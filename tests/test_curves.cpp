// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
// Ellipses, arcs of ellipse, B-splines and text: model, solver, curve math, file format.
#include "Curves.h"
#include "FcstdImport.h"
#include "Solver.h"
#include "SketchTools.h"
#include "TextPath.h"
#include <QFile>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonDocument>
#include <QLineF>
#include <cmath>
#include <cstdio>

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)
static bool near(double a, double b, double tol = 1e-6) { return std::abs(a - b) < tol; }
static bool nearP(QPointF a, QPointF b, double tol = 1e-6) { return QLineF(a, b).length() < tol; }
static Constraint con(Constraint::Type t, QVector<Ref> refs, double v = 0) { Constraint c; c.type = t; c.refs = refs; c.value = v; return c; }
static Geo line(QPointF a, QPointF b) { Geo g; g.type = Geo::Line; g.p1 = a; g.p2 = b; return g; }
static Geo ellipse(QPointF c, double a, double b, double rot) { Geo g; g.type = Geo::Ellipse; g.center = c; g.r = a; g.r2 = b; g.rot = rot; return g; }
static Geo spline(QVector<QPointF> poles, int degree = 3)
{
    Geo g; g.type = Geo::BSpline; g.poles = poles; g.degree = degree;
    Curves::normaliseBSpline(g);
    return g;
}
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

int main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    QString err;

    {   // ellipse with FreeCAD-style helpers: solving changes nothing; 5 DOF; dimensions drive it
        Sketch s;
        int e = Tools::addEllipse(s, ellipse({5, 3}, 10, 4, 0.3));
        CHECK(s.geometry.size() == 5 && Tools::ellipseHelpers(s, e).size() == 4);
        Sketch before = s;
        SolveResult r = Solver::solve(s);
        CHECK(r.ok && r.dof == 5 && r.redundant.isEmpty() && maxMove(before, s) < 1e-9);
        const QVector<int> h = Tools::ellipseHelpers(s, e);   // major, minor, focus1, focus2
        s.addConstraint(con(Constraint::Lock, {{e, Mid}}, 1)); s.constraints.last().value2 = 2;
        s.addConstraint(con(Constraint::Distance, {{h[0], Edge}}, 24));
        s.addConstraint(con(Constraint::Distance, {{h[1], Edge}}, 6));
        s.addConstraint(con(Constraint::Angle, {{h[0], Edge}}, 0.5 + M_PI));   // major line runs from +major to -major
        r = Solver::solve(s);
        const Geo *E = s.find(e);
        CHECK(r.ok && r.dof == 0 && r.redundant.isEmpty());
        CHECK(near(E->r, 12) && near(E->r2, 3) && near(std::remainder(E->rot - 0.5, M_PI), 0) && nearP(E->center, {1, 2}));
        CHECK(nearP(s.find(h[2])->p1, E->center + E->focusDistance() * E->majorDir(), 1e-6)
              || nearP(s.find(h[2])->p1, E->center - E->focusDistance() * E->majorDir(), 1e-6));
        // deleting the ellipse removes its helpers
        s.remove(e);
        CHECK(s.geometry.isEmpty());
    }
    {   // point on ellipse, line tangent to ellipse, equal ellipses
        Sketch s;
        int e = s.add(ellipse({0, 0}, 10, 5, 0.2));
        int p = [&] { Geo g; g.type = Geo::Point; g.p1 = {14, 9}; return s.add(g); }();
        int l = s.add(line({-20, 8}, {20, 9}));
        int e2 = s.add(ellipse({30, 0}, 7, 3, 1.0));
        s.addConstraint(con(Constraint::PointOnObject, {{p, Start}, {e, Edge}}));
        s.addConstraint(con(Constraint::Tangent, {{l, Edge}, {e, Edge}}));
        s.addConstraint(con(Constraint::Equal, {{e, Edge}, {e2, Edge}}));
        SolveResult r = Solver::solve(s);
        const Geo *E = s.find(e), *L = s.find(l), *E2 = s.find(e2);
        CHECK(r.ok && r.redundant.isEmpty() && r.invalid.isEmpty());
        CHECK(Curves::distance(*E, s.find(p)->p1) < 1e-7);
        // tangent to the (infinite) line: the ellipse touches it and stays on one side
        QPointF dir = (L->p2 - L->p1) / QLineF(L->p1, L->p2).length();
        double lo = 1e9, hi = -1e9;
        for (int k = 0; k < 20000; ++k) {
            QPointF q = Curves::value(*E, 2 * M_PI * k / 20000) - L->p1;
            double sd = dir.x() * q.y() - dir.y() * q.x();
            lo = std::min(lo, sd); hi = std::max(hi, sd);
        }
        CHECK((std::abs(lo) < 1e-5 && hi > 0) || (std::abs(hi) < 1e-5 && lo < 0));
        CHECK(near(E->r, E2->r) && near(E->r2, E2->r2));
    }
    {   // arc of ellipse: end-to-end tangent with a line, endpoints on the curve
        Sketch s;
        Geo ae = ellipse({0, 0}, 12, 6, 0.0); ae.type = Geo::ArcOfEllipse; ae.a0 = 0.2; ae.a1 = 2.0;
        int a = Tools::addEllipse(s, ae);
        const Geo *A0 = s.find(a);
        CHECK(nearP(A0->point(Start), A0->ellipsePoint(0.2)) && nearP(A0->point(End), A0->ellipsePoint(2.0)));
        int l = s.add(line({20, -10}, {12.5, 2}));
        s.addConstraint(con(Constraint::Tangent, {{l, End}, {a, Start}}));
        SolveResult r = Solver::solve(s);
        const Geo *A = s.find(a), *L = s.find(l);
        CHECK(r.ok && r.redundant.isEmpty() && r.invalid.isEmpty());
        CHECK(nearP(L->p2, A->point(Start), 1e-7));
        QPointF tan = Curves::unitTangent(*A, A->a0), dir = (L->p2 - L->p1) / QLineF(L->p1, L->p2).length();
        CHECK(std::abs(tan.x() * dir.y() - tan.y() * dir.x()) < 1e-6);
    }
    {   // B-spline: clamped ends are the end poles; locks fix it; point on spline; end tangency
        Sketch s;
        int b = s.add(spline({{0, 0}, {5, 10}, {15, 8}, {20, 15}, {28, 5}}));
        const Geo *B = s.find(b);
        CHECK(B->knots.size() == 3 && B->mults.first() == 4 && nearP(B->point(Start), {0, 0}) && nearP(Curves::value(*B, 1.0), {28, 5}));
        SolveResult r = Solver::solve(s);
        CHECK(r.ok && r.dof == 10);
        for (int i = 0; i < 5; ++i) {
            Constraint lk = con(Constraint::Lock, {{b, kPoleBase + i}}, B->poles[i].x());
            lk.value2 = B->poles[i].y();
            s.addConstraint(lk);
        }
        int p = [&] { Geo g; g.type = Geo::Point; g.p1 = {12, 14}; return s.add(g); }();
        int l = s.add(line({-10, -8}, {-1, 1}));
        s.addConstraint(con(Constraint::PointOnObject, {{p, Start}, {b, Edge}}));
        s.addConstraint(con(Constraint::Tangent, {{l, End}, {b, Start}}));
        r = Solver::solve(s);
        B = s.find(b);
        const Geo *L = s.find(l);
        CHECK(r.ok && r.redundant.isEmpty() && r.invalid.isEmpty());
        CHECK(Curves::distance(*B, s.find(p)->p1) < 1e-7);
        CHECK(nearP(L->p2, {0, 0}, 1e-7));
        QPointF tan = Curves::unitTangent(*B, 0), dir = (L->p2 - L->p1) / QLineF(L->p1, L->p2).length();
        CHECK(std::abs(tan.x() * dir.y() - tan.y() * dir.x()) < 1e-6);
        // dragging a pole moves the curve
        Sketch d = s;
        d.constraints.clear();
        CHECK(Solver::solve(d, {DragTarget{Ref{b, kPoleBase + 2}, {16, 12}}}).ok && nearP(d.find(b)->poles[2], {16, 12}, 1e-6));
    }
    {   // curve math: exact Beziers for cubic splines, close ones for conics; periodic closes
        Geo b = spline({{0, 0}, {5, 10}, {15, 8}, {20, 15}, {28, 5}, {35, 12}});
        QVector<QPointF> c = Curves::cubics(b);
        double worst = 0;
        for (int i = 0; i + 3 < c.size(); i += 4) {
            const double ta = b.knots[i / 4], tb = b.knots[i / 4 + 1];
            for (int k = 0; k <= 10; ++k) {
                double u = k / 10.0, v = 1 - u;
                QPointF bz = v * v * v * c[i] + 3 * v * v * u * c[i + 1] + 3 * v * u * u * c[i + 2] + u * u * u * c[i + 3];
                worst = std::max(worst, QLineF(bz, Curves::value(b, ta + (tb - ta) * u)).length());
            }
        }
        CHECK(worst < 1e-9);
        Geo e = ellipse({3, 4}, 20, 7, 0.7);
        c = Curves::cubics(e, 0.001);
        worst = 0;
        for (int i = 0; i + 3 < c.size(); i += 4)
            for (int k = 0; k <= 10; ++k) {
                double u = k / 10.0, v = 1 - u;
                QPointF bz = v * v * v * c[i] + 3 * v * v * u * c[i + 1] + 3 * v * u * u * c[i + 2] + u * u * u * c[i + 3];
                worst = std::max(worst, Curves::distance(e, bz));
            }
        if (worst >= 0.002) std::printf("ellipse bezier worst %g, %d pieces\n", worst, int(c.size() / 4));
        CHECK(worst < 0.002);
        Geo pb; pb.type = Geo::BSpline; pb.periodic = true; pb.degree = 3; pb.poles = {{0, 0}, {10, 0}, {10, 10}, {0, 10}};
        Curves::normaliseBSpline(pb);
        CHECK(nearP(Curves::value(pb, Curves::paramStart(pb)), Curves::value(pb, Curves::paramEnd(pb)), 1e-9));
        CHECK(pb.pointPositions().size() == 4);   // periodic: poles only, no end points
        QVector<QPointF> xs = Curves::intersections(line({-30, 4}, {30, 4}), e);
        CHECK(xs.size() == 2);
        for (QPointF x : xs) CHECK(Curves::distance(e, x) < 1e-9 && near(x.y(), 4, 1e-9));
    }
    {   // file format round trip
        Sketch s;
        int e = Tools::addEllipse(s, ellipse({1, 2}, 9, 4, 0.4));
        Geo ae = ellipse({30, 2}, 8, 5, -0.3); ae.type = Geo::ArcOfEllipse; ae.a0 = -1; ae.a1 = 2;
        int a = s.add(ae);
        int b = s.add(spline({{0, 30}, {10, 40}, {20, 30}, {30, 40}}));
        const int th = s.add(line({0, -20}, {-1, -10}));
        s.find(th)->construction = true;
        Geo t; t.type = Geo::Text; t.text = "Hello"; t.font = "DejaVu Sans"; t.bold = true; t.textHandle = th; t.textHeightMode = false;
        int tx = s.add(t);
        s.updateTexts();
        Constraint lk = con(Constraint::Lock, {{b, kPoleBase + 2}}, 20); lk.value2 = 30; s.addConstraint(lk);
        Sketch r;
        CHECK(r.fromJson(QJsonDocument::fromJson(QJsonDocument(s.toJson()).toJson()).object(), &err));
        CHECK(r.geometry.size() == s.geometry.size() && r.constraints.size() == s.constraints.size());
        CHECK(r.find(e)->type == Geo::Ellipse && near(r.find(e)->r2, 4) && near(r.find(e)->rot, 0.4));
        CHECK(r.find(a)->type == Geo::ArcOfEllipse && near(r.find(a)->a0, -1));
        CHECK(r.find(b)->poles.size() == 4 && r.find(b)->mults == s.find(b)->mults);
        CHECK(r.find(tx)->text == "Hello" && r.find(tx)->bold && r.find(tx)->textHandle == th && !r.find(tx)->textHeightMode && near(r.find(tx)->rot, s.find(tx)->rot));
        CHECK(r.constraints.last().refs[0].pos == kPoleBase + 2);
        int aligned = 0;
        for (const Constraint &c : r.constraints) aligned += c.type == Constraint::InternalAlignment && c.alignment >= 1;
        CHECK(aligned == 4);
    }
    {   // text (FreeCAD 26.3): its bounding box sits on its handle line (height or width), follows it
        Sketch s;
        const int h = s.add(line({10, 5}, {10, 13}));
        s.find(h)->construction = true;
        Geo t; t.type = Geo::Text; t.text = "HELLO"; t.textHandle = h;
        const int id = s.add(t);
        s.updateTexts();
        QRectF b = TextPath::outline(*s.find(id)).boundingRect();
        CHECK(near(b.left(), 10, 1e-6) && near(b.top(), 5, 1e-6) && near(b.height(), 8, 1e-6));   // QRectF top = smallest y
        s.find(id)->textHeightMode = false;   // width: the line runs along the bottom
        s.find(h)->p2 = {40, 5};
        s.updateTexts();
        b = TextPath::outline(*s.find(id)).boundingRect();
        CHECK(near(b.left(), 10, 1e-6) && near(b.top(), 5, 1e-6) && near(b.width(), 30, 1e-6));
        // constraining the line places the text; the text itself has nothing free
        Constraint lk = con(Constraint::Lock, {{h, Start}}, 3); lk.value2 = 4; s.addConstraint(lk);
        s.addConstraint(con(Constraint::Horizontal, {{h, Edge}}));
        s.addConstraint(con(Constraint::Distance, {{h, Edge}}, 20));
        SolveResult r = Solver::solve(s);
        b = TextPath::outline(*s.find(id)).boundingRect();
        CHECK(r.ok && r.dof == 0 && near(b.left(), 3, 1e-6) && near(b.top(), 4, 1e-6) && near(b.width(), 20, 1e-6));
        // deleting the text deletes its line (and the other way round)
        Sketch d = s; d.remove(id); CHECK(!d.find(h));
        d = s; d.remove(h); CHECK(!d.find(id));
        // a text from before m30 (no line) gets one where it is, and keeps its Block
        Sketch old;
        Geo ot; ot.type = Geo::Text; ot.p1 = {10, 5}; ot.text = "Hi"; ot.r = 8; ot.rot = 0.3;
        const int oid = old.add(ot);
        old.addConstraint(con(Constraint::Block, {{oid, Edge}}));
        const QRectF ob = TextPath::outline(*old.find(oid)).boundingRect();
        Sketch loaded; QString e2;
        CHECK(loaded.fromJson(old.toJson(), &e2));
        const Geo *lt = loaded.find(oid);
        CHECK(lt && lt->textHandle && loaded.find(lt->textHandle) && loaded.find(lt->textHandle)->construction);
        const QRectF lb = TextPath::outline(*lt).boundingRect();
        CHECK(near(lb.left(), ob.left(), 1e-6) && near(lb.top(), ob.top(), 1e-6) && near(lb.width(), ob.width(), 1e-6));
        CHECK(loaded.constraints.size() == 1 && loaded.constraints[0].type == Constraint::Block && loaded.constraints[0].refs[0].geo == lt->textHandle);
        CHECK(Solver::solve(loaded).ok && Solver::solve(loaded).dof == 0);
    }

    {   // trim / split ellipses and B-splines
        Sketch s;
        int e = Tools::addEllipse(s, ellipse({0, 0}, 20, 10, 0));
        int l = s.add(line({-30, 0}, {30, 0}));
        CHECK(Tools::trim(s, e, QPointF(0, 10), &err));       // remove the top half
        const Geo *E = s.find(e);
        CHECK(E && E->type == Geo::ArcOfEllipse && nearP(E->point(Start), {-20, 0}, 1e-6) && nearP(E->point(End), {20, 0}, 1e-6));
        SolveResult r = Solver::solve(s);
        CHECK(r.ok && r.redundant.isEmpty() && r.conflicting.isEmpty());
        CHECK(Tools::split(s, e, s.find(e)->ellipsePoint(-M_PI / 2), &err));   // two quarter arcs
        int arcs = 0;
        for (const Geo &g : s.geometry) arcs += g.type == Geo::ArcOfEllipse;
        r = Solver::solve(s);
        CHECK(arcs == 2 && r.ok && r.redundant.isEmpty() && r.conflicting.isEmpty());
        (void)l;
    }
    {
        Sketch s;
        Geo b0 = spline({{0, 0}, {10, 20}, {20, -10}, {30, 15}, {40, 0}});
        int b = s.add(b0);
        CHECK(Tools::split(s, b, Curves::value(b0, 0.4), &err));
        QVector<const Geo *> pieces;
        for (const Geo &g : s.geometry) if (g.type == Geo::BSpline) pieces << &g;
        CHECK(pieces.size() == 2);
        double worst = 0;
        for (const Geo *pc : pieces)
            for (int k = 0; k <= 50; ++k) {
                double u = Curves::paramStart(*pc) + (Curves::paramEnd(*pc) - Curves::paramStart(*pc)) * k / 50;
                worst = std::max(worst, Curves::distance(b0, Curves::value(*pc, u)));
            }
        CHECK(worst < 1e-9);   // exact subdivision
        CHECK(nearP(pieces[0]->point(End), pieces[1]->point(Start), 1e-9));
        Sketch before = s;
        SolveResult r = Solver::solve(s);
        CHECK(r.ok && r.redundant.isEmpty() && maxMove(before, s) < 1e-9);

        Sketch t;   // trim the middle of a spline between two crossing lines
        int b2 = t.add(b0);
        t.add(line({12, -20}, {12, 30}));
        t.add(line({28, -20}, {28, 30}));
        CHECK(Tools::trim(t, b2, Curves::value(b0, 0.5), &err));
        int n = 0;
        worst = 0;
        for (const Geo &g : t.geometry) if (g.type == Geo::BSpline) {
            ++n;
            for (int k = 0; k <= 30; ++k) worst = std::max(worst, Curves::distance(b0, Curves::value(g, Curves::paramStart(g) + (Curves::paramEnd(g) - Curves::paramStart(g)) * k / 30)));
            CHECK(std::abs(g.point(End).x() - 12) < 1e-6 || std::abs(g.point(Start).x() - 28) < 1e-6);
        }
        CHECK(n == 2 && worst < 1e-9);
        r = Solver::solve(t);
        CHECK(r.ok && r.redundant.isEmpty() && r.conflicting.isEmpty());
    }
    {   // mirror an ellipse (with helpers), an arc of ellipse and a B-spline about the vertical axis
        Sketch s;
        int e = Tools::addEllipse(s, ellipse({10, 5}, 8, 3, 0.4));
        Geo ae = ellipse({20, -10}, 6, 4, 0.2); ae.type = Geo::ArcOfEllipse; ae.a0 = 0.3; ae.a1 = 2.2;
        int a = s.add(ae);
        int b = s.add(spline({{5, 20}, {10, 30}, {20, 25}, {25, 35}}));
        QVector<int> all;
        for (const Geo &g : s.geometry) all << g.id;   // helpers selected too: must not be doubled
        QVector<int> m = Tools::mirror(s, all, Ref{kVAxis, Edge}, &err);
        CHECK(m.size() == 3);
        if (m.size() == 3) {
            const Geo *E = s.find(m[0]), *A = s.find(m[1]), *B = s.find(m[2]);
            CHECK(E->type == Geo::Ellipse && nearP(E->center, {-10, 5}) && Tools::ellipseHelpers(s, m[0]).size() == 4);
            CHECK(nearP(E->ellipsePoint(0), QPointF(-s.find(e)->ellipsePoint(0).x(), s.find(e)->ellipsePoint(0).y()), 1e-9));
            QPointF as = s.find(a)->point(Start), ae2 = s.find(a)->point(End);
            CHECK(nearP(A->point(End), {-as.x(), as.y()}, 1e-9) && nearP(A->point(Start), {-ae2.x(), ae2.y()}, 1e-9));
            CHECK(nearP(B->poles[2], {-20, 25}));
        }
        SolveResult r = Solver::solve(s);
        CHECK(r.ok && r.redundant.isEmpty() && r.conflicting.isEmpty());
        (void)b;
    }

    {   // 3-point arc
        Geo a; bool aStart = false;
        const double h = std::sqrt(50.0);
        CHECK(Tools::arc3Points({10, 0}, {0, 10}, {h, h}, &a, &aStart) && aStart && near(a.r, 10) && nearP(a.center, {0, 0}));
        CHECK(Tools::arc3Points({10, 0}, {0, 10}, {-h, -h}, &a, &aStart) && !aStart && nearP(a.arcStart(), {0, 10}) && nearP(a.arcEnd(), {10, 0}));
        CHECK(near(a.a1 - a.a0, 1.5 * M_PI, 1e-9));
        CHECK(!Tools::arc3Points({0, 0}, {10, 0}, {5, 0}, &a, &aStart));   // collinear
    }
    {   // arc slot (both directions): tangent caps, concentric arcs, nothing redundant
        for (double sweep : {1.2, -1.2}) {
            Sketch s;
            QVector<int> ids = Tools::addArcSlot(s, {0, 0}, 20, 0.3, sweep, 3, false);
            CHECK(ids.size() == 4);
            Sketch before = s;
            SolveResult r = Solver::solve(s);
            CHECK(r.ok && r.redundant.isEmpty() && r.conflicting.isEmpty() && maxMove(before, s) < 1e-9);
            CHECK(near(s.find(ids[0])->r, 23) && near(s.find(ids[3])->r, 17) && near(s.find(ids[1])->r, 3) && near(s.find(ids[2])->r, 3));
        }
        Sketch s;   // half width = radius: no inner arc, caps meet at the centre
        QVector<int> ids = Tools::addArcSlot(s, {0, 0}, 10, 0, 1.0, 10, false);
        SolveResult r = Solver::solve(s);
        CHECK(ids.size() == 3 && r.ok && r.redundant.isEmpty());
    }
    {   // chamfer: cut back the same distance along both lines; the arc stays as construction
        Sketch s;
        int a = s.add(line({0, 0}, {20, 0})), b = s.add(line({0, 0}, {10, 15}));
        s.addConstraint(con(Constraint::Coincident, {{a, Start}, {b, Start}}));
        const double size = Tools::chamferSizeForSetback(s, Ref{a, Start}, 4);
        int ch = Tools::chamfer(s, Ref{a, Start}, size, &err);
        CHECK(ch != 0);
        const Geo *C = s.find(ch);
        CHECK(C && C->type == Geo::Line && near(QLineF(QPointF(0, 0), C->p1).length(), 4, 1e-9) && near(QLineF(QPointF(0, 0), C->p2).length(), 4, 1e-9));
        int constructionArcs = 0;
        for (const Geo &g : s.geometry) constructionArcs += g.type == Geo::Arc && g.construction;
        CHECK(constructionArcs == 1);
        Sketch before = s;
        SolveResult r = Solver::solve(s);
        CHECK(r.ok && r.redundant.isEmpty() && maxMove(before, s) < 1e-9);
    }
    {   // offset: closed rectangle outwards (arcs at the corners) and inwards (trimmed corners)
        auto rect = [] {
            Sketch s;
            int l[4] = {s.add(line({0, 0}, {30, 0})), s.add(line({30, 0}, {30, 20})), s.add(line({30, 20}, {0, 20})), s.add(line({0, 20}, {0, 0}))};
            for (int i = 0; i < 4; ++i) s.addConstraint(con(Constraint::Coincident, {{l[i], End}, {l[(i + 1) % 4], Start}}));
            return s;
        };
        Sketch s = rect();
        QVector<int> ids = {1, 2, 3, 4};
        double d = Tools::offsetSide(s, ids, {15, -2});   // below the bottom edge: outside
        CHECK(near(std::abs(d), 2));
        QVector<int> made = Tools::offset(s, ids, d, true, &err);
        int lines = 0, arcs = 0;
        for (int id : made) { lines += s.find(id)->type == Geo::Line; arcs += s.find(id)->type == Geo::Arc; }
        CHECK(lines == 4 && arcs == 4);
        for (int id : made) if (s.find(id)->type == Geo::Arc) CHECK(near(s.find(id)->r, 2));
        Sketch before = s;
        SolveResult r = Solver::solve(s);
        CHECK(r.ok && r.redundant.isEmpty() && r.conflicting.isEmpty() && maxMove(before, s) < 1e-9);
        QRectF box;
        for (int id : made) box = box.isNull() ? Curves::bounds(*s.find(id)) : box.united(Curves::bounds(*s.find(id)));
        CHECK(near(box.left(), -2, 1e-6) && near(box.right(), 32, 1e-6) && near(box.top(), -2, 1e-6) && near(box.bottom(), 22, 1e-6));

        Sketch t = rect();
        made = Tools::offset(t, ids, Tools::offsetSide(t, ids, {15, 3}), false, &err);   // inside
        lines = 0; arcs = 0;
        for (int id : made) { lines += t.find(id)->type == Geo::Line; arcs += t.find(id)->type == Geo::Arc; }
        CHECK(lines == 4 && arcs == 0);
        box = QRectF();
        for (int id : made) box = box.isNull() ? Curves::bounds(*t.find(id)) : box.united(Curves::bounds(*t.find(id)));
        CHECK(near(box.left(), 3, 1e-6) && near(box.right(), 27, 1e-6) && near(box.top(), 3, 1e-6) && near(box.bottom(), 17, 1e-6));
        r = Solver::solve(t);
        CHECK(r.ok && r.redundant.isEmpty());

        Sketch c;   // a circle and an open line + arc chain
        Geo circ; circ.type = Geo::Circle; circ.center = {50, 50}; circ.r = 5;
        int ci = c.add(circ);
        int l1 = c.add(line({0, 0}, {10, 0}));
        Geo arc; arc.type = Geo::Arc; arc.center = {10, 5}; arc.r = 5; arc.a0 = -M_PI / 2; arc.a1 = M_PI / 2;
        int a1 = c.add(arc);
        c.addConstraint(con(Constraint::Tangent, {{l1, End}, {a1, Start}}));
        made = Tools::offset(c, {ci, l1, a1}, 1.0, true, &err);
        CHECK(made.size() == 3);
        r = Solver::solve(c);
        CHECK(r.ok && r.redundant.isEmpty() && r.conflicting.isEmpty());
    }

    {   // FreeCAD 1.1.2 file: ellipse (+ helpers, axis length, point on it, tangent line), arc of
        // ellipse, B-spline with control circles (a line end on pole 0, x of pole 2), periodic spline
        QVector<FcSketch> sk;
        CHECK(readFcstd(QString(CV_TEST_DIR) + "/conics.FCStd", &sk, &err));
        CHECK(sk.size() == 1);
        if (sk.size() == 1) {
            Sketch s;
            QStringList log;
            mergeImported(s, sk[0], &log);
            int ellipses = 0, arcs = 0, splines = 0, circles = 0, aligned = 0;
            const Geo *E = nullptr, *B = nullptr;
            for (const Geo &g : s.geometry) {
                ellipses += g.type == Geo::Ellipse; arcs += g.type == Geo::ArcOfEllipse;
                splines += g.type == Geo::BSpline; circles += g.type == Geo::Circle;
                if (g.type == Geo::Ellipse) E = &g;
                if (g.type == Geo::BSpline && !g.periodic) B = &g;
            }
            for (const Constraint &c : s.constraints) aligned += c.type == Constraint::InternalAlignment;
            CHECK(ellipses == 1 && arcs == 1 && splines == 2 && circles == 0 && aligned == 11);   // 4 ellipse helpers, 4 arc helpers, 3 knot points
            CHECK(E && near(E->r, 11, 1e-6) && near(E->r2, 7.184453, 1e-6));
            CHECK(B && B->poles.size() == 5 && near(B->poles[2].x(), 16, 1e-9) && near(B->poles[1].x(), 4.995755, 1e-6));
            CHECK(sk[0].log.join("\n").contains("weight"));
            Sketch before = s;
            SolveResult r = Solver::solve(s);
            CHECK(r.ok && r.conflicting.isEmpty() && r.redundant.isEmpty() && r.invalid.isEmpty());
            CHECK(maxMove(before, s) < 1e-6);   // FreeCAD's solution satisfies our constraints as they are
            // the line end really sits on pole 0, and pole 2 is held at x = 16
            bool onPole = false, xHeld = false;
            for (const Constraint &c : s.constraints) {
                for (const Ref &rf : c.refs) if (B && rf.geo == B->id && rf.pos == kPoleBase) onPole = true;
                if (c.type == Constraint::DistanceX && B && c.refs.size() == 1 && c.refs[0] == Ref{B->id, kPoleBase + 2}) xHeld = near(c.value, 16);
            }
            CHECK(onPole && xHeld);
            for (const QString &l : log) std::printf("  import note: %s\n", qPrintable(l));
            for (const QString &l : sk[0].log) std::printf("  import note: %s\n", qPrintable(l));
        }
    }


    {   // B-spline through points: same curve as FreeCAD 1.1.2 (OCCT interpolate + increaseDegree(3))
        QFile f(QString(CV_TEST_DIR) + "/interp_ref.json");
        CHECK(f.open(QIODevice::ReadOnly));
        const QJsonArray refs = QJsonDocument::fromJson(f.readAll()).array();
        CHECK(refs.size() >= 10);
        for (const QJsonValue &v : refs) {
            const QJsonObject o = v.toObject();
            QVector<QPointF> pts;
            for (const QJsonValue &p : o["points"].toArray()) pts << QPointF(p.toArray()[0].toDouble(), p.toArray()[1].toDouble());
            Geo g; QVector<int> knotOf;
            const bool ok = Curves::interpolateBSpline(pts, o["periodic"].toBool(), &g, &knotOf);
            CHECK(ok);
            if (!ok) continue;
            const QJsonArray poles = o["poles"].toArray(), knots = o["knots"].toArray(), mults = o["mults"].toArray();
            bool same = g.degree == o["degree"].toInt() && g.poles.size() == poles.size() && g.knots.size() == knots.size();
            for (int i = 0; same && i < poles.size(); ++i)
                same = nearP(g.poles[i], {poles[i].toArray()[0].toDouble(), poles[i].toArray()[1].toDouble()}, 1e-7);
            for (int i = 0; same && i < knots.size(); ++i) same = near(g.knots[i], knots[i].toDouble(), 1e-7) && g.mults[i] == mults[i].toInt();
            if (!same) std::printf("  interpolation differs from FreeCAD: %s\n", qPrintable(o["name"].toString()));
            CHECK(same);
            for (int i = 0; i < pts.size(); ++i)   // passes through every point; knots where FreeCAD has them
                CHECK(Curves::distance(g, pts[i]) < 1e-7 && (knotOf[i] < 0 || nearP(Curves::value(g, g.knots[knotOf[i]]), pts[i], 1e-7)));
        }
    }
    {   // the tool's result: knot points stay on the curve when it is solved and dragged
        for (bool periodic : {false, true}) {
            Sketch s;
            QVector<int> ptIds;
            const int b = Tools::addBSplineThroughPoints(s, {{0, 0}, {10, 8}, {22, 5}, {30, 14}, {12, 20}}, periodic, false, &ptIds);
            CHECK(b && ptIds.size() == 5);
            Sketch before = s;
            SolveResult r = Solver::solve(s);
            CHECK(r.ok && r.redundant.isEmpty() && r.conflicting.isEmpty() && maxMove(before, s) < 1e-7);
            CHECK(r.dof == 2 * s.find(b)->poles.size());   // each knot point: 2 unknowns, 2 equations
            // drag a knot point: the curve follows, the other knots stay on it
            s.addConstraint(con(Constraint::Lock, {{ptIds[2], Start}}, 25)); s.constraints.last().value2 = 0;
            for (int i : {0, 4}) { s.addConstraint(con(Constraint::Lock, {{ptIds[i], Start}}, s.find(ptIds[i])->p1.x())); s.constraints.last().value2 = s.find(ptIds[i])->p1.y(); }
            r = Solver::solve(s);
            CHECK(r.ok && r.conflicting.isEmpty());
            const Geo *B = s.find(b);
            for (int k = 0; k < 5; ++k) {
                const Constraint *al = nullptr;
                for (const Constraint &c : s.constraints) if (c.type == Constraint::InternalAlignment && c.refs[0].geo == ptIds[k]) al = &c;
                CHECK(al && nearP(Curves::value(*B, B->knots[al->alignIndex]), s.find(ptIds[k])->p1, 1e-6));
            }
            CHECK(nearP(s.find(ptIds[2])->p1, {25, 0}, 1e-6));
            // saved and loaded; deleting the spline deletes its knot points
            Sketch t; CHECK(t.fromJson(s.toJson(), &err));
            int knots = 0;
            for (const Constraint &c : t.constraints) if (c.alignment == Constraint::BSplineKnotPoint) ++knots;
            CHECK(knots == 5);
            t.remove(b);
            CHECK(t.geometry.isEmpty());
        }
        {   // split and trim: knot points follow their knots to the pieces, or go with the cut part
            Sketch s;
            QVector<int> ptIds;
            const int b = Tools::addBSplineThroughPoints(s, {{0, 0}, {10, 8}, {22, 5}, {30, 14}, {42, 2}}, false, false, &ptIds);
            const Geo B = *s.find(b);
            CHECK(Tools::split(s, b, Curves::value(B, 30), &err));
            CHECK(s.geometry.size() == 7);
            SolveResult r = Solver::solve(s);
            CHECK(r.ok && r.redundant.isEmpty() && r.conflicting.isEmpty());
            int onKnots = 0;
            for (const Constraint &c : s.constraints)
                if (c.alignment == Constraint::BSplineKnotPoint) {
                    const Geo *piece = s.find(c.refs[1].geo);
                    onKnots += piece && nearP(Curves::value(*piece, piece->knots[c.alignIndex]), s.find(c.refs[0].geo)->p1, 1e-6);
                }
            CHECK(onKnots == 5);
            Sketch t = s;   // trim: a line across the second piece, click its far end
            Geo cut; cut.type = Geo::Line; cut.p1 = {36, -10}; cut.p2 = {36, 30};
            t.add(cut);
            const int second = s.geometry[s.geometry.size() - 1].id;
            CHECK(Tools::trim(t, second, {41.5, 2.5}, &err));
            int knotPts = 0;
            for (const Geo &g : t.geometry) knotPts += g.type == Geo::Point;
            CHECK(knotPts == 4);   // the knot point at (42, 2) went with the trimmed part
            r = Solver::solve(t);
            CHECK(r.ok && r.redundant.isEmpty() && r.conflicting.isEmpty());
        }
        // three points (not periodic): the middle one lies on the curve, not on a knot
        Sketch s;
        QVector<int> ptIds;
        const int b = Tools::addBSplineThroughPoints(s, {{0, 0}, {10, 8}, {22, 5}}, false, false, &ptIds);
        int onObj = 0;
        for (const Constraint &c : s.constraints) if (c.type == Constraint::PointOnObject && c.refs[0].geo == ptIds[1] && c.refs[1].geo == b) ++onObj;
        CHECK(onObj == 1);
        SolveResult r = Solver::solve(s);
        CHECK(r.ok && r.redundant.isEmpty());
    }
    {   // periodic B-splines: opened exactly; split (one open curve), trim (the gap around the click)
        for (bool interp : {false, true}) {
            Geo g;
            if (interp) CHECK(Curves::interpolateBSpline({{0, 0}, {10, 8}, {22, 5}, {30, 14}, {12, 20}}, true, &g));
            else { g.type = Geo::BSpline; g.poles = {{0, 0}, {20, -5}, {30, 10}, {15, 25}, {-5, 15}}; g.degree = 3; g.periodic = true; Curves::normaliseBSpline(g); }
            const double k0 = Curves::paramStart(g), P = Curves::paramEnd(g) - k0;
            for (double t : {k0, k0 + 0.37 * P, k0 + g.knots[2] - g.knots[0]}) {
                const Geo o = Curves::unwrapPeriodic(g, t);
                bool same = !o.periodic && o.degree == g.degree;
                for (int i = 0; same && i <= 40; ++i) {
                    const double u = Curves::paramStart(o) + (Curves::paramEnd(o) - Curves::paramStart(o)) * i / 40.0;
                    double v = u; while (v >= k0 + P) v -= P;
                    same = nearP(Curves::value(o, u), Curves::value(g, v), 1e-7);
                }
                CHECK(same && near(Curves::paramEnd(o) - Curves::paramStart(o), P, 1e-9));
            }
            // split
            Sketch s; QVector<int> ptIds;
            int b;
            if (interp) b = Tools::addBSplineThroughPoints(s, {{0, 0}, {10, 8}, {22, 5}, {30, 14}, {12, 20}}, true, false, &ptIds);
            else b = s.add(g);
            Sketch sp = s;
            CHECK(Tools::split(sp, b, Curves::value(g, k0 + 0.3 * P), &err));
            const Geo *B = sp.find(b);
            CHECK(B && !B->periodic && nearP(B->point(Start), Curves::value(g, k0 + 0.3 * P), 1e-6) && nearP(B->point(Start), B->point(End), 1e-9));
            SolveResult r = Solver::solve(sp);
            CHECK(r.ok && r.redundant.isEmpty() && r.conflicting.isEmpty());
            if (interp) {   // all knot points still on their knots
                int on = 0;
                for (const Constraint &c : sp.constraints) if (c.alignment == Constraint::BSplineKnotPoint) ++on;
                CHECK(on == 5);
            }
            // trim: a line across the curve; click the part on one side
            Sketch tr = s;
            Geo l; l.type = Geo::Line; l.p1 = {15, -20}; l.p2 = {15, 40};
            tr.add(l);
            const QVector<QPointF> xs = Tools::intersections(g, l);
            CHECK(xs.size() == 2);
            QPointF clickPt;   // a point of the curve right of the line
            for (int i = 0; i < 200; ++i) { QPointF q = Curves::value(g, k0 + P * i / 200.0); if (q.x() > 20) { clickPt = q; break; } }
            CHECK(Tools::trim(tr, b, clickPt, &err));
            B = tr.find(b);
            CHECK(B && !B->periodic);
            bool left = true;
            for (int i = 0; i <= 50; ++i) left = left && Curves::value(*B, Curves::paramStart(*B) + (Curves::paramEnd(*B) - Curves::paramStart(*B)) * i / 50.0).x() < 15 + 1e-6;
            CHECK(left);
            CHECK(std::abs(B->point(Start).x() - 15) < 1e-6 && std::abs(B->point(End).x() - 15) < 1e-6);
            r = Solver::solve(tr);
            CHECK(r.ok && r.redundant.isEmpty() && r.conflicting.isEmpty());
        }
    }
    {   // arcs of hyperbola and parabola: FreeCAD 1.1.2 file (helpers, points on them, centre at origin)
        QVector<FcSketch> sk;
        CHECK(readFcstd(QString(CV_TEST_DIR) + "/conics2.FCStd", &sk, &err));
        if (sk.size() == 1) {
            Sketch s; QStringList log;
            mergeImported(s, sk[0], &log);
            const Geo *H = nullptr, *P = nullptr;
            int aligned = 0;
            for (const Geo &g : s.geometry) { if (g.type == Geo::ArcOfHyperbola) H = &g; if (g.type == Geo::ArcOfParabola) P = &g; }
            for (const Constraint &c : s.constraints) aligned += c.type == Constraint::InternalAlignment;
            CHECK(H && P && aligned == 5);
            // FreeCAD's values (tests/freecad_files/make_conics2.py)
            CHECK(H && nearP(H->center, {0, 0}, 1e-9) && near(H->r, 6.871863273674722, 1e-9) && near(H->r2, 3.2339507878013136, 1e-9));
            CHECK(H && nearP(H->point(Start), {29.047027792697467, 2.623669513173952}, 1e-7));
            CHECK(P && nearP(P->point(Start), {15.352017339372498, -25.04390892737886}, 1e-7) && near(P->r, 7.615480552532317, 1e-9));
            Sketch before = s;
            SolveResult r = Solver::solve(s);
            CHECK(r.ok && r.dof == 13 && r.redundant.isEmpty() && r.conflicting.isEmpty() && maxMove(before, s) < 1e-6);
            // helpers follow the curves: drag the hyperbola's focus point, the hyperbola changes with it
            s.constraints.erase(std::remove_if(s.constraints.begin(), s.constraints.end(), [](const Constraint &c) { return c.type == Constraint::PointOnObject; }), s.constraints.end());
            int focusPt = 0, axisLine = 0;
            for (const Constraint &c : s.constraints) {
                if (c.alignment == Constraint::HyperbolaFocus) focusPt = c.refs[0].geo;
                if (c.alignment == Constraint::ParabolaFocalAxis) axisLine = c.refs[0].geo;
            }
            r = Solver::solve(s, {DragTarget{{focusPt, Start}, s.find(focusPt)->p1 + QPointF(2, 1)}});
            CHECK(r.ok);
            Solver::solve(s);
            H = nullptr; P = nullptr;
            for (const Geo &g : s.geometry) { if (g.type == Geo::ArcOfHyperbola) H = &g; if (g.type == Geo::ArcOfParabola) P = &g; }
            CHECK(H && nearP(H->focus(), s.find(focusPt)->p1, 1e-6));
            CHECK(P && nearP(P->center, s.find(axisLine)->p1, 1e-6) && nearP(P->focus(), s.find(axisLine)->p2, 1e-6));
            // save / load
            Sketch u; CHECK(u.fromJson(s.toJson(), &err));
            const Geo *H2 = nullptr;
            for (const Geo &g : u.geometry) if (g.type == Geo::ArcOfHyperbola) H2 = &g;
            CHECK(H2 && nearP(H2->point(End), H->point(End), 1e-9));
            // split and trim keep both pieces on the curve
            Sketch sp = s;
            CHECK(Tools::split(sp, H->id, H->hyperbolaPoint((H->a0 + H->a1) / 2), &err));
            r = Solver::solve(sp);
            CHECK(r.ok && r.conflicting.isEmpty() && r.redundant.isEmpty());
            int hyps = 0; for (const Geo &g : sp.geometry) hyps += g.type == Geo::ArcOfHyperbola;
            CHECK(hyps == 2);
        }
        // the tools' maths: a hyperbola through its clicks
        Sketch s;
        Geo h; h.type = Geo::ArcOfHyperbola; h.center = {1, 2}; h.r = 5; h.r2 = 3; h.rot = 0.3; h.a0 = -0.7; h.a1 = 0.9;
        const int id = Tools::addEllipse(s, h);
        int helpers = 0; for (const Geo &g : s.geometry) helpers += g.id != id;
        CHECK(helpers == 3);
        SolveResult r = Solver::solve(s);
        CHECK(r.ok && r.redundant.isEmpty() && r.dof == 5 + 2);   // centre 2, a, b, angle + 2 ends
        Geo pb; pb.type = Geo::ArcOfParabola; pb.center = {0, 0}; pb.r = 2; pb.rot = 1.0; pb.a0 = -4; pb.a1 = 3;
        Sketch s2; Tools::addEllipse(s2, pb);
        r = Solver::solve(s2);
        CHECK(r.ok && r.redundant.isEmpty() && r.dof == 4 + 2);   // vertex 2, focal length, angle + 2 ends
    }
    {   // m27: a periodic B-spline from 3 control points is cubic, as FreeCAD's (OpenCascade's curve,
        // sampled by FreeCAD 1.1.2: buildFromPolesMultsKnots(poles, [1]*4, [0, 1/3, 2/3, 1], True, 3))
        Geo b; b.type = Geo::BSpline; b.periodic = true; b.degree = 3;
        b.poles = {QPointF(0, 0), QPointF(10, 0), QPointF(5, 8)};
        Curves::normaliseBSpline(b);
        CHECK(b.degree == 3);
        const QPointF fc[] = {{7.5,1.3333333333333335},{7.6953125,2.520833333333334},{7.1875,3.8333333333333335},{6.210937499999999,4.895833333333333},{5.0,5.333333333333334},{3.789062499999999,4.895833333333332},{2.8125,3.8333333333333326},{2.3046875,2.520833333333332},{2.5000000000000004,1.3333333333333335},{3.515625000000001,0.5833333333333333},{5.000000000000002,0.3333333333333334},{6.484375,0.5833333333333334},{7.5,1.3333333333333337}};
        const double t0 = Curves::paramStart(b), t1 = Curves::paramEnd(b);
        bool same = true;
        for (int k = 0; k <= 12; ++k) if (!nearP(Curves::value(b, t0 + (t1 - t0) * k / 12), fc[k], 1e-9)) same = false;
        CHECK(same);
        Sketch s;   // and the solver takes it
        const int id = s.add(b);
        for (int k = 0; k < 3; ++k) { Constraint c; c.type = Constraint::Lock; c.refs = {Ref{id, kPoleBase + k}}; c.value = b.poles[k].x(); c.value2 = b.poles[k].y(); s.addConstraint(c); }
        Geo l; l.type = Geo::Line; l.p1 = {20, 20}; l.p2 = {30, 20};
        const int lid = s.add(l);
        Constraint on; on.type = Constraint::PointOnObject; on.refs = {Ref{lid, Start}, Ref{id, Edge}}; s.addConstraint(on);
        SolveResult r = Solver::solve(s);
        CHECK(r.ok && Curves::distance(*s.find(id), s.find(lid)->p1) < 1e-6);
    }
    {   // m28: FreeCAD's B-spline tools, against FreeCAD 1.1.2 (tests/bspline_ops_ref.json, made by
        // tests/freecad_files/make_bspline_ops_ref.py)
        QFile f(QString(CV_TEST_DIR) + "/bspline_ops_ref.json");
        CHECK(f.open(QIODevice::ReadOnly));
        const QJsonArray refs = QJsonDocument::fromJson(f.readAll()).array();
        auto geoOf = [](const QJsonObject &o) {
            Geo g; g.type = Geo::BSpline; g.degree = o["degree"].toInt(); g.periodic = o["periodic"].toBool();
            for (const auto &p : o["poles"].toArray()) g.poles << QPointF(p.toArray()[0].toDouble(), p.toArray()[1].toDouble());
            for (const auto &w : o["weights"].toArray()) g.weights << w.toDouble();
            for (const auto &k : o["knots"].toArray()) g.knots << k.toDouble();
            for (const auto &m : o["mults"].toArray()) g.mults << m.toInt();
            return g;
        };
        auto same = [](const Geo &a, const Geo &b, double tol = 1e-7) {
            if (a.degree != b.degree || a.periodic != b.periodic || a.poles.size() != b.poles.size() || a.mults != b.mults || a.knots.size() != b.knots.size()) return false;
            for (int i = 0; i < a.knots.size(); ++i) if (std::abs(a.knots[i] - b.knots[i]) > 1e-9) return false;
            for (int i = 0; i < a.poles.size(); ++i) if (QLineF(a.poles[i], b.poles[i]).length() > tol || std::abs(a.weights.value(i, 1) - b.weights.value(i, 1)) > tol) return false;
            return true;
        };
        auto maxDist = [](const Geo &a, const Geo &b) {   // how far a strays from b
            double d = 0;
            for (int k = 0; k <= 400; ++k) {
                const QPointF p = Curves::value(a, Curves::paramStart(a) + (Curves::paramEnd(a) - Curves::paramStart(a)) * k / 400);
                d = std::max(d, Curves::distance(b, p));
            }
            return d;
        };
        int checked = 0;
        for (const auto &v : refs) {
            const QJsonObject c = v.toObject();
            const QString op = c["op"].toString(), name = c["name"].toString();
            const Geo res = geoOf(c["res"].toObject());
            Geo src = c.contains("src") ? geoOf(c["src"].toObject()) : Geo();
            Geo ours; QString why; double err = 0;
            bool ok = true;
            if (op == "increaseDegree") ours = Curves::increaseDegree(src);
            else if (op == "insertKnot") ok = Curves::insertKnot(src, c["u"].toDouble(), 1, &ours, &why);
            else if (op == "increaseMultiplicity") {
                if (src.mults[c["index"].toInt()] >= src.degree) {   // OpenCascade leaves it; FreeCAD's tool refuses
                    CHECK(!Curves::changeMultiplicity(src, c["index"].toInt(), 1, &ours, &err, &why));
                    ++checked;
                    continue;
                }
                ok = Curves::changeMultiplicity(src, c["index"].toInt(), 1, &ours, &err, &why);
            }
            else if (op == "decreaseMultiplicity") ok = Curves::changeMultiplicity(src, c["index"].toInt(), -1, &ours, &err, &why);
            else if (op == "decreaseDegree") {
                ours = Curves::decreaseDegree(src, 1e-7, &err);
                // an approximation both ways: OpenCascade stops at 20 spans (1.1 mm off here); ours keeps
                // halving spans up to 64 and is much closer
                CHECK(ours.degree == 2 && maxDist(ours, src) < 1e-3 && maxDist(ours, src) < maxDist(res, src));
                std::printf("  decrease degree: FreeCAD %d poles off by %.2g mm, ours %d poles off by %.2g mm\n", int(res.poles.size()), maxDist(res, src), int(ours.poles.size()), maxDist(ours, src));
                ++checked;
                continue;
            } else if (op == "join") {
                Sketch sk;
                int ja = 0, jb = 0;
                if (name == "line+arc") {
                    Geo l; l.type = Geo::Line; l.p1 = {0, 0}; l.p2 = {10, 0}; ja = sk.add(l);
                    Geo a; a.type = Geo::Arc; a.center = {10, 5}; a.r = 5; a.a0 = -M_PI / 2; a.a1 = 0.8; jb = sk.add(a);
                } else {
                    ja = sk.add(geoOf(c["a"].toObject())); jb = sk.add(geoOf(c["b"].toObject()));
                    Constraint t; t.type = Constraint::Tangent; t.refs = {Ref{ja, End}, Ref{jb, Start}}; sk.addConstraint(t);
                }
                const int nid = Tools::joinCurves(sk, Ref{ja, End}, Ref{jb, Start}, &why);
                CHECK(nid && sk.geometry.size() == 1);
                if (nid) ours = *sk.find(nid);
            }
            CHECK(ok);
            const bool eq = ok && same(ours, res);
            if (!eq) std::printf("  %s %s: degree %d/%d poles %d/%d off by %g (%s)\n", qPrintable(op), qPrintable(name), ours.degree, res.degree,
                                 int(ours.poles.size()), int(res.poles.size()), ok ? maxDist(ours, res) : -1.0, qPrintable(why));
            CHECK(eq);
            ++checked;
        }
        CHECK(checked == 13);
        // FreeCAD's toNurbs (recorded with FreeCAD 1.1.2)
        struct Conv { const char *name; Geo g; int degree; QVector<int> mults; QVector<double> weights; };
        auto arc = [](QPointF c, double r, double a0, double a1) { Geo g; g.type = Geo::Arc; g.center = c; g.r = r; g.a0 = a0; g.a1 = a1; return g; };
        Geo line; line.type = Geo::Line; line.p1 = {0, 0}; line.p2 = {10, 5};
        Geo circ; circ.type = Geo::Circle; circ.center = {1, 2}; circ.r = 5;
        Geo ell; ell.type = Geo::Ellipse; ell.center = {1, 1}; ell.r = 8; ell.r2 = 3;
        Geo aoe = ell; aoe.type = Geo::ArcOfEllipse; aoe.center = {0, 0}; aoe.a0 = 0.2; aoe.a1 = 2.5;
        Geo hyp; hyp.type = Geo::ArcOfHyperbola; hyp.r = 4; hyp.r2 = 2; hyp.a0 = -1; hyp.a1 = 1.2;
        Geo par; par.type = Geo::ArcOfParabola; par.r = 2; par.a0 = -3; par.a1 = 4;
        const Conv convs[] = {{"line", line, 1, {2, 2}, {1, 1}},
                              {"arc90", arc({0, 0}, 10, 0, M_PI / 2), 2, {3, 3}, {1, 0.7071067811865476, 1}},
                              {"arc200", arc({1, 2}, 5, 0.3, 0.3 + 200 * M_PI / 180), 2, {3, 2, 3}, {1, 0.6427876096865394, 1, 0.6427876096865394, 1}},
                              {"circle", circ, 3, {4, 3, 4}, {3, 1, 1, 3, 1, 1, 3}},
                              {"ellipse", ell, 3, {4, 3, 4}, {3, 1, 1, 3, 1, 1, 3}},
                              {"arcell", aoe, 2, {3, 3}, {1, 0.4084874408841574, 1}},
                              {"archyp", hyp, 2, {3, 3}, {1, 1.6685185538222564, 1}},
                              {"arcpar", par, 2, {3, 3}, {1, 1, 1}}};
        for (const Conv &cv : convs) {
            Geo b;
            CHECK(Curves::toBSpline(cv.g, &b));
            bool w = b.weights.size() == cv.weights.size();
            for (int i = 0; w && i < b.weights.size(); ++i) w = std::abs(b.weights[i] - cv.weights[i]) < 1e-5;
            const double d = maxDist(b, cv.g);
            if (b.degree != cv.degree || b.mults != cv.mults || !w || d > 1e-9) std::printf("  toNurbs %s: degree %d mults %d off %g\n", cv.name, b.degree, int(b.mults.size()), d);
            CHECK(b.degree == cv.degree && b.mults == cv.mults && w && d < 1e-9);
        }
        Geo hb; Curves::toBSpline(hyp, &hb);   // FreeCAD's middle pole
        CHECK(QLineF(hb.poles[1], QPointF(2.409332915725825, 0.12006669004714532)).length() < 1e-9);
    }
    {   // m29: FreeCAD 26.3's Fillet / Chamfer tool (tests/fillet_ref.json, made by
        // tests/freecad_files/make_fillet_ref.py): corner point or two picked curves, preserve corner
        // or not, fillet or chamfer. Same elements (unordered), same constraints, same radius guess.
        // m36: tests/fillet_main_ref.json (make_fillet_main_ref.py, a FreeCAD build with main's
        // 63c1d79e2c, #34581): curves sharing a point only through a chain of coincidences and
        // endpoint-to-endpoint tangencies (26.3 refuses them all).
        QJsonArray cases;
        for (const char *file : {"/fillet_ref.json", "/fillet_main_ref.json"}) {
            QFile f(QString(CV_TEST_DIR) + file);
            CHECK(f.open(QIODevice::ReadOnly));
            const QJsonArray part = QJsonDocument::fromJson(f.readAll()).array();
            CHECK(part.size() >= 14);
            for (const QJsonValue &v : part) cases.append(v);
        }
        CHECK(cases.size() >= 36);
        auto P = [](const QJsonValue &v) { return QPointF(v.toArray()[0].toDouble(), v.toArray()[1].toDouble()); };
        for (const QJsonValue &cv : cases) {
            const QJsonObject c = cv.toObject();
            const QString name = c["name"].toString();
            Sketch sk;
            QVector<int> ids;   // FreeCAD index -> our id (input elements)
            auto C = [&](Constraint::Type t, QVector<Ref> r, double v = 0) { sk.addConstraint(con(t, r, v)); };
            if (name.startsWith("L ")) {
                ids << sk.add(line({0, 0}, {20, 0})) << sk.add(line({20, 0}, {20, 10}));
                C(Constraint::Coincident, {Ref{ids[0], End}, Ref{ids[1], Start}});
                C(Constraint::Horizontal, {Ref{ids[0], Edge}}); C(Constraint::Vertical, {Ref{ids[1], Edge}});
                C(Constraint::Distance, {Ref{ids[0], Edge}}, 20); C(Constraint::Distance, {Ref{ids[1], Edge}}, 10);
                C(Constraint::DistanceX, {Ref{ids[0], End}}, 20);
            } else if (name.startsWith("V ")) {
                ids << sk.add(line({-10, 5}, {5, 5})) << sk.add(line(QPointF(5, 5) + 12 * QPointF(std::cos(2 * M_PI / 3), std::sin(2 * M_PI / 3)), {5, 5}));
                C(Constraint::Coincident, {Ref{ids[0], End}, Ref{ids[1], End}});
            } else if (name.startsWith("line-arc")) {
                Geo a; a.type = Geo::Arc; a.center = {10, 0}; a.r = 10; a.a0 = M_PI / 2; a.a1 = M_PI;
                ids << sk.add(line({-15, 0}, {0, 0})) << sk.add(a);
                C(Constraint::Coincident, {Ref{ids[0], End}, Ref{ids[1], End}});
            } else if (name.startsWith("arc-arc")) {
                Geo a; a.type = Geo::Arc; a.center = {-10, 0}; a.r = 10; a.a0 = -M_PI / 2; a.a1 = 0;
                Geo b2; b2.type = Geo::Arc; b2.center = {0, 8}; b2.r = 8; b2.a0 = M_PI; b2.a1 = 1.5 * M_PI;
                ids << sk.add(a) << sk.add(b2);
                C(Constraint::Coincident, {Ref{ids[0], End}, Ref{ids[1], End}});
            } else if (name.startsWith("line-spline")) {
                Geo b2 = spline({{0, 0}, {4, 8}, {10, 10}, {16, 6}});
                ids << sk.add(line({-15, 0}, {0, 0})) << sk.add(b2);
                C(Constraint::Coincident, {Ref{ids[0], End}, Ref{ids[1], Start}});
            } else if (name.startsWith("crossing")) {
                ids << sk.add(line({0, 0}, {20, 0})) << sk.add(line({10, -5}, {10, 10}));
            } else if (name.startsWith("tangent chain")) {   // 0 -(end-to-end Tangent)- 1 -(Coincident)- 2
                ids << sk.add(line({0, 10}, {10, 10})) << sk.add(line({10, 10}, {20, 10})) << sk.add(line({10, 10}, {10, 20}));
                C(Constraint::Tangent, {Ref{ids[0], End}, Ref{ids[1], Start}});
                C(Constraint::Coincident, {Ref{ids[1], Start}, Ref{ids[2], Start}});
            } else if (name.startsWith("coincident chain")) {   // 0 and 2 meet only through construction line 1
                Geo mid = line({20, 0}, {25, -5}); mid.construction = true;
                ids << sk.add(line({0, 0}, {20, 0})) << sk.add(mid) << sk.add(line({20, 0}, {20, 10}));
                C(Constraint::Coincident, {Ref{ids[0], End}, Ref{ids[1], Start}});
                C(Constraint::Coincident, {Ref{ids[1], Start}, Ref{ids[2], Start}});
            } else if (name.startsWith("split arc")) {   // two arcs end to end tangent, a line from the joint
                Geo a; a.type = Geo::Arc; a.center = {0, 0}; a.r = 10; a.a0 = 0; a.a1 = M_PI / 4;
                Geo b2 = a; b2.a0 = M_PI / 4; b2.a1 = M_PI / 2;
                const QPointF j = 10 * QPointF(std::cos(M_PI / 4), std::sin(M_PI / 4));
                ids << sk.add(a) << sk.add(b2) << sk.add(line(j, j + QPointF(12, 3)));
                C(Constraint::Tangent, {Ref{ids[0], End}, Ref{ids[1], Start}});
                C(Constraint::Coincident, {Ref{ids[1], Start}, Ref{ids[2], Start}});
            }
            const Sketch before = sk;
            Tools::FilletOptions o; o.preserveCorner = c["preserve"].toBool(); o.chamfer = c["chamfer"].toBool();
            const QJsonArray how = c["how"].toArray();
            QString err; int made = 0; double r = -1;
            if (how[0].toString() == "vertex") {
                const Ref corner{ids[how[1].toInt()], how[2].toInt()};
                r = Tools::cornerFilletRadius(sk, corner);
                if (r >= 0) made = Tools::filletCorner(sk, corner, r, o, &err);
            } else {
                const QJsonArray refs = c["refs"].toArray();
                const int g1 = ids[how[1].toInt()], g2 = ids[how[2].toInt()];
                r = Tools::edgesFilletRadius(sk, g1, g2, P(refs[0]), P(refs[1]));
                made = Tools::filletEdges(sk, g1, g2, P(refs[0]), P(refs[1]), r, o, &err);
            }
            const QString tag = name + (o.preserveCorner ? " preserve" : "") + (o.chamfer ? " chamfer" : "");
            const bool fcDid = c["result"].isNull() || (c["result"].isDouble() && c["result"].toInt() == 0);
            if (bool(made) != fcDid) std::printf("  fillet %s: FreeCAD %s, ours %s (%s)\n", qPrintable(tag), fcDid ? "made it" : "refused", made ? "made it" : "refused", qPrintable(err));
            CHECK(bool(made) == fcDid);
            if (!c["radius"].isNull() && r > 0 && !near(r, c["radius"].toDouble(), 1e-9)) { std::printf("  fillet %s: radius %g, FreeCAD %g\n", qPrintable(tag), r, c["radius"].toDouble()); ++failures; }
            if (!made) { CHECK(sk.geometry.size() == before.geometry.size()); continue; }
            // elements: match FreeCAD's to ours by type, construction and points
            const QJsonArray fg = c["geo"].toArray();
            QVector<int> map(fg.size(), 0);
            QSet<int> used;
            // FreeCAD moves a trimmed arc's end by dragging it with the solver, which also turns the arc a
            // little (its other end moves 0.02 mm here); ours trims it exactly (docs/freecad-differences.md)
            // Without preserve corner FreeCAD trims curves other than two lines by dragging their ends with
            // the solver, which bends the rest a little (a line tilts, an arc's far end moves up to 0.3 mm);
            // ours trims exactly. There the elements are matched by order (inputs, then new ones) and
            // only the structure is compared.
            const bool lines = name.startsWith("L ") || name.startsWith("V ") || name.contains(" chain");
            const bool loose = !lines && !o.preserveCorner;
            const double tol = 1e-6;
            if (loose) {
                QVector<int> order = ids;
                for (const Geo &g : sk.geometry) if (!ids.contains(g.id)) order << g.id;
                for (int i = 0; i < fg.size() && i < order.size(); ++i) { map[i] = order[i]; used.insert(order[i]); }
            }
            for (int i = 0; i < fg.size() && !loose; ++i) {
                const QJsonObject e = fg[i].toObject();
                const Geo::Type t = e["t"].toString() == "GeomLineSegment" ? Geo::Line : e["t"].toString() == "GeomBSplineCurve" ? Geo::BSpline : Geo::Arc;
                for (const Geo &g : sk.geometry) {
                    if (used.contains(g.id) || g.type != t || g.construction != e["c"].toBool()) continue;
                    const bool same = t == Geo::Line ? nearP(g.p1, P(e["s"])) && nearP(g.p2, P(e["e"]))
                                    : t == Geo::BSpline ? nearP(g.point(Start), P(e["s"]), tol) && nearP(g.point(End), P(e["e"]), tol)
                                                     : nearP(g.center, P(e["m"]), tol) && near(g.r, e["r"].toDouble(), tol) && nearP(g.arcStart(), P(e["s"]), tol) && nearP(g.arcEnd(), P(e["e"]), tol);
                    if (same) { map[i] = g.id; used.insert(g.id); break; }
                }
                if (!map[i]) std::printf("  fillet %s: FreeCAD element %d (%s) not found\n", qPrintable(tag), i, qPrintable(QJsonDocument(e).toJson(QJsonDocument::Compact)));
                CHECK(map[i]);
            }
            CHECK(int(sk.geometry.size()) == fg.size());
            // constraints, with FreeCAD's element numbers mapped to ours
            const QHash<QString, Constraint::Type> types = {{"Coincident", Constraint::Coincident}, {"Horizontal", Constraint::Horizontal}, {"Vertical", Constraint::Vertical},
                {"Distance", Constraint::Distance}, {"DistanceX", Constraint::DistanceX}, {"Tangent", Constraint::Tangent}, {"Equal", Constraint::Equal}, {"PointOnObject", Constraint::PointOnObject}};
            auto key = [](Constraint::Type t, QVector<Ref> r) {
                if (t == Constraint::Coincident || t == Constraint::Tangent || t == Constraint::Equal) std::sort(r.begin(), r.end(), [](const Ref &a, const Ref &b) { return a.geo != b.geo ? a.geo < b.geo : a.pos < b.pos; });
                QString k = QString::number(int(t));
                for (const Ref &x : r) k += QString(" %1.%2").arg(x.geo).arg(x.pos);
                return k;
            };
            QStringList want, have;
            for (const QJsonValue &v : c["cons"].toArray()) {
                const QJsonArray a = v.toArray();
                QVector<Ref> r{Ref{map.value(a[1].toInt()), a[2].toInt()}};
                if (a[3].toInt() != -2000) r << Ref{map.value(a[3].toInt()), a[4].toInt()};
                want << key(types.value(a[0].toString()), r);
            }
            for (const Constraint &k : sk.constraints) have << key(k.type, k.refs);
            want.sort(); have.sort();
            if (want != have) std::printf("  fillet %s: constraints\n    FreeCAD %s\n    ours    %s\n", qPrintable(tag), qPrintable(want.join(" | ")), qPrintable(have.join(" | ")));
            CHECK(want == have);
            Sketch solved = sk;
            CHECK(Solver::solve(solved).ok);
        }
    }
    if (failures) std::printf("%d FAILURE(S)\n", failures);
    else std::printf("all curve tests passed\n");
    return failures ? 1 : 0;
}
