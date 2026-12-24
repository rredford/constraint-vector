// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
// Minimal solver checks: rectangle, circle, tangent, drag, conflict, save/load round trip.
#include "RecentFiles.h"
#include "Update.h"
#include <QTemporaryDir>
#include <QSettings>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include "Solver.h"
#include <QJsonObject>
#include <QJsonArray>
#include "Expression.h"
#include "FcstdImport.h"
#include "SketchTools.h"
#include <QJsonDocument>
#include <QLineF>
#include <QFile>
#include <QDir>
#include <QElapsedTimer>
#include <cmath>
#include <cstdio>

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)
static bool near(double a, double b, double tol = 1e-6) { return std::abs(a - b) < tol; }
static bool nearP(QPointF a, QPointF b, double tol = 1e-6) { return QLineF(a, b).length() < tol; }
static double maxMove(const Sketch &a, const Sketch &b)
{
    double m = 0;
    for (int i = 0; i < a.geometry.size(); ++i) {
        const Geo &x = a.geometry[i], &y = b.geometry[i];
        for (QPointF d : {x.p1 - y.p1, x.p2 - y.p2, x.center - y.center}) m = std::max({m, std::abs(d.x()), std::abs(d.y())});
        m = std::max({m, std::abs(x.r - y.r), std::abs(x.r2 - y.r2)});
        for (int k = 0; k < x.poles.size(); ++k) m = std::max(m, QLineF(x.poles[k], y.poles[k]).length());
    }
    return m;
}

static Constraint con(Constraint::Type t, QVector<Ref> refs, double v = 0)
{
    Constraint c; c.type = t; c.refs = refs; c.value = v; return c;
}

static Geo line(QPointF a, QPointF b) { Geo g; g.type = Geo::Line; g.p1 = a; g.p2 = b; return g; }

int main()
{
    // Sloppy rectangle -> constrained 40 x 25 at origin.
    Sketch s;
    int a = s.add(line({0.3, -0.2}, {38, 1}));
    int b = s.add(line({38.5, 0.4}, {39, 24}));
    int c = s.add(line({40, 26}, {1, 25}));
    int d = s.add(line({-1, 24}, {0.5, 1}));
    s.addConstraint(con(Constraint::Coincident, {{a, End}, {b, Start}}));
    s.addConstraint(con(Constraint::Coincident, {{b, End}, {c, Start}}));
    s.addConstraint(con(Constraint::Coincident, {{c, End}, {d, Start}}));
    s.addConstraint(con(Constraint::Coincident, {{d, End}, {a, Start}}));
    s.addConstraint(con(Constraint::Horizontal, {{a, Edge}}));
    s.addConstraint(con(Constraint::Horizontal, {{c, Edge}}));
    s.addConstraint(con(Constraint::Vertical, {{b, Edge}}));
    s.addConstraint(con(Constraint::Vertical, {{d, Edge}}));
    SolveResult r = Solver::solve(s);
    CHECK(r.ok);
    CHECK(r.dof == 4);
    s.addConstraint(con(Constraint::Lock, {{a, Start}}, 0));   // value2 = 0
    s.addConstraint(con(Constraint::Distance, {{a, Edge}}, 40));
    s.addConstraint(con(Constraint::DistanceY, {{b, Edge}}, 25));
    r = Solver::solve(s);
    CHECK(r.ok);
    CHECK(r.dof == 0);
    CHECK(r.fullyConstrained());
    CHECK(near(s.find(b)->p2.x(), 40) && near(s.find(b)->p2.y(), 25));
    CHECK(near(s.find(d)->p1.x(), 0) && near(s.find(d)->p1.y(), 25));

    // Conflict: a third horizontal-length on the vertical side.
    Sketch s2 = s;
    s2.addConstraint(con(Constraint::Distance, {{a, Edge}}, 50));
    r = Solver::solve(s2);
    CHECK(!r.conflicting.isEmpty());

    // Reference dimension does not drive.
    Sketch s3 = s;
    Constraint ref = con(Constraint::Distance, {{c, Edge}}, 999);
    ref.driving = false;
    int refId = s3.addConstraint(ref);
    r = Solver::solve(s3);
    CHECK(r.ok && r.dof == 0);
    CHECK(near(s3.findConstraint(refId)->value, 40));

    // Circle tangent to the top line, radius 5, centre x = 20.
    Geo circ; circ.type = Geo::Circle; circ.center = {18, 18}; circ.r = 3;
    int e = s.add(circ);
    s.addConstraint(con(Constraint::Radius, {{e, Edge}}, 5));
    s.addConstraint(con(Constraint::Tangent, {{c, Edge}, {e, Edge}}));
    s.addConstraint(con(Constraint::DistanceX, {{e, Mid}}, 20));
    r = Solver::solve(s);
    CHECK(r.ok);
    CHECK(near(s.find(e)->r, 5));
    CHECK(near(s.find(e)->center.y(), 20, 1e-5));
    CHECK(r.dof == 0);

    // Arc with radius; drag its centre (free) — should follow drag target.
    Sketch s4;
    Geo arc; arc.type = Geo::Arc; arc.center = {0, 0}; arc.r = 10; arc.a0 = 0; arc.a1 = M_PI / 2;
    int f = s4.add(arc);
    s4.addConstraint(con(Constraint::Radius, {{f, Edge}}, 12));
    r = Solver::solve(s4);
    CHECK(r.ok && near(s4.find(f)->r, 12));
    CHECK(near(QLineF(s4.find(f)->center, s4.find(f)->arcStart()).length(), 12, 1e-6));
    r = Solver::solve(s4, {DragTarget{{f, Mid}, {5, 5}}});
    CHECK(r.ok && near(s4.find(f)->center.x(), 5, 1e-4) && near(s4.find(f)->r, 12));

    // Drag a horizontal line's endpoint off-axis: y must stay on the line.
    Sketch s5;
    int g = s5.add(line({0, 0}, {10, 0}));
    s5.addConstraint(con(Constraint::Horizontal, {{g, Edge}}));
    r = Solver::solve(s5, {DragTarget{{g, End}, {20, 5}}});
    CHECK(r.ok);
    CHECK(near(s5.find(g)->p1.y(), s5.find(g)->p2.y(), 1e-6));

    // Angle constraint between two lines.
    Sketch s6;
    int h = s6.add(line({0, 0}, {10, 0}));
    int k = s6.add(line({0, 0}, {10, 3}));
    s6.addConstraint(con(Constraint::Coincident, {{h, Start}, {k, Start}}));
    s6.addConstraint(con(Constraint::Angle, {{h, Edge}, {k, Edge}}, M_PI / 3));
    r = Solver::solve(s6);
    CHECK(r.ok);
    QPointF dk = s6.find(k)->p2 - s6.find(k)->p1, dh = s6.find(h)->p2 - s6.find(h)->p1;
    CHECK(near(std::atan2(dk.y(), dk.x()) - std::atan2(dh.y(), dh.x()), M_PI / 3, 1e-6));

    // Equal length: two different lines end up the same, non-zero length.
    Sketch s7;
    int m1 = s7.add(line({0, 0}, {10, 0}));
    int m2 = s7.add(line({0, 5}, {20, 5}));
    s7.addConstraint(con(Constraint::Equal, {{m1, Edge}, {m2, Edge}}));
    r = Solver::solve(s7);
    double len1 = QLineF(s7.find(m1)->p1, s7.find(m1)->p2).length(), len2 = QLineF(s7.find(m2)->p1, s7.find(m2)->p2).length();
    std::printf("equal: ok=%d len1=%g len2=%g\n", r.ok, len1, len2);
    CHECK(r.ok && near(len1, len2, 1e-6) && len1 > 5);

    // Equal on a drawn L-shape (chained lines with auto H/V + coincident).
    Sketch s8;
    int q1 = s8.add(line({0, 0}, {20, 0}));
    int q2 = s8.add(line({20, 0}, {20, 10}));
    s8.addConstraint(con(Constraint::Coincident, {{q2, Start}, {q1, End}}));
    s8.addConstraint(con(Constraint::Horizontal, {{q1, Edge}}));
    s8.addConstraint(con(Constraint::Vertical, {{q2, Edge}}));
    s8.addConstraint(con(Constraint::Equal, {{q1, Edge}, {q2, Edge}}));
    r = Solver::solve(s8);
    len1 = QLineF(s8.find(q1)->p1, s8.find(q1)->p2).length(); len2 = QLineF(s8.find(q2)->p1, s8.find(q2)->p2).length();
    std::printf("equal L: ok=%d len1=%g len2=%g\n", r.ok, len1, len2);
    CHECK(r.ok && near(len1, len2, 1e-6) && len1 > 5);

    // Origin and axes: line start on origin, end on the V axis, point on H axis; blocked line stays put.
    Sketch s9;
    int u = s9.add(line({1, 2}, {3, 9}));
    Geo pnt; pnt.type = Geo::Point; pnt.p1 = {7, 3};
    int w = s9.add(pnt);
    int bl = s9.add(line({5, 5}, {8, 6}));
    s9.addConstraint(con(Constraint::Coincident, {{u, Start}, {kHAxis, Start}}));
    s9.addConstraint(con(Constraint::PointOnObject, {{u, End}, {kVAxis, Edge}}));
    s9.addConstraint(con(Constraint::PointOnObject, {{w, Start}, {kHAxis, Edge}}));
    s9.addConstraint(con(Constraint::Block, {{bl, Edge}}));
    r = Solver::solve(s9);
    CHECK(r.ok && r.invalid.isEmpty());
    CHECK(near(s9.find(u)->p1.x(), 0) && near(s9.find(u)->p1.y(), 0) && near(s9.find(u)->p2.x(), 0));
    CHECK(near(s9.find(w)->p1.y(), 0));
    CHECK(s9.find(bl)->p1 == QPointF(5, 5) && s9.find(bl)->p2 == QPointF(8, 6));
    CHECK(r.dof == 1 + 1);   // line: free length along V axis; point: free x

    // Per-element state: in s9 the blocked line is constrained, the point is free.
    CHECK(r.isGeoConstrained(bl) && !r.isGeoConstrained(w));
    CHECK(r.isPointConstrained(Ref{u, Start}) && !r.isPointConstrained(Ref{u, End}));

    // Expressions: evaluator basics.
    {
        Expr::Resolver none = [](const QString &n, double *, QString *e) { *e = "unknown " + n; return false; };
        double v; QString e;
        CHECK(Expr::evaluate("2+3*4^2", none, &v, &e) && near(v, 50));
        CHECK(Expr::evaluate("2^3^2", none, &v, &e) && near(v, 512));
        CHECK(Expr::evaluate("-(1in) + 2cm", none, &v, &e) && near(v, -5.4));
        CHECK(Expr::evaluate("sin(30) * 2", none, &v, &e) && near(v, 1));
        CHECK(Expr::evaluate("atan2(1, 1)", none, &v, &e) && near(v, 45));
        CHECK(Expr::evaluate("max(1, 7, 3) + sqrt(16)", none, &v, &e) && near(v, 11));
        CHECK(!Expr::evaluate("1/0", none, &v, &e));
        CHECK(!Expr::evaluate("2 + ", none, &v, &e));
        CHECK(!Expr::evaluate("foo * 2", none, &v, &e));
        CHECK(Expr::isPlainNumber(" 12.5 ", &v) && near(v, 12.5));
        CHECK(!Expr::isPlainNumber("12+1", &v));
    }
    // Expressions drive the sketch: parameter -> named dimension -> another dimension.
    {
        Sketch x;
        int l1 = x.add(line({0, 0}, {10, 0}));
        int l2 = x.add(line({0, 5}, {10, 5}));
        x.parameters << Parameter{"t", "3", 0};
        Constraint w = con(Constraint::Distance, {{l1, Edge}}, 10); w.name = "width"; w.expression = "t * 10 mm + 0.5cm";   // FreeCAD: units on both sides of +
        x.addConstraint(w);
        Constraint h = con(Constraint::Distance, {{l2, Edge}}, 10); h.expression = "width / 2";
        x.addConstraint(h);
        Constraint an = con(Constraint::Angle, {{l1, Edge}}, 0); an.expression = "atan2(1,1)";
        x.addConstraint(an);
        r = Solver::solve(x);
        CHECK(r.ok && r.exprErrors.isEmpty());
        CHECK(near(QLineF(x.find(l1)->p1, x.find(l1)->p2).length(), 35, 1e-6));
        CHECK(near(QLineF(x.find(l2)->p1, x.find(l2)->p2).length(), 17.5, 1e-6));
        CHECK(near(x.constraints[2].value, M_PI / 4));
        x.parameters[0].expression = "width";          // cycle: t -> width -> t
        r = Solver::solve(x);
        CHECK(!r.exprErrors.isEmpty() || !r.paramErrors.isEmpty());
        x.parameters[0].expression = "-2";             // width would be negative -> error, not applied
        r = Solver::solve(x);
        CHECK(r.exprErrors.contains(x.constraints[0].id));
        QString err;
        Sketch y; CHECK(y.fromJson(QJsonDocument::fromJson(QJsonDocument(x.toJson()).toJson()).object(), &err));
        CHECK(y.parameters.size() == 1 && y.constraints[0].expression == "t * 10 mm + 0.5cm");
    }

    // FreeCAD import (file saved by FreeCAD 1.1): everything converts and re-solving moves nothing.
    {
        QVector<FcSketch> sk; QString err;
        CHECK(readFcstd(QString(CV_TEST_DIR) + "/sketchertest.FCStd", &sk, &err));
        CHECK(sk.size() == 3);
        if (sk.size() == 3) {
            CHECK(sk[0].sketch.geometry.size() == 13 && sk[0].sketch.constraints.size() == 29 && sk[0].log.isEmpty());
            CHECK(sk[1].sketch.geometry.size() == 4 && sk[1].sketch.constraints.size() == 8 && sk[1].log.isEmpty());
            for (const FcSketch &f : sk) {
                Sketch c = f.sketch;
                SolveResult rr = Solver::solve(c);
                CHECK(rr.ok && rr.conflicting.isEmpty() && rr.invalid.isEmpty());
                for (int i = 0; i < c.geometry.size(); ++i) {
                    const Geo &a = f.sketch.geometry[i], &b = c.geometry[i];
                    CHECK(QLineF(a.p1, b.p1).length() < 1e-6 && QLineF(a.p2, b.p2).length() < 1e-6 && QLineF(a.center, b.center).length() < 1e-6);
                }
            }
            Sketch all; QStringList log;
            for (const FcSketch &f : sk) mergeImported(all, f, &log);
            CHECK(all.groups.size() == 3 && all.geometry.size() == 19 && all.constraints.size() == 39);
            // Sketch002: radius 'yeah' on circle 2, the other circle's radius = yeah * 2 (FreeCAD formula)
            Sketch f = sk[2].sketch;
            CHECK(f.constraints.size() == 2 && f.constraints[1].expression == "yeah * 2");
            f.constraints[0].value = 15;
            SolveResult ry = Solver::solve(f);
            CHECK(ry.ok && near(f.geometry[0].r, 30, 1e-6) && near(f.geometry[1].r, 15, 1e-6));
        }
    }

    // Tools: polygon, slot, fillet, trim.
    {
        Sketch t1;
        QVector<int> hex = Tools::addPolygon(t1, {0, 0}, {10, 0}, 6, false);
        CHECK(hex.size() == 7);
        SolveResult rr = Solver::solve(t1);
        CHECK(rr.ok && rr.conflicting.isEmpty() && rr.redundant.isEmpty());
        CHECK(rr.dof == 4);   // centre (2) + size (1) + rotation (1)

        Sketch t2;
        QVector<int> slot = Tools::addSlot(t2, {0, 0}, {40, 0}, false);
        rr = Solver::solve(t2);
        CHECK(slot.size() == 4 && rr.ok && rr.conflicting.isEmpty() && rr.redundant.isEmpty());
        CHECK(rr.dof == 4);   // first centre (2), length (1), radius (1); horizontal axis fixed

        Sketch t3;   // square corner fillet
        int a = t3.add(line({0, 0}, {20, 0})), b = t3.add(line({20, 0}, {20, 20}));
        t3.addConstraint(con(Constraint::Coincident, {{a, End}, {b, Start}}));
        t3.addConstraint(con(Constraint::Horizontal, {{a, Edge}}));
        t3.addConstraint(con(Constraint::Vertical, {{b, Edge}}));
        QString err;
        int arc = Tools::fillet(t3, Ref{a, End}, 5, &err);
        CHECK(arc > 0);
        rr = Solver::solve(t3);
        CHECK(rr.ok && rr.conflicting.isEmpty());
        if (arc) {
            const Geo *g = t3.find(arc);
            CHECK(near(g->r, 5, 1e-6) && near(g->center.x(), 15, 1e-6) && near(g->center.y(), 5, 1e-6));
            CHECK(near(t3.find(a)->p2.x(), 15, 1e-6) && near(t3.find(b)->p1.y(), 5, 1e-6));
            CHECK(near(g->a1 - g->a0, M_PI / 2, 1e-6));
        }

        Sketch t4;   // cross: trim the right half of the horizontal line, then the middle of a circle
        int h = t4.add(line({-10, 0}, {10, 0})), v = t4.add(line({0, -10}, {0, 10}));
        CHECK(Tools::trim(t4, h, {5, 0}, &err));
        CHECK(near(t4.find(h)->p1.x(), -10) && near(t4.find(h)->p2.x(), 0));
        Geo c; c.type = Geo::Circle; c.center = {0, 0}; c.r = 5;
        int ci = t4.add(c);
        CHECK(Tools::trim(t4, ci, {5, 0}, &err));   // circle cut by the vertical line (2x) and the half line (1x)
        CHECK(t4.find(ci)->type == Geo::Arc);
        rr = Solver::solve(t4);
        CHECK(rr.ok && rr.conflicting.isEmpty());
        int before = t4.geometry.size();
        CHECK(Tools::trim(t4, v, {0, 2.5}, &err));   // middle of the vertical line: split
        CHECK(t4.geometry.size() == before + 1);
        rr = Solver::solve(t4);
        CHECK(rr.ok && rr.conflicting.isEmpty());
    }

    // Trim sequence from the user's FreeCAD comparison: outer circle, inner circle, line through both.
    // Both orders, solving between steps like the app does. Must end like FreeCAD: two line pieces with
    // horizontal copied, coincident joints, nothing redundant.
    for (int order = 0; order < 2; ++order) {
        Sketch q;
        Geo oc; oc.type = Geo::Circle; oc.r = 20; int O = q.add(oc);
        Geo ic; ic.type = Geo::Circle; ic.r = 8; int I = q.add(ic);
        int L = q.add(line({-20, 0}, {20, 0}));
        q.addConstraint(con(Constraint::PointOnObject, {{L, Start}, {O, Edge}}));
        q.addConstraint(con(Constraint::PointOnObject, {{L, End}, {O, Edge}}));
        q.addConstraint(con(Constraint::PointOnObject, {{O, Mid}, {L, Edge}}));
        q.addConstraint(con(Constraint::Coincident, {{I, Mid}, {O, Mid}}));
        q.addConstraint(con(Constraint::Horizontal, {{L, Edge}}));
        QString err;
        const double sgn = order == 0 ? 1 : -1;
        Solver::solve(q);
        CHECK(Tools::trim(q, O, {0, 20 * sgn}, &err)); Solver::solve(q);
        CHECK(Tools::trim(q, I, {0, -8 * sgn}, &err)); Solver::solve(q);
        CHECK(Tools::trim(q, L, {0, 0.001}, &err));
        SolveResult rq = Solver::solve(q);
        CHECK(rq.ok && rq.conflicting.isEmpty() && rq.redundant.isEmpty());
        CHECK(q.geometry.size() == 4 && q.constraints.size() == 7);
        int lines = 0;
        for (const Geo &g : q.geometry)
            if (g.type == Geo::Line) {
                ++lines;
                CHECK(near(std::abs(g.p1.x() - g.p2.x()), 12, 1e-6));   // each piece runs from 8 to 20
            }
        CHECK(lines == 2);
    }

    // Dragging a slot's joint past the other end must not break the shape (arcs stay half circles,
    // the line never collapses to zero), and dragging back reopens it.
    {
        Sketch q;
        QVector<int> ids = Tools::addSlot(q, {0, 0}, {40, 0}, false);
        Solver::solve(q);
        const int T = ids[2];
        for (double x = 40; x >= -12; x -= 4) Solver::solve(q, {DragTarget{{T, Start}, {x, 10}}});
        for (int k : {0, 1}) CHECK(near(q.find(ids[k])->a1 - q.find(ids[k])->a0, M_PI, 1e-6));
        const Geo *t = q.find(T);
        CHECK(QLineF(t->p1, t->p2).length() > 1e-4);
        for (double x = -8; x <= 40; x += 4) Solver::solve(q, {DragTarget{{T, Start}, {x, 10}}});
        CHECK(QLineF(q.find(T)->p1, q.find(T)->p2).length() > 20);

        // Width to zero: drag the joint down across the slot. It must not turn inside out or lock;
        // dragging back up restores the width.
        Sketch w;
        QVector<int> wi = Tools::addSlot(w, {0, 0}, {40, 0}, false);
        Solver::solve(w);
        for (double y = 10; y >= -12; y -= 2) Solver::solve(w, {DragTarget{{wi[2], Start}, {40, y}}});
        CHECK(w.find(wi[0])->r > 0.5);
        for (double y = -10; y <= 10; y += 4) Solver::solve(w, {DragTarget{{wi[2], Start}, {40, y}}});
        CHECK(near(w.find(wi[0])->r, 10, 1e-3));
    }

    // Cross-sketch FreeCAD formula: Sketch001's radius = <<diffsheet>>.Constraints.diffsheet / 2.
    {
        QVector<FcSketch> sk; QString err;
        CHECK(readFcstd(QString(CV_TEST_DIR) + "/sketchestest.FCStd", &sk, &err) && sk.size() == 2);
        Sketch all; QStringList log;
        for (const FcSketch &f : sk) mergeImported(all, f, &log);
        QString expr;
        for (const Constraint &c : all.constraints) if (!c.expression.isEmpty()) expr = c.expression;
        CHECK(expr == "diffsheet / 2");
        for (Constraint &c : all.constraints) if (c.name == "diffsheet") c.value = 30;
        SolveResult rr = Solver::solve(all);
        bool found = false;
        for (const Geo &g : all.geometry) if (near(g.r, 15, 1e-6)) found = true;
        CHECK(rr.ok && found);
        // Importing only the dependent sketch keeps the value and drops the formula, with a note.
        Sketch only; QStringList log2;
        mergeImported(only, sk[1], &log2);
        bool anyExpr = false;
        for (const Constraint &c : only.constraints) if (!c.expression.isEmpty()) anyExpr = true;
        CHECK(!anyExpr && !log2.isEmpty());
        // Renaming a dimension updates the formulas that use it; clashes are refused.
        int id = 0;
        for (const Constraint &c : all.constraints) if (c.name == "diffsheet") id = c.id;
        CHECK(all.renameDimension(id, "big", &err));
        for (const Constraint &c : all.constraints) if (!c.expression.isEmpty()) CHECK(c.expression == "big / 2");
        all.parameters << Parameter{"p1", "1", 1};
        CHECK(!all.renameDimension(id, "p1", &err));
    }

    // User files: an averaged radius, and a chain of formulas (start -> double1 -> ... -> big).
    {
        QString err;
        Sketch h;
        CHECK(h.load(QString(CV_TEST_DIR) + "/files/halfcircleinset.cov", &err));
        for (Constraint &c : h.constraints) if (c.name == "bigone") c.value = 120;
        SolveResult rh = Solver::solve(h);
        CHECK(rh.ok && rh.exprErrors.isEmpty() && near(h.find(2)->r, 85, 1e-6));   // (120 + 50) / 2

        Sketch m;
        CHECK(m.load(QString(CV_TEST_DIR) + "/files/multireferences.cov", &err));
        for (Constraint &c : m.constraints) if (c.name == "start") c.value = 3;
        SolveResult rm = Solver::solve(m);
        CHECK(rm.ok && rm.exprErrors.isEmpty());
        CHECK(near(m.find(5)->r, 48, 1e-6));   // 3 * 2^4
        // A reversed chain order in the file must not matter: evaluation follows dependencies.
        std::reverse(m.constraints.begin(), m.constraints.end());
        for (Constraint &c : m.constraints) if (c.name == "start") c.value = 1;
        rm = Solver::solve(m);
        CHECK(rm.ok && near(m.find(5)->r, 16, 1e-6));
    }

    // Groups: move and rotate a fully constrained rectangle pinned to the origin.
    {
        Sketch g;
        int other = g.addGroup("Other");
        g.activeGroup = 1;
        int a = g.add(line({0, 0}, {20, 0})), b = g.add(line({20, 0}, {20, 10}));
        int c = g.add(line({20, 10}, {0, 10})), d = g.add(line({0, 10}, {0, 0}));
        for (auto [x, y] : {std::pair{a, b}, {b, c}, {c, d}, {d, a}}) g.addConstraint(con(Constraint::Coincident, {{x, End}, {y, Start}}));
        g.addConstraint(con(Constraint::Horizontal, {{a, Edge}}));
        g.addConstraint(con(Constraint::Horizontal, {{c, Edge}}));
        g.addConstraint(con(Constraint::Vertical, {{b, Edge}}));
        g.addConstraint(con(Constraint::Vertical, {{d, Edge}}));
        g.addConstraint(con(Constraint::Coincident, {{a, Start}, {kHAxis, Start}}));
        g.addConstraint(con(Constraint::Distance, {{a, Edge}}, 20));
        g.addConstraint(con(Constraint::Distance, {{b, Edge}}, 10));
        g.activeGroup = other;
        int e = g.add(line({30, 0}, {40, 0}));                       // in the other group, linked to the rectangle
        g.addConstraint(con(Constraint::Coincident, {{e, Start}, {b, Start}}));
        SolveResult rg = Solver::solve(g);
        CHECK(rg.ok && g.find(e)->group == other && g.find(a)->group == 1);
        CHECK(Tools::groupLinks(g, 1).size() == 1);

        Sketch moved = g;
        QStringList notes;
        Tools::transformGroup(moved, 1, {5, 7}, 0, {0, 0}, &notes);
        rg = Solver::solve(moved);
        CHECK(rg.ok && rg.conflicting.isEmpty() && rg.redundant.isEmpty());
        CHECK(near(moved.find(a)->p1.x(), 5, 1e-6) && near(moved.find(a)->p1.y(), 7, 1e-6));   // stays where it was moved
        CHECK(Tools::groupLinks(moved, 1).isEmpty());

        Sketch rot = g;
        Tools::transformGroup(rot, 1, {0, 0}, M_PI / 6, Tools::groupCenter(rot, 1), &notes);
        QPointF before = rot.find(c)->p1;
        rg = Solver::solve(rot);
        CHECK(rg.ok && rg.conflicting.isEmpty() && rg.redundant.isEmpty());
        CHECK(QLineF(before, rot.find(c)->p1).length() < 1e-6);                                   // didn't spring back
        QPointF dir = rot.find(a)->p2 - rot.find(a)->p1;
        CHECK(near(std::atan2(dir.y(), dir.x()), M_PI / 6, 1e-6));
        CHECK(near(QLineF(rot.find(a)->p1, rot.find(a)->p2).length(), 20, 1e-6));             // size kept
        CHECK(rg.dof == Solver::solve(moved).dof);                                               // same freedom as before

        Sketch quarter = g;
        Tools::transformGroup(quarter, 1, {0, 0}, M_PI / 2, {0, 0}, &notes);
        rg = Solver::solve(quarter);
        CHECK(rg.ok && rg.redundant.isEmpty() && near(quarter.find(a)->p2.y(), 20, 1e-6));
    }

    // Element names: unique across elements, dimensions and parameters; saved in the file.
    {
        Sketch n; QString err;
        int a = n.add(line({0, 0}, {10, 0})), b = n.add(line({0, 5}, {10, 5}));
        Constraint d = con(Constraint::Distance, {{a, Edge}}, 10); d.name = "width"; n.addConstraint(d);
        n.parameters << Parameter{"t", "1", 1};
        CHECK(n.renameElement(a, "top", &err));
        CHECK(!n.renameElement(b, "top", &err));     // another element
        CHECK(!n.renameElement(b, "width", &err));   // a dimension
        CHECK(!n.renameElement(b, "t", &err));       // a parameter
        CHECK(!n.renameElement(b, "2bad", &err));    // not a valid name
        CHECK(!n.renameDimension(n.constraints[0].id, "top", &err));   // dimensions can't take element names either
        Sketch back; CHECK(back.fromJson(QJsonDocument::fromJson(QJsonDocument(n.toJson()).toJson()).object(), &err));
        CHECK(back.find(a)->name == "top");
    }

    // Split / extend / mirror / copy-paste.
    {
        QString err;
        Sketch sp;
        int h = sp.add(line({0, 0}, {30, 0}));
        sp.addConstraint(con(Constraint::Horizontal, {{h, Edge}}));
        sp.addConstraint(con(Constraint::Coincident, {{h, Start}, {kHAxis, Start}}));
        sp.addConstraint(con(Constraint::Distance, {{h, Edge}}, 30));   // will now measure the first piece
        CHECK(Tools::split(sp, h, {10, 0}, &err));
        {   // FreeCAD 26.3: an endpoint tangency joins the pieces; horizontal stays on the first piece only
            int tangents = 0, horizontals = 0, parallels = 0;
            for (const Constraint &c : sp.constraints) {
                tangents += c.type == Constraint::Tangent;
                horizontals += c.type == Constraint::Horizontal;
                parallels += c.type == Constraint::Parallel;
            }
            CHECK(tangents == 1 && horizontals == 1 && parallels == 0);
        }
        {   // a slanted line: as FreeCAD 26.3, the pieces are joined by an endpoint tangency (1.1.2: coincidence)
            Sketch sl;
            int k = sl.add(line({0, 0}, {20, 10}));
            CHECK(Tools::split(sl, k, {10, 5}, &err));
            int tangent = 0;
            for (const Constraint &c : sl.constraints) tangent += c.type == Constraint::Tangent;
            SolveResult rl = Solver::solve(sl);
            CHECK(tangent == 1 && sl.constraints.size() == 1 && rl.ok && rl.redundant.isEmpty() && rl.dof == 5);   // 2 lines (8) - joined in line (3)
        }
        CHECK(sp.geometry.size() == 2 && near(sp.find(h)->p2.x(), 10) && near(sp.geometry[1].p1.x(), 10));
        sp.constraints.removeIf([](const Constraint &c) { return c.type == Constraint::Distance; });
        SolveResult rs = Solver::solve(sp);
        CHECK(rs.ok && rs.conflicting.isEmpty() && rs.redundant.isEmpty());
        CHECK(!Tools::split(sp, h, {0.0001, 0}, &err));   // too close to the end

        Sketch sc;   // a split circle becomes a full arc from the click
        Geo cc; cc.type = Geo::Circle; cc.center = {0, 0}; cc.r = 10;
        int ci = sc.add(cc);
        sc.addConstraint(con(Constraint::Radius, {{ci, Edge}}, 10));
        CHECK(Tools::split(sc, ci, {0, 10}, &err) && sc.find(ci)->type == Geo::Arc);
        CHECK(near(sc.find(ci)->a1 - sc.find(ci)->a0, 2 * M_PI) && near(sc.find(ci)->arcStart().y(), 10, 1e-9));
        rs = Solver::solve(sc);
        CHECK(rs.ok && rs.conflicting.isEmpty() && rs.redundant.isEmpty());

        // FreeCAD extend preview: shorten inside, extend outside, switch ends past the other end.
        Geo el; el.type = Geo::Line; el.p1 = {0, 0}; el.p2 = {10, 0};
        int mp;
        Geo e1 = Tools::extendPreview(el, false, {6, 3}, &mp);
        CHECK(mp == End && near(e1.p2.x(), 6));
        Geo e2 = Tools::extendPreview(el, false, {17, -2}, &mp);
        CHECK(mp == End && near(e2.p2.x(), 17));
        Geo e3 = Tools::extendPreview(el, false, {-4, 1}, &mp);
        CHECK(mp == Start && near(e3.p1.x(), -4) && near(e3.p2.x(), 10));
        Geo ea; ea.type = Geo::Arc; ea.center = {0, 0}; ea.r = 5; ea.a0 = 0; ea.a1 = M_PI / 2;
        Geo e4 = Tools::extendPreview(ea, false, {-5, 0}, &mp);
        CHECK(mp == End && near(e4.a1, M_PI, 1e-9) && near(e4.a0, 0));

        Sketch ex;   // line pointing at a vertical wall, arc reaching for a line
        int a = ex.add(line({0, 0}, {10, 0}));
        int wall = ex.add(line({25, -10}, {25, 10}));
        CHECK(Tools::extend(ex, a, {9, 0}, &err) && near(ex.find(a)->p2.x(), 25, 1e-9));
        CHECK(ex.constraints.size() == 1 && ex.constraints[0].type == Constraint::PointOnObject);
        Geo arc; arc.type = Geo::Arc; arc.center = {0, 30}; arc.r = 10; arc.a0 = 0; arc.a1 = M_PI / 4;
        int ar = ex.add(arc);
        ex.add(line({-20, 30}, {-5, 30}));   // the arc's circle meets it at (-10, 30), i.e. angle 180°
        CHECK(Tools::extend(ex, ar, ex.find(ar)->arcEnd(), &err) && near(ex.find(ar)->a1, M_PI, 1e-9));
        CHECK(!Tools::extend(ex, wall, {25, 10}, &err));   // nothing above the wall
        rs = Solver::solve(ex);
        CHECK(rs.ok && rs.conflicting.isEmpty());

        Sketch mi;   // mirror a line and an arc about a vertical line, then about the origin
        int ax = mi.add(line({0, -50}, {0, 50}));
        mi.addConstraint(con(Constraint::Vertical, {{ax, Edge}}));
        int l1 = mi.add(line({5, 0}, {20, 10}));
        Geo ma; ma.type = Geo::Arc; ma.center = {30, 0}; ma.r = 5; ma.a0 = 0; ma.a1 = M_PI / 2;
        int a1 = mi.add(ma);
        QVector<int> m1 = Tools::mirror(mi, {l1, a1}, Ref{ax, Edge}, &err);
        CHECK(m1.size() == 2);
        if (m1.size() == 2) {
            CHECK(near(mi.find(m1[0])->p2.x(), -20) && near(mi.find(m1[0])->p2.y(), 10));
            const Geo *ca = mi.find(m1[1]);
            CHECK(near(ca->center.x(), -30) && near(ca->arcStart().x(), -30, 1e-9) && near(ca->arcStart().y(), 5, 1e-9));
        }
        rs = Solver::solve(mi);
        CHECK(rs.ok && rs.conflicting.isEmpty() && rs.redundant.isEmpty());
        QVector<int> m2 = Tools::mirror(mi, {l1}, Ref{kHAxis, Start}, &err);
        CHECK(m2.size() == 1 && near(mi.find(m2[0])->p1.x(), -5) && near(mi.find(m2[0])->p1.y(), 0));
        rs = Solver::solve(mi);
        CHECK(rs.ok && rs.redundant.isEmpty());

        {   // FreeCAD Symmetry tool: a closed triangle with one vertex on the mirror line
            Sketch tr;
            int t1 = tr.add(line({0, 0}, {10, 5})), t2 = tr.add(line({10, 5}, {5, 15})), t3 = tr.add(line({5, 15}, {0, 0}));
            tr.addConstraint(con(Constraint::Coincident, {{t1, End}, {t2, Start}}));
            tr.addConstraint(con(Constraint::Coincident, {{t2, End}, {t3, Start}}));
            tr.addConstraint(con(Constraint::Coincident, {{t3, End}, {t1, Start}}));
            tr.addConstraint(con(Constraint::Distance, {{t1, Edge}}, std::hypot(10, 5)));
            QVector<int> mt = Tools::mirror(tr, {t1, t2, t3}, Ref{kVAxis, Edge}, &err);
            int nSym = 0, nCoi = 0, nDist = 0;
            for (const Constraint &c : tr.constraints) {
                nSym += c.type == Constraint::Symmetric; nCoi += c.type == Constraint::Coincident; nDist += c.type == Constraint::Distance;
            }
            // one symmetry per shared vertex (the one on the axis becomes a coincidence),
            // the joints copied, dimensions not copied (the symmetry carries them)
            CHECK(mt.size() == 3 && nSym == 2 && nCoi == 3 + 3 + 1 && nDist == 1);
            rs = Solver::solve(tr);
            CHECK(rs.ok && rs.redundant.isEmpty() && rs.conflicting.isEmpty());

            Sketch fr;   // free copies keep their own constraints instead
            int f1 = fr.add(line({5, 0}, {15, 0})), f2 = fr.add(line({15, 0}, {15, 8}));
            fr.addConstraint(con(Constraint::Coincident, {{f1, End}, {f2, Start}}));
            fr.addConstraint(con(Constraint::Horizontal, {{f1, Edge}}));
            fr.addConstraint(con(Constraint::Distance, {{f2, Edge}}, 8));
            fr.addConstraint(con(Constraint::Lock, {{f1, Start}}, 5));
            int before = fr.constraints.size();
            QVector<int> mf = Tools::mirror(fr, {f1, f2}, Ref{kVAxis, Edge}, &err, false);
            CHECK(mf.size() == 2 && fr.constraints.size() == before + 3);   // coincident, horizontal, distance; not the lock
            rs = Solver::solve(fr);
            CHECK(rs.ok && rs.redundant.isEmpty() && near(fr.find(mf[1])->p2.y(), 8));
        }

        {   // dragging: an arc end keeps the centre (weakly, FreeCAD); a selected arc moves rigidly
            Sketch dg;
            Geo da; da.type = Geo::Arc; da.center = {0, 0}; da.r = 5; da.a0 = 0; da.a1 = M_PI / 2;
            int di = dg.add(da);
            CHECK(Solver::solve(dg, {DragTarget{Ref{di, End}, {-3, 8}}}).ok);
            CHECK(near(dg.find(di)->center.x(), 0, 1e-6) && near(dg.find(di)->center.y(), 0, 1e-6));
            const Geo g0 = *dg.find(di);
            const QPointF dd(4, -2);
            CHECK(Solver::solve(dg, {DragTarget{Ref{di, Mid}, g0.center + dd}, DragTarget{Ref{di, Edge}, g0.center + QPointF(0, g0.r) + dd},
                                     DragTarget{Ref{di, Start}, g0.arcStart() + dd}, DragTarget{Ref{di, End}, g0.arcEnd() + dd}}).ok);
            CHECK(near(dg.find(di)->center.x(), 4, 1e-6) && near(dg.find(di)->center.y(), -2, 1e-6) && near(dg.find(di)->r, g0.r, 1e-6));
        }

        {   // FreeCAD 1.1.2 bug: trimming at a full circle's rightmost point (its "start") made a
            // coincidence with a point the circle doesn't have. We must tie the end to the circle.
            for (QPointF c : {QPointF(0, 0), QPointF(20, 20)}) {
                for (QPointF click : {c + QPointF(9, 0), c}) {   // right end, then the middle piece
                    Sketch tb;
                    int ln = tb.add(line(c + QPointF(-10, 0), c + QPointF(10, 0)));
                    tb.addConstraint(con(Constraint::Horizontal, {{ln, Edge}}));
                    Geo ci; ci.type = Geo::Circle; ci.center = c; ci.r = 5;
                    int cid = tb.add(ci);
                    CHECK(Tools::trim(tb, ln, click, &err));
                    bool bad = false, onCircle = false;
                    for (const Constraint &k : tb.constraints)
                        for (const Ref &r : k.refs) {
                            if (r.geo == cid && r.pos != Edge && r.pos != Mid) bad = true;   // a circle has no start/end
                            if (r.geo == cid && k.type == Constraint::PointOnObject) onCircle = true;
                        }
                    SolveResult rt = Solver::solve(tb);
                    CHECK(!bad && onCircle && rt.ok && rt.invalid.isEmpty() && rt.redundant.isEmpty() && rt.conflicting.isEmpty());
                }
            }
        }

        Sketch cp;   // copy a constrained square, paste it shifted
        int q1 = cp.add(line({0, 0}, {10, 0})), q2 = cp.add(line({10, 0}, {10, 10}));
        cp.addConstraint(con(Constraint::Coincident, {{q1, End}, {q2, Start}}));
        cp.addConstraint(con(Constraint::Horizontal, {{q1, Edge}}));
        Constraint dd = con(Constraint::Distance, {{q2, Edge}}, 10); dd.name = "side"; cp.addConstraint(dd);
        cp.addConstraint(con(Constraint::Coincident, {{q1, Start}, {kHAxis, Start}}));   // to the origin: not copied
        QVector<int> pasted = Tools::pasteFragment(cp, Tools::copyFragment(cp, {q1, q2}), {50, 0});
        CHECK(pasted.size() == 2 && cp.constraints.size() == 7);
        CHECK(near(cp.find(pasted[0])->p1.x(), 50));
        bool nameless = true;
        for (const Constraint &c : cp.constraints) if (c.id > 4 && !c.name.isEmpty()) nameless = false;
        CHECK(nameless);
        rs = Solver::solve(cp);
        CHECK(rs.ok && rs.conflicting.isEmpty() && near(cp.find(pasted[0])->p1.x(), 50, 1e-6));
    }

    // JSON round trip keeps constraints.
    Sketch t;
    QString err;
    CHECK(t.fromJson(QJsonDocument::fromJson(QJsonDocument(s.toJson()).toJson()).object(), &err));
    CHECK(t.constraints.size() == s.constraints.size());
    r = Solver::solve(t);
    CHECK(r.ok && r.dof == 0);


    {   // groups with edit off: solved on their own first, then held fixed for the rest
        Sketch s;
        const int ga = s.groups[0].id, gb = s.addGroup("B");
        auto lineIn = [&](int grp, QPointF a, QPointF b) { Geo g; g.type = Geo::Line; g.p1 = a; g.p2 = b; g.group = grp; return s.add(g); };
        const int l1 = lineIn(ga, {0, 0}, {10, 1}), l2 = lineIn(gb, {10, 1}, {20, 5});
        s.parameters << Parameter{"len", "12", 12};
        auto add = [&](Constraint::Type t, QVector<Ref> refs, double v = 0, const QString &expr = {}) { Constraint c; c.type = t; c.refs = refs; c.value = v; c.expression = expr; return s.addConstraint(c); };
        add(Constraint::Horizontal, {{l1, Edge}});
        add(Constraint::Lock, {{l1, Start}}, 0); s.constraints.last().value2 = 0;
        add(Constraint::Distance, {{l1, Edge}}, 12, "len");
        s.activeGroup = gb;   // made while editing B: B's constraint (B uses A's edge)
        add(Constraint::Coincident, {{l2, Start}, {l1, End}});
        s.group(ga)->edit = false;
        CHECK(s.isFrozen(l1) && !s.isFrozen(l2) && !s.isEditable(l1) && s.isEditable(l2));
        CHECK(s.constraintFrozen(s.constraints[0]) && !s.constraintFrozen(s.constraints[3]));
        SolveResult r = Solver::solve(s);
        // group A's own constraints still apply (parameters drive it); B follows it
        CHECK(r.ok && near(s.find(l1)->p2.x(), 12) && near(s.find(l1)->p2.y(), 0));
        CHECK(nearP(s.find(l2)->p1, {12, 0}));
        CHECK(r.dof == 2);   // only B's free end: A is not counted
        // B can't move A: a lock on B's start elsewhere conflicts instead of dragging A along
        Sketch t = s;
        { Constraint c; c.type = Constraint::Lock; c.refs = {{l2, Start}}; c.value = 15; c.value2 = 3; t.addConstraint(c); }
        r = Solver::solve(t);
        CHECK(!r.conflicting.isEmpty() || !r.redundant.isEmpty() || !r.ok);
        CHECK(nearP(t.find(l1)->p2, {12, 0}));
        // dragging B's start: A stays
        t = s;
        r = Solver::solve(t, {DragTarget{{l2, End}, {30, 9}}});
        CHECK(r.ok && nearP(t.find(l1)->p2, {12, 0}) && nearP(t.find(l2)->p2, {30, 9}));
        // a parameter change reaches A (solved on its own), and B follows
        s.parameters[0].expression = "15";
        r = Solver::solve(s);
        CHECK(r.ok && near(s.find(l1)->p2.x(), 15) && nearP(s.find(l2)->p1, {15, 0}));
        // file: "edit": false; older files' "locked": true opens with edit off
        Sketch u; QString err;
        CHECK(u.fromJson(s.toJson(), &err) && !u.group(ga)->edit && u.group(gb)->edit);
        QJsonObject o = s.toJson();
        QJsonArray gs = o["groups"].toArray();
        QJsonObject g0 = gs[0].toObject(); g0.remove("edit"); g0["locked"] = true; gs[0] = g0; o["groups"] = gs;
        CHECK(u.fromJson(o, &err) && !u.group(ga)->edit);
        // edit active group only
        s.editActiveOnly = true; s.activeGroup = gb; s.applyEditActiveOnly();
        CHECK(!s.group(ga)->edit && s.group(gb)->edit);
        s.activeGroup = ga; s.applyEditActiveOnly();
        CHECK(s.group(ga)->edit && !s.group(gb)->edit);
        CHECK(u.fromJson(s.toJson(), &err) && u.editActiveOnly);
        // a problem inside a group with edit off doesn't show in the edited group's result
        {
            Sketch w = s;
            w.editActiveOnly = false;
            w.group(ga)->edit = false; w.group(gb)->edit = true;
            Constraint c; c.type = Constraint::Horizontal; c.refs = {{l1, Start}, {l1, End}};   // repeats #1
            const int dup = w.addConstraint(c);
            SolveResult wr = Solver::solve(w);
            CHECK(wr.ok && !wr.redundant.contains(dup) && wr.redundant.isEmpty());
            w.group(ga)->edit = true;
            wr = Solver::solve(w);
            CHECK(!wr.redundant.isEmpty());
        }
        // the other way round: A edited, B (whose constraint ties it to A) off. B's constraint
        // doesn't act on A and isn't counted; B follows A afterwards (FreeCAD: the other sketch recomputes)
        {
            Sketch w = s;
            w.editActiveOnly = false;
            w.group(ga)->edit = true; w.group(gb)->edit = false;
            const Constraint *co = nullptr;
            for (const Constraint &c : w.constraints) if (c.type == Constraint::Coincident) co = &c;
            CHECK(co && w.constraintGroup(*co) == gb && w.constraintFrozen(*co));
            w.parameters[0].expression = "20";
            SolveResult wr = Solver::solve(w);
            CHECK(wr.ok && wr.dof == 0 && near(w.find(l1)->p2.x(), 20) && nearP(w.find(l2)->p1, {20, 0}));
            Sketch u2; QString e2;   // the owner is saved when it isn't the newest element's group
            CHECK(u2.fromJson(w.toJson(), &e2));
            for (const Constraint &c : u2.constraints) if (c.type == Constraint::Coincident) CHECK(u2.constraintGroup(c) == gb);
        }
        // everything editable again: same result as one system
        for (Group &g : s.groups) g.edit = true;
        r = Solver::solve(s);
        CHECK(r.ok && r.dof == 2);
    }

    {   // big shapes drag fast (cursor as an ordinary constraint, sparse step, no diagnosis per move)
        Sketch s;
        QVector<int> ids;
        for (int i = 0; i < 120; ++i) { Geo g; g.type = Geo::Line; g.p1 = {i * 3.0, std::sin(i * 0.2) * 5}; g.p2 = {(i + 1) * 3.0, std::sin((i + 1) * 0.2) * 5}; ids << s.add(g); }
        for (int i = 0; i + 1 < ids.size(); ++i) {
            Constraint c; c.type = Constraint::Coincident; c.refs = {{ids[i], End}, {ids[i + 1], Start}}; s.addConstraint(c);
            Constraint e; e.type = Constraint::Equal; e.refs = {{ids[i], Edge}, {ids[i + 1], Edge}}; s.addConstraint(e);
        }
        SolveResult r = Solver::solve(s);
        CHECK(r.ok && r.redundant.isEmpty());
        Solver::dragTrustClean = true;
        QElapsedTimer tm; tm.start();
        for (int k = 1; k <= 10; ++k) CHECK(Solver::solve(s, {DragTarget{{ids[60], Start}, {180 + k * 0.5, 20 + k * 0.3}}}).ok);
        const qint64 ms = tm.elapsed();
        Solver::dragTrustClean = false;
        CHECK(QLineF(s.find(ids[60])->p1, {185, 23}).length() < 1e-6);
        const double len = QLineF(s.find(ids[0])->p1, s.find(ids[0])->p2).length();
        bool kept = true;
        for (int i = 0; i + 1 < ids.size(); ++i)
            kept = kept && QLineF(s.find(ids[i])->p2, s.find(ids[i + 1])->p1).length() < 1e-6 && std::abs(QLineF(s.find(ids[i + 1])->p1, s.find(ids[i + 1])->p2).length() - len) < 1e-6;
        CHECK(kept);
        CHECK(ms < 2000);   // was seconds per move before (dense SQP)
    }

    {   // .cov is shared with other programs: our files start with "format", others are refused clearly
        Sketch s;
        Geo g; g.type = Geo::Line; g.p2 = {10, 0}; s.add(g);
        const QString path = QDir::temp().filePath("cv_format_test.cov");
        QString e;
        CHECK(s.save(path, &e));
        QFile f(path); f.open(QIODevice::ReadOnly);
        const QByteArray head = f.read(64); f.close();
        CHECK(head.startsWith("{\n    \"format\": \"constraint-vector\",\n    \"version\": 1,"));
        Sketch t; CHECK(t.load(path, &e) && t.geometry.size() == 1);
        QFile o(path); o.open(QIODevice::WriteOnly | QIODevice::Truncate); o.write("        - function foo()\n        1     x = 1\n"); o.close();   // Julia coverage data
        CHECK(!t.load(path, &e) && e.contains("not a Constraint Vector file"));
        QFile j(path); j.open(QIODevice::WriteOnly | QIODevice::Truncate); j.write("{\"a\": 1}"); j.close();
        CHECK(!t.load(path, &e) && e.contains("not a Constraint Vector file"));
        QFile::remove(path);
    }

    {   // the user's three-group sketch (examples/glassessmile): each group alone is fully constrained,
        // and with only the glasses editable, a change there carries over to the lenses and the mouth
        Sketch s; QString e;
        CHECK(s.load(QString(CV_TEST_DIR) + "/../examples/glassessmile/glassessmile.cov", &e));
        for (const Group &g : s.groups) {
            Sketch one = s;
            for (Group &h : one.groups) h.edit = h.id == g.id;
            SolveResult r = Solver::solve(one);
            CHECK(r.ok && r.dof == 0 && r.redundant.isEmpty() && r.conflicting.isEmpty());
        }
        for (Group &h : s.groups) h.edit = h.name == "Sketch";
        for (Constraint &c : s.constraints) if (c.id == 9) c.value = 30;   // the bridge: 20 -> 30 mm, so each lens moves 5 mm out
        SolveResult r = Solver::solve(s);
        CHECK(r.ok && r.dof == 0);
        const Geo *left = s.find(2), *lens = s.find(6), *corner = s.find(9);
        CHECK(left && lens && corner && near(left->center.x(), -35) && nearP(lens->center, left->center) && near(corner->center.x(), -35));
    }

    {   // FreeCAD 1.1 rectangle variants: each solves cleanly with the freedoms FreeCAD leaves
        struct Case { int method; QVector<QPointF> clicks; double radius, thickness; int dof; const char *name; };
        for (const Case &k : {Case{0, {{0, 0}, {40, 25}}, 0, 0, 4, "diagonal"},
                              Case{1, {{20, 10}, {40, 25}}, 0, 0, 4, "centre"},
                              Case{2, {{0, 0}, {30, 10}, {20, 30}}, 0, 0, 5, "three points"},
                              Case{0, {{0, 0}, {40, 25}}, 5, 0, 5, "rounded"},
                              Case{2, {{0, 0}, {30, 10}, {20, 30}}, 4, 0, 6, "rounded, three points"},
                              Case{0, {{0, 0}, {40, 25}}, 0, 3, 5, "frame outside"},
                              Case{0, {{40, 25}, {0, 0}}, 0, -3, 5, "frame inside, drawn backwards"},
                              Case{1, {{20, 10}, {40, 25}}, 6, 2, 6, "rounded frame, centre"},
                              Case{2, {{0, 0}, {30, 10}, {20, 30}}, 0, 2, 6, "frame, three points"}}) {
            Sketch s;
            Tools::RectSpec r;
            CHECK(Tools::rectangleCorners(k.method, k.clicks, r.c));
            r.radius = k.radius; r.thickness = k.thickness; r.aligned = k.method != 2; r.centerPoint = k.method == 1;
            QString e;
            CHECK(!Tools::addRectangleShape(s, r, &e).isEmpty());
            Sketch before = s;
            SolveResult res = Solver::solve(s);
            const bool ok = res.ok && res.redundant.isEmpty() && res.conflicting.isEmpty() && res.dof == k.dof && maxMove(before, s) < 1e-6;
            if (!ok) std::printf("  rectangle %s: ok %d dof %d red %d conf %d move %g\n", k.name, res.ok, res.dof, int(res.redundant.size()), int(res.conflicting.size()), maxMove(before, s));
            CHECK(ok);
        }
    }

    {   // loops of named dimensions and parameters: every member is reported, nothing outside breaks,
        // and fixing one link brings everything back
        Sketch s;
        QVector<int> ln;
        for (int i = 0; i < 6; ++i) { Geo g; g.type = Geo::Line; g.p1 = {0, i * 10.0}; g.p2 = {10, i * 10.0}; ln << s.add(g); }
        auto dim = [&](int line, const QString &name, const QString &expr) {
            Constraint c; c.type = Constraint::Distance; c.refs = {{line, Edge}}; c.value = 10; c.name = name; c.expression = expr;
            return s.addConstraint(c);
        };
        const int a = dim(ln[0], "a", "b"), b = dim(ln[1], "b", "a");                       // 2-loop
        const int c = dim(ln[2], "c", "d + 1 mm"), d = dim(ln[3], "d", "k * 2");             // 3-loop through a parameter
        s.parameters << Parameter{"k", "c / 4", 0};
        const int self = dim(ln[4], "self", "self + 1");                                    // a dimension using itself
        const int out = dim(ln[5], "out", "c + 5 mm");                                         // depends on a loop, not in it
        SolveResult r = Solver::solve(s);
        for (int id : {a, b, c, d, self}) CHECK(r.exprErrors.value(id).contains("circular"));
        CHECK(r.paramErrors.value("k").contains("circular"));
        CHECK(r.exprErrors.contains(out) && !r.exprErrors.value(out).contains("circular"));   // "'c' has an error"
        CHECK(r.ok);   // the geometry still solves with the last good values
        for (int i = 0; i < 6; ++i) CHECK(near(QLineF(s.find(ln[i])->p1, s.find(ln[i])->p2).length(), 10, 1e-9));
        // break the loops: everything evaluates again
        s.findConstraint(b)->expression = "12";
        s.parameters[0].expression = "3";
        s.findConstraint(self)->expression = "7";
        r = Solver::solve(s);
        CHECK(r.ok && r.exprErrors.isEmpty() && r.paramErrors.isEmpty());
        CHECK(near(s.findConstraint(a)->value, 12) && near(s.findConstraint(d)->value, 6) && near(s.findConstraint(c)->value, 7));
        CHECK(near(s.findConstraint(out)->value, 12) && near(s.findConstraint(self)->value, 7));
        // built-in names can't be used: "e" would be read as the constant (that's how this was found)
        QString why;
        CHECK(!s.renameDimension(a, "e", &why) && why.contains("constant") && !s.renameDimension(a, "mm", &why) && why.contains("unit"));
        CHECK(!Expr::isValidName("pi") && !Expr::isValidName("thou") && Expr::isValidName("e2") && Expr::isValidName("Sheet.e"));
        // a long loop (200 parameters, p0 -> p1 -> ... -> p199 -> p0) and a long chain without one
        Sketch big;
        for (int i = 0; i < 200; ++i) big.parameters << Parameter{QString("p%1").arg(i), QString("p%1 + 1").arg((i + 1) % 200), 0};
        r = Solver::solve(big);
        CHECK(r.paramErrors.size() == 200);
        big.parameters[199].expression = "1";
        r = Solver::solve(big);
        CHECK(r.paramErrors.isEmpty() && near(big.parameters[0].value, 200));
        Sketch chain;   // 3000 deep: no stack trouble
        for (int i = 0; i < 3000; ++i) chain.parameters << Parameter{QString("q%1").arg(i), i + 1 < 3000 ? QString("q%1 + 1").arg(i + 1) : QString("0"), 0};
        r = Solver::solve(chain);
        CHECK(r.paramErrors.isEmpty() && near(chain.parameters[0].value, 2999));
    }
    {   // Big sketches (m26 speed work): the faster paths must report what the plain ones do.
        // A zigzag chain of n lines; the first `fixedCount` are fully constrained (start locked,
        // lengths, alternate angles), the rest only joined and sized (free to fold).
        auto chain = [](int n, int fixedCount, Sketch &s, QVector<int> &ids) {
            int prev = 0;
            for (int i = 0; i < n; ++i) {
                Geo g; g.type = Geo::Line; g.p1 = QPointF(i * 10, (i % 2) * 6); g.p2 = QPointF((i + 1) * 10, ((i + 1) % 2) * 6);
                const int id = s.add(g);
                ids << id;
                Constraint c; c.type = Constraint::Distance; c.refs = {Ref{id, Edge}}; c.value = std::hypot(10.0, 6.0); s.addConstraint(c);
                if (prev) { Constraint k; k.type = Constraint::Coincident; k.refs = {Ref{prev, End}, Ref{id, Start}}; s.addConstraint(k); }
                if (i < fixedCount) {   // its direction too
                    Constraint a; a.type = Constraint::Angle; a.refs = {Ref{id, Edge}}; a.value = std::atan2((i % 2 ? -6.0 : 6.0), 10.0); s.addConstraint(a);
                }
                prev = id;
            }
            Constraint l; l.type = Constraint::Lock; l.refs = {Ref{ids[0], Start}}; l.value = 0; l.value2 = 0; s.addConstraint(l);
        };
        for (int n : {100, 300}) {   // 400 unknowns (dense, column pivoting) and 1200 (sparse)
            {   // fully constrained, then one redundant and one conflicting constraint
                Sketch s; QVector<int> ids;
                chain(n, n, s, ids);
                SolveResult r = Solver::solve(s);
                CHECK(r.ok && r.dof == 0 && r.redundant.isEmpty() && r.conflicting.isEmpty() && r.freeGeos.isEmpty());
                Constraint d; d.type = Constraint::Distance; d.refs = {Ref{ids[n / 2], Start}, Ref{ids[n / 2], End}}; d.value = std::hypot(10.0, 6.0);
                const int red = s.addConstraint(d);
                r = Solver::solve(s);
                CHECK(r.redundant.contains(red) || !r.redundant.isEmpty());
                s.findConstraint(red)->value = 5;
                r = Solver::solve(s);
                CHECK(!r.ok && !r.conflicting.isEmpty());
            }
            {   // half free: exactly the second half can move
                Sketch s; QVector<int> ids;
                chain(n, n / 2, s, ids);
                SolveResult r = Solver::solve(s);
                CHECK(r.ok && r.dof == n - n / 2 && r.redundant.isEmpty());
                bool exact = true;
                for (int i = 0; i < n; ++i) if (r.freeGeos.contains(ids[i]) != (i >= n / 2)) exact = false;
                CHECK(exact);
            }
        }
        {   // many independent shapes, solved side by side: the same as one at a time
            Sketch s; QVector<int> ids;
            for (int k = 0; k < 12; ++k) {
                Geo c; c.type = Geo::Circle; c.center = QPointF(k * 20, 0); c.r = 3 + k;
                ids << s.add(c);
                Constraint r; r.type = Constraint::Radius; r.refs = {Ref{ids.last(), Edge}}; r.value = 5; s.addConstraint(r);
                if (k % 2) { Constraint l; l.type = Constraint::Lock; l.refs = {Ref{ids.last(), Mid}}; l.value = k * 20; l.value2 = 1; s.addConstraint(l); }
            }
            Sketch one = s;
            Solver::splitComponents = false;
            SolveResult a = Solver::solve(one);
            Solver::splitComponents = true;
            SolveResult b = Solver::solve(s);
            CHECK(a.ok && b.ok && a.dof == b.dof && b.dof == 12 && a.freeGeos == b.freeGeos);
            bool same = true;
            for (int i = 0; i < s.geometry.size(); ++i) if (!nearP(s.geometry[i].center, one.geometry[i].center) || !near(s.geometry[i].r, one.geometry[i].r)) same = false;
            CHECK(same);
        }
        {   // a drag of a big free chain stays fast (sparse steps) and reaches the cursor
            Sketch s; QVector<int> ids;
            chain(800, 0, s, ids);
            Solver::solve(s);
            Solver::dragTrustClean = true;
            QElapsedTimer t; t.start();
            const QPointF to = s.find(ids[400])->p1 + QPointF(3, 2);
            SolveResult r = Solver::solve(s, {DragTarget{Ref{ids[400], Start}, to}});
            Solver::dragTrustClean = false;
            CHECK(r.ok && nearP(s.find(ids[400])->p1, to, 1e-6));
            CHECK(t.elapsed() < 2000);   // seconds before m26; ~10 ms now
            SolveResult quick = Solver::solve(s, {}, true);   // no check: dof unknown
            CHECK(quick.ok && quick.dof == -1);
        }
    }
    {   // m27: FreeCAD's unit check (its results recorded with FreeCAD 1.1.2: "2 mm + 3", "3 + 2 mm",
        // "min(2 mm; 3)", "hypot(3 mm; 4)", "sum(1 mm; 2)", dimension + plain number are refused;
        // "2 mm * 3", "10 mm / 2 mm", "mod(5 mm; 2)", "sin(30) * 10 mm", "1 in + 1 mm", "10 deg" for a
        // length and comparisons are not)
        Expr::Resolver none = [](const QString &, double *, QString *) { return false; };
        double v; QString e;
        for (const char *bad : {"2 mm + 3", "3 + 2 mm", "2 deg + 1 mm", "min(2 mm; 3)", "hypot(3 mm; 4)", "sum(1 mm; 2)", "30 deg + 1"}) {
            e.clear();
            CHECK(!Expr::evaluate(bad, none, &v, &e) && e.contains("units"));
        }
        for (const char *good : {"2 mm * 3", "2 mm * 3 mm", "10 mm / 2 mm", "mod(5 mm; 2)", "sin(30) * 10 mm", "1 in + 1 mm", "10 deg",
                                 "2 mm > 1 ? 5 : 6", "max(2 mm; 3 mm)", "abs(-3 mm)", "sqrt(16 mm^2) + 1 mm", "atan2(1 mm; 1 mm)", "(2 + 3) mm + 1 cm"})
            CHECK(Expr::evaluate(good, none, &v, &e));
        Expr::Unit u;
        CHECK(Expr::evaluate("sqrt(16 mm^2)", none, &v, &e, {}, &u) && u == (Expr::Unit{1, 0, true}) && near(v, 4));
        CHECK(Expr::evaluate("2 mm ^ 2", none, &v, &e, {}, &u) && u == (Expr::Unit{2, 0, true}) && near(v, 2));   // FreeCAD: 2 mm²
        CHECK(Expr::evaluate("2 cm^2", none, &v, &e) && near(v, 200));
        // in a sketch: a named dimension is a length, a parameter has its formula's unit
        Sketch x;
        const int l1 = x.add(line({0, 0}, {10, 0})), l2 = x.add(line({0, 5}, {10, 5}));
        x.parameters << Parameter{"gap", "2 mm", 0} << Parameter{"n", "3", 0};
        Constraint w = con(Constraint::Distance, {{l1, Edge}}, 10); w.name = "w"; w.expression = "n * 4 mm"; const int wi = x.addConstraint(w);
        Constraint h = con(Constraint::Distance, {{l2, Edge}}, 10); h.expression = "w + gap"; const int hi = x.addConstraint(h);
        SolveResult r = Solver::solve(x);
        CHECK(r.exprErrors.isEmpty() && near(x.findConstraint(hi)->value, 14));
        x.findConstraint(hi)->expression = "w + n";   // length + plain number: FreeCAD refuses it
        r = Solver::solve(x);
        CHECK(r.exprErrors.value(hi).contains("units") && !r.exprErrors.contains(wi));
        CHECK(x.nameUnit("gap") == (Expr::Unit{1, 0, true}) && x.nameUnit("n") == Expr::Unit{} && x.nameUnit("w") == (Expr::Unit{1, 0, true}));
    }
    // FreeCAD 26.3 constraint orientation: a tangent circle and a distance point keep their side of the line
    {
        Sketch o;
        const int l = o.add(line({0, 0}, {20, 0}));
        Geo c; c.type = Geo::Circle; c.center = {5, 3}; c.r = 2;
        const int ci = o.add(c);
        Geo pt; pt.type = Geo::Point; pt.p1 = {12, -5};
        const int pi = o.add(pt);
        o.addConstraint(con(Constraint::Coincident, {{l, Start}, {kHAxis, Start}}));
        o.addConstraint(con(Constraint::Horizontal, {{l, Edge}}));
        o.addConstraint(con(Constraint::Distance, {{l, Edge}}, 20));
        o.addConstraint(con(Constraint::Tangent, {{l, Edge}, {ci, Edge}}));
        o.addConstraint(con(Constraint::Distance, {{pi, Start}, {l, Edge}}, 4));
        CHECK(o.constraints[3].orientation == Constraint::CounterClockwise && o.constraints[4].orientation == Constraint::Clockwise);
        CHECK(Solver::solve(o).ok);
        CHECK(o.find(ci)->center.y() > 0 && o.find(pi)->p1.y() < 0);
        // drag both across the line: they stop at it instead of flipping over (FreeCAD 26.3)
        for (int k = 1; k <= 10; ++k) {
            Solver::solve(o, {DragTarget{Ref{ci, Mid}, QPointF(5, 3 - k)}});
            Solver::solve(o, {DragTarget{Ref{pi, Start}, QPointF(12, -5 + k)}});
        }
        CHECK(o.find(ci)->center.y() > 0 && near(o.find(ci)->center.y(), o.find(ci)->r));
        CHECK(near(o.find(pi)->p1.y(), -4));
        // saved and loaded: kept; an old file without it: read from the geometry
        QString err;
        Sketch back; CHECK(back.fromJson(o.toJson(), &err) && back.constraints[3].orientation == Constraint::CounterClockwise);
        QJsonObject j = o.toJson();
        QJsonArray cs = j["constraints"].toArray();
        for (int i = 0; i < cs.size(); ++i) { QJsonObject x = cs[i].toObject(); x.remove("orientation"); cs[i] = x; }
        j["constraints"] = cs;
        Sketch old; CHECK(old.fromJson(j, &err) && old.constraints[3].orientation == Constraint::CounterClockwise && old.constraints[4].orientation == Constraint::Clockwise);
        // mirrored about the vertical axis the line runs the other way: the copy reads its side again
        Sketch m = o;
        const QVector<int> made = Tools::mirror(m, {l, ci}, Ref{kVAxis, Edge}, &err, false);
        CHECK(!made.isEmpty());
        int copies = 0;
        for (const Constraint &k : m.constraints) if (k.type == Constraint::Tangent && !k.refs.isEmpty() && made.contains(k.refs[0].geo)) { ++copies; CHECK(k.orientation == Constraint::Clockwise); }
        CHECK(copies == 1);
    }

    {   // m38: File > Open Recent (5 files, missing ones dropped) and the last folder used
        QTemporaryDir tmp;
        QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, tmp.filePath("settings"));
        QStringList files;
        for (int i = 0; i < 7; ++i) {
            files << tmp.filePath(QString("s%1.cov").arg(i));
            QFile f(files.last()); f.open(QIODevice::WriteOnly); f.write("{}");
        }
        CHECK(RecentFiles::load().isEmpty());
        for (const QString &f : files) RecentFiles::remember(f);
        QStringList r = RecentFiles::load();
        CHECK(r.size() == 5 && r[0] == files[6] && r[4] == files[2]);    // newest first, five kept
        RecentFiles::remember(files[3]);                                  // opened again: to the top, once
        r = RecentFiles::load();
        CHECK(r.size() == 5 && r[0] == files[3] && r.count(files[3]) == 1 && r[1] == files[6]);
        QFile::remove(files[6]);                                          // a file that is gone is dropped
        r = RecentFiles::load();
        CHECK(r.size() == 4 && !r.contains(files[6]));
        CHECK(QSettings("ConstraintVector", "ConstraintVector").value("files/recent").toStringList() == r);   // and stored so
        CHECK(RecentFiles::lastDir() == QFileInfo(files[3]).absolutePath());
        QDir(tmp.path()).mkdir("other");
        RecentFiles::setLastDir(tmp.filePath("other/x.svg"));            // an import from another folder
        CHECK(RecentFiles::lastDir() == QFileInfo(tmp.filePath("other")).absoluteFilePath());
        RecentFiles::setLastDir(tmp.filePath("gone/x.svg"));             // a folder that isn't there: home
        CHECK(RecentFiles::lastDir() == QDir::homePath());
        CHECK(RecentFiles::added({"/a", "/b"}, "/b") == (QStringList{"/b", "/a"}));
        RecentFiles::clear();
        CHECK(RecentFiles::load().isEmpty());
    }

    {   // m40: update check (GitHub's latest release)
        CHECK(Update::compareVersions("v0.40.0", "0.39.0") > 0);
        CHECK(Update::compareVersions("0.39.0", "0.39") == 0);
        CHECK(Update::compareVersions("0.39.1", "0.40.0") < 0);
        CHECK(Update::compareVersions("1.0.0-rc1", "1.0.0") < 0);
        CHECK(Update::compareVersions("0.10.0", "0.9.0") > 0);   // numbers, not text
        const QByteArray json = R"({"tag_name":"v0.41.0","html_url":"https://github.com/rredford/constraint-vector/releases/tag/v0.41.0",
            "body":"Notes","assets":[{"name":"Constraint_Vector-x86_64.AppImage.zsync","browser_download_url":"https://x/z","size":10},
            {"name":"Constraint_Vector-x86_64.AppImage","browser_download_url":"https://x/a","size":1234}]})";
        Update::Release r; QString err;
        CHECK(Update::parseRelease(json, &r, &err) && r.version == "0.41.0" && r.appImageUrl == "https://x/a" && r.appImageSize == 1234 && r.notes == "Notes");
        CHECK(!Update::parseRelease(R"({"message":"Not Found"})", &r, &err) && err == "Not Found");
        CHECK(!Update::parseRelease("<html>", &r, &err));
        const QDateTime now = QDateTime::currentDateTimeUtc();
        CHECK(Update::dueForCheck(QDateTime(), now) && Update::dueForCheck(now.addSecs(-21 * 3600), now) && !Update::dueForCheck(now.addSecs(-3600), now));
        CHECK(Update::looksLikeAppImage(QByteArray("\x7f" "ELF\x02\x01\x01\x00" "AI\x02", 11)) && !Update::looksLikeAppImage("<html>"));
    }

    std::printf(failures ? "%d FAILURE(S)\n" : "all solver tests passed\n", failures);
    return failures ? 1 : 0;
}
