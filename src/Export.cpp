// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#include "Export.h"
#include "FcstdExport.h"
#include "Curves.h"
#include "Regions.h"
#include "TextPath.h"
#include <QFile>
#include <QPolygonF>
#include <QLineF>
#include <QRegularExpression>
#include <QTextStream>
#include <cmath>

// ---------------- options ----------------
QJsonObject ExportOptions::toJson() const
{
    return {{"margin", margin}, {"strokeWidth", strokeWidth}, {"stroke", stroke},
            {"includeConstruction", includeConstruction}, {"mergePaths", mergePaths}, {"includeHidden", includeHidden},
            {"points", points}, {"areas", areas}};
}

ExportOptions ExportOptions::fromJson(const QJsonObject &o)
{
    ExportOptions e;
    e.margin = o["margin"].toDouble(e.margin);
    e.strokeWidth = o["strokeWidth"].toDouble(e.strokeWidth);
    e.stroke = o["stroke"].toString(e.stroke);
    e.includeConstruction = o["includeConstruction"].toBool(e.includeConstruction);
    e.mergePaths = o["mergePaths"].toBool(e.mergePaths);
    e.includeHidden = o["includeHidden"].toBool(e.includeHidden);
    e.points = o["points"].toBool(e.points);
    e.areas = o["areas"].toBool(e.areas);
    return e;
}

ExportFormat formatForPath(const QString &path)
{
    QString p = path.toLower();
    if (p.endsWith(".dxf")) return ExportFormat::Dxf;
    if (p.endsWith(".pdf")) return ExportFormat::Pdf;
    if (p.endsWith(".fcstd")) return ExportFormat::Fcstd;
    return ExportFormat::Svg;
}

// ---------------- geometry helpers ----------------
QPointF ExportSeg::from() const { return reversed ? geo.point(End) : geo.point(Start); }
QPointF ExportSeg::to() const { return reversed ? geo.point(Start) : geo.point(End); }

QVector<const Geo *> exportedGeometry(const Sketch &s, const ExportOptions &o)
{
    QVector<const Geo *> out;
    for (const Geo &g : s.geometry)
        if (g.type != Geo::Point && (o.includeConstruction || !g.construction) && (o.includeHidden || s.isVisible(g.id))) out << &g;
    return out;
}

QVector<const Geo *> exportedPoints(const Sketch &s, const ExportOptions &o)
{
    QVector<const Geo *> out;
    if (!o.points) return out;
    for (const Geo &g : s.geometry)
        if (g.type == Geo::Point && (o.includeConstruction || !g.construction) && (o.includeHidden || s.isVisible(g.id))) out << &g;
    return out;
}

double exportPointRadius(const Sketch &s, const ExportOptions &o)
{
    (void)s;
    return o.strokeWidth / 2;
}

QRectF exportBounds(const Sketch &s, const ExportOptions &o)
{
    QRectF box; bool any = false;
    const double pr = exportPointRadius(s, o);
    for (const Geo *g : exportedPoints(s, o)) {
        const QRectF b(g->p1.x() - pr, g->p1.y() - pr, 2 * pr, 2 * pr);
        box = any ? box.united(b) : b;
        any = true;
    }
    for (const Geo *g : exportedGeometry(s, o)) {
        QRectF b = g->type == Geo::Text ? exportPath(*g).boundingRect() : Curves::bounds(*g);
        box = any ? box.united(b) : b;
        any = true;
    }
    return any ? box : QRectF();
}

QPainterPath exportPath(const Geo &g)
{
    QPainterPath path;
    switch (g.type) {
    case Geo::Point: break;
    case Geo::Text: path = TextPath::outline(g); break;
    case Geo::Line: path.moveTo(g.p1); path.lineTo(g.p2); break;
    case Geo::Circle: path.addEllipse(g.center, g.r, g.r); break;
    default: {
        const QVector<QPointF> c = Curves::cubics(g, 0.0005);
        if (c.isEmpty()) break;
        path.moveTo(c[0]);
        for (int i = 0; i + 3 < c.size(); i += 4) path.cubicTo(c[i + 1], c[i + 2], c[i + 3]);
        if (g.isClosed()) path.closeSubpath();
    }
    }
    return path;
}

QVector<ExportChain> buildChains(const QVector<const Geo *> &geos)
{
    constexpr double tol = 1e-6;
    auto same = [](QPointF a, QPointF b) { return QLineF(a, b).length() < tol; };
    QVector<ExportChain> chains;
    QVector<bool> used(geos.size(), false);
    for (int i = 0; i < geos.size(); ++i) {
        if (used[i]) continue;
        used[i] = true;
        ExportChain ch;
        ch.group = geos[i]->group;
        ch.segs << ExportSeg{*geos[i]};
        if (geos[i]->isClosed() || geos[i]->type == Geo::Text) { ch.closed = geos[i]->isClosed(); chains << ch; continue; }
        // Grow forward, then flip and grow again (covers both ends).
        for (int pass = 0; pass < 2; ++pass) {
            bool grew = true;
            while (grew && !same(ch.segs.first().from(), ch.segs.last().to())) {
                grew = false;
                for (int j = 0; j < geos.size(); ++j) {
                    if (used[j] || geos[j]->isClosed() || geos[j]->type == Geo::Text || geos[j]->group != ch.group) continue;
                    ExportSeg sg{*geos[j]};
                    if (same(sg.from(), ch.segs.last().to())) { }
                    else { sg.reversed = true; if (!same(sg.from(), ch.segs.last().to())) continue; }
                    used[j] = true; ch.segs << sg; grew = true;
                    break;
                }
            }
            if (pass == 0) {   // reverse the chain to grow from the other end
                std::reverse(ch.segs.begin(), ch.segs.end());
                for (ExportSeg &sg : ch.segs) sg.reversed = !sg.reversed;
            }
        }
        ch.closed = ch.segs.size() > 1 && same(ch.segs.first().from(), ch.segs.last().to());
        chains << ch;
    }
    return chains;
}

static QString num(double v)
{
    QString s = QString::number(v, 'f', 6);
    if (s.contains('.')) { while (s.endsWith('0')) s.chop(1); if (s.endsWith('.')) s.chop(1); }
    return s == "-0" ? "0" : s;
}

// ---------------- SVG ----------------
QString exportSvg(const Sketch &s, const ExportOptions &o)
{
    const QRectF box = exportBounds(s, o);
    const double m = o.margin, W = box.width() + 2 * m, H = box.height() + 2 * m;
    auto X = [&](double x) { return num(x - box.left() + m); };
    auto Y = [&](double y) { return num(box.bottom() - y + m); };   // flip: sketch Y up -> SVG Y down
    auto P = [&](QPointF p) { return X(p.x()) + " " + Y(p.y()); };
    auto deg = [](double rad) { return num(rad * 180 / M_PI); };

    // Path commands that continue from the segment's start to its end.
    auto segment = [&](const ExportSeg &sg) -> QString {
        const Geo &g = sg.geo;
        switch (g.type) {
        case Geo::Line: return " L " + P(sg.to());
        case Geo::Arc:   // sketch CCW looks CCW after the Y flip: sweep-flag 0 (1 when walked backwards)
            return " A " + num(g.r) + " " + num(g.r) + " 0 " + ((g.a1 - g.a0) > M_PI ? "1" : "0") + " " + (sg.reversed ? "1" : "0") + " " + P(sg.to());
        case Geo::ArcOfEllipse:   // the Y flip mirrors the rotation too
            return " A " + num(g.r) + " " + num(g.r2) + " " + deg(-g.rot) + " " + ((g.a1 - g.a0) > M_PI ? "1" : "0") + " "
                 + (sg.reversed ? "1" : "0") + " " + P(sg.to());
        default: {   // B-spline: cubic Beziers (exact for degree <= 3)
            QVector<QPointF> c = Curves::cubics(g, 0.0005);
            if (sg.reversed) std::reverse(c.begin(), c.end());
            QString d;
            for (int i = 0; i + 3 < c.size(); i += 4) d += " C " + P(c[i + 1]) + " " + P(c[i + 2]) + " " + P(c[i + 3]);
            return d;
        }
        }
    };
    // Any painter path (text outlines) as SVG path data.
    auto pathData = [&](const QPainterPath &path) {
        QString d;
        for (int i = 0; i < path.elementCount(); ++i) {
            const QPainterPath::Element e = path.elementAt(i);
            if (e.isMoveTo()) d += (d.isEmpty() ? "M " : " Z M ") + P(e);
            else if (e.isLineTo()) d += " L " + P(e);
            else if (e.isCurveTo() && i + 2 < path.elementCount()) {
                d += " C " + P(e) + " " + P(path.elementAt(i + 1)) + " " + P(path.elementAt(i + 2));
                i += 2;
            }
        }
        return d.isEmpty() ? d : d + " Z";
    };
    // A closed element on its own.
    auto closedShape = [&](const Geo &g, const QString &dash) -> QString {
        switch (g.type) {
        case Geo::Circle:
            return "    <circle cx=\"" + X(g.center.x()) + "\" cy=\"" + Y(g.center.y()) + "\" r=\"" + num(g.r) + "\"" + dash + "/>\n";
        case Geo::Ellipse:
            return "    <ellipse cx=\"" + X(g.center.x()) + "\" cy=\"" + Y(g.center.y()) + "\" rx=\"" + num(g.r) + "\" ry=\"" + num(g.r2)
                 + "\" transform=\"rotate(" + deg(-g.rot) + " " + X(g.center.x()) + " " + Y(g.center.y()) + ")\"" + dash + "/>\n";
        case Geo::Text:
            return "    <path d=\"" + pathData(TextPath::outline(g)) + "\"" + dash + "><title>" + g.text.toHtmlEscaped() + "</title></path>\n";
        default: {   // periodic B-spline
            ExportSeg sg{g};
            QVector<QPointF> c = Curves::cubics(g, 0.0005);
            return "    <path d=\"M " + P(c.value(0)) + segment(sg) + " Z\"" + dash + "/>\n";
        }
        }
    };

    QString out;
    QTextStream t(&out);
    t << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!-- Created with Constraint Vector -->\n"
      << "<svg xmlns=\"http://www.w3.org/2000/svg\" version=\"1.1\" width=\"" << num(W) << "mm\" height=\"" << num(H)
      << "mm\" viewBox=\"0 0 " << num(W) << " " << num(H) << "\">\n";
    const QVector<const Geo *> geos = exportedGeometry(s, o), dots = exportedPoints(s, o);
    const double pr = exportPointRadius(s, o);
    for (const Group &grp : s.groups) {
        QVector<const Geo *> mine;
        for (const Geo *g : geos) if (g->group == grp.id) mine << g;
        bool anyDot = false;
        for (const Geo *g : dots) if (g->group == grp.id) anyDot = true;
        if (mine.isEmpty() && !anyDot) continue;   // hidden or empty group
        QString id = grp.name.toHtmlEscaped();
        id.replace(' ', '_');
        t << "  <g id=\"" << id << "\" fill=\"none\" stroke=\"" << o.stroke << "\" stroke-width=\"" << num(o.strokeWidth)
          << "\" stroke-linecap=\"round\" stroke-linejoin=\"round\">\n";

        // m35: the group's enclosed areas, under its outlines: closed shapes to colour in Inkscape
        // (white like the paper, so they can be clicked). Per group (user): a group's areas come
        // from its own lines only. Construction geometry and texts don't bound areas.
        if (o.areas) {
            QVector<const Geo *> solid;
            for (const Geo *g : mine) if (!g->construction && g->isCurve()) solid << g;
            int k = 0;
            for (const Regions::Area &a : Regions::find(solid)) {
                QString d;
                for (const QVector<ExportSeg> &l : a.loops) {
                    if (l.isEmpty()) continue;
                    d += (d.isEmpty() ? "M " : " M ") + P(l.first().from());
                    for (const ExportSeg &sg : l) d += segment(sg);
                    d += " Z";
                }
                t << "    <path id=\"" << id << "_area" << ++k << "\" class=\"area\" d=\"" << d << "\" fill=\"#ffffff\" stroke=\"none\" fill-rule=\"evenodd\"/>\n";
            }
        }

        QVector<ExportChain> chains;
        if (o.mergePaths) chains = buildChains(mine);
        else for (const Geo *g : mine) { ExportChain ch; ch.segs << ExportSeg{*g}; ch.closed = g->isClosed(); ch.group = g->group; chains << ch; }
        for (const ExportChain &ch : chains) {
            const Geo &g0 = ch.segs.first().geo;
            QString dash = g0.construction ? " stroke-dasharray=\"2 1\"" : "";
            if (g0.isClosed() || g0.type == Geo::Text) { t << closedShape(g0, dash); continue; }
            QString d = "M " + P(ch.segs.first().from());
            for (int i = 0; i < ch.segs.size(); ++i) d += segment(ch.segs[i]);
            if (ch.closed) d += " Z";
            t << "    <path d=\"" << d << "\"" << dash << "/>\n";
        }
        for (const Geo *g : dots)
            if (g->group == grp.id)
                t << "    <circle cx=\"" << X(g->p1.x()) << "\" cy=\"" << Y(g->p1.y()) << "\" r=\"" << num(pr) << "\" fill=\"" << o.stroke << "\" stroke=\"none\"/>\n";
        t << "  </g>\n";
    }
    t << "</svg>\n";
    return out;
}

// ---------------- DXF (R12 ASCII, mm, Y up, one layer per group) ----------------
QString exportDxf(const Sketch &s, const ExportOptions &o)
{
    QString out;
    QTextStream t(&out);
    auto code = [&](int c, const QString &v) { t << c << "\n" << v << "\n"; };
    auto layerName = [&](const Geo &g) {
        if (g.construction) return QString("CONSTRUCTION");
        for (const Group &gr : s.groups)
            if (gr.id == g.group) {
                QString n = gr.name.toUpper();
                n.replace(QRegularExpression("[^A-Z0-9_\\-$]"), "_");
                return n.isEmpty() ? QString("0") : n;
            }
        return QString("0");
    };
    QRectF box = exportBounds(s, o);
    code(0, "SECTION"); code(2, "HEADER");
    code(9, "$ACADVER"); code(1, "AC1009");
    code(9, "$INSUNITS"); code(70, "4");                    // millimetres
    code(9, "$MEASUREMENT"); code(70, "1");                 // metric
    code(9, "$EXTMIN"); code(10, num(box.left())); code(20, num(box.top())); code(30, "0");
    code(9, "$EXTMAX"); code(10, num(box.right())); code(20, num(box.bottom())); code(30, "0");
    code(0, "ENDSEC");
    // Layer table
    QStringList layers;
    for (const Geo *g : exportedGeometry(s, o) + exportedPoints(s, o)) if (!layers.contains(layerName(*g))) layers << layerName(*g);
    code(0, "SECTION"); code(2, "TABLES");
    code(0, "TABLE"); code(2, "LAYER"); code(70, QString::number(layers.size()));
    for (const QString &l : layers) {
        code(0, "LAYER"); code(2, l); code(70, "0"); code(62, l == "CONSTRUCTION" ? "5" : "7"); code(6, l == "CONSTRUCTION" ? "DASHED" : "CONTINUOUS");
    }
    code(0, "ENDTAB"); code(0, "ENDSEC");
    // Entities
    code(0, "SECTION"); code(2, "ENTITIES");
    for (const Geo *g : exportedGeometry(s, o)) {
        const QString l = layerName(*g);
        switch (g->type) {
        case Geo::Line:
            code(0, "LINE"); code(8, l);
            code(10, num(g->p1.x())); code(20, num(g->p1.y())); code(30, "0");
            code(11, num(g->p2.x())); code(21, num(g->p2.y())); code(31, "0");
            break;
        case Geo::Circle:
            code(0, "CIRCLE"); code(8, l);
            code(10, num(g->center.x())); code(20, num(g->center.y())); code(30, "0"); code(40, num(g->r));
            break;
        case Geo::Arc: {
            double a0 = std::fmod(g->a0 * 180 / M_PI + 720, 360), a1 = std::fmod(g->a1 * 180 / M_PI + 720, 360);
            code(0, "ARC"); code(8, l);
            code(10, num(g->center.x())); code(20, num(g->center.y())); code(30, "0"); code(40, num(g->r));
            code(50, num(a0)); code(51, num(a1));   // DXF arcs are CCW, like ours
            break;
        }
        case Geo::Point:
            break;   // written below, with exportedPoints
        case Geo::Ellipse:
        case Geo::ArcOfEllipse:
        case Geo::ArcOfHyperbola:
        case Geo::ArcOfParabola:
        case Geo::BSpline:
        case Geo::Text: {
            // DXF R12 has no ellipse or spline entity: fine polylines (chord error <= 0.005 mm).
            QVector<QVector<QPointF>> parts;
            if (g->type == Geo::Text) {
                for (const QPolygonF &poly : exportPath(*g).toSubpathPolygons()) parts << QVector<QPointF>(poly.begin(), poly.end());
            } else parts << Curves::polyline(*g, 0.005);
            for (const QVector<QPointF> &pts : parts) {
                if (pts.size() < 2) continue;
                const bool closed = g->type == Geo::Text || g->isClosed();
                code(0, "POLYLINE"); code(8, l); code(66, "1"); code(70, closed ? "1" : "0");
                code(10, "0"); code(20, "0"); code(30, "0");
                const int n = closed && QLineF(pts.first(), pts.last()).length() < 1e-9 ? pts.size() - 1 : pts.size();
                for (int i = 0; i < n; ++i) {
                    code(0, "VERTEX"); code(8, l);
                    code(10, num(pts[i].x())); code(20, num(pts[i].y())); code(30, "0");
                }
                code(0, "SEQEND"); code(8, l);
            }
            break;
        }
        }
    }
    for (const Geo *g : exportedPoints(s, o)) {
        code(0, "POINT"); code(8, layerName(*g));
        code(10, num(g->p1.x())); code(20, num(g->p1.y())); code(30, "0");
    }
    code(0, "ENDSEC");
    code(0, "EOF");
    return out;
}

bool writeTextFile(const QString &path, const QString &text, QString *error)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) { *error = f.errorString(); return false; }
    f.write(text.toUtf8());
    return true;
}

bool exportCoreFile(const Sketch &s, const QString &path, const ExportOptions &o, QString *error)
{
    switch (formatForPath(path)) {
    case ExportFormat::Svg: return writeTextFile(path, exportSvg(s, o), error);
    case ExportFormat::Dxf: return writeTextFile(path, exportDxf(s, o), error);
    case ExportFormat::Pdf: *error = "PDF export needs the GUI library (PdfExport)."; return false;
    case ExportFormat::Fcstd: { QStringList notes; return writeFcstd(s, path, error, &notes); }
    }
    return false;
}
