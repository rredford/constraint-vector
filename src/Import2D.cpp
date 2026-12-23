// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#include "Import2D.h"
#include "Curves.h"
#include "SketchTools.h"
#include "TextPath.h"
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QHash>
#include <QLineF>
#include <QRegularExpression>
#include <QTransform>
#include <QXmlStreamReader>
#include <cmath>
#include <functional>
#include <memory>

namespace {

double dot(QPointF a, QPointF b) { return a.x() * b.x() + a.y() * b.y(); }
double cross(QPointF a, QPointF b) { return a.x() * b.y() - a.y() * b.x(); }
double len(QPointF a) { return std::hypot(a.x(), a.y()); }
QPointF lin(const QTransform &t, QPointF v) { return t.map(v) - t.map(QPointF(0, 0)); }   // linear part

// ---------------- emitting geometry (shared by SVG and DXF) ----------------
class Emitter {
public:
    Sketch &s;
    const ImportOptions &opt;
    QStringList &log;
    int group = 1;
    QHash<QString, int> groupIds;

    Emitter(Sketch &sk, const ImportOptions &o, QStringList &l) : s(sk), opt(o), log(l) {}

    void useGroup(const QString &name)
    {
        const QString n = name.isEmpty() ? QString("Imported") : name;
        auto it = groupIds.find(n);
        if (it == groupIds.end()) {
            int id;
            if (s.groups.size() == 1 && s.geometry.isEmpty() && groupIds.isEmpty()) { s.groups[0].name = n; id = s.groups[0].id; }
            else id = s.addGroup(n);
            it = groupIds.insert(n, id);
        }
        group = *it;
    }
    int add(Geo g) { g.group = group; return s.add(g); }

    void line(const QTransform &t, QPointF a, QPointF b)
    {
        Geo g; g.type = Geo::Line; g.p1 = t.map(a); g.p2 = t.map(b);
        if (len(g.p2 - g.p1) > 1e-5) add(g);   // shorter: a rounding gap (FreeCAD drops these too)
    }
    void point(const QTransform &t, QPointF p) { Geo g; g.type = Geo::Point; g.p1 = t.map(p); add(g); }

    // A conic (circle/ellipse arc) given in source coordinates by its centre and two orthogonal
    // semi-axis vectors P, Q (point(u) = c + cos u P + sin u Q), parameters u0 < u1 (or full).
    // Any affine map keeps it a conic: rebuild principal axes from the mapped conjugate diameters.
    void conic(const QTransform &t, QPointF c, QPointF P, QPointF Q, double u0, double u1, bool full)
    {
        const QPointF cc = t.map(c), p = lin(t, P), q = lin(t, Q);
        const double t0 = 0.5 * std::atan2(2 * dot(p, q), dot(p, p) - dot(q, q));
        QPointF A = p * std::cos(t0) + q * std::sin(t0), B = -p * std::sin(t0) + q * std::cos(t0);
        double v0 = u0 - t0, v1 = u1 - t0;
        if (cross(A, B) < 0) { B = -B; const double w0 = -v1, w1 = -v0; v0 = w0; v1 = w1; }
        const double a = len(A), b = len(B), rot = std::atan2(A.y(), A.x());
        if (a < 1e-12 || b < 1e-12) return;
        while (v1 <= v0) v1 += 2 * M_PI;
        if (std::abs(a - b) <= 1e-9 * std::max(a, b)) {   // circle / arc
            Geo g; g.center = cc; g.r = (a + b) / 2;
            if (full) g.type = Geo::Circle;
            else { g.type = Geo::Arc; g.a0 = rot + v0; g.a1 = rot + v1; }
            add(g);
            return;
        }
        Geo e; e.type = full ? Geo::Ellipse : Geo::ArcOfEllipse; e.center = cc; e.r = a; e.r2 = b; e.rot = rot;
        e.a0 = v0; e.a1 = v1; e.group = group;
        Tools::addEllipse(s, e, opt.ellipseHelpers);
    }
    void circle(const QTransform &t, QPointF c, double r) { conic(t, c, {r, 0}, {0, r}, 0, 2 * M_PI, true); }

    void bspline(const QTransform &t, QVector<QPointF> poles, int degree, QVector<double> weights = {},
                 QVector<double> knots = {}, QVector<int> mults = {}, bool periodic = false)
    {
        Geo g; g.type = Geo::BSpline; g.degree = degree; g.periodic = periodic;
        for (QPointF &p : poles) p = t.map(p);
        g.poles = poles; g.weights = weights; g.knots = knots; g.mults = mults;
        Curves::normaliseBSpline(g);
        if (g.poles.size() < 2) return;
        // a "curve" whose poles are all on one line through its ends is a straight line
        bool straight = !periodic && !Curves::isRational(g);
        const QPointF a = g.poles.first(), b = g.poles.last(), d = b - a;
        for (QPointF p : g.poles) {
            const double l = len(d);
            if (l < 1e-12 || std::abs(cross(p - a, d)) / l > 1e-9 || dot(p - a, d) < -1e-9 || dot(p - b, -d) < -1e-9) { straight = false; break; }
        }
        if (straight) { Geo l; l.type = Geo::Line; l.p1 = a; l.p2 = b; if (len(d) > 1e-9) add(l); return; }
        add(g);
    }

    void text(const QTransform &t, QPointF at, const QString &str, double emSize, const QString &family, bool bold, bool italic, double extraAngle = 0)
    {
        if (str.trimmed().isEmpty()) return;
        Geo g; g.type = Geo::Text; g.text = str; g.font = family; g.bold = bold; g.italic = italic;
        g.p1 = t.map(at);
        const QPointF xdir = lin(t, QPointF(1, 0));
        g.rot = std::atan2(xdir.y(), xdir.x()) + extraAngle;
        double ratio = 0.7;   // cap height / em
        if (TextPath::available()) {
            QFont f(family.isEmpty() ? QString("Sans Serif") : family);
            f.setPixelSize(100); f.setBold(bold); f.setItalic(italic);
            const double ch = QFontMetricsF(f).capHeight();
            if (ch > 0) ratio = ch / 100;
        }
        g.r = emSize * ratio * len(xdir);
        if (g.r > 0) add(g);
    }
};

// Coincident constraints where curve ends meet (within tol).
void joinEnds(Sketch &s, const QVector<int> &ids, double tol)
{
    struct E { QPointF p; Ref r; };
    QVector<E> ends;
    for (int id : ids) {
        const Geo *g = s.find(id);
        if (!g || !g->isCurve() || g->isClosed()) continue;
        ends.push_back({g->point(Start), Ref{id, Start}});
        ends.push_back({g->point(End), Ref{id, End}});
    }
    std::sort(ends.begin(), ends.end(), [](const E &a, const E &b) { return a.p.x() < b.p.x(); });
    QVector<int> rootOf(ends.size());
    for (int i = 0; i < ends.size(); ++i) rootOf[i] = i;
    for (int i = 0; i < ends.size(); ++i)
        for (int j = i + 1; j < ends.size() && ends[j].p.x() - ends[i].p.x() <= tol; ++j) {
            if (ends[i].r.geo == ends[j].r.geo || len(ends[i].p - ends[j].p) > tol) continue;
            if (rootOf[j] != j) continue;   // already joined to an earlier point
            rootOf[j] = rootOf[i];
            Constraint c; c.type = Constraint::Coincident; c.refs = {ends[rootOf[i]].r, ends[j].r};
            s.addConstraint(c);
        }
}

// ---------------- SVG ----------------
struct Node {
    QString name;
    QXmlStreamAttributes attrs;
    QString text;
    QVector<std::shared_ptr<Node>> kids;
    QString attr(const char *n) const
    {
        for (const QXmlStreamAttribute &a : attrs)
            if (a.qualifiedName() == QLatin1String(n) || a.name() == QLatin1String(n)) return a.value().toString();
        return {};
    }
};

// Length with an optional unit -> user units (px, 96 dpi) or mm.
double unitFactorPx(const QString &u)
{
    if (u == "mm") return 96 / 25.4;
    if (u == "cm") return 96 / 2.54;
    if (u == "in") return 96;
    if (u == "pt") return 96.0 / 72;
    if (u == "pc") return 16;
    return 1;   // px, user units, em (approximate)
}
double lengthPx(const QString &s, double dflt = 0)
{
    static const QRegularExpression re("^\\s*([-+]?(?:\\d+\\.?\\d*|\\.\\d+)(?:[eE][-+]?\\d+)?)\\s*([a-z%]*)\\s*$");
    auto m = re.match(s);
    if (!m.hasMatch()) return dflt;
    return m.captured(1).toDouble() * unitFactorPx(m.captured(2));
}

QTransform parseTransform(const QString &s)
{
    QTransform t;
    static const QRegularExpression fn("(matrix|translate|scale|rotate|skewX|skewY)\\s*\\(([^)]*)\\)");
    static const QRegularExpression num("[-+]?(?:\\d+\\.?\\d*|\\.\\d+)(?:[eE][-+]?\\d+)?");
    auto it = fn.globalMatch(s);
    while (it.hasNext()) {
        auto m = it.next();
        QVector<double> v;
        auto ni = num.globalMatch(m.captured(2));
        while (ni.hasNext()) v << ni.next().captured(0).toDouble();
        const QString f = m.captured(1);
        QTransform k;
        if (f == "matrix" && v.size() == 6) k = QTransform(v[0], v[1], v[2], v[3], v[4], v[5]);
        else if (f == "translate" && !v.isEmpty()) k.translate(v[0], v.value(1, 0));
        else if (f == "scale" && !v.isEmpty()) k.scale(v[0], v.value(1, v[0]));
        else if (f == "rotate" && !v.isEmpty()) {
            if (v.size() == 3) { k.translate(v[1], v[2]); k.rotate(v[0]); k.translate(-v[1], -v[2]); }
            else k.rotate(v[0]);
        } else if (f == "skewX" && !v.isEmpty()) k.shear(std::tan(v[0] * M_PI / 180), 0);
        else if (f == "skewY" && !v.isEmpty()) k.shear(0, std::tan(v[0] * M_PI / 180));
        t = k * t;   // later items apply first to the points (QTransform: row vectors)
    }
    return t;
}

// style="display:none" / display / visibility attributes
bool hidden(const Node &n)
{
    if (n.attr("display") == "none" || n.attr("visibility") == "hidden") return true;
    const QString st = n.attr("style");
    return st.contains(QRegularExpression("display\\s*:\\s*none")) || st.contains(QRegularExpression("visibility\\s*:\\s*hidden"));
}
QString styleValue(const Node &n, const QString &key)
{
    const QString direct = n.attr(key.toLatin1().constData());
    if (!direct.isEmpty()) return direct;
    static QHash<QString, QRegularExpression> cache;
    if (!cache.contains(key)) cache[key] = QRegularExpression(key + "\\s*:\\s*([^;]+)");
    auto m = cache[key].match(n.attr("style"));
    return m.hasMatch() ? m.captured(1).trimmed() : QString();
}

class PathParser {
public:
    explicit PathParser(const QString &d) : s(d) {}
    bool atCommand() { skipSep(); return i < s.size() && s[i].isLetter() && s[i] != 'e' && s[i] != 'E'; }
    bool atEnd() { skipSep(); return i >= s.size(); }
    QChar command() { skipSep(); return s[i++]; }
    bool number(double *v)
    {
        skipSep();
        int st = i;
        if (i < s.size() && (s[i] == '+' || s[i] == '-')) ++i;
        bool dot = false, digits = false;
        while (i < s.size() && (s[i].isDigit() || (s[i] == '.' && !dot))) { if (s[i] == '.') dot = true; else digits = true; ++i; }
        if (digits && i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
            int k = i + 1;
            if (k < s.size() && (s[k] == '+' || s[k] == '-')) ++k;
            if (k < s.size() && s[k].isDigit()) { i = k; while (i < s.size() && s[i].isDigit()) ++i; }
        }
        if (!digits) { i = st; return false; }
        *v = s.mid(st, i - st).toDouble();
        return true;
    }
    bool flag(bool *f)   // arc flags may be written without separators ("011")
    {
        skipSep();
        if (i < s.size() && (s[i] == '0' || s[i] == '1')) { *f = s[i] == '1'; ++i; return true; }
        return false;
    }
private:
    void skipSep() { while (i < s.size() && (s[i].isSpace() || s[i] == ',')) ++i; }
    QString s;
    int i = 0;
};

class SvgImporter {
public:
    SvgImporter(Emitter &e) : em(e) {}
    Emitter &em;
    QHash<QString, std::shared_ptr<Node>> byId;
    int useDepth = 0;

    void collectIds(const std::shared_ptr<Node> &n)
    {
        const QString id = n->attr("id");
        if (!id.isEmpty()) byId.insert(id, n);
        for (const auto &k : n->kids) collectIds(k);
    }

    void path(const QTransform &t, const QString &d)
    {
        PathParser p(d);
        QPointF cur, start, lastCtrl;
        QChar lastCmd;
        while (!p.atEnd()) {
            if (!p.atCommand()) { em.log << "SVG path: unexpected data, rest of the path skipped"; return; }
            const QChar cmd = p.command();
            const bool rel = cmd.isLower();
            const QChar C = cmd.toUpper();
            auto P = [&](double x, double y) { return rel ? cur + QPointF(x, y) : QPointF(x, y); };
            bool first = true;
            do {
                double a, b, c, d2, e, f;
                if (C == 'Z') {
                    if (len(cur - start) > 1e-12) em.line(t, cur, start);
                    cur = start; lastCmd = 'Z';
                    break;
                } else if (C == 'M') {
                    if (!p.number(&a) || !p.number(&b)) break;
                    QPointF q = P(a, b);
                    if (first) { cur = start = q; first = false; lastCmd = 'M'; continue; }
                    em.line(t, cur, q); cur = q;   // following pairs are line-tos
                } else if (C == 'L') {
                    if (!p.number(&a) || !p.number(&b)) break;
                    QPointF q = P(a, b); em.line(t, cur, q); cur = q;
                } else if (C == 'H') {
                    if (!p.number(&a)) break;
                    QPointF q(rel ? cur.x() + a : a, cur.y()); em.line(t, cur, q); cur = q;
                } else if (C == 'V') {
                    if (!p.number(&a)) break;
                    QPointF q(cur.x(), rel ? cur.y() + a : a); em.line(t, cur, q); cur = q;
                } else if (C == 'C' || C == 'S') {
                    QPointF c1;
                    if (C == 'C') { if (!p.number(&a) || !p.number(&b)) break; c1 = P(a, b); }
                    else c1 = (lastCmd == 'C' || lastCmd == 'S') ? 2 * cur - lastCtrl : cur;
                    if (!p.number(&c) || !p.number(&d2) || !p.number(&e) || !p.number(&f)) break;
                    QPointF c2 = P(c, d2), q = P(e, f);
                    em.bspline(t, {cur, c1, c2, q}, 3);
                    lastCtrl = c2; cur = q;
                } else if (C == 'Q' || C == 'T') {
                    QPointF c1;
                    if (C == 'Q') { if (!p.number(&a) || !p.number(&b)) break; c1 = P(a, b); }
                    else c1 = (lastCmd == 'Q' || lastCmd == 'T') ? 2 * cur - lastCtrl : cur;
                    if (!p.number(&c) || !p.number(&d2)) break;
                    QPointF q = P(c, d2);
                    em.bspline(t, {cur, c1, q}, 2);
                    lastCtrl = c1; cur = q;
                } else if (C == 'A') {
                    double rx, ry, phi; bool large, sweep;
                    if (!p.number(&rx) || !p.number(&ry) || !p.number(&phi) || !p.flag(&large) || !p.flag(&sweep) || !p.number(&e) || !p.number(&f)) break;
                    QPointF q = P(e, f);
                    arc(t, cur, q, rx, ry, phi, large, sweep);
                    cur = q;
                } else { em.log << QString("SVG path: command '%1' not supported").arg(cmd); return; }
                lastCmd = C;
                first = false;
            } while (!p.atCommand() && !p.atEnd());
            if (C != 'C' && C != 'S' && C != 'Q' && C != 'T') lastCtrl = cur;
        }
    }

    // SVG elliptical arc (endpoint form) -> centre form (SVG spec F.6.5), then emitted as a conic.
    void arc(const QTransform &t, QPointF p1, QPointF p2, double rx, double ry, double phiDeg, bool large, bool sweep)
    {
        rx = std::abs(rx); ry = std::abs(ry);
        if (len(p2 - p1) < 1e-12) return;
        if (rx < 1e-12 || ry < 1e-12) { em.line(t, p1, p2); return; }
        const double phi = phiDeg * M_PI / 180, cs = std::cos(phi), sn = std::sin(phi);
        const QPointF h = (p1 - p2) / 2;
        const double x1 = cs * h.x() + sn * h.y(), y1 = -sn * h.x() + cs * h.y();
        double lam = (x1 * x1) / (rx * rx) + (y1 * y1) / (ry * ry);
        if (lam > 1) { rx *= std::sqrt(lam); ry *= std::sqrt(lam); }
        double num = rx * rx * ry * ry - rx * rx * y1 * y1 - ry * ry * x1 * x1;
        double den = rx * rx * y1 * y1 + ry * ry * x1 * x1;
        double k = std::sqrt(std::max(0.0, num / den)) * (large == sweep ? -1 : 1);
        const double cxp = k * rx * y1 / ry, cyp = -k * ry * x1 / rx;
        const QPointF c(cs * cxp - sn * cyp + (p1.x() + p2.x()) / 2, sn * cxp + cs * cyp + (p1.y() + p2.y()) / 2);
        auto ang = [](double ux, double uy) { return std::atan2(uy, ux); };
        const double th1 = ang((x1 - cxp) / rx, (y1 - cyp) / ry);
        double dth = ang((-x1 - cxp) / rx, (-y1 - cyp) / ry) - th1;
        if (sweep && dth < 0) dth += 2 * M_PI;
        if (!sweep && dth > 0) dth -= 2 * M_PI;
        const QPointF P(rx * cs, rx * sn), Q(-ry * sn, ry * cs);
        const double u0 = dth >= 0 ? th1 : th1 + dth, u1 = dth >= 0 ? th1 + dth : th1;
        em.conic(t, c, P, Q, u0, u1, false);
    }

    void element(const Node &n, QTransform t, bool topLevel)
    {
        static const QStringList skip = {"defs", "clipPath", "mask", "marker", "pattern", "symbol", "metadata", "title", "desc",
                                         "style", "script", "namedview", "linearGradient", "radialGradient", "filter"};
        if (skip.contains(n.name) || hidden(n)) return;
        // m35: cov's own enclosed-area shapes (class "area") repeat the outlines: not lines
        if (n.name == "path" && n.attr("class") == "area") return;
        if (!n.attr("transform").isEmpty()) t = parseTransform(n.attr("transform")) * t;
        auto num = [&](const char *a, double d = 0) { return lengthPx(n.attr(a), d); };
        if (n.name == "g" || n.name == "svg" || n.name == "a" || n.name == "switch") {
            if (topLevel && n.name == "g") {
                QString label = n.attr("inkscape:label");
                if (label.isEmpty()) label = n.attr("id");
                em.useGroup(label);
            }
            for (const auto &k : n.kids) element(*k, t, false);
            if (topLevel && n.name == "g") em.useGroup("SVG");
        } else if (n.name == "path") path(t, n.attr("d"));
        else if (n.name == "line") em.line(t, {num("x1"), num("y1")}, {num("x2"), num("y2")});
        else if (n.name == "polyline" || n.name == "polygon") {
            QString pts = n.attr("points");
            path(t, "M " + pts + (n.name == "polygon" ? " Z" : ""));
        } else if (n.name == "rect") {
            const double x = num("x"), y = num("y"), w = num("width"), h = num("height");
            double rx = num("rx", -1), ry = num("ry", -1);
            if (rx < 0) rx = ry;
            if (ry < 0) ry = rx;
            rx = std::clamp(rx, 0.0, w / 2); ry = std::clamp(ry, 0.0, h / 2);
            if (w <= 0 || h <= 0) return;
            if (rx <= 0 || ry <= 0) { path(t, QString("M %1 %2 h %3 v %4 h %5 Z").arg(x).arg(y).arg(w).arg(h).arg(-w)); return; }
            path(t, QString("M %1 %2 H %3 A %4 %5 0 0 1 %6 %7 V %8 A %4 %5 0 0 1 %9 %10 H %11 A %4 %5 0 0 1 %12 %13 V %14 A %4 %5 0 0 1 %11 %2 Z")
                     .arg(x + rx).arg(y).arg(x + w - rx).arg(rx).arg(ry).arg(x + w).arg(y + ry).arg(y + h - ry)
                     .arg(x + w - rx).arg(y + h).arg(x + rx).arg(x).arg(y + h - ry).arg(y + ry));
        } else if (n.name == "circle") {
            const double r = num("r");
            if (r > 0) em.circle(t, {num("cx"), num("cy")}, r);
        } else if (n.name == "ellipse") {
            const double rx = num("rx"), ry = num("ry");
            if (rx > 0 && ry > 0) em.conic(t, {num("cx"), num("cy")}, {rx, 0}, {0, ry}, 0, 2 * M_PI, true);
        } else if (n.name == "use") {
            QString href = n.attr("xlink:href"); if (href.isEmpty()) href = n.attr("href");
            auto it = byId.find(href.mid(1));
            if (it == byId.end() || useDepth > 8) { em.log << "SVG <use>: reference " + href + " not found"; return; }
            QTransform tu = QTransform::fromTranslate(num("x"), num("y")) * t;
            ++useDepth;
            const Node &ref = **it;
            if (ref.name == "symbol") for (const auto &k : ref.kids) element(*k, tu, false);
            else element(ref, tu, false);
            --useDepth;
        } else if (n.name == "text") {
            const double size = lengthPx(styleValue(n, "font-size"), 16);
            QString family = styleValue(n, "font-family").split(',').value(0).remove('\'').remove('"').trimmed();
            const bool bold = styleValue(n, "font-weight").contains("bold") || styleValue(n, "font-weight").toInt() >= 600;
            const bool italic = styleValue(n, "font-style").contains("italic");
            QStringList lines;
            QString own = n.text.simplified();
            if (!own.isEmpty()) lines << own;
            for (const auto &k : n.kids) if (k->name == "tspan") { QString tt = k->text.simplified(); if (!tt.isEmpty()) lines << tt; }
            double x = num("x"), y = num("y");
            if (n.attr("x").isEmpty() && !n.kids.isEmpty()) { x = lengthPx(n.kids[0]->attr("x")); y = lengthPx(n.kids[0]->attr("y")); }
            if (styleValue(n, "text-anchor") == "middle" || styleValue(n, "text-anchor") == "end")
                em.log << "SVG <text>: centred/right-aligned text placed from its left end";
            em.text(t, {x, y}, lines.join('\n'), size, family, bold, italic);
        } else if (n.name == "image") em.log << "SVG <image>: bitmaps are not imported";
    }
};

std::shared_ptr<Node> parseXml(const QByteArray &data, QString *error)
{
    QXmlStreamReader x(data);
    std::shared_ptr<Node> root;
    QVector<std::shared_ptr<Node>> stack;
    while (!x.atEnd()) {
        x.readNext();
        if (x.isStartElement()) {
            auto n = std::make_shared<Node>();
            n->name = x.name().toString();
            n->attrs = x.attributes();
            if (!stack.isEmpty()) stack.last()->kids << n;
            else root = n;
            stack << n;
        } else if (x.isEndElement()) {
            if (!stack.isEmpty()) stack.removeLast();
        } else if (x.isCharacters() && !stack.isEmpty()) stack.last()->text += x.text();
    }
    if (x.hasError()) { *error = "SVG: " + x.errorString(); return nullptr; }
    if (!root || root->name != "svg") { *error = "Not an SVG file."; return nullptr; }
    return root;
}

// ---------------- DXF ----------------
struct DxfEnt {
    QString type, layer;
    QVector<QPair<int, QString>> codes;
    QVector<DxfEnt> vertices;   // POLYLINE
    double d(int code, double dflt = 0) const { for (const auto &c : codes) if (c.first == code) return c.second.trimmed().toDouble(); return dflt; }
    QString s(int code) const { for (const auto &c : codes) if (c.first == code) return c.second; return {}; }
    int i(int code, int dflt = 0) const { for (const auto &c : codes) if (c.first == code) return c.second.trimmed().toInt(); return dflt; }
    QVector<double> all(int code) const { QVector<double> v; for (const auto &c : codes) if (c.first == code) v << c.second.trimmed().toDouble(); return v; }
};
struct DxfBlock { QPointF base; QVector<DxfEnt> ents; };

class DxfImporter {
public:
    Emitter &em;
    QHash<QString, DxfBlock> blocks;
    double unit = 1;
    int depth = 0;
    QSet<QString> warned;
    explicit DxfImporter(Emitter &e) : em(e) {}

    void note(const QString &s) { if (!warned.contains(s)) { warned.insert(s); em.log << s; } }

    void entity(const DxfEnt &e, const QTransform &t, const QString &insertLayer)
    {
        const QString layer = (e.layer == "0" && !insertLayer.isEmpty()) ? insertLayer : e.layer;
        em.useGroup(layer.isEmpty() ? QString("0") : layer);
        // OCS mirrored about Y when the extrusion points down (common in 2D CAD output)
        QTransform tt = t;
        if (e.d(230, 1) < 0) tt = QTransform::fromScale(-1, 1) * t;
        const QString &T = e.type;
        if (T == "LINE") em.line(tt, {e.d(10), e.d(20)}, {e.d(11), e.d(21)});
        else if (T == "POINT") em.point(tt, {e.d(10), e.d(20)});
        else if (T == "CIRCLE") em.circle(tt, {e.d(10), e.d(20)}, e.d(40));
        else if (T == "ARC") {
            const double r = e.d(40), a0 = e.d(50) * M_PI / 180;
            double a1 = e.d(51) * M_PI / 180;
            while (a1 <= a0) a1 += 2 * M_PI;
            em.conic(tt, {e.d(10), e.d(20)}, {r, 0}, {0, r}, a0, a1, false);
        } else if (T == "ELLIPSE") {
            const QPointF c(e.d(10), e.d(20)), M(e.d(11), e.d(21));
            const double ratio = e.d(40, 1);
            const QPointF N = QPointF(-M.y(), M.x()) * ratio;
            double u0 = e.d(41, 0), u1 = e.d(42, 2 * M_PI);
            const bool full = std::abs(std::remainder(u1 - u0, 2 * M_PI)) < 1e-9;
            while (u1 <= u0) u1 += 2 * M_PI;
            em.conic(tt, c, M, N, u0, u1, full);
        } else if (T == "LWPOLYLINE") {
            QVector<QPointF> pts; QVector<double> bulge;
            for (const auto &c : e.codes) {
                if (c.first == 10) { pts << QPointF(c.second.toDouble(), 0); bulge << 0; }
                else if (c.first == 20 && !pts.isEmpty()) pts.last().setY(c.second.toDouble());
                else if (c.first == 42 && !bulge.isEmpty()) bulge.last() = c.second.toDouble();
            }
            polyline(tt, pts, bulge, e.i(70) & 1);
        } else if (T == "POLYLINE") {
            if (e.i(70) & (8 | 16 | 64)) { note("DXF: 3D polylines and meshes are not imported"); return; }
            QVector<QPointF> pts; QVector<double> bulge;
            for (const DxfEnt &v : e.vertices) { pts << QPointF(v.d(10), v.d(20)); bulge << v.d(42); }
            polyline(tt, pts, bulge, e.i(70) & 1);
        } else if (T == "SPLINE") {
            const int degree = e.i(71, 3);
            QVector<double> xs = e.all(10), ys = e.all(20), knotsFlat = e.all(40), w = e.all(41);
            QVector<QPointF> poles;
            for (int k = 0; k < std::min(xs.size(), ys.size()); ++k) poles << QPointF(xs[k], ys[k]);
            if (poles.size() < 2) {
                QVector<double> fx = e.all(11), fy = e.all(21);
                if (fx.size() >= 2) {   // fit points only: a curve through them (Catmull-Rom style cubic pieces)
                    QVector<QPointF> f;
                    for (int k = 0; k < std::min(fx.size(), fy.size()); ++k) f << QPointF(fx[k], fy[k]);
                    for (int k = 0; k + 1 < f.size(); ++k) {
                        QPointF d0 = (f[std::min(k + 1, int(f.size()) - 1)] - f[std::max(k - 1, 0)]) / 2, d1 = (f[std::min(k + 2, int(f.size()) - 1)] - f[k]) / 2;
                        em.bspline(tt, {f[k], f[k] + d0 / 3, f[k + 1] - d1 / 3, f[k + 1]}, 3);
                    }
                    note("DXF: splines given by fit points only were approximated through those points");
                }
                return;
            }
            if (w.size() != poles.size()) w.clear();
            QVector<double> knots; QVector<int> mults;
            for (double k : knotsFlat) {
                if (!knots.isEmpty() && std::abs(knots.last() - k) < 1e-12) ++mults.last();
                else { knots << k; mults << 1; }
            }
            const bool clamped = mults.size() >= 2 && mults.first() == degree + 1 && mults.last() == degree + 1
                                 && knotsFlat.size() == poles.size() + degree + 1;
            if (!clamped) {
                note("DXF: an unclamped spline was approximated (same control points, clamped)");
                em.bspline(tt, poles, degree);   // fallback: uniform clamped on the same poles
                return;
            }
            em.bspline(tt, poles, degree, w, knots, mults, false);
        } else if (T == "TEXT" || T == "MTEXT") {
            QString str = e.s(1);
            if (T == "MTEXT") {
                QString more; for (const auto &c : e.codes) if (c.first == 3) more += c.second;
                str = more + str;
                str.replace("\\P", "\n");
                str.remove(QRegularExpression("\\\\[A-Za-z][^;]*;"));
                str.remove('{').remove('}');
                note("DXF: MTEXT formatting was dropped and its position approximated");
            }
            double rot = e.d(50) * M_PI / 180;
            if (T == "MTEXT" && (e.d(11) != 0 || e.d(21) != 0)) rot = std::atan2(e.d(21), e.d(11));
            const double h = e.d(40, 2.5);
            QPointF at(e.d(10), e.d(20));
            if (T == "MTEXT") at -= QPointF(-std::sin(rot), std::cos(rot)) * h;   // top-left -> first baseline (approx.)
            Geo g; g.type = Geo::Text; g.text = str; g.p1 = tt.map(at); g.r = h * len(lin(tt, {1, 0}));
            const QPointF xd = lin(tt, QPointF(std::cos(rot), std::sin(rot)));
            g.rot = std::atan2(xd.y(), xd.x());
            if (!str.trimmed().isEmpty() && g.r > 0) em.add(g);
        } else if (T == "INSERT") {
            auto it = blocks.find(e.s(2));
            if (it == blocks.end()) { note("DXF: block '" + e.s(2) + "' not found"); return; }
            if (e.i(70, 1) > 1 || e.i(71, 1) > 1) note("DXF: block arrays (rows/columns) use the first copy only");
            if (depth > 8) return;
            QTransform k;
            k.translate(e.d(10), e.d(20));
            k.rotate(e.d(50));
            k.scale(e.d(41, 1), e.d(42, e.d(41, 1)));
            k.translate(-it->base.x(), -it->base.y());
            ++depth;
            for (const DxfEnt &be : it->ents) entity(be, k * tt, layer);
            --depth;
        } else if (!T.isEmpty() && T != "SEQEND" && T != "VERTEX" && T != "ATTRIB" && T != "ATTDEF")
            note("DXF: " + T + " entities are not imported");
    }

    void polyline(const QTransform &t, const QVector<QPointF> &pts, const QVector<double> &bulge, bool closed)
    {
        const int n = pts.size();
        for (int k = 0; k + 1 < n + (closed ? 1 : 0); ++k) {
            const QPointF a = pts[k], b = pts[(k + 1) % n];
            const double bu = bulge.value(k);
            if (std::abs(bu) < 1e-12) { em.line(t, a, b); continue; }
            // bulge = tan(sweep / 4), positive = counter-clockwise
            const double sweep = 4 * std::atan(bu);
            const double chord = len(b - a), r = chord / (2 * std::sin(std::abs(sweep) / 2));
            const QPointF mid = (a + b) / 2, dir = (b - a) / chord, nrm(-dir.y(), dir.x());
            const double off = r * std::cos(std::abs(sweep) / 2);   // negative past 180 degrees: centre on the other side
            const QPointF c = mid + nrm * (sweep > 0 ? off : -off);
            double a0 = std::atan2(a.y() - c.y(), a.x() - c.x()), a1 = std::atan2(b.y() - c.y(), b.x() - c.x());
            if (sweep < 0) std::swap(a0, a1);
            while (a1 <= a0) a1 += 2 * M_PI;
            em.conic(t, c, {r, 0}, {0, r}, a0, a1, false);
        }
    }
};

QVector<QPair<int, QString>> dxfPairs(const QByteArray &data)
{
    QVector<QPair<int, QString>> out;
    const QList<QByteArray> lines = data.split('\n');
    for (int k = 0; k + 1 < lines.size(); k += 2) {
        bool ok;
        int code = lines[k].trimmed().toInt(&ok);
        if (!ok) { --k; continue; }   // tolerate stray lines
        out.push_back({code, QString::fromUtf8(lines[k + 1]).trimmed().remove('\r')});
    }
    return out;
}

} // namespace

// ---------------- public ----------------
bool importSvg(const QByteArray &data, ImportedDrawing *out, QString *error, const ImportOptions &o)
{
    auto root = parseXml(data, error);
    if (!root) return false;
    *out = ImportedDrawing();
    Emitter em(out->sketch, o, out->log);
    SvgImporter im(em);
    im.collectIds(root);
    // Root: viewBox and size -> mm, then flip Y so the page's bottom-left corner is the origin.
    double W = lengthPx(root->attr("width"), -1), H = lengthPx(root->attr("height"), -1);   // px
    QVector<double> vb;
    for (const QString &v : root->attr("viewBox").split(QRegularExpression("[\\s,]+"), Qt::SkipEmptyParts)) vb << v.toDouble();
    QTransform user;   // user units -> px
    if (vb.size() == 4 && vb[2] > 0 && vb[3] > 0) {
        if (W < 0) W = vb[2];
        if (H < 0) H = vb[3];
        const double sx = W / vb[2], sy = H / vb[3];
        const QString par = root->attr("preserveAspectRatio");
        if (par.startsWith("none")) user = QTransform::fromTranslate(-vb[0], -vb[1]) * QTransform::fromScale(sx, sy);
        else {   // xMidYMid meet
            const double sc = std::min(sx, sy);
            user = QTransform::fromTranslate(-vb[0], -vb[1]) * QTransform::fromScale(sc, sc)
                 * QTransform::fromTranslate((W - vb[2] * sc) / 2, (H - vb[3] * sc) / 2);
        }
    }
    const double mmPerPx = 25.4 / 96;
    QTransform toMm = user * QTransform::fromScale(mmPerPx, mmPerPx);
    const double pageH = H > 0 ? H * mmPerPx : 0;
    const QTransform flip(1, 0, 0, -1, 0, pageH);
    em.useGroup("SVG");
    for (const auto &k : root->kids) im.element(*k, toMm * flip, true);
    // drop an unused default group
    if (out->sketch.groups.size() > 1)
        for (int i = out->sketch.groups.size() - 1; i >= 0; --i) {
            const int gid = out->sketch.groups[i].id;
            bool used = false;
            for (const Geo &g : out->sketch.geometry) if (g.group == gid) { used = true; break; }
            if (!used) out->sketch.groups.removeAt(i);
        }
    out->sketch.activeGroup = out->sketch.groups.value(0).id;
    if (o.joinEnds) {
        QVector<int> ids; for (const Geo &g : out->sketch.geometry) ids << g.id;
        joinEnds(out->sketch, ids, o.joinTolerance);
    }
    if (out->sketch.geometry.isEmpty()) out->log << "SVG: no drawable shapes found";
    return true;
}

bool importDxf(const QByteArray &data, ImportedDrawing *out, QString *error, const ImportOptions &o)
{
    if (data.startsWith("AutoCAD Binary DXF")) { *error = "Binary DXF is not supported (save as ASCII DXF)."; return false; }
    const auto pairs = dxfPairs(data);
    if (pairs.isEmpty()) { *error = "Not a DXF file."; return false; }
    *out = ImportedDrawing();
    Emitter em(out->sketch, o, out->log);
    DxfImporter im(em);
    QString section;
    QVector<DxfEnt> ents;
    DxfBlock *block = nullptr;
    QString blockName;
    DxfEnt cur;
    bool inEnt = false, inPoly = false;
    DxfEnt poly;
    auto flush = [&] {
        if (!inEnt) return;
        inEnt = false;
        if (cur.type == "VERTEX" && inPoly) { poly.vertices << cur; return; }
        if (cur.type == "SEQEND" && inPoly) { inPoly = false; (block ? block->ents : ents) << poly; return; }
        if (cur.type == "POLYLINE") { inPoly = true; poly = cur; return; }
        if (section == "BLOCKS" && cur.type == "BLOCK") {
            blockName = cur.s(2);
            block = &im.blocks[blockName];
            block->base = QPointF(cur.d(10), cur.d(20));
            return;
        }
        if (section == "BLOCKS" && cur.type == "ENDBLK") { block = nullptr; return; }
        if (section == "ENTITIES" || (section == "BLOCKS" && block)) (block ? block->ents : ents) << cur;
    };
    QString headerVar;
    for (int k = 0; k < pairs.size(); ++k) {
        const auto &[code, val] = pairs[k];
        if (code == 0) {
            flush();
            if (val == "SECTION") { section = (k + 1 < pairs.size() && pairs[k + 1].first == 2) ? pairs[k + 1].second : QString(); ++k; continue; }
            if (val == "ENDSEC") { section.clear(); continue; }
            if (val == "EOF") break;
            if (section == "ENTITIES" || section == "BLOCKS") { cur = DxfEnt(); cur.type = val; inEnt = true; }
            continue;
        }
        if (section == "HEADER") {
            if (code == 9) headerVar = val;
            else if (headerVar == "$INSUNITS" && code == 70) {
                static const QHash<int, double> u = {{1, 25.4}, {2, 304.8}, {4, 1}, {5, 10}, {6, 1000}, {13, 0.001}, {14, 100}};
                im.unit = u.value(val.toInt(), 1);
                if (!u.contains(val.toInt()) && val.toInt() != 0) out->log << "DXF: drawing units not recognised, read as mm";
            }
            continue;
        }
        if (inEnt) {
            if (code == 8) cur.layer = val;
            cur.codes.push_back({code, val});
        }
    }
    flush();
    const QTransform t = QTransform::fromScale(im.unit, im.unit);
    for (const DxfEnt &e : ents) im.entity(e, t, QString());
    out->sketch.activeGroup = out->sketch.groups.value(0).id;
    if (o.joinEnds) {
        QVector<int> ids; for (const Geo &g : out->sketch.geometry) ids << g.id;
        joinEnds(out->sketch, ids, o.joinTolerance * std::max(1.0, im.unit));
    }
    if (out->sketch.geometry.isEmpty()) out->log << "DXF: no drawable entities found";
    return true;
}

bool importDrawingFile(const QString &path, ImportedDrawing *out, QString *error, const ImportOptions &o)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) { *error = f.errorString(); return false; }
    const QByteArray data = f.readAll();
    const QString ext = QFileInfo(path).suffix().toLower();
    bool ok = ext == "dxf" ? importDxf(data, out, error, o) : importSvg(data, out, error, o);
    if (ok) {   // name the default group after the file
        const QString base = QFileInfo(path).completeBaseName();
        for (Group &g : out->sketch.groups) if (g.name == "SVG" || g.name == "Imported") g.name = base;
    }
    return ok;
}

QVector<int> mergeDrawing(Sketch &target, const Sketch &src, const QString &prefix)
{
    QHash<int, int> groupMap, geoMap;
    for (const Group &g : src.groups) groupMap[g.id] = target.addGroup(prefix + g.name);
    QVector<int> out;
    for (Geo g : src.geometry) {
        const int old = g.id;
        g.group = groupMap.value(g.group, target.activeGroup);
        if (!g.name.isEmpty() && target.nameInUse(g.name)) g.name.clear();
        geoMap[old] = target.add(g);
        out << geoMap[old];
    }
    for (Constraint c : src.constraints) {
        for (Ref &r : c.refs) if (!isAxis(r.geo)) r.geo = geoMap.value(r.geo);
        if (!c.name.isEmpty() && target.nameInUse(c.name)) c.name.clear();
        const double v = c.value, v2 = c.value2;
        int id = target.addConstraint(c);
        if (Constraint *k = target.findConstraint(id)) { k->value = v; k->value2 = v2; }
    }
    return out;
}
