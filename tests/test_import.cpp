// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
// SVG and DXF import: shapes, transforms, units, layers, joined ends, and export -> import round trips.
#include "Curves.h"
#include "Export.h"
#include "Import2D.h"
#include "Regions.h"
#include "Solver.h"
#include <QGuiApplication>
#include <QLineF>
#include <QPainterPath>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)
static bool near(double a, double b, double tol = 1e-6) { return std::abs(a - b) < tol; }
static bool nearP(QPointF a, QPointF b, double tol = 1e-6) { return QLineF(a, b).length() < tol; }

static QVector<const Geo *> ofType(const Sketch &s, Geo::Type t)
{
    QVector<const Geo *> v;
    for (const Geo &g : s.geometry) if (g.type == t) v << &g;
    return v;
}
static const Geo *findGeo(const Sketch &s, Geo::Type t, std::function<bool(const Geo &)> pred)
{
    for (const Geo &g : s.geometry) if (g.type == t && pred(g)) return &g;
    return nullptr;
}
static int count(const Sketch &s, Constraint::Type t)
{
    int n = 0;
    for (const Constraint &c : s.constraints) n += c.type == t;
    return n;
}
// Largest distance from points along every imported curve to the nearest original curve.
static double worstDistance(const Sketch &imported, const QVector<Geo> &original, QPointF shift)
{
    double worst = 0;
    for (const Geo &g : imported.geometry) {
        if (!g.isCurve()) continue;
        const double t0 = Curves::paramStart(g), t1 = Curves::paramEnd(g);
        for (int k = 0; k <= 16; ++k) {
            QPointF p = Curves::value(g, t0 + (t1 - t0) * k / 16) - shift;
            double best = 1e30;
            for (const Geo &o : original) if (o.isCurve()) best = std::min(best, Curves::distance(o, p));
            worst = std::max(worst, best);
        }
    }
    return worst;
}

// An area as a filled shape (outer loop and holes, even-odd), for "is this point inside".
static QPainterPath areaPath(const Regions::Area &a)
{
    QPainterPath path;
    path.setFillRule(Qt::OddEvenFill);
    for (const QVector<ExportSeg> &l : a.loops) {
        QPolygonF poly;
        for (const ExportSeg &sg : l) {
            QVector<QPointF> p = Curves::polyline(sg.geo, 0.001);
            if (sg.reversed) std::reverse(p.begin(), p.end());
            poly << p;
        }
        path.addPolygon(poly);
        path.closeSubpath();
    }
    return path;
}
// The areas containing a point (indices, largest first).
static QVector<int> areasAt(const QVector<Regions::Area> &areas, QPointF p)
{
    QVector<int> out;
    for (int i = 0; i < areas.size(); ++i) if (areaPath(areas[i]).contains(p)) out << i;
    return out;
}
// The areas as the SVG export makes them: per group, from the group's own lines.
static QVector<Regions::Area> groupAreas(const Sketch &s)
{
    QVector<Regions::Area> all;
    for (const Group &grp : s.groups) {
        QVector<const Geo *> v;
        for (const Geo *g : exportedGeometry(s, ExportOptions())) if (g->group == grp.id && !g->construction && g->isCurve()) v << g;
        all << Regions::find(v);
    }
    std::stable_sort(all.begin(), all.end(), [](const Regions::Area &x, const Regions::Area &y) { return x.area > y.area; });
    return all;
}

int main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    QString err;

    {   // SVG: mm page, layers, every basic shape, transforms, <use>, text
        const QByteArray svg = R"svg(<?xml version="1.0"?>
<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"
     xmlns:inkscape="http://www.inkscape.org/namespaces/inkscape" width="100mm" height="50mm" viewBox="0 0 100 50">
  <defs><circle id="dot" cx="0" cy="0" r="2"/></defs>
  <g inkscape:label="Parts" inkscape:groupmode="layer">
    <rect x="10" y="10" width="20" height="10"/>
    <circle cx="60" cy="25" r="5"/>
    <path d="M 70 10 A 10 10 0 0 1 90 10"/>
    <path d="m10 45 c10 -10 20 10 30 0"/>
    <ellipse cx="50" cy="40" rx="8" ry="3" transform="rotate(30 50 40)"/>
  </g>
  <g id="Extras">
    <rect x="40" y="2" width="20" height="6" rx="2"/>
    <polygon points="80,30 95,30 90,45"/>
    <use xlink:href="#dot" x="5" y="5"/>
    <g transform="scale(2)"><line x1="1" y1="1" x2="4" y2="1"/></g>
    <circle cx="20" cy="30" r="3" transform="skewX(20)"/>
    <text x="5" y="48" style="font-size:4px;font-family:DejaVu Sans">Hi there</text>
    <rect x="0" y="0" width="5" height="5" style="display:none"/>
  </g>
</svg>)svg";
        ImportedDrawing d;
        CHECK(importSvg(svg, &d, &err));
        const Sketch &s = d.sketch;
        CHECK(s.groups.size() == 2 && s.groups[0].name == "Parts" && s.groups[1].name == "Extras");
        // rect 10..30 x 10..20 -> y flipped on the 50 mm page: 30..40
        CHECK(findGeo(s, Geo::Line, [](const Geo &g) { return nearP(g.p1, {10, 40}) && nearP(g.p2, {30, 40}); }));
        CHECK(findGeo(s, Geo::Circle, [](const Geo &g) { return nearP(g.center, {60, 25}) && near(g.r, 5); }));
        CHECK(findGeo(s, Geo::Arc, [](const Geo &g) { return nearP(g.center, {80, 40}) && near(g.r, 10) && near(g.a1 - g.a0, M_PI); }));
        const Geo *bz = findGeo(s, Geo::BSpline, [](const Geo &g) { return g.poles.size() == 4 && nearP(g.poles[0], {10, 5}) && nearP(g.poles[3], {40, 5}); });
        CHECK(bz && nearP(bz->poles[1], {20, 15}));
        const Geo *el = findGeo(s, Geo::Ellipse, [](const Geo &g) { return nearP(g.center, {50, 10}); });
        CHECK(el && near(el->r, 8) && near(el->r2, 3) && near(std::remainder(el->rot + M_PI / 6, M_PI), 0));   // rotate(30) on a Y-down page
        CHECK(findGeo(s, Geo::Circle, [](const Geo &g) { return nearP(g.center, {5, 45}) && near(g.r, 2); }));   // <use>
        CHECK(findGeo(s, Geo::Line, [](const Geo &g) { return nearP(g.p1, {2, 48}) && nearP(g.p2, {8, 48}); }));   // scale(2)
        CHECK(findGeo(s, Geo::Ellipse, [](const Geo &g) { return g.r > 3.01 && g.r2 < 2.99; }));   // skewed circle
        CHECK(ofType(s, Geo::Arc).size() >= 1 + 4);   // the semicircle + the rounded rect's corners
        const Geo *tx = findGeo(s, Geo::Text, [](const Geo &g) { return g.text == "Hi there"; });
        CHECK(tx && nearP(tx->p1, {5, 2}) && tx->r > 2 && tx->r < 4);
        // joined ends: rect (4), triangle (3), rounded rect (8)
        CHECK(count(s, Constraint::Coincident) >= 4 + 3 + 8);
        Sketch sol = s;
        SolveResult r = Solver::solve(sol);
        CHECK(r.ok && r.conflicting.isEmpty() && r.redundant.isEmpty());
        for (const QString &l : d.log) std::printf("  svg note: %s\n", qPrintable(l));
    }
    {   // SVG: page in inches, viewBox scale, px default units
        ImportedDrawing d;
        CHECK(importSvg(R"(<svg xmlns="http://www.w3.org/2000/svg" width="2in" height="1in" viewBox="0 0 200 100"><line x1="0" y1="100" x2="200" y2="100"/></svg>)", &d, &err));
        CHECK(d.sketch.geometry.size() == 1 && nearP(d.sketch.geometry[0].p1, {0, 0}) && nearP(d.sketch.geometry[0].p2, {50.8, 0}));
        CHECK(importSvg(R"(<svg xmlns="http://www.w3.org/2000/svg"><circle cx="96" cy="0" r="96"/></svg>)", &d, &err));
        CHECK(d.sketch.geometry.size() == 1 && near(d.sketch.geometry[0].r, 25.4));   // 96 px = 1 inch
    }
    {   // round trip: export the curves demo and the face to SVG, import, compare
        for (const char *f : {"/examples/curves/curves_demo.cov", "/examples/face/face.cov"}) {
            Sketch s;
            CHECK(s.load(QString(CV_SOURCE_DIR) + f, &err));
            Solver::solve(s);
            ExportOptions o;
            const QRectF box = exportBounds(s, o);
            ImportedDrawing d;
            CHECK(importSvg(exportSvg(s, o).toUtf8(), &d, &err));
            QVector<Geo> orig;
            for (const Geo *g : exportedGeometry(s, o)) if (g->type != Geo::Text) orig << *g;
            // text outlines come back as many small curves: leave them out of the comparison
            Sketch curvesOnly;
            for (const Geo &g : d.sketch.geometry) {
                if (g.construction) continue;   // ellipse helpers added on import
                const QPointF mid = Curves::bounds(g).center() + QPointF(box.left() - o.margin, box.top() - o.margin);
                bool fromText = false;
                for (const Geo *t : exportedGeometry(s, o)) if (t->type == Geo::Text && Curves::bounds(*t).adjusted(-1, -1, 1, 1).contains(mid)) fromText = true;
                if (!fromText) curvesOnly.geometry << g;
            }
            const QPointF shift(o.margin - box.left(), o.margin - box.top());
            const double w = worstDistance(curvesOnly, orig, shift);
            if (w > 1e-6) std::printf("  round trip %s: worst %g\n", f, w);
            CHECK(w < 1e-6);
            CHECK(curvesOnly.geometry.size() >= orig.size());
        }
    }
    {   // DXF: inches, layers, bulges, ellipse, spline, block insert, text
        const QByteArray dxf =
            "0\nSECTION\n2\nHEADER\n9\n$INSUNITS\n70\n1\n0\nENDSEC\n"
            "0\nSECTION\n2\nBLOCKS\n0\nBLOCK\n2\nBOLT\n10\n0\n20\n0\n"
            "0\nCIRCLE\n8\n0\n10\n0\n20\n0\n40\n0.5\n0\nLINE\n8\n0\n10\n0\n20\n0\n11\n1\n21\n0\n0\nENDBLK\n0\nENDSEC\n"
            "0\nSECTION\n2\nENTITIES\n"
            "0\nLINE\n8\nOutline\n10\n0\n20\n0\n11\n4\n21\n0\n"
            "0\nARC\n8\nOutline\n10\n4\n20\n1\n40\n1\n50\n270\n51\n90\n"
            "0\nLWPOLYLINE\n8\nShapes\n90\n2\n70\n1\n10\n10\n20\n0\n42\n1\n10\n12\n20\n0\n42\n1\n"
            "0\nELLIPSE\n8\nShapes\n10\n20\n20\n5\n11\n3\n21\n0\n40\n0.5\n41\n0\n42\n6.283185307179586\n"
            "0\nSPLINE\n8\nShapes\n70\n8\n71\n3\n72\n9\n73\n5\n40\n0\n40\n0\n40\n0\n40\n0\n40\n0.5\n40\n1\n40\n1\n40\n1\n40\n1\n"
            "10\n0\n20\n10\n10\n1\n20\n12\n10\n2\n20\n9\n10\n3\n20\n12\n10\n4\n20\n10\n"
            "0\nINSERT\n8\nHardware\n2\nBOLT\n10\n30\n20\n0\n41\n2\n42\n2\n50\n90\n"
            "0\nTEXT\n8\nNotes\n10\n0\n20\n-2\n40\n0.25\n1\nPart A\n"
            "0\nENDSEC\n0\nEOF\n";
        ImportedDrawing d;
        CHECK(importDxf(dxf, &d, &err));
        const Sketch &s = d.sketch;
        QStringList names; for (const Group &g : s.groups) names << g.name;
        CHECK(names.contains("Outline") && names.contains("Shapes") && names.contains("Hardware") && names.contains("Notes"));
        CHECK(findGeo(s, Geo::Line, [](const Geo &g) { return nearP(g.p1, {0, 0}) && nearP(g.p2, {101.6, 0}); }));   // 4 in
        CHECK(findGeo(s, Geo::Arc, [](const Geo &g) { return nearP(g.center, {101.6, 25.4}) && near(g.r, 25.4) && nearP(g.arcEnd(), {101.6, 50.8}); }));
        // closed polyline with two bulge 1 (half circles) -> a full circle of 2 arcs, r = 1 in
        int bulgeArcs = 0;
        for (const Geo *a : ofType(s, Geo::Arc)) if (nearP(a->center, {279.4, 0}) && near(a->r, 25.4)) ++bulgeArcs;
        CHECK(bulgeArcs == 2);
        CHECK(findGeo(s, Geo::Ellipse, [](const Geo &g) { return nearP(g.center, {508, 127}) && near(g.r, 76.2) && near(g.r2, 38.1); }));
        const Geo *sp = findGeo(s, Geo::BSpline, [](const Geo &) { return true; });
        CHECK(sp && sp->poles.size() == 5 && sp->knots.size() == 3 && nearP(sp->poles[2], {50.8, 228.6}));
        // the block: rotated 90 degrees, scaled 2, at (30, 0) in: circle r 1 in, line along +y
        CHECK(findGeo(s, Geo::Circle, [](const Geo &g) { return nearP(g.center, {762, 0}) && near(g.r, 25.4); }));
        CHECK(findGeo(s, Geo::Line, [](const Geo &g) { return nearP(g.p1, {762, 0}) && nearP(g.p2, {762, 50.8}); }));
        const Geo *tx = findGeo(s, Geo::Text, [](const Geo &g) { return g.text == "Part A"; });
        CHECK(tx && near(tx->r, 6.35) && nearP(tx->p1, {0, -50.8}));
        CHECK(count(s, Constraint::Coincident) >= 1 + 2);   // line-arc, polyline joints
        Sketch sol = s;
        SolveResult r = Solver::solve(sol);
        CHECK(r.ok && r.conflicting.isEmpty() && r.redundant.isEmpty());
        for (const QString &l : d.log) std::printf("  dxf note: %s\n", qPrintable(l));
    }
    {   // DXF round trip of lines/arcs/circles (exact entities)
        Sketch s;
        CHECK(s.load(QString(CV_SOURCE_DIR) + "/examples/face/face.cov", &err));
        Solver::solve(s);
        ImportedDrawing d;
        CHECK(importDxf(exportDxf(s).toUtf8(), &d, &err));
        QVector<Geo> orig;
        for (const Geo *g : exportedGeometry(s, ExportOptions())) orig << *g;
        CHECK(d.sketch.geometry.size() == orig.size());
        CHECK(worstDistance(d.sketch, orig, {}) < 1e-5);   // DXF numbers have 6 decimals
    }

    // ---- m35: enclosed areas in the SVG export (the user's xmasroom: "a completely connected shape
    // should be fillable in Inkscape"). Cut only where lines join, never where they just cross.
    {
        Sketch s;
        CHECK(s.load(QString(CV_SOURCE_DIR) + "/tests/files/xmasroom.cov", &err));
        Solver::solve(s);
        const QVector<Regions::Area> areas = groupAreas(s);
        std::printf("xmasroom: %d areas\n", int(areas.size()));
        CHECK(areas.size() == 91);
        // every loop is closed and continuous
        bool joined = true;
        for (const Regions::Area &a : areas)
            for (const QVector<ExportSeg> &l : a.loops)
                for (int i = 0; i < l.size(); ++i)
                    if (!nearP(l[i].to(), l[(i + 1) % l.size()].from(), 1e-4)) joined = false;
        CHECK(joined);
        // points given in the user's SVG (page coordinates: margin 1, Y down)
        const QRectF box = exportBounds(s, ExportOptions());
        auto at = [&](double x, double y) { return QPointF(x - 1 + box.left(), box.bottom() + 1 - y); };
        auto smallest = [&](QPointF p) { const QVector<int> v = areasAt(areas, p); return v.isEmpty() ? -1 : v.last(); };
        // the four tree tiers: each its own area (the middle ones are bounded by their neighbours' arcs)
        const int t1 = smallest(at(412, 205)), t2 = smallest(at(406, 235)), t3 = smallest(at(406, 290)), t4 = smallest(at(406, 340));
        CHECK(t1 >= 0 && t2 >= 0 && t3 >= 0 && t4 >= 0);
        if (getenv("CV_AREAS_DEBUG")) {
            std::printf("tiers %d %d %d %d, panes %d %d\n", t1, t2, t3, t4, smallest(at(100, 230)), smallest(at(100, 280)));
            const int w = smallest(at(100, 230));
            if (w >= 0) for (const auto &l : areas[w].loops) { std::printf("  loop:"); for (const ExportSeg &sg : l) { QPointF f = sg.from(); std::printf(" %d(%.1f,%.1f)", sg.geo.id, f.x() + 1 - box.left(), box.bottom() + 1 - f.y()); } std::printf("\n"); }
            for (int i : {t1, t2, t3, t4, smallest(at(100, 230)), smallest(at(100, 280))}) if (i >= 0)
                std::printf("  area %d: %.1f mm2, box %.1f %.1f %.1f %.1f (page y %.1f-%.1f)\n", i, areas[i].area, areas[i].box.x(), areas[i].box.y(), areas[i].box.width(), areas[i].box.height(),
                            box.bottom() + 1 - areas[i].box.bottom(), box.bottom() + 1 - areas[i].box.top());
        }
        CHECK(t1 != t2 && t2 != t3 && t3 != t4 && t1 != t3 && t2 != t4 && t1 != t4);
        // an ornament (group "treestuff"; a hook's lines ending on its arc) is its own area over its
        // tier (group "tree"): groups don't cut each other
        const int orn = smallest(at(400.6, 207.6));
        CHECK(orn >= 0 && orn != t1 && areaPath(areas[t1]).contains(at(400.6, 207.6)));
        // window panes: the two crossing bars end on the frame (T-joints), so the panes are separate
        CHECK(smallest(at(100, 230)) != smallest(at(100, 280)));
        // the room: the side wall and the ceiling are separate; open lines bound nothing
        CHECK(smallest(at(600, 300)) != smallest(at(300, 50)) && smallest(at(600, 300)) >= 0);
        // the big gift box and the long gift overlap: they just cross, so both stay whole
        CHECK(areasAt(areas, at(320, 432)).size() >= 2);
    }
    {   // the snowman: overlapping balls stay whole round shapes, the ground stays whole under the ball
        Sketch s;
        CHECK(s.load(QString(CV_SOURCE_DIR) + "/tests/files/snowman.cov", &err));
        Solver::solve(s);
        const QVector<Regions::Area> areas = groupAreas(s);
        CHECK(areas.size() == 20);
        int balls = 0;
        for (const Regions::Area &a : areas)   // the bottom ball, r 40, whole (no holes: no buttons on it)
            if (a.loops.size() == 1 && std::abs(a.area - M_PI * 1600) < 2) ++balls;
        CHECK(balls == 1);
        const Geo *bottom = s.find(1), *middle = s.find(8);
        const QPointF lens((bottom->center + middle->center) / 2 + QPointF(0, 12));   // inside both balls
        CHECK(Curves::distance(*bottom, lens) > 0 && QLineF(lens, bottom->center).length() < 40 && QLineF(lens, middle->center).length() < 30);
        CHECK(areasAt(areas, lens).size() == 2);
        CHECK(areasAt(areas, bottom->center - QPointF(0, 38)).size() == 2);   // ball over the ground
    }
    {   // robot: closed parts are areas, open strokes (claws, cables) bound nothing
        Sketch s;
        CHECK(s.load(QString(CV_SOURCE_DIR) + "/examples/robot/robot.cov", &err));
        Solver::solve(s);
        const int n = groupAreas(s).size();
        std::printf("robot: %d areas\n", n);
        CHECK(n == 52);
    }
    {   // small cases: a closed periodic B-spline crossed by a line stays whole; a square cut by a
        // line that ends on both sides (joints) gives two areas; the same line running past the
        // square (crossings only) gives the whole square
        Sketch s;
        Geo sq[4];
        const QPointF c[4] = {{0, 0}, {10, 0}, {10, 10}, {0, 10}};
        for (int i = 0; i < 4; ++i) { sq[i].type = Geo::Line; sq[i].p1 = c[i]; sq[i].p2 = c[(i + 1) % 4]; s.add(sq[i]); }
        Geo cut; cut.type = Geo::Line; cut.p1 = {5, 0}; cut.p2 = {5, 10};
        const int ci = s.add(cut);
        QVector<const Geo *> v;
        for (const Geo &g : s.geometry) v << &g;
        QVector<Regions::Area> a = Regions::find(v);
        CHECK(a.size() == 2 && near(a[0].area, 50, 1e-6) && near(a[1].area, 50, 1e-6));
        s.find(ci)->p1 = {5, -3}; s.find(ci)->p2 = {5, 13};
        a = Regions::find(v);
        CHECK(a.size() == 1 && near(a[0].area, 100, 1e-6));
        Geo sp;
        sp.type = Geo::BSpline; sp.periodic = true; sp.degree = 3;
        sp.poles = {{20, 0}, {30, 0}, {30, 10}, {20, 10}};
        sp.weights = {1, 1, 1, 1};
        Curves::clampedUniformKnots(4, 3, &sp.knots, &sp.mults);
        sp.knots = {0, 1, 2, 3, 4}; sp.mults = {1, 1, 1, 1, 1};
        Sketch t;
        t.add(sp);
        Geo across; across.type = Geo::Line; across.p1 = {18, 5}; across.p2 = {32, 5};
        t.add(across);
        QVector<const Geo *> w;
        for (const Geo &g : t.geometry) w << &g;
        a = Regions::find(w);
        CHECK(a.size() == 1);
        // the SVG: closed area paths in their group, before (under) its outlines; off when asked
        const QString svg = exportSvg(s);
        CHECK(svg.count("class=\"area\"") == 1 && svg.indexOf("class=\"area\"") < svg.indexOf("<path d="));
        ExportOptions off; off.areas = false;
        CHECK(!exportSvg(s, off).contains("class=\"area\""));
    }

    if (failures) std::printf("%d FAILURE(S)\n", failures);
    else std::printf("all import tests passed\n");
    return failures ? 1 : 0;
}
