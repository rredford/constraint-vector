// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#include "FcstdExport.h"
#include "Expression.h"
#include "Curves.h"
#include <QMap>
#include <QJsonObject>
#include <QJsonDocument>
#include <QPainterPath>
#include "TextPath.h"
#include <QFile>
#include <QHash>
#include <algorithm>
#include <QRegularExpression>
#include <QSet>
#include <cmath>
#include <zlib.h>

namespace {

QString num(double v) { return QString::number(v, 'f', 16); }
QString esc(QString s) { return s.toHtmlEscaped().replace('\n', "&#10;"); }

// FreeCAD names: letters, digits and _ (our names may hold dots, e.g. imported "Plate.W")
QString fcName(const QString &n)
{
    QString s = n;
    s.replace(QRegularExpression("[^A-Za-z0-9_]"), "_");
    if (s.isEmpty() || s[0].isDigit()) s.prepend('_');
    return s;
}

struct Writer {
    Writer(const Sketch &s, QStringList *n) : sk(s), notes(n) {}
    const Sketch &sk;
    QStringList *notes;
    QHash<int, int> index;             // our element id -> FreeCAD geometry index
    QHash<QPair<int, int>, int> pole;  // (B-spline id, pole) -> control circle index
    QHash<int, int> internalType;      // helper id -> FreeCAD InternalType
    QMap<int, QVector<int>> textGlyphs;   // text id -> geometry indices of its letters
    QVector<QPair<int, int>> extraKnots;          // (periodic B-spline id, knot) given a knot point here
    QHash<QPair<int, int>, int> knotPoint;        // -> its geometry index
    QHash<int, QString> consName;      // our constraint id -> FreeCAD name ("" = none)
    QHash<int, int> consIndex;         // our constraint id -> FreeCAD constraint index (first of a Lock pair)
    QHash<QString, QString> paramProp; // parameter name -> VarSet property name
    QString geometryXml, constraintXml, exprXml;
    int geoCount = 0, consCount = 0, exprCount = 0;

    void note(const QString &s) { if (notes && !notes->contains(s)) *notes << s; }

    QString geomEntry(const QString &type, int internal, bool construction, const QString &body)
    {
        ++geoCount;
        QString flags(32, '0');
        if (construction) flags[30] = '1';
        return QString("                        <Geometry type=\"%1\" id=\"%2\" migrated=\"1\">\n"
                       "                            <GeoExtensions count=\"1\">\n"
                       "                                <GeoExtension type=\"Sketcher::SketchGeometryExtension\" id=\"%2\" internalGeometryType=\"%3\" geometryModeFlags=\"%4\" geometryLayer=\"0\"/>\n"
                       "                            </GeoExtensions>\n"
                       "                            %5\n"
                       "                            <Construction value=\"%6\"/>\n"
                       "                        </Geometry>\n")
            .arg(type).arg(geoCount).arg(internal).arg(flags, body).arg(construction ? 1 : 0);
    }
    static QString frame(QPointF c) { return QString("CenterX=\"%1\" CenterY=\"%2\" CenterZ=\"0\" NormalX=\"0\" NormalY=\"0\" NormalZ=\"1\"").arg(num(c.x()), num(c.y())); }

    void geometry()
    {
        for (const Constraint &c : sk.constraints)
            if (c.type == Constraint::InternalAlignment && !c.refs.isEmpty()) internalType[c.refs[0].geo] = c.alignment;
        for (const Geo &g : sk.geometry) {
            if (g.type == Geo::Text) continue;   // after the rest: its letters (FreeCAD 26.3), below
            index[g.id] = geoCount;
            const int it = internalType.value(g.id, 0);
            switch (g.type) {
            case Geo::Line:
                geometryXml += geomEntry("Part::GeomLineSegment", it, g.construction,
                    QString("<LineSegment StartX=\"%1\" StartY=\"%2\" StartZ=\"0\" EndX=\"%3\" EndY=\"%4\" EndZ=\"0\"/>").arg(num(g.p1.x()), num(g.p1.y()), num(g.p2.x()), num(g.p2.y())));
                break;
            case Geo::Point:
                geometryXml += geomEntry("Part::GeomPoint", it, g.construction, QString("<GeomPoint X=\"%1\" Y=\"%2\" Z=\"0\"/>").arg(num(g.p1.x()), num(g.p1.y())));
                break;
            case Geo::Circle:
                geometryXml += geomEntry("Part::GeomCircle", it, g.construction, QString("<Circle %1 AngleXU=\"0\" Radius=\"%2\"/>").arg(frame(g.center), num(g.r)));
                break;
            case Geo::Arc:
                geometryXml += geomEntry("Part::GeomArcOfCircle", it, g.construction,
                    QString("<ArcOfCircle %1 AngleXU=\"0\" Radius=\"%2\" StartAngle=\"%3\" EndAngle=\"%4\"/>").arg(frame(g.center), num(g.r), num(g.a0), num(g.a1)));
                break;
            case Geo::Ellipse:
                geometryXml += geomEntry("Part::GeomEllipse", it, g.construction,
                    QString("<Ellipse %1 MajorRadius=\"%2\" MinorRadius=\"%3\" AngleXU=\"%4\"/>").arg(frame(g.center), num(g.r), num(g.r2), num(g.rot)));
                break;
            case Geo::ArcOfEllipse:
                geometryXml += geomEntry("Part::GeomArcOfEllipse", it, g.construction,
                    QString("<ArcOfEllipse %1 MajorRadius=\"%2\" MinorRadius=\"%3\" AngleXU=\"%4\" StartAngle=\"%5\" EndAngle=\"%6\"/>")
                        .arg(frame(g.center), num(g.r), num(g.r2), num(g.rot), num(g.a0), num(g.a1)));
                break;
            case Geo::ArcOfHyperbola:
                geometryXml += geomEntry("Part::GeomArcOfHyperbola", it, g.construction,
                    QString("<ArcOfHyperbola %1 MajorRadius=\"%2\" MinorRadius=\"%3\" AngleXU=\"%4\" StartAngle=\"%5\" EndAngle=\"%6\"/>")
                        .arg(frame(g.center), num(g.r), num(g.r2), num(g.rot), num(g.a0), num(g.a1)));
                break;
            case Geo::ArcOfParabola:
                geometryXml += geomEntry("Part::GeomArcOfParabola", it, g.construction,
                    QString("<ArcOfParabola %1 Focal=\"%2\" AngleXU=\"%3\" StartAngle=\"%4\" EndAngle=\"%5\"/>")
                        .arg(frame(g.center), num(g.r), num(g.rot), num(g.a0), num(g.a1)));
                break;
            case Geo::BSpline: {
                QString body = QString("<BSplineCurve PolesCount=\"%1\" KnotsCount=\"%2\" Degree=\"%3\" IsPeriodic=\"%4\">\n")
                                   .arg(g.poles.size()).arg(g.knots.size()).arg(g.degree).arg(g.periodic ? 1 : 0);
                for (int i = 0; i < g.poles.size(); ++i)
                    body += QString("                                <Pole X=\"%1\" Y=\"%2\" Z=\"0\" Weight=\"%3\"/>\n").arg(num(g.poles[i].x()), num(g.poles[i].y()), num(g.weights.value(i, 1)));
                for (int i = 0; i < g.knots.size(); ++i)
                    body += QString("                                <Knot Value=\"%1\" Mult=\"%2\"/>\n").arg(num(g.knots[i])).arg(g.mults.value(i, 1));
                body += "                            </BSplineCurve>";
                geometryXml += geomEntry("Part::GeomBSplineCurve", it, g.construction, body);
                break;
            }
            case Geo::Text:
                break;
            }
        }
        // Texts as FreeCAD 26.3 has them: the handle line (written above) and the letters' outlines
        // (lines and cubic B-splines), tied together by a Text constraint (written with the constraints).
        for (const Geo &g : sk.geometry) {
            if (g.type != Geo::Text) continue;
            if (!g.textHandle || !index.contains(g.textHandle)) { note(QString("text '%1' has no handle line: not written").arg(g.text)); continue; }
            QVector<int> &glyphs = textGlyphs[g.id];
            const QPainterPath path = TextPath::outline(g);
            QPointF at;
            for (int i = 0; i < path.elementCount(); ++i) {
                const QPainterPath::Element e = path.elementAt(i);
                if (e.isMoveTo()) { at = e; continue; }
                if (e.isLineTo()) {
                    const QPointF to = e;
                    if (QLineF(at, to).length() > 1e-9) {
                        glyphs << geoCount;
                        geometryXml += geomEntry("Part::GeomLineSegment", 0, g.construction,
                            QString("<LineSegment StartX=\"%1\" StartY=\"%2\" StartZ=\"0\" EndX=\"%3\" EndY=\"%4\" EndZ=\"0\"/>").arg(num(at.x()), num(at.y()), num(to.x()), num(to.y())));
                    }
                    at = to;
                } else if (e.isCurveTo() && i + 2 < path.elementCount()) {
                    const QPointF c1 = e, c2 = path.elementAt(i + 1), to = path.elementAt(i + 2);
                    i += 2;
                    glyphs << geoCount;
                    QString body = "<BSplineCurve PolesCount=\"4\" KnotsCount=\"2\" Degree=\"3\" IsPeriodic=\"0\">\n";
                    for (QPointF q : {at, c1, c2, to})
                        body += QString("                                <Pole X=\"%1\" Y=\"%2\" Z=\"0\" Weight=\"1\"/>\n").arg(num(q.x()), num(q.y()));
                    body += "                                <Knot Value=\"0\" Mult=\"4\"/>\n                                <Knot Value=\"1\" Mult=\"4\"/>\n                            </BSplineCurve>";
                    geometryXml += geomEntry("Part::GeomBSplineCurve", 0, g.construction, body);
                    at = to;
                }
            }
        }
        // FreeCAD's control-point circles (as its exposeInternalGeometry): they hold the weights,
        // which FreeCAD's solver would otherwise leave free
        for (const Geo &g : sk.geometry) {
            if (g.type != Geo::BSpline) continue;
            if (g.periodic) {   // and its knot points: FreeCAD leaves a periodic curve's start point free without them
                QSet<int> have;
                for (const Constraint &c : sk.constraints)
                    if (c.type == Constraint::InternalAlignment && c.alignment == Constraint::BSplineKnotPoint && c.refs.size() == 2 && c.refs[1].geo == g.id) have.insert(c.alignIndex);
                for (int k = 0; k + 1 < g.knots.size(); ++k) {
                    if (have.contains(k)) continue;
                    extraKnots << qMakePair(g.id, k);
                    knotPoint[{g.id, k}] = geoCount;
                    const QPointF at = Curves::value(g, g.knots[k]);
                    geometryXml += geomEntry("Part::GeomPoint", 10, true, QString("<GeomPoint X=\"%1\" Y=\"%2\" Z=\"0\"/>").arg(num(at.x()), num(at.y())));
                }
            }
            for (int i = 0; i < g.poles.size(); ++i) {
                pole[{g.id, i}] = geoCount;
                geometryXml += geomEntry("Part::GeomCircle", 9, true, QString("<Circle %1 AngleXU=\"0\" Radius=\"%2\"/>").arg(frame(g.poles[i]), num(g.weights.value(i, 1))));
            }
        }
    }

    // A ref as FreeCAD (geometry index, position); false if it can't be written
    bool ref(const Ref &r, int *g, int *pos)
    {
        if (r.geo == kHAxis) { *g = -1; *pos = r.pos; return true; }
        if (r.geo == kVAxis) { *g = -2; *pos = r.pos; return true; }
        if (isPolePos(r.pos)) {
            auto it = pole.find({r.geo, r.pos - kPoleBase});
            if (it == pole.end()) return false;
            *g = it.value(); *pos = Mid;
            return true;
        }
        auto it = index.find(r.geo);
        if (it == index.end()) return false;
        *g = it.value(); *pos = r.pos;
        return true;
    }

    void constrain(int type, double value, const QString &name, const Constraint *c, int f, int fp, int s = -2000, int sp = 0, int t = -2000, int tp = 0,
                   int alignType = -1, int alignIndex = -1)
    {
        QString extra;
        if (alignType >= 0) extra = QString(" InternalAlignmentType=\"%1\" InternalAlignmentIndex=\"%2\"").arg(alignType).arg(alignIndex);
        if (c && c->orientation) extra += QString(" Orientation=\"%1\"").arg(c->orientation);   // FreeCAD 26.3; older FreeCAD ignores it
        const bool driving = c ? c->driving : true, active = c ? c->active : true, hidden = c ? c->hidden : false, visible = c ? c->visible : true;
        const double ld = c && c->labelDistance != 0 ? c->labelDistance : 10, lp = c ? c->labelPosition : 0;
        constraintXml += QString("                        <Constrain Name=\"%1\" Type=\"%2\"%3 Value=\"%4\" LabelDistance=\"%5\" LabelPosition=\"%6\" IsDriving=\"%7\" IsInVirtualSpace=\"%8\" IsVisible=\"%9\" IsActive=\"%10\" "
                                 "First=\"%11\" FirstPos=\"%12\" Second=\"%13\" SecondPos=\"%14\" Third=\"%15\" ThirdPos=\"%16\" ElementIds=\"%11 %13 %15\" ElementPositions=\"%12 %14 %16\" />\n")
                             .arg(esc(name)).arg(type).arg(extra, num(value), num(ld), num(lp)).arg(driving ? 1 : 0).arg(hidden ? 1 : 0).arg(visible ? 1 : 0).arg(active ? 1 : 0)
                             .arg(f).arg(fp).arg(s).arg(sp).arg(t).arg(tp);
        ++consCount;
    }

    void constraints()
    {
        QSet<QString> used;
        for (const Constraint &c : sk.constraints) {   // names: FreeCAD's characters, unique
            if (c.name.isEmpty() || !c.isDimensional()) continue;
            QString n = fcName(c.name), base = n;
            for (int k = 2; used.contains(n); ++k) n = base + QString::number(k);
            used.insert(n);
            consName[c.id] = n;
            if (n != c.name) note(QString("dimension '%1' is named '%2' in FreeCAD").arg(c.name, n));
        }
        // control circles first: their alignment and weight (as FreeCAD's exposeInternalGeometry)
        for (const auto &kp : std::as_const(extraKnots))
            constrain(15, 0, {}, nullptr, knotPoint[kp], Start, index[kp.first], 0, -2000, 0, 10, kp.second);
        // in the order of the circles (a QHash's order changes from run to run: the file would too)
        QVector<std::pair<int, QPair<int, int>>> circles;
        for (auto it = pole.begin(); it != pole.end(); ++it) circles.push_back({it.value(), it.key()});
        std::sort(circles.begin(), circles.end());
        for (const auto &[circle, key] : circles) {
            const Geo *b = sk.find(key.first);   // const find
            constrain(15, 0, {}, nullptr, circle, Mid, index[b->id], 0, -2000, 0, 9, key.second);
            constrain(19, b->weights.value(key.second, 1), {}, nullptr, circle, 0);
        }
        for (auto it = textGlyphs.begin(); it != textGlyphs.end(); ++it) {   // FreeCAD 26.3 Text: handle + letters
            const Geo *t = sk.find(it.key());
            QStringList ids{QString::number(index[t->textHandle])}, pos{"0"};
            for (int gi : it.value()) { ids << QString::number(gi); pos << "0"; }
            QJsonObject meta;
            meta["text"] = t->text;
            meta["isTextHeight"] = t->textHeightMode;
            meta["font"] = QString(t->font.isEmpty() ? QString("DejaVu Sans") : t->font).remove(' ') + (t->bold && t->italic ? "-BoldOblique" : t->bold ? "-Bold" : t->italic ? "-Oblique" : "");
            const QString md = QString::fromUtf8(QJsonDocument(meta).toJson(QJsonDocument::Compact));
            constraintXml += QString("                        <Constrain Name=\"\" MetaData=\"%1\" Type=\"21\" Orientation=\"0\" Value=\"0\" LabelDistance=\"10\" LabelPosition=\"0\" IsDriving=\"1\" IsInVirtualSpace=\"0\" IsVisible=\"1\" IsActive=\"1\" "
                                     "First=\"%2\" FirstPos=\"0\" Second=\"%3\" SecondPos=\"0\" Third=\"%4\" ThirdPos=\"0\" ElementIds=\"%5\" ElementPositions=\"%6\" />\n")
                                 .arg(esc(md), ids.value(0), ids.value(1, "-2000"), ids.value(2, "-2000"), ids.join(' '), pos.join(' '));
            ++consCount;
        }
        for (const Constraint &c : sk.constraints) {
            QVector<int> g(c.refs.size()), p(c.refs.size());
            bool ok = true;
            for (int i = 0; i < c.refs.size(); ++i) ok = ok && ref(c.refs[i], &g[i], &p[i]);
            if (c.type == Constraint::RigidGroup) {   // FreeCAD 26.3 Group (Type 20): handle, then members
                if (!ok || g.size() < 3) { note(QString("rigid group #%1: an element can't be written").arg(c.id)); continue; }
                QStringList ids, pos;
                for (int gi : g) { ids << QString::number(gi); pos << "0"; }
                constraintXml += QString("                        <Constrain Name=\"\" MetaData=\"\" Type=\"20\" Orientation=\"0\" Value=\"0\" LabelDistance=\"10\" LabelPosition=\"0\" IsDriving=\"1\" IsInVirtualSpace=\"%1\" IsVisible=\"%2\" IsActive=\"%3\" "
                                         "First=\"%4\" FirstPos=\"0\" Second=\"%5\" SecondPos=\"0\" Third=\"%6\" ThirdPos=\"0\" ElementIds=\"%7\" ElementPositions=\"%8\" />\n")
                                     .arg(c.hidden ? 1 : 0).arg(c.visible ? 1 : 0).arg(c.active ? 1 : 0)
                                     .arg(ids[0], ids[1], ids[2], ids.join(' '), pos.join(' '));
                ++consCount;
                continue;
            }
            if (!ok) { note("constraints on a text itself are not written (constrain its handle line)"); continue; }
            const QString name = consName.value(c.id);
            consIndex[c.id] = consCount;
            const int n = c.refs.size();
            auto G = [&](int i) { return i < n ? g[i] : -2000; };
            auto P = [&](int i) { return i < n ? p[i] : 0; };
            switch (c.type) {
            case Constraint::Coincident: constrain(1, 0, name, &c, G(0), P(0), G(1), P(1)); break;
            case Constraint::Horizontal: case Constraint::Vertical:
                constrain(c.type == Constraint::Horizontal ? 2 : 3, 0, name, &c, G(0), P(0), G(1), P(1)); break;
            case Constraint::Parallel: constrain(4, 0, name, &c, G(0), 0, G(1), 0); break;
            case Constraint::Tangent: case Constraint::Perpendicular: {
                const int t = c.type == Constraint::Tangent ? 5 : 10;
                if (n == 3) constrain(t, c.value, name, &c, G(0), 0, G(1), 0, G(2), P(2));
                else constrain(t, 0, name, &c, G(0), P(0), G(1), P(1));
                break;
            }
            case Constraint::Distance: constrain(6, c.value, name, &c, G(0), P(0), G(1), P(1)); break;
            case Constraint::DistanceX: case Constraint::DistanceY:
                constrain(c.type == Constraint::DistanceX ? 7 : 8, c.value, name, &c, G(0), P(0), G(1), P(1)); break;
            case Constraint::Angle: constrain(9, c.value, name, &c, G(0), P(0), G(1), n > 1 ? P(1) : 0); break;
            case Constraint::Radius: case Constraint::Diameter:
                constrain(c.type == Constraint::Radius ? 11 : 18, c.value, name, &c, G(0), 0); break;
            case Constraint::Equal: constrain(12, 0, name, &c, G(0), 0, G(1), 0); break;
            case Constraint::PointOnObject: constrain(13, 0, name, &c, G(0), P(0), G(1), 0); break;
            case Constraint::Symmetric: constrain(14, 0, name, &c, G(0), P(0), G(1), P(1), G(2), P(2)); break;
            case Constraint::Block: constrain(17, 0, name, &c, G(0), 0); break;
            case Constraint::Lock: {   // FreeCAD's lock: a horizontal and a vertical distance from the origin
                constrain(7, c.value, {}, &c, G(0), P(0));
                constrain(8, c.value2, {}, &c, G(0), P(0));
                break;
            }
            case Constraint::InternalAlignment:
                constrain(15, 0, name, &c, G(0), P(0), G(1), 0, -2000, 0, c.alignment, c.alignment == Constraint::BSplineKnotPoint ? c.alignIndex : -1);
                break;
            default:
                note(QString("a %1 constraint is not written").arg(Constraint::typeName(c.type)));
                consIndex.remove(c.id);
                break;
            }
        }
    }

    // Our formula in FreeCAD's words: parameters live in the VarSet, named dimensions in this sketch
    QString formula(const QString &text) const
    {
        QString out = text;
        QStringList names = Expr::names(text);
        std::sort(names.begin(), names.end(), [](const QString &a, const QString &b) { return a.size() > b.size(); });
        for (const QString &nm : names) {
            QString to;
            if (paramProp.contains(nm)) to = "Parameters." + paramProp[nm];
            else for (const Constraint &c : sk.constraints) if (c.name == nm && consName.contains(c.id)) to = ".Constraints." + consName[c.id];
            if (to.isEmpty()) continue;
            out.replace(QRegularExpression("(?<![A-Za-z0-9_.])" + QRegularExpression::escape(nm) + "(?![A-Za-z0-9_.(])"), to);
        }
        out.replace(',', ';');   // FreeCAD separates arguments with ';'
        return out;
    }

    void expressions()
    {
        for (const Constraint &c : sk.constraints) {
            if (c.expression.isEmpty() || !c.driving || !consIndex.contains(c.id)) continue;
            double v;
            if (Expr::isPlainNumber(c.expression, &v)) continue;
            const QString path = consName.contains(c.id) ? ".Constraints." + consName[c.id] : QString("Constraints[%1]").arg(consIndex[c.id]);
            exprXml += QString("                        <Expression path=\"%1\" expression=\"%2\"/>\n").arg(esc(path), esc(formula(c.expression)));
            ++exprCount;
        }
    }
};

} // namespace

QByteArray fcstdDocumentXml(const Sketch &sk, QStringList *notes)
{
    Writer w(sk, notes);
    for (const Parameter &p : sk.parameters) {   // VarSet property names, unique
        QString n = fcName(p.name), base = n;
        for (int k = 2; std::any_of(w.paramProp.begin(), w.paramProp.end(), [&](const QString &x) { return x == n; }); ++k) n = base + QString::number(k);
        w.paramProp[p.name] = n;
    }
    w.geometry();
    w.constraints();
    w.expressions();
    if (sk.groups.size() > 1) w.note("the groups are written as one FreeCAD sketch");

    QString varsetProps, varsetExpr;
    int varsetExprCount = 0;
    for (const Parameter &p : sk.parameters) {
        const Expr::Unit u = sk.nameUnit(p.name);
        const QString type = u.known && u.length == 1 && u.angle == 0 ? "App::PropertyDistance" : u.known && u.angle == 1 && u.length == 0 ? "App::PropertyAngle" : "App::PropertyFloat";
        varsetProps += QString("                <Property name=\"%1\" type=\"%2\" group=\"Base\" doc=\"\" attr=\"0\" ro=\"0\" hide=\"0\" status=\"2097152\">\n"
                               "                    <Float value=\"%3\"/>\n                </Property>\n").arg(w.paramProp[p.name], type, num(p.value));
        double v;
        static const QRegularExpression withUnit("^\\s*[-+]?(\\d+\\.?\\d*|\\.\\d+)([eE][-+]?\\d+)?\\s*[A-Za-z°µ]*\\s*$");
        if (!Expr::isPlainNumber(p.expression, &v) && !withUnit.match(p.expression).hasMatch()) {
            varsetExpr += QString("                        <Expression path=\"%1\" expression=\"%2\"/>\n").arg(w.paramProp[p.name], esc(w.formula(p.expression)));
            ++varsetExprCount;
        }
    }
    const bool params = !sk.parameters.isEmpty();

    QString x;
    x += "<?xml version='1.0' encoding='utf-8'?>\n<!--\n FreeCAD Document, written by Constraint Vector\n-->\n";
    x += "<Document SchemaVersion=\"4\" ProgramVersion=\"1.1.2\" FileVersion=\"1\">\n";
    x += "    <Properties Count=\"1\" TransientCount=\"0\">\n        <Property name=\"Label\" type=\"App::PropertyString\">\n            <String value=\"Constraint Vector\"/>\n        </Property>\n    </Properties>\n";
    x += QString("    <Objects Count=\"%1\">\n").arg(params ? 2 : 1);
    x += "        <Object type=\"Sketcher::SketchObject\" name=\"Sketch\" id=\"1\" />\n";
    if (params) x += "        <Object type=\"App::VarSet\" name=\"Parameters\" id=\"2\" />\n";
    x += "    </Objects>\n";
    x += QString("    <ObjectData Count=\"%1\">\n").arg(params ? 2 : 1);
    x += "        <Object name=\"Sketch\">\n            <Properties Count=\"4\" TransientCount=\"0\">\n";
    x += QString("                <Property name=\"Constraints\" type=\"Sketcher::PropertyConstraintList\">\n                    <ConstraintList count=\"%1\">\n").arg(w.consCount);
    x += w.constraintXml;
    x += "                    </ConstraintList>\n                </Property>\n";
    x += QString("                <Property name=\"ExpressionEngine\" type=\"App::PropertyExpressionEngine\" status=\"67108864\">\n                    <ExpressionEngine count=\"%1\">\n").arg(w.exprCount);
    x += w.exprXml;
    x += "                    </ExpressionEngine>\n                </Property>\n";
    x += QString("                <Property name=\"Geometry\" type=\"Part::PropertyGeometryList\" status=\"8192\">\n                    <GeometryList count=\"%1\">\n").arg(w.geoCount);
    x += w.geometryXml;
    x += "                    </GeometryList>\n                </Property>\n";
    x += "                <Property name=\"Label\" type=\"App::PropertyString\" status=\"134217728\">\n                    <String value=\"Sketch\"/>\n                </Property>\n";
    x += "            </Properties>\n        </Object>\n";
    if (params) {
        x += QString("        <Object name=\"Parameters\">\n            <Properties Count=\"%1\" TransientCount=\"0\">\n").arg(sk.parameters.size() + 2);
        x += QString("                <Property name=\"ExpressionEngine\" type=\"App::PropertyExpressionEngine\" status=\"67108864\">\n                    <ExpressionEngine count=\"%1\">\n").arg(varsetExprCount);
        x += varsetExpr;
        x += "                    </ExpressionEngine>\n                </Property>\n";
        x += "                <Property name=\"Label\" type=\"App::PropertyString\" status=\"134217729\">\n                    <String value=\"Parameters\"/>\n                </Property>\n";
        x += varsetProps;
        x += "            </Properties>\n        </Object>\n";
    }
    x += "    </ObjectData>\n</Document>\n";
    return x.toUtf8();
}

// ---------------- minimal zip writer (one deflated file) ----------------
static void le16(QByteArray &b, quint16 v) { b.append(char(v & 0xff)); b.append(char(v >> 8)); }
static void le32(QByteArray &b, quint32 v) { for (int i = 0; i < 4; ++i) b.append(char((v >> (8 * i)) & 0xff)); }

bool writeFcstd(const Sketch &sketch, const QString &path, QString *error, QStringList *notes)
{
    const QByteArray doc = fcstdDocumentXml(sketch, notes);
    const QByteArray name = "Document.xml";
    const quint32 crc = crc32(0L, reinterpret_cast<const Bytef *>(doc.constData()), doc.size());
    QByteArray packed(int(compressBound(doc.size())) + 64, 0);   // raw deflate (zip method 8)
    {
        z_stream zs{};
        deflateInit2(&zs, Z_BEST_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
        zs.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(doc.constData())); zs.avail_in = doc.size();
        zs.next_out = reinterpret_cast<Bytef *>(packed.data()); zs.avail_out = packed.size();
        deflate(&zs, Z_FINISH);
        packed.resize(zs.total_out);
        deflateEnd(&zs);
    }
    QByteArray zip, central;
    // local header
    le32(zip, 0x04034b50); le16(zip, 20); le16(zip, 0); le16(zip, 8); le16(zip, 0); le16(zip, 0x21);
    le32(zip, crc); le32(zip, packed.size()); le32(zip, doc.size()); le16(zip, name.size()); le16(zip, 0);
    zip += name; zip += packed;
    // central directory
    le32(central, 0x02014b50); le16(central, 20); le16(central, 20); le16(central, 0); le16(central, 8); le16(central, 0); le16(central, 0x21);
    le32(central, crc); le32(central, packed.size()); le32(central, doc.size()); le16(central, name.size()); le16(central, 0); le16(central, 0);
    le16(central, 0); le16(central, 0); le32(central, 0); le32(central, 0);
    central += name;
    const quint32 cdOffset = zip.size();
    zip += central;
    le32(zip, 0x06054b50); le16(zip, 0); le16(zip, 0); le16(zip, 1); le16(zip, 1); le32(zip, central.size()); le32(zip, cdOffset); le16(zip, 0);
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) { *error = "cannot write " + path; return false; }
    f.write(zip);
    return true;
}
