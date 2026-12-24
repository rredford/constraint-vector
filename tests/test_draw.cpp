// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
// Drawing input, driven by synthetic mouse and key events: on-view parameters (typed values while
// drawing, FreeCAD 1.1.2) and snapping / auto-constraints.
#include "SketchView.h"
#include "DesktopIntegration.h"
#include "DimensionTool.h"
#include "TextPath.h"
#include <QTimer>
#include <QElapsedTimer>
#include <QDialog>
#include <QPlainTextEdit>
#include "Solver.h"
#include "Curves.h"
#include "SketchTools.h"
#include "FcstdImport.h"
#include "ConstraintPanel.h"
#include "GroupPanel.h"
#include "Export.h"
#include <QMimeData>
#include <QDropEvent>
#include <QMenu>
#include <QToolButton>
#include <QToolBar>
#include "ToolbarGroups.h"
#include <QAction>
#include <QCheckBox>
#include <QListWidget>
#include <QSettings>
#include <QTreeWidget>
#include <QStyle>
#include <QStyleOptionViewItem>
#include <QApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QJsonObject>
#include <QEventLoop>
#include <QTemporaryDir>
#include <QDirIterator>
#include <QLabel>
#include <QRadioButton>
#include <cmath>
#include <cstdio>

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { ++failures; std::printf("FAIL %s:%d: %s  ", __FILE__, __LINE__, #cond); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)
static bool near(double a, double b, double tol = 1e-6) { return std::abs(a - b) < tol; }
static bool near(QPointF a, QPointF b, double tol = 1e-6) { return QLineF(a, b).length() < tol; }

struct Rig {
    Sketch sk;
    SketchView *v;
    Rig(int ovpMode = 1, SketchView::SnapSettings snap = {})
    {
        sk.viewCenter = QPointF(0, 0);
        sk.viewZoom = 4;
        v = new SketchView(&sk);
        v->resize(800, 600);
        v->setOnViewParameters(ovpMode);
        v->setSnapSettings(snap);
    }
    ~Rig() { delete v; }
    QPointF px(QPointF w) const { return QPointF(400 + w.x() * 4, 300 - w.y() * 4); }
    void move(QPointF w)
    {
        QMouseEvent e(QEvent::MouseMove, px(w), px(w), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(v, &e);
    }
    void click(QPointF w)
    {
        move(w);
        QMouseEvent p(QEvent::MouseButtonPress, px(w), px(w), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(v, &p);
        QMouseEvent r(QEvent::MouseButtonRelease, px(w), px(w), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(v, &r);
    }
    void key(int k, const QString &text = {}, Qt::KeyboardModifiers m = Qt::NoModifier)
    {
        QKeyEvent so(QEvent::ShortcutOverride, k, m, text);
        QApplication::sendEvent(v, &so);
        QKeyEvent e(QEvent::KeyPress, k, m, text);
        QApplication::sendEvent(v, &e);
    }
    void type(const QString &s)
    {
        for (QChar c : s) {
            int k = c.isDigit() ? Qt::Key_0 + c.digitValue() : c == '.' ? Qt::Key_Period : c == '-' ? Qt::Key_Minus : c == '*' ? Qt::Key_Asterisk : Qt::Key_unknown;
            key(k, QString(c));
        }
    }
    void enter(Qt::KeyboardModifiers m = Qt::NoModifier) { key(Qt::Key_Return, "\r", m); }
    int count(Constraint::Type t) const { int n = 0; for (const Constraint &c : sk.constraints) n += c.type == t; return n; }
    const Constraint *find(Constraint::Type t) const { for (const Constraint &c : sk.constraints) if (c.type == t) return &c; return nullptr; }
    const Geo *last(Geo::Type t) const { const Geo *g = nullptr; for (const Geo &x : sk.geometry) if (x.type == t) g = &x; return g; }
    SolveResult solve() { Sketch c = sk; return Solver::solve(c); }
};

// CV_DRAW_SHOTS=dir: save pictures of the view while drawing (to look at the on-view parameters)
static void shot(SketchView *v, const char *name)
{
    const QByteArray dir = qgetenv("CV_DRAW_SHOTS");
    if (!dir.isEmpty()) v->grab().save(QString::fromUtf8(dir) + "/" + name + ".png");
}

static SketchView::SnapSettings noSnap() { SketchView::SnapSettings s; s.enabled = false; return s; }

int main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);

    {   // line: click a start, type length, Enter, angle, Enter -> line + Distance + Angle
        Rig r(1, noSnap());
        r.v->setTool(SketchView::DrawLine);
        r.click({10, 10});
        r.move({30, 12});
        shot(r.v, "line_live");
        r.type("50"); r.enter();
        r.type("3");
        shot(r.v, "line_typing");
        r.type("0"); r.enter();
        shot(r.v, "line_done");
        const Geo *l = r.last(Geo::Line);
        CHECK(l, "no line");
        if (l) {
            CHECK(near(l->p1, {10, 10}), "start %g %g", l->p1.x(), l->p1.y());
            CHECK(near(QLineF(l->p1, l->p2).length(), 50), "length %g", QLineF(l->p1, l->p2).length());
            CHECK(near(std::atan2(l->p2.y() - l->p1.y(), l->p2.x() - l->p1.x()), M_PI / 6), "angle");
        }
        CHECK(r.count(Constraint::Distance) == 1 && near(r.find(Constraint::Distance)->value, 50), "distance");
        CHECK(r.count(Constraint::Angle) == 1 && near(r.find(Constraint::Angle)->value, M_PI / 6), "angle constraint");
        CHECK(r.solve().dof == 2, "dof %d (start point free)", r.solve().dof);
    }
    {   // typed angle 0 -> Horizontal (FreeCAD ConstraintLineByAngle); only the angle typed, length by mouse
        Rig r(1, noSnap());
        r.v->setTool(SketchView::DrawLine);
        r.click({0, 5});
        r.move({20, 9});
        r.key(Qt::Key_Tab, "\t");          // move to the angle box without locking the length
        r.type("0"); r.enter();
        r.click({20, 9});                  // the click lands on the typed direction
        const Geo *l = r.last(Geo::Line);
        CHECK(l && near(l->p2, {20, 5}), "projected end %g %g", l ? l->p2.x() : 0, l ? l->p2.y() : 0);
        CHECK(r.count(Constraint::Horizontal) == 1 && r.count(Constraint::Angle) == 0 && r.count(Constraint::Distance) == 0, "horizontal only");
    }
    {   // circle centred on the origin (snap) with a typed radius: fully constrained
        SketchView::SnapSettings s; s.grid = false;
        Rig r(1, s);
        r.v->setTool(SketchView::DrawCircle);
        r.click({0.3, -0.2});              // within the snap radius of the origin
        r.move({8, 3});
        r.type("12.5"); r.enter();
        const Geo *c = r.last(Geo::Circle);
        CHECK(c && near(c->center, {0, 0}) && near(c->r, 12.5), "circle");
        CHECK(r.count(Constraint::Coincident) == 1 && r.count(Constraint::Radius) == 1, "coincident + radius");
        CHECK(r.solve().fullyConstrained(), "fully constrained");
    }
    {   // rectangle: width, height
        Rig r(1, noSnap());
        r.v->setTool(SketchView::DrawRect);
        r.click({5, 5});
        r.move({-10, 20});                 // up-left: the typed sizes keep that direction
        r.type("20"); r.enter();
        shot(r.v, "rect_width_locked");
        r.type("8"); r.enter();
        QRectF box;
        for (const Geo &g : r.sk.geometry) box = box.united(QRectF(g.p1, g.p2).normalized());
        CHECK(near(box.left(), -15) && near(box.right(), 5) && near(box.top(), 5) && near(box.bottom(), 13), "rect %g %g %g %g", box.left(), box.right(), box.top(), box.bottom());
        CHECK(r.count(Constraint::Distance) == 2, "two sizes (%d)", r.count(Constraint::Distance));
        CHECK(r.solve().dof == 2, "only the position is free (%d)", r.solve().dof);
    }
    {   // arc: radius, start angle, sweep
        Rig r(1, noSnap());
        r.v->setTool(SketchView::DrawArc);
        r.click({20, 20});
        r.move({30, 21});
        r.type("10"); r.enter();
        r.type("0"); r.enter();
        r.move({20, 30});                  // counter-clockwise from the start
        shot(r.v, "arc_sweep");
        r.type("90"); r.enter();
        const Geo *a = r.last(Geo::Arc);
        CHECK(a && near(a->r, 10) && near(std::remainder(a->a0, 2 * M_PI), 0) && near(a->a1 - a->a0, M_PI / 2), "arc %g %g %g", a ? a->r : 0, a ? a->a0 : 0, a ? a->a1 : 0);
        CHECK(r.count(Constraint::Radius) == 1 && r.count(Constraint::Angle) == 1, "radius + sweep");
        const Constraint *ang = r.find(Constraint::Angle);
        CHECK(ang && near(ang->value, M_PI / 2), "sweep value");
        CHECK(r.solve().dof == 3, "centre + start angle free (%d)", r.solve().dof);
    }
    {   // positional values (mode 2): a point by X, Y
        Rig r(2, noSnap());
        r.v->setTool(SketchView::DrawPoint);
        r.move({1, 1});
        shot(r.v, "point_xy");
        r.type("3"); r.enter();
        r.type("-4.5"); r.enter();
        const Geo *p = r.last(Geo::Point);
        CHECK(p && near(p->p1, {3, -4.5}), "point %g %g", p ? p->p1.x() : 0, p ? p->p1.y() : 0);
        CHECK(r.count(Constraint::DistanceX) == 1 && r.count(Constraint::DistanceY) == 1, "x/y");
        CHECK(r.solve().fullyConstrained(), "point fixed");
    }
    {   // X = 0 and Y = 0 typed: coincident with the origin; X = 0 only: on the V axis
        Rig r(2, noSnap());
        r.v->setTool(SketchView::DrawPoint);
        r.move({1, 1});
        r.type("0"); r.enter(); r.type("0"); r.enter();
        CHECK(r.count(Constraint::Coincident) == 1, "origin");
        r.move({1, 1});
        r.type("0"); r.enter(); r.type("7"); r.enter();
        CHECK(r.count(Constraint::PointOnObject) == 1 && r.count(Constraint::DistanceY) == 1, "on V axis + y");
    }
    {   // Ctrl+Enter accepts all values of the step as they are; Backspace edits
        Rig r(1, noSnap());
        r.v->setTool(SketchView::DrawLine);
        r.click({5, 5.5});
        r.move({15, 15.5});
        r.type("159"); r.key(Qt::Key_Backspace); r.key(Qt::Key_Backspace);   // "1"
        r.type("5");                                                           // "15"
        r.enter(Qt::ControlModifier);
        const Geo *l = r.last(Geo::Line);
        CHECK(l && near(QLineF(l->p1, l->p2).length(), 15) && near(std::atan2(l->p2.y() - l->p1.y(), l->p2.x() - l->p1.x()), M_PI / 4), "ctrl+enter");
        CHECK(r.count(Constraint::Distance) == 1 && r.count(Constraint::Angle) == 1, "both constrained");
    }
    {   // polyline: typed segments chain on
        Rig r(1, noSnap());
        r.v->setTool(SketchView::DrawPolyline);
        r.click({0, 2});
        r.move({5, 2.2});
        r.type("10"); r.enter(); r.type("0"); r.enter();
        r.move({10, 8});
        r.type("6"); r.enter(); r.type("90"); r.enter();
        int lines = 0; for (const Geo &g : r.sk.geometry) lines += g.type == Geo::Line;
        CHECK(lines == 2, "two segments (%d)", lines);
        const Geo *l = r.last(Geo::Line);
        CHECK(l && near(l->p1, {10, 2}) && near(l->p2, {10, 8}), "second segment");
        CHECK(r.count(Constraint::Horizontal) == 1 && r.count(Constraint::Vertical) == 1 && r.count(Constraint::Coincident) == 1, "H, V, joined");
    }
    {   // ellipse: major radius + angle, minor radius
        Rig r(1, noSnap());
        r.v->setTool(SketchView::DrawEllipse);
        r.click({-20, -20});
        r.move({-10, -18});
        r.type("15"); r.enter(); r.type("30"); r.enter();
        r.move({-20, -14});
        r.type("6"); r.enter();
        const Geo *e = r.last(Geo::Ellipse);
        CHECK(e && near(e->r, 15) && near(e->r2, 6) && near(std::remainder(e->rot - M_PI / 6, M_PI), 0), "ellipse %g %g %g", e ? e->r : 0, e ? e->r2 : 0, e ? e->rot : 0);
        CHECK(r.count(Constraint::Distance) == 2 && r.count(Constraint::Angle) == 1, "ellipse sizes + angle");
        CHECK(r.solve().dof == 2, "only the centre free (%d)", r.solve().dof);
    }
    {   // slot: length, angle, radius
        Rig r(1, noSnap());
        r.v->setTool(SketchView::DrawSlot);
        r.click({0, -30});
        r.move({10, -29});
        r.type("25"); r.enter(); r.type("0"); r.enter();
        r.move({12, -26});
        r.type("4"); r.enter();
        int arcs = 0; for (const Geo &g : r.sk.geometry) arcs += g.type == Geo::Arc;
        CHECK(arcs == 2, "slot made");
        CHECK(r.solve().dof == 2, "only the position free (%d)", r.solve().dof);
        CHECK(r.solve().redundant.isEmpty() && r.solve().conflicting.isEmpty(), "clean");
    }
    {   // polygon: radius and angle typed; radius becomes a constraint (FreeCAD adds none for the angle)
        Rig r(1, noSnap());
        r.v->setTool(SketchView::DrawPolygon);
        r.click({30, 30});
        r.move({40, 31});
        r.type("10"); r.enter(); r.type("0"); r.enter();
        CHECK(r.count(Constraint::Radius) == 1, "polygon radius");
        CHECK(r.solve().redundant.isEmpty() && r.solve().conflicting.isEmpty(), "clean");
    }
    {   // a typed value that would be redundant is dropped: horizontal line whose start and end
        // snap... here: a line from the origin typed 0 deg, then a second constraint path
        Rig r(1, SketchView::SnapSettings{});
        r.v->setTool(SketchView::DrawLine);
        r.click({0.2, 0.1});               // origin
        r.move({10, 0.05});                // near the H axis
        r.key(Qt::Key_Tab, "\t");
        r.type("0"); r.enter();
        r.click({10, 0});                  // end snaps to the H axis: point-on-object; typed 0 deg would be redundant
        CHECK(r.solve().redundant.isEmpty() && r.solve().conflicting.isEmpty(), "no redundancy left");
        CHECK(r.count(Constraint::PointOnObject) == 1, "end on axis");
    }

    {   // arc slot: centre-line radius + start angle, sweep, end radius
        Rig r(1, noSnap());
        r.v->setTool(SketchView::DrawArcSlot);
        r.click({-30, 30});
        r.move({-20, 31});
        r.type("12"); r.enter(); r.type("0"); r.enter();
        r.move({-30, 42});
        r.type("120"); r.enter();
        r.move({-30, 47});
        r.type("2"); r.enter();
        int arcs = 0; for (const Geo &g : r.sk.geometry) arcs += g.type == Geo::Arc;
        CHECK(arcs == 4, "arc slot made (%d arcs)", arcs);
        const SolveResult res = r.solve();
        CHECK(res.redundant.isEmpty() && res.conflicting.isEmpty(), "clean");
        CHECK(res.dof == 3, "centre + start angle free (%d)", res.dof);
        CHECK(r.count(Constraint::Angle) == 1 && r.count(Constraint::Radius) >= 1, "sweep + cap radius");
    }
    {   // B-spline: Enter still finishes it (its point values are positional, hidden by default)
        Rig r(1, noSnap());
        r.v->setTool(SketchView::DrawBSpline);
        r.click({0, -40}); r.click({10, -35}); r.click({20, -45});
        r.enter();
        CHECK(r.last(Geo::BSpline) && r.last(Geo::BSpline)->poles.size() == 3, "B-spline finished by Enter");
    }
    {   // B-spline through points (FreeCAD "from knots"): knot points, snapped ends on the curve's ends
        Rig r(1, SketchView::SnapSettings{});
        Geo l; l.type = Geo::Line; l.p1 = {-30, -60}; l.p2 = {0, -60};
        const int lid = r.sk.add(l);
        r.v->setTool(SketchView::DrawBSplineInterp);
        r.click({0, -60}); r.click({10, -52}); r.click({22, -55}); r.click({30, -46});
        r.enter();
        const Geo *b = r.last(Geo::BSpline);
        CHECK(b && b->poles.size() == 6 && !b->periodic, "spline through 4 points");
        int knots = 0, endOnLine = 0;
        for (const Constraint &c : r.sk.constraints) {
            knots += c.alignment == Constraint::BSplineKnotPoint;
            endOnLine += c.type == Constraint::Coincident && b && c.refs.contains(Ref{b->id, Start}) && c.refs.contains(Ref{lid, End});
        }
        CHECK(knots == 4 && endOnLine == 1, "knot points %d, start joined to the line %d", knots, endOnLine);
        SolveResult res = r.solve();
        CHECK(res.ok && res.redundant.isEmpty() && res.conflicting.isEmpty(), "clean");
        r.v->setTool(SketchView::DrawBSplineInterpPeriodic);
        r.click({50, -50}); r.click({60, -40});
        r.enter();   // two points: not enough for a closed curve
        CHECK(r.last(Geo::BSpline) == b, "periodic needs 3 points");
        r.click({70, -55});
        r.enter();
        CHECK(r.last(Geo::BSpline) && r.last(Geo::BSpline)->periodic && r.last(Geo::BSpline)->poles.size() == 4, "periodic through 3 points");
        r.v->setTool(SketchView::DrawBSplinePeriodic);
        r.click({50, 0}); r.click({60, 10}); r.click({70, 0}); r.click({60, -10});
        r.enter();
        CHECK(r.last(Geo::BSpline) && r.last(Geo::BSpline)->periodic && r.last(Geo::BSpline)->poles.size() == 4, "periodic control points");
        shot(r.v, "bspline_interp");
    }
    {   // arc of hyperbola (centre, vertex, start on the curve, end) and parabola (focus, vertex, start, end)
        Rig r(1, SketchView::SnapSettings{});
        r.v->setTool(SketchView::DrawArcHyperbola);
        r.click({0, 0}); r.click({10, 0}); r.click({20, 8}); r.click({15, -6});
        const Geo *h = r.last(Geo::ArcOfHyperbola);
        CHECK(h && near(h->r, 10, 1e-9) && h->a0 < h->a1, "hyperbola made");
        if (h) {
            CHECK(QLineF(h->point(End), {20, 8}).length() < 1e-6, "ends at the 3rd click (CW: start/end swapped)");
            const double u1 = std::atanh(-6 * 10 / (15 * h->r2));   // FreeCAD: tanh(u) = y a / (x b) for the 4th click
            CHECK(QLineF(h->point(Start), {10 * std::cosh(u1), h->r2 * std::sinh(u1)}).length() < 1e-6, "start from the 4th click");
        }
        r.v->setTool(SketchView::DrawArcParabola);
        r.click({0, -20}); r.click({0, -30}); r.click({-12, -20}); r.click({10, -20});
        const Geo *pb = r.last(Geo::ArcOfParabola);
        CHECK(pb && near(pb->r, 10, 1e-9) && QLineF(pb->center, {0, -30}).length() < 1e-9, "parabola made");
        if (pb) CHECK(std::abs(pb->point(Start).x() - 10) < 1e-6 || std::abs(pb->point(End).x() - 10) < 1e-6, "parabola through the clicks' offsets");
        int helpers = 0;
        for (const Constraint &c : r.sk.constraints) helpers += c.type == Constraint::InternalAlignment;
        CHECK(helpers == 5, "helpers");
        SolveResult res = r.solve();
        CHECK(res.ok && res.redundant.isEmpty() && res.conflicting.isEmpty(), "clean");
        shot(r.v, "hyperbola_parabola");
    }
    {   // constraint list filter (FreeCAD's): types, named, associated; "display only filtered" sets visibility
        QSettings("ConstraintVector", "ConstraintVector").remove("constraintFilter");
        Sketch s;
        Geo a; a.type = Geo::Line; a.p2 = {10, 0}; const int la = s.add(a);
        Geo b; b.type = Geo::Line; b.p1 = {10, 0}; b.p2 = {10, 8}; const int lb = s.add(b);
        auto add = [&](Constraint::Type t, QVector<Ref> refs, double v = 0, QString name = {}) { Constraint c; c.type = t; c.refs = refs; c.value = v; c.name = name; return s.addConstraint(c); };
        const int co = add(Constraint::Coincident, {{la, End}, {lb, Start}});
        const int ho = add(Constraint::Horizontal, {{la, Edge}});
        const int di = add(Constraint::Distance, {{la, Edge}}, 10, "width");
        const int ve = add(Constraint::Vertical, {{lb, Edge}});
        SolveResult res = Solver::solve(s);
        ConstraintPanel panel;
        QSet<int> visibleSent; int sent = 0;
        QObject::connect(&panel, &ConstraintPanel::setVisible, [&](const QSet<int> &v) { visibleSent = v; ++sent; });
        panel.refresh(s, res);
        auto *tree = panel.findChild<QTreeWidget *>();
        auto *list = panel.findChild<QListWidget *>();
        QCheckBox *on = nullptr;
        for (auto *cb : panel.findChildren<QCheckBox *>()) if (cb->text() == "Filter") on = cb;
        auto listed = [&] { QSet<int> ids; for (int i = 0; i < tree->topLevelItemCount(); ++i) if (!tree->topLevelItem(i)->isHidden()) ids << tree->topLevelItem(i)->data(0, Qt::UserRole).toInt(); return ids; };
        auto item = [&](const QString &label) { for (int i = 0; i < list->count(); ++i) if (list->item(i)->text().trimmed() == label) return list->item(i); return (QListWidgetItem *)nullptr; };
        CHECK(tree && list && on && listed().size() == 4, "all listed");
        on->setChecked(true);
        CHECK(listed().size() == 4, "filter on, all types ticked");
        item("Geometric")->setCheckState(Qt::Unchecked);   // unticks every geometric type
        CHECK(listed() == QSet<int>{di}, "datums only");
        CHECK(item("All")->checkState() == Qt::PartiallyChecked && item("Coincident")->checkState() == Qt::Unchecked, "group ticks follow");
        item("Datums")->setCheckState(Qt::Unchecked);
        item("Named")->setCheckState(Qt::Checked);
        CHECK(listed() == QSet<int>{di}, "named");
        item("All")->setCheckState(Qt::Checked);
        item("Associated with selected elements")->setCheckState(Qt::Checked);
        panel.setSelectedGeometry({lb});
        CHECK(listed() == (QSet<int>{co, ve}), "associated with the selected line");
        // display only filtered: the sketch's visibility follows
        QAction *track = nullptr;
        for (auto *a2 : panel.findChildren<QAction *>()) if (a2->text() == "Display only filtered constraints") track = a2;
        CHECK(track, "setting exists");
        track->setChecked(true);
        QCoreApplication::processEvents();
        CHECK(sent >= 1 && visibleSent == (QSet<int>{co, ve}), "visibility follows the filter");
        for (Constraint &c : s.constraints) c.visible = visibleSent.contains(c.id);
        track->setChecked(false);
        panel.refresh(s, res);
        QCoreApplication::processEvents();
        CHECK(visibleSent.size() == 4, "all visible again when it's off");
        (void)ho;
        QSettings("ConstraintVector", "ConstraintVector").remove("constraintFilter");
    }
    {   // tangency auto-constraint (FreeCAD seekTangentAutoConstraint): a line drawn touching a circle
        Rig r(1, SketchView::SnapSettings{});
        Geo c; c.type = Geo::Circle; c.center = {0, 0}; c.r = 10; const int cid = r.sk.add(c);
        r.v->setTool(SketchView::DrawLine);
        const double k = 10 * std::sqrt(2.0) + 0.03;   // a hair off the exact tangent
        r.click({k, 0}); r.click({0, k});
        CHECK(r.count(Constraint::Tangent) == 1, "tangent suggested");
        const Geo *l = r.last(Geo::Line);
        SolveResult res = r.solve();
        if (l) {
            const QPointF d = l->p2 - l->p1, w = c.center - l->p1;
            const double dist = std::abs(d.x() * w.y() - d.y() * w.x()) / std::hypot(d.x(), d.y());
            CHECK(res.ok && std::abs(dist - r.sk.find(cid)->r) < 1e-6, "touches after solving");
        }
        r.click({30, 0}); r.click({30, 25});   // well away from the circle: none
        CHECK(r.count(Constraint::Tangent) == 1, "no tangent when not touching");
    }
    {   // fixed grid spacing: snap to grid uses it
        SketchView::SnapSettings sn; sn.grid = true; sn.objects = false;
        Rig r(1, sn);
        SketchView::GridSettings g; g.automatic = false; g.size = 3;
        r.v->setGridSettings(g);
        r.v->setTool(SketchView::DrawPoint);
        r.click({8.6, 5.9});
        const Geo *p = r.last(Geo::Point);
        CHECK(p && QLineF(p->p1, {9, 6}).length() < 1e-9, "snapped to the 3 mm grid");
        g.show = false; r.v->setGridSettings(g);
        shot(r.v, "grid_hidden");
    }
    {   // construction methods (FreeCAD 1.1): rectangle variants, circle by 3 rim points, line by width/height; M cycles
        Rig r(1, SketchView::SnapSettings{});
        r.v->setTool(SketchView::DrawRect);
        CHECK(r.v->toolMethods().size() == 4 && r.v->toolMethod() == 0, "rectangle methods");
        r.key(Qt::Key_M, "m");
        CHECK(r.v->toolMethod() == 1, "M: centre and corner");
        r.click({5, 5}); r.click({25, 15});
        int lines = 0, pts = 0;
        for (const Geo &g : r.sk.geometry) { lines += g.type == Geo::Line; pts += g.type == Geo::Point; }
        CHECK(lines == 4 && pts == 1 && r.count(Constraint::Symmetric) == 1, "centred rectangle with its centre point");
        SolveResult res = r.solve();
        CHECK(res.ok && res.redundant.isEmpty() && res.dof == 4, "centred: 4 freedoms");
        // rounded + frame, diagonal
        r.v->setToolMethod(0);
        r.v->setRectOptions(true, true);
        r.click({40, 5}); r.click({80, 35});
        r.click({42, 8});    // radius: distance to the nearest corner
        r.click({85, 20});   // thickness: 5 outside
        int arcs = 0; for (const Geo &g : r.sk.geometry) arcs += g.type == Geo::Arc;
        CHECK(arcs == 8 && r.count(Constraint::Equal) == 3, "rounded frame: 8 arcs, outer ones equal");
        res = r.solve();
        CHECK(res.ok && res.redundant.isEmpty() && res.conflicting.isEmpty() && res.dof == 4 + 6, "rounded frame: 6 more freedoms");
        // three corners, rotated
        r.v->setRectOptions(false, false);
        r.v->setToolMethod(2);
        r.click({5, 50}); r.click({25, 60}); r.click({15, 80});
        CHECK(r.count(Constraint::Perpendicular) == 1 && r.count(Constraint::Parallel) == 2, "rotated rectangle: parallel / perpendicular");
        res = r.solve();
        CHECK(res.ok && res.redundant.isEmpty() && res.dof == 10 + 5, "rotated: 5 freedoms");
        // circle by 3 rim points
        r.v->setTool(SketchView::DrawCircle);
        r.v->setToolMethod(1);
        r.click({100, 5}); r.click({110, 15}); r.click({120, 5});
        const Geo *c = r.last(Geo::Circle);
        CHECK(c && QLineF(c->center, {110, 5}).length() < 1e-9 && std::abs(c->r - 10) < 1e-9, "circle through 3 points");
        // line by width and height (typed)
        r.v->setTool(SketchView::DrawLine);
        r.v->setToolMethod(1);
        r.click({5, -50});
        r.move({15, -45});
        r.type("30"); r.enter(); r.type("-8"); r.enter();
        const Geo *l = r.last(Geo::Line);
        CHECK(l && QLineF(l->p2, {35, -58}).length() < 1e-9 && r.count(Constraint::DistanceX) >= 1 && r.count(Constraint::DistanceY) >= 1, "line by width and height");
        shot(r.v, "construction_methods");
    }
    {   // the constraints a click would add, shown by the cursor (FreeCAD's auto-constraint icons)
        Rig r(1, SketchView::SnapSettings{});
        Geo c; c.type = Geo::Circle; c.center = {50, 50}; c.r = 10; r.sk.add(c);
        Geo pt; pt.type = Geo::Point; pt.p1 = {40, 5}; r.sk.add(pt);
        r.v->syncFromSketch();
        r.v->setTool(SketchView::DrawLine);
        r.move({5, 20});
        CHECK(r.v->suggestedConstraints().isEmpty(), "nothing in empty space");
        r.move({40, 5});
        CHECK(r.v->suggestedConstraints() == QVector<Constraint::Type>{Constraint::Coincident}, "on a point: coincident");
        r.click({5, 5});
        r.move({25, 5.3});
        CHECK(r.v->suggestedConstraints() == QVector<Constraint::Type>{Constraint::Horizontal}, "nearly level: horizontal");
        // tangent: the end where the line from (5,5) through the circle's tangent point continues
        const double d = std::hypot(45.0, 45.0), a = std::asin(10 / d), base = std::atan2(45.0, 45.0) + a;
        const QPointF end = QPointF(5, 5) + 80 * QPointF(std::cos(base), std::sin(base));
        r.move(end);
        CHECK(r.v->suggestedConstraints().contains(Constraint::Tangent), "touching the circle: tangent");
        shot(r.v, "suggested_constraints");
        const int before = r.count(Constraint::Tangent);
        r.click(end);
        CHECK(r.count(Constraint::Tangent) == before + 1, "and the click adds it");
    }
    {   // hiding toolbar buttons: the group gets a drop-down with the hidden ones, showing the last used
        QSettings("ConstraintVector", "ConstraintVector").remove("toolbar");
        QToolBar tb;
        QAction *sel = tb.addAction("Select");
        QAction *pt = tb.addAction("Point"), *pl = tb.addAction("Polyline"), *ln = tb.addAction("Line");
        tb.addSeparator();
        QAction *arc = tb.addAction("Arc");
        int lineUsed = 0;
        QObject::connect(ln, &QAction::triggered, [&] { ++lineUsed; });
        {
            ToolbarGroups g;
            g.addToolBar(&tb, {{"Points and lines", {"Point", "Polyline", "Line"}}});
            CHECK(tb.actions().size() == 6 && !g.dropDown("Points and lines"), "all shown, no drop-down");
            g.setHidden({"Polyline", "Line"});
            QList<QAction *> now = tb.actions();
            CHECK(now.contains(pt) && !now.contains(pl) && !now.contains(ln) && now.contains(sel) && now.contains(arc), "hidden ones off the toolbar");
            QToolButton *dd = g.dropDown("Points and lines");
            CHECK(dd && dd->defaultAction() == pl && dd->menu()->actions().size() == 2, "drop-down with both, first shown");
            CHECK(now.indexOf(pt) < now.indexOf(arc), "order kept");
            ln->trigger();   // used (shortcut or menu): the drop-down now shows it
            CHECK(lineUsed == 1 && dd->defaultAction() == ln, "last used shown");
        }
        {   // remembered: the hidden set and the last used one
            QToolBar tb2;
            tb2.addAction("Point"); QAction *pl2 = tb2.addAction("Polyline"); QAction *ln2 = tb2.addAction("Line");
            ToolbarGroups g2;
            g2.addToolBar(&tb2, {{"Points and lines", {"Point", "Polyline", "Line"}}});
            CHECK(!tb2.actions().contains(pl2) && g2.dropDown("Points and lines") && g2.dropDown("Points and lines")->defaultAction() == ln2, "restored");
            g2.setHidden({});
            CHECK(tb2.actions().contains(pl2) && !g2.dropDown("Points and lines"), "all back");
        }
        QSettings("ConstraintVector", "ConstraintVector").remove("toolbar");
    }
    {   // groups with edit off: usable as references, but nothing changes them
        Rig r(1, SketchView::SnapSettings{});
        const int ga = r.sk.groups[0].id, gb = r.sk.addGroup("B");
        Geo l; l.type = Geo::Line; l.p1 = {-20, 20}; l.p2 = {0, 20}; l.group = ga;
        const int fl = r.sk.add(l);
        r.sk.group(ga)->edit = false;
        r.sk.activeGroup = gb;
        r.v->syncFromSketch();
        r.v->setTool(SketchView::DrawLine);
        r.click({0, 20}); r.click({15, 30});   // starts on the frozen line's end: snapped
        const Geo *nl = r.last(Geo::Line);
        CHECK(nl && nl->id != fl && nl->group == gb, "new line in B");
        int joined = 0;
        for (const Constraint &c : r.sk.constraints) joined += c.type == Constraint::Coincident && c.refs.contains(Ref{fl, End});
        CHECK(joined == 1, "coincident to the line with edit off");
        CHECK(near(r.sk.find(fl)->p2, {0, 20}) && near(r.sk.find(fl)->p1, {-20, 20}), "frozen line unchanged");
        r.v->setTool(SketchView::Select);
        r.click({-10, 20});   // select the frozen line, try to delete it / constrain it alone
        CHECK(r.v->selectedGeometry().contains(fl), "can be selected as a reference");
        r.v->applyConstraint(Constraint::Horizontal);
        CHECK(r.count(Constraint::Horizontal) == 0, "no constraint only on it");
        r.v->deleteSelection();
        CHECK(r.sk.find(fl), "not deleted");
        // drag it: nothing moves
        r.move({-10, 20});
        QMouseEvent p(QEvent::MouseButtonPress, r.px({-10, 20}), r.px({-10, 20}), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(r.v, &p);
        for (double y : {22.0, 26.0, 30.0}) {
            QMouseEvent m(QEvent::MouseMove, r.px({-10, y}), r.px({-10, y}), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(r.v, &m);
        }
        QMouseEvent rl(QEvent::MouseButtonRelease, r.px({-10, 30}), r.px({-10, 30}), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(r.v, &rl);
        CHECK(near(r.sk.find(fl)->p1, {-20, 20}), "drag does not move it");
        // with the new line: a constraint between the two is fine (the frozen side stays)
        r.click({7.5, 25});
        r.v->applyConstraint(Constraint::Perpendicular);
        CHECK(r.count(Constraint::Perpendicular) == 1, "constraint to the reference");
        CHECK(near(r.sk.find(fl)->p1, {-20, 20}) && near(r.sk.find(fl)->p2, {0, 20}), "reference unchanged");
        CHECK(std::abs(r.sk.find(nl->id)->p2.x() - r.sk.find(nl->id)->p1.x()) < 1e-6, "new line turned perpendicular");
        // drawing into a group with edit off is refused
        r.sk.activeGroup = ga;
        const int n = r.sk.geometry.size();
        r.v->setTool(SketchView::DrawPoint);
        r.click({40, 40});
        CHECK(r.sk.geometry.size() == n, "no drawing into an edit-off group");
        shot(r.v, "edit_off");
    }
    {   // off: typing does nothing, clicks draw as before
        Rig r(0, noSnap());
        r.v->setTool(SketchView::DrawCircle);
        r.click({50, 50});
        r.type("5"); r.enter();
        CHECK(!r.last(Geo::Circle), "no circle from typing when off");
        r.click({53, 54});
        CHECK(r.last(Geo::Circle) && near(r.last(Geo::Circle)->r, 5), "mouse circle");
    }

    {   // units: lengths in mm cm m in ft, angles in deg rad; letters go to the box once typing started
        Rig r(1, noSnap());
        r.v->setTool(SketchView::DrawLine);
        r.click({5, 60});
        r.move({20, 62});
        r.type("1"); r.key(Qt::Key_I, "i"); r.key(Qt::Key_N, "n");      // "1in": I and N are not tools here
        r.enter();
        r.type("0.5"); r.key(Qt::Key_R, "r"); r.key(Qt::Key_A, "a"); r.key(Qt::Key_D, "d");
        r.enter();
        CHECK(r.v->tool() == SketchView::DrawLine, "still drawing");
        const Geo *l = r.last(Geo::Line);
        CHECK(l && near(QLineF(l->p1, l->p2).length(), 25.4) && near(std::atan2(l->p2.y() - l->p1.y(), l->p2.x() - l->p1.x()), 0.5), "1in at 0.5rad");
    }
    {   // a unit that doesn't suit the box is refused; Enter keeps the box; Esc clears it
        Rig r(1, noSnap());
        r.v->setTool(SketchView::DrawCircle);
        r.click({-50, 60});
        r.move({-45, 60});
        r.type("3"); r.key(Qt::Key_D, "d"); r.key(Qt::Key_E, "e"); r.key(Qt::Key_G, "g");
        r.enter();
        shot(r.v, "unit_error");
        CHECK(!r.last(Geo::Circle), "3deg is not a radius");
        r.key(Qt::Key_Escape);
        CHECK(r.v->tool() == SketchView::DrawCircle, "first Esc only clears the box");
        r.type("4"); r.key(Qt::Key_Space, " "); r.key(Qt::Key_C, "c"); r.key(Qt::Key_M, "m"); r.enter();
        CHECK(r.last(Geo::Circle) && near(r.last(Geo::Circle)->r, 40), "4 cm");
    }
    {   // '=' starts a formula; names are parameters / named dimensions, and the constraint keeps it
        Rig r(1, noSnap());
        r.sk.parameters << Parameter{"w", "30", 30};
        r.v->setTool(SketchView::DrawLine);
        r.click({5, 70});
        r.move({20, 72});
        r.key(Qt::Key_Equal, "=");
        r.key(Qt::Key_W, "w"); r.type("/2");
        shot(r.v, "formula_typing");
        r.enter();
        r.key(Qt::Key_Equal, "="); r.key(Qt::Key_W, "w"); r.type("*0"); r.enter();   // angle 0 by formula
        const Geo *l = r.last(Geo::Line);
        CHECK(l && near(QLineF(l->p1, l->p2).length(), 15), "w/2");
        const Constraint *d = r.find(Constraint::Distance);
        CHECK(d && d->expression == "w/2", "formula kept: '%s'", d ? qPrintable(d->expression) : "");
        const Constraint *a = r.find(Constraint::Angle);
        CHECK(a && a->expression == "w*0" && r.count(Constraint::Horizontal) == 0, "angle formula kept (not turned into Horizontal)");
        r.sk.parameters[0].expression = "40";   // the line follows the parameter
        Solver::solve(r.sk);
        l = r.last(Geo::Line);
        CHECK(l && near(QLineF(l->p1, l->p2).length(), 20, 1e-6), "follows w (%g)", l ? QLineF(l->p1, l->p2).length() : 0);
    }

    // ---- snapping (FreeCAD 1.1 SnapManager) ----
    {   // to the middle of a line: Symmetric; to a curve: PointOnObject; to a point: Coincident
        Rig r(0);
        r.v->setTool(SketchView::DrawLine);
        r.click({5, 20}); r.click({45, 20});    // (an auto Horizontal)
        r.v->setTool(SketchView::DrawPoint);
        r.click({25.5, 20.2});              // within 5 % of the line's middle
        CHECK(r.count(Constraint::Symmetric) == 1, "symmetric at the middle (%d)", r.count(Constraint::Symmetric));
        const Geo *p = r.last(Geo::Point);
        CHECK(p && near(p->p1, {25, 20}), "snapped to the middle");
        r.click({31, 20.6});
        CHECK(r.count(Constraint::PointOnObject) == 1, "on the line");
        p = r.last(Geo::Point);
        CHECK(p && near(p->p1, {31, 20}), "projected onto the line %g %g", p ? p->p1.x() : 0, p ? p->p1.y() : 0);
        r.click({45.5, 19.6});
        CHECK(r.count(Constraint::Coincident) >= 1, "end point");
    }
    {   // axes fix one coordinate; grid snaps the other within a fifth of the step
        SketchView::SnapSettings s; s.grid = true;
        Rig r(0, s);
        r.v->setTool(SketchView::DrawPoint);
        r.click({7.1, 0.9});                // grid step at 4 px/mm is 5 mm: 7.1 is not within 1 mm of 5 or 10
        const Geo *p = r.last(Geo::Point);
        CHECK(p && near(p->p1.y(), 0) && near(p->p1.x(), 7.1), "on H axis, x free %g %g", p ? p->p1.x() : 0, p ? p->p1.y() : 0);
        CHECK(r.count(Constraint::PointOnObject) == 1, "point on the H axis");
        r.click({9.4, 14.7});
        p = r.last(Geo::Point);
        CHECK(p && near(p->p1, {10, 15}), "grid %g %g", p ? p->p1.x() : 0, p ? p->p1.y() : 0);
        r.click({12.6, 30.9});              // x 2.4 from the grid: not snapped; y within 1
        p = r.last(Geo::Point);
        CHECK(p && near(p->p1, {12.6, 30}), "per coordinate %g %g", p ? p->p1.x() : 0, p ? p->p1.y() : 0);
    }
    {   // horizontal within 2 degrees (FreeCAD seekAlignmentAutoConstraint)
        Rig r(0, noSnap());
        r.v->setTool(SketchView::DrawLine);
        r.click({0, 40}); r.click({50, 41.5});    // 1.7 deg
        CHECK(r.count(Constraint::Horizontal) == 1, "auto horizontal");
        r.click({0, 50}); r.click({50, 52.5});    // 2.9 deg
        CHECK(r.count(Constraint::Horizontal) == 1, "not beyond 2 deg");
    }

    {   // hidden (virtual space) and switched-off constraints on the canvas
        Rig r(1, noSnap());
        QVector<FcSketch> v; QString err;
        if (readFcstd(QString(CV_TEST_DIR) + "/params.FCStd", &v, &err)) {
            QStringList log;
            mergeImported(r.sk, v[0], &log);
            r.sk.viewCenter = QPointF(30, 12); r.sk.viewZoom = 8;
            r.v->syncFromSketch();
            shot(r.v, "constraints_normal");
            r.v->setShowHidden(true);
            shot(r.v, "constraints_hidden_space");
            CHECK(r.v->showHidden(), "virtual space shown");
        } else CHECK(false, "params.FCStd: %s", qPrintable(err));
    }

    {   // the Constraints panel: clicking a tick box (hide) rebuilds the list; that used to crash
        // because the list was rebuilt while Qt was still handling the click
        Sketch sk; QVector<FcSketch> v; QString err; QStringList log;
        if (readFcstd(QString(CV_TEST_DIR) + "/params.FCStd", &v, &err)) {
            mergeImported(sk, v[0], &log);
            ConstraintPanel panel;
            panel.resize(400, 300);
            panel.show();
            SolveResult res = Solver::solve(sk);
            panel.refresh(sk, res);
            int hiddenCalls = 0;
            QObject::connect(&panel, &ConstraintPanel::setHidden, [&](const QVector<int> &ids, bool hide) {
                ++hiddenCalls;
                for (int id : ids) if (Constraint *c = sk.findConstraint(id)) c->hidden = hide;
                panel.refresh(sk, res);   // as the main window does
            });
            auto *tree = panel.findChild<QTreeWidget *>();
            QTreeWidgetItem *row = nullptr;
            for (int i = 0; i < tree->topLevelItemCount(); ++i) if (tree->topLevelItem(i)->text(0) == "19") row = tree->topLevelItem(i);
            CHECK(row, "row 19");
            if (row) {
                tree->scrollToItem(row);
                QApplication::processEvents();
                const QRect r = tree->visualItemRect(row);
                QStyleOptionViewItem opt;
                opt.rect = QRect(r.left(), r.top(), tree->columnWidth(0), r.height());
                opt.features = QStyleOptionViewItem::HasCheckIndicator;
                const QRect box = tree->style()->subElementRect(QStyle::SE_ItemViewItemCheckIndicator, &opt, tree);
                const QPointF at = box.center();
                for (int k = 0; k < 2; ++k) {   // hide, then show again
                    QMouseEvent p(QEvent::MouseButtonPress, at, tree->viewport()->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                    QApplication::sendEvent(tree->viewport(), &p);
                    QMouseEvent rel(QEvent::MouseButtonRelease, at, tree->viewport()->mapToGlobal(at), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                    QApplication::sendEvent(tree->viewport(), &rel);
                    QApplication::processEvents();
                }
                CHECK(hiddenCalls == 2, "two tick-box clicks reached the sketch (%d)", hiddenCalls);
                const Constraint *c19 = sk.findConstraintConst(19);
                CHECK(c19 && !c19->hidden, "hidden, then shown again");
            }
        } else CHECK(false, "params.FCStd: %s", qPrintable(err));
    }

    {   // m27: the last FreeCAD 1.1.2 drawing methods
        {   // rectangle: centre and 2 corners (a parallelogram; right angle only when the corners make one)
            Rig r(0);
            r.v->setTool(SketchView::DrawRect);
            r.v->setToolMethod(3);
            r.click({50, 50}); r.click({62, 43}); r.click({48, 62});
            int lines = 0, pts = 0;
            for (const Geo &g : r.sk.geometry) { lines += g.type == Geo::Line; pts += g.type == Geo::Point; }
            SolveResult res = r.solve();
            CHECK(lines == 4 && pts == 1 && r.count(Constraint::Parallel) == 2 && r.count(Constraint::Perpendicular) == 0 && r.count(Constraint::Symmetric) == 1,
                  "centre + 2 corners: %d lines %d points", lines, pts);
            CHECK(res.ok && res.redundant.isEmpty() && res.dof == 6, "parallelogram with centre: dof %d", res.dof);
            const Geo *c = r.last(Geo::Point);
            CHECK(c && QLineF(c->p1, QPointF(50, 50)).length() < 1e-9, "centre point where clicked");
            Rig q(0);   // rounded, oblique corners: arcs tangent to both sides
            q.v->setTool(SketchView::DrawRect); q.v->setToolMethod(3); q.v->setRectOptions(true, false);
            q.click({50, 50}); q.click({62, 43}); q.click({48, 62}); q.click({60, 44});
            SolveResult rq = q.solve();
            CHECK(q.count(Constraint::Tangent) == 8 && rq.ok && rq.redundant.isEmpty() && rq.dof == 7, "rounded parallelogram: dof %d", rq.dof);
            bool tangentNow = true;   // as drawn, before any solve
            for (const Constraint &k : q.sk.constraints) if (k.type == Constraint::Tangent && QLineF(q.sk.pointAt(k.refs[0]), q.sk.pointAt(k.refs[1])).length() > 1e-9) tangentNow = false;
            CHECK(tangentNow, "corner arcs meet the sides exactly as drawn");
        }
        {   // rounded rectangle, inner frame as thick as the radius (case 1) and thicker (case 2): sharp inside
            for (double t : {-3.0, -5.0}) {
                Sketch s;
                Tools::RectSpec spec;
                spec.c[0] = {0, 0}; spec.c[1] = {40, 0}; spec.c[2] = {40, 24}; spec.c[3] = {0, 24};
                spec.radius = 3; spec.thickness = t; spec.aligned = true;
                QString err;
                const QVector<int> ids = Tools::addRectangleShape(s, spec, &err);
                int arcs = 0; for (const Geo &g : s.geometry) arcs += g.type == Geo::Arc;
                SolveResult res = Solver::solve(s);
                CHECK(!ids.isEmpty() && arcs == 4 && res.ok && res.redundant.isEmpty() && res.dof == (t == -3.0 ? 5 : 6),
                      "rounded with sharp inner frame t=%g: %s arcs %d dof %d", t, qPrintable(err), arcs, res.dof);
                double inner = 1e9;   // the inner rectangle's corner: on the arc centre (case 1) or further in
                for (const Geo &g : s.geometry) if (g.type == Geo::Line && !g.construction && g.p1.y() > 1 && g.p1.y() < 23 && g.p1.x() > 1) inner = std::min(inner, g.p1.x());
                CHECK(std::abs(inner - (t == -3.0 ? 3 : 5)) < 1e-9, "inner corner x %g", inner);
            }
        }
        {   // ellipse by the ends of an axis and a rim point
            Rig r(0);
            r.v->setTool(SketchView::DrawEllipse);
            r.v->setToolMethod(1);
            r.click({0, 0}); r.click({20, 0}); r.click({10, 4});
            const Geo *e = r.last(Geo::Ellipse);
            CHECK(e && QLineF(e->center, QPointF(10, 0)).length() < 1e-9 && std::abs(e->r - 10) < 1e-9 && std::abs(e->r2 - 4) < 1e-9, "3-rim ellipse");
            CHECK(r.solve().ok, "solves");
        }
        {   // arc slot tool, rectangle slot: straight ends along the radii
            Rig r(0);
            r.v->setTool(SketchView::DrawArcSlot);
            r.v->setToolMethod(1);
            const QPointF o(5, 5);   // off the axes (snapping is on)
            r.click(o); r.click(o + QPointF(20, 0));
            for (int a = 10; a <= 90; a += 10) r.move(o + QPointF(20 * std::cos(a * M_PI / 180), 20 * std::sin(a * M_PI / 180)));
            r.click(o + QPointF(0, 20)); r.click(o + QPointF(12, 0));
            int arcs = 0, lines = 0; for (const Geo &g : r.sk.geometry) { arcs += g.type == Geo::Arc; lines += g.type == Geo::Line; }
            SolveResult res = r.solve();
            CHECK(arcs == 2 && lines == 2 && r.count(Constraint::Perpendicular) == 2 && res.ok && res.redundant.isEmpty() && res.dof == 6,
                  "rectangle slot: %d arcs %d lines dof %d", arcs, lines, res.dof);
            Sketch pie;   // no second radius: the ends meet at the centre
            Tools::addArcRectSlot(pie, {0, 0}, 10, 0, M_PI / 3, 0, false);
            SolveResult rp = Solver::solve(pie);
            CHECK(pie.geometry.size() == 3 && rp.ok && rp.redundant.isEmpty() && rp.dof == 5, "pie: dof %d", rp.dof);
        }
        {   // a line perpendicular to a circle goes through its centre (FreeCAD)
            Rig r(0);
            Geo l; l.type = Geo::Line; l.p1 = {0, 1}; l.p2 = {20, 3}; const int li = r.sk.add(l);
            Geo c; c.type = Geo::Circle; c.center = {10, 8}; c.r = 3; const int ci = r.sk.add(c);
            r.v->syncFromSketch();
            r.v->setSelection({Ref{li, Edge}, Ref{ci, Edge}});
            r.v->applyConstraint(Constraint::Perpendicular);
            CHECK(r.count(Constraint::Perpendicular) == 1, "line + circle perpendicular made");
            r.v->resolve();
            const Geo *L = r.sk.find(li), *C = r.sk.find(ci);
            const QPointF d = L->p2 - L->p1, w = C->center - L->p1;
            CHECK(std::abs(d.x() * w.y() - d.y() * w.x()) / std::hypot(d.x(), d.y()) < 1e-6, "centre on the line");
        }
        {   // offset, intersection join: corners extended, no arcs
            Sketch s;
            QVector<int> ids;
            const QPointF c[4] = {{0, 0}, {30, 0}, {30, 20}, {0, 20}};
            for (int i = 0; i < 4; ++i) { Geo g; g.type = Geo::Line; g.p1 = c[i]; g.p2 = c[(i + 1) % 4]; ids << s.add(g); }
            for (int i = 0; i < 4; ++i) { Constraint k; k.type = Constraint::Coincident; k.refs = {Ref{ids[i], End}, Ref{ids[(i + 1) % 4], Start}}; s.addConstraint(k); }
            QString err;
            const double side = Tools::offsetSide(s, ids, {100, 100});
            const QVector<int> made = Tools::offset(s, ids, (side >= 0 ? 1 : -1) * 2, false, &err, true);
            int arcs = 0; QRectF box;
            for (int id : made) { const Geo *g = s.find(id); arcs += g->type == Geo::Arc; box = box.isNull() ? Curves::bounds(*g) : box.united(Curves::bounds(*g)); }
            CHECK(made.size() == 4 && arcs == 0 && std::abs(box.left() + 2) < 1e-9 && std::abs(box.right() - 32) < 1e-9, "intersection join: %d made", int(made.size()));
        }
        {   // B-spline by control points: U / J change the degree; 3 periodic points make a cubic
            Rig r(0);
            r.v->setTool(SketchView::DrawBSpline);
            r.key(Qt::Key_U, "u");
            CHECK(r.v->splineDegree() == 4, "U raises");
            for (QPointF p : {QPointF(0, 0), QPointF(10, 10), QPointF(20, 0), QPointF(30, 10), QPointF(40, 0), QPointF(50, 10)}) r.click(p);
            r.enter();
            const Geo *b = r.last(Geo::BSpline);
            CHECK(b && b->degree == 4 && b->poles.size() == 6, "degree 4 B-spline");
            r.key(Qt::Key_J, "j"); r.key(Qt::Key_J, "j"); r.key(Qt::Key_J, "j");
            CHECK(r.v->splineDegree() == 1, "J lowers");
            r.v->setSplineDegree(3);
            r.v->setTool(SketchView::DrawBSplinePeriodic);
            for (QPointF p : {QPointF(0, 30), QPointF(10, 30), QPointF(5, 38)}) r.click(p);
            r.enter();
            b = r.last(Geo::BSpline);
            CHECK(b && b->periodic && b->poles.size() == 3 && b->degree == 3, "periodic from 3 points: cubic (degree %d)", b ? b->degree : -1);
            CHECK(r.solve().ok, "solves");
        }
        {   // constraint list: "Selected constraints" filter and extended information; elements: extended naming
            QSettings st("ConstraintVector", "ConstraintVector");
            st.remove("constraintFilter");
            st.setValue("constraintFilter/extended", true);
            Sketch s;
            Geo a; a.type = Geo::Line; a.p2 = {10, 0}; const int la = s.add(a);
            Geo b; b.type = Geo::Line; b.p1 = {10, 0}; b.p2 = {10, 8}; const int lb = s.add(b);
            Constraint k; k.type = Constraint::Coincident; k.refs = {Ref{la, End}, Ref{lb, Start}}; const int co = s.addConstraint(k);
            Constraint h; h.type = Constraint::Horizontal; h.refs = {Ref{la, Edge}}; const int ho = s.addConstraint(h);
            SolveResult res = Solver::solve(s);
            ConstraintPanel panel;
            panel.refresh(s, res);
            auto *tree = panel.findChild<QTreeWidget *>();
            auto *list = panel.findChild<QListWidget *>();
            QString coText;
            for (int i = 0; i < tree->topLevelItemCount(); ++i) if (tree->topLevelItem(i)->data(0, Qt::UserRole).toInt() == co) coText = tree->topLevelItem(i)->text(2);
            CHECK(coText == Constraint::typeName(Constraint::Coincident) + QString(" [(%1,2),(%2,1)]").arg(la).arg(lb), "extended information: %s", qPrintable(coText));
            QCheckBox *on = nullptr;
            for (auto *cb : panel.findChildren<QCheckBox *>()) if (cb->text() == "Filter") on = cb;
            on->setChecked(true);
            auto listed = [&] { QSet<int> ids; for (int i = 0; i < tree->topLevelItemCount(); ++i) if (!tree->topLevelItem(i)->isHidden()) ids << tree->topLevelItem(i)->data(0, Qt::UserRole).toInt(); return ids; };
            QListWidgetItem *sel = nullptr, *assoc = nullptr;
            for (int i = 0; i < list->count(); ++i) {
                if (list->item(i)->text().trimmed() == "Selected constraints") sel = list->item(i);
                if (list->item(i)->text().trimmed() == "Associated with selected elements") assoc = list->item(i);
            }
            assoc->setCheckState(Qt::Checked);
            sel->setCheckState(Qt::Checked);
            CHECK(assoc->checkState() == Qt::Unchecked, "selected and associated exclude each other");
            CHECK(listed().isEmpty(), "nothing selected: nothing listed");
            panel.select(ho);
            CHECK(listed() == QSet<int>{ho}, "the clicked constraint only");
            sel->setCheckState(Qt::Unchecked);
            CHECK(listed().size() == 2, "all again");
            st.remove("constraintFilter");
        }
    }
    {   // m26: after a drag of a big sketch the check runs in the background (forced here with a
        // 0 ms limit); until it arrives the previous check stays shown, then it replaces it.
        Rig r;
        Geo g; g.type = Geo::Line; g.p1 = {0, 0}; g.p2 = {20, 0};
        const int id = r.sk.add(g);
        Constraint d; d.type = Constraint::Distance; d.refs = {Ref{id, Edge}}; d.value = 20; r.sk.addConstraint(d);
        Constraint l; l.type = Constraint::Lock; l.refs = {Ref{id, Start}}; l.value = 0; l.value2 = 0; r.sk.addConstraint(l);
        r.v->syncFromSketch();
        CHECK(r.v->lastResult().dof == 1, "async check");
        const double was = SketchView::asyncCheckMs;
        SketchView::asyncCheckMs = 0;
        auto dragTo = [&](QPointF from, QPointF to) {
            r.move(from);
            QMouseEvent p(QEvent::MouseButtonPress, r.px(from), r.px(from), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(r.v, &p);
            for (int k = 1; k <= 5; ++k) {
                const QPointF at = from + (to - from) * k / 5.0;
                QMouseEvent m(QEvent::MouseMove, r.px(at), r.px(at), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
                QApplication::sendEvent(r.v, &m);
            }
            QMouseEvent rel(QEvent::MouseButtonRelease, r.px(to), r.px(to), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(r.v, &rel);
        };
        dragTo({20, 0}, {14, 14});
        CHECK(r.v->checkPending() && r.v->lastResult().dof == 1 && r.v->lastResult().ok, "async check");
        r.v->waitForCheck();
        CHECK(!r.v->checkPending() && r.v->lastResult().dof == 1 && r.v->lastResult().ok, "async check");
        CHECK(std::abs(QLineF(r.sk.find(id)->p1, r.sk.find(id)->p2).length() - 20) < 1e-6 && r.sk.find(id)->p2.y() > 5, "async check");
        // a change before the check arrives: that check is dropped (the change has its own)
        dragTo(r.sk.find(id)->p2, {0, 20});
        r.sk.constraints.removeLast();   // the lock goes: 3 degrees of freedom
        r.v->resolve();
        r.v->waitForCheck();
        CHECK(r.v->lastResult().dof == 3, "stale check replaced a newer result: dof %d", r.v->lastResult().dof);
        SketchView::asyncCheckMs = 1e9;   // small sketches: checked at once
        dragTo(r.sk.find(id)->p2, {20, 0});
        CHECK(!r.v->checkPending() && r.v->lastResult().dof == 3, "async check");
        SketchView::asyncCheckMs = was;
    }
    // ---- FreeCAD transform tools: Translate (copies, rows, move), Rotate (polar), Scale ----
    auto squareWithSize = [](Rig &r) {   // a horizontal 10 mm line with its length and H
        Geo g; g.type = Geo::Line; g.p1 = {0, 0}; g.p2 = {10, 0};
        const int id = r.sk.add(g);
        Constraint d; d.type = Constraint::Distance; d.refs = {Ref{id, Edge}}; d.value = 10; r.sk.addConstraint(d);
        Constraint h; h.type = Constraint::Horizontal; h.refs = {Ref{id, Edge}}; r.sk.addConstraint(h);
        r.v->syncFromSketch();
        r.v->selectGeometry({id});
        return id;
    };
    {   // two copies along +20 x: three lines, lengths and H copied
        Rig r(0, noSnap());
        squareWithSize(r);
        r.v->setXfCopies(2);
        r.v->setTool(SketchView::TranslateTool);
        CHECK(r.v->isTransformTool(), "translate tool");
        r.click({0, 0}); r.click({20, 0});
        int lines = 0; for (const Geo &g : r.sk.geometry) lines += g.type == Geo::Line;
        CHECK(lines == 3 && r.count(Constraint::Distance) == 3 && r.count(Constraint::Horizontal) == 3, "copies: %d lines", lines);
        CHECK(r.last(Geo::Line) && near(r.last(Geo::Line)->p1, {40, 0}), "second copy at +40");
    }
    {   // rows: 2 copies x 2 rows = 6 lines (with the original), the "equal" option ties sizes by Equal
        Rig r(0, noSnap());
        squareWithSize(r);
        r.v->setXfCopies(2); r.v->setXfRows(2); r.v->setXfEqual(true);
        r.v->setTool(SketchView::TranslateTool);
        r.click({0, 0}); r.click({20, 0});
        CHECK(r.sk.geometry.size() == 1, "rows wait for the third click");
        r.click({0, 15});
        CHECK(r.sk.geometry.size() == 6, "array: %d", int(r.sk.geometry.size()));
        CHECK(r.count(Constraint::Distance) == 1 && r.count(Constraint::Equal) == 5, "equal: %d distances, %d equal", r.count(Constraint::Distance), r.count(Constraint::Equal));
        CHECK(r.last(Geo::Line) && near(r.last(Geo::Line)->p1, {40, 15}), "last at (40, 15)");
    }
    {   // copies 0 = move
        Rig r(0, noSnap());
        const int id = squareWithSize(r);
        r.v->setXfCopies(0);
        r.v->setTool(SketchView::TranslateTool);
        r.click({0, 0}); r.click({5, 5});
        CHECK(r.sk.geometry.size() == 1 && !r.sk.find(id) && near(r.sk.geometry[0].p1, {5, 5}), "moved");
    }
    {   // rotate: three polar copies over a quarter turn; H is dropped, lengths kept
        Rig r(0, noSnap());
        squareWithSize(r);
        r.v->setXfCopies(3);
        r.v->setTool(SketchView::RotateTool);
        r.click({0, 0}); r.click({20, 0});
        for (int k = 1; k <= 9; ++k) r.move(QPointF(20 * std::cos(k * M_PI / 18), 20 * std::sin(k * M_PI / 18)));
        shot(r.v, "rotate_preview");
        r.click({0, 20});
        CHECK(r.sk.geometry.size() == 4 && r.count(Constraint::Horizontal) == 1 && r.count(Constraint::Distance) == 4, "polar: %d", int(r.sk.geometry.size()));
        CHECK(r.last(Geo::Line) && near(r.last(Geo::Line)->p2, {0, 10}, 1e-6), "a quarter turn: %g %g", r.last(Geo::Line)->p2.x(), r.last(Geo::Line)->p2.y());
    }
    {   // scale x2 about the origin, keeping / not keeping the original; lengths scale
        for (bool keep : {false, true}) {
            Rig r(0, noSnap());
            squareWithSize(r);
            r.v->setScaleKeep(keep);
            r.v->setTool(SketchView::ScaleTool);
            r.click({0, 0}); r.click({5, 0}); r.click({10, 0});
            CHECK(int(r.sk.geometry.size()) == (keep ? 2 : 1), "scale keep %d: %d", keep, int(r.sk.geometry.size()));
            CHECK(r.last(Geo::Line) && near(r.last(Geo::Line)->p2, {20, 0}), "scaled end");
            bool twenty = false; for (const Constraint &c : r.sk.constraints) twenty |= c.type == Constraint::Distance && near(c.value, 20);
            CHECK(twenty, "length scaled");
        }
    }

    // ---- B-spline tools on the selection and as click tools; the information overlays ----
    {
        Rig r(0, noSnap());
        Geo b; b.type = Geo::BSpline; b.poles = {{-30, 0}, {-15, 20}, {0, -10}, {15, 20}, {30, 0}}; b.degree = 3;
        Curves::normaliseBSpline(b);
        const int id = r.sk.add(b);
        r.v->syncFromSketch();
        auto samples = [&] { QVector<QPointF> v; const Geo &g = *r.sk.find(id); for (int i = 0; i <= 10; ++i) v << Curves::value(g, Curves::paramStart(g) + i * (Curves::paramEnd(g) - Curves::paramStart(g)) / 10); return v; };
        const QVector<QPointF> before = samples();
        auto same = [&] { const QVector<QPointF> now = samples(); double w = 0; for (int i = 0; i < now.size(); ++i) w = std::max(w, QLineF(now[i], before[i]).length()); return w < 1e-9; };
        r.v->selectGeometry({id});
        r.v->bsplineDegreeOnSelection(+1);
        CHECK(r.sk.find(id) && r.sk.find(id)->degree == 4 && same(), "degree +1, same curve");
        const int knots = r.sk.find(id)->knots.size();
        r.v->setTool(SketchView::InsertKnot);
        r.click(Curves::value(*r.sk.find(id), Curves::paramStart(*r.sk.find(id)) + 0.3 * (Curves::paramEnd(*r.sk.find(id)) - Curves::paramStart(*r.sk.find(id)))));
        CHECK(r.sk.find(id)->knots.size() == knots + 1 && same(), "knot inserted: %d", int(r.sk.find(id)->knots.size()));
        auto interiorMult = [&] { int m = 0; const Geo &g = *r.sk.find(id); for (int i = 1; i + 1 < g.mults.size(); ++i) m += g.mults[i]; return m; };
        const int m0 = interiorMult();
        const QPointF knotAt = Curves::value(*r.sk.find(id), r.sk.find(id)->knots[1]);
        r.v->setTool(SketchView::KnotMultUp);
        r.click(knotAt);
        CHECK(interiorMult() == m0 + 1 && same(), "multiplicity +1");
        r.v->setTool(SketchView::KnotMultDown);
        r.click(knotAt);
        CHECK(interiorMult() == m0 && same(), "multiplicity -1");
        r.v->setTool(SketchView::Select);
        r.v->setBSplineInfo(SketchView::InfoDegree | SketchView::InfoPolygon | SketchView::InfoComb | SketchView::InfoMultiplicity | SketchView::InfoWeight);
        const QImage all = r.v->grab().toImage();
        r.v->setBSplineInfo(0);
        const QImage none = r.v->grab().toImage();
        CHECK(all != none, "overlays drawn");
        r.v->setBSplineInfo(SketchView::InfoDegree | SketchView::InfoPolygon | SketchView::InfoComb | SketchView::InfoMultiplicity | SketchView::InfoWeight);
        shot(r.v, "bspline_overlays");
    }
    {   // combs: each spline scaled on its own (longest tooth = half its largest distance from its
        // control points' centre), 16 teeth per control point, redone when the spline changes
        Rig r(0, noSnap());
        auto spline = [&](QVector<QPointF> poles) {
            Geo g; g.type = Geo::BSpline; g.degree = 3; g.poles = poles;
            const int spans = poles.size() - 3;
            for (int i = 0; i <= spans; ++i) { g.knots << double(i); g.mults << (i == 0 || i == spans ? 4 : 1); }
            return r.sk.add(g);
        };
        const int sharp = spline({{0, 0}, {5, 40}, {10, -40}, {15, 40}, {20, 0}});
        const int flat = spline({{0, 80}, {30, 81}, {60, 81}, {90, 81}, {120, 82}, {150, 80}});
        r.v->syncFromSketch();
        r.v->setBSplineInfo(SketchView::InfoComb);
        r.v->grab();
        auto longest = [&](int id) { double m = 0; for (const QLineF &l : r.v->combTeeth().value(id)) m = std::max(m, l.length()); return m; };
        auto reach = [&](int id) {   // half the largest distance from the control points' centre
            const Geo &g = *r.sk.find(id); QPointF mid; for (QPointF q : g.poles) mid += q; mid /= g.poles.size();
            double m = 0; for (const QLineF &l : r.v->combTeeth().value(id)) m = std::max(m, QLineF(l.p1(), mid).length());
            return m / 2;
        };
        CHECK(r.v->combTeeth().value(sharp).size() == 5 * 16 && r.v->combTeeth().value(flat).size() == 6 * 16, "teeth: %d, %d",
              int(r.v->combTeeth().value(sharp).size()), int(r.v->combTeeth().value(flat).size()));
        CHECK(std::abs(longest(sharp) - reach(sharp)) < 1e-6 && std::abs(longest(flat) - reach(flat)) < 1e-6,
              "each comb on its own scale: %g/%g, %g/%g", longest(sharp), reach(sharp), longest(flat), reach(flat));
        r.sk.find(sharp)->poles[1] = {5, 20};
        r.v->grab();
        CHECK(std::abs(longest(sharp) - reach(sharp)) < 1e-6 && near(r.v->combTeeth().value(sharp).value(0).p1(), {0, 0}), "redone after a change");
        r.sk.remove(flat);
        r.v->syncFromSketch();
        r.v->grab();
        CHECK(!r.v->combTeeth().contains(flat), "a deleted spline's comb is dropped");
        r.v->setBSplineInfo(0);
        r.v->grab();
        CHECK(r.v->combTeeth().isEmpty(), "combs off, none kept");
    }
    {   // convert an arc (same id), then join it to a line that ends where the arc starts
        Rig r(0, noSnap());
        Geo a; a.type = Geo::Arc; a.center = {0, 0}; a.r = 10; a.a0 = 0; a.a1 = M_PI / 2;
        const int arc = r.sk.add(a);
        Geo l; l.type = Geo::Line; l.p1 = {30, 0}; l.p2 = {10, 0};
        const int line = r.sk.add(l);
        Constraint c; c.type = Constraint::Coincident; c.refs = {Ref{line, End}, Ref{arc, Start}}; r.sk.addConstraint(c);
        r.v->syncFromSketch();
        r.v->selectGeometry({arc});
        r.v->convertSelectionToBSpline();
        CHECK(r.sk.find(arc) && r.sk.find(arc)->type == Geo::BSpline && r.count(Constraint::Coincident) == 1, "converted in place");
        CHECK(near(Curves::value(*r.sk.find(arc), Curves::paramStart(*r.sk.find(arc))), {10, 0}), "same start");
        r.v->setSelection({Ref{line, End}, Ref{arc, Start}});
        r.v->joinSelection();
        int splines = 0, lines = 0; for (const Geo &g : r.sk.geometry) { splines += g.type == Geo::BSpline; lines += g.type == Geo::Line; }
        CHECK(splines == 1 && lines == 0 && r.sk.geometry.size() == 1, "joined: %d splines %d lines", splines, lines);
        const Geo *j = r.last(Geo::BSpline);
        CHECK(j && (near(Curves::value(*j, Curves::paramStart(*j)), {30, 0}) || near(Curves::value(*j, Curves::paramEnd(*j)), {30, 0})), "joined ends");
    }

    // ---- Fillet / Chamfer (FreeCAD 26.3): a corner click, or two picked curves; M switches, U keeps the corner ----
    auto lCorner = [](Rig &r) {
        Geo a; a.type = Geo::Line; a.p1 = {0, 0}; a.p2 = {20, 0};
        Geo b; b.type = Geo::Line; b.p1 = {20, 0}; b.p2 = {20, 10};
        const int ia = r.sk.add(a), ib = r.sk.add(b);
        Constraint c; c.type = Constraint::Coincident; c.refs = {Ref{ia, End}, Ref{ib, Start}}; r.sk.addConstraint(c);
        r.v->syncFromSketch();
        return QPair<int, int>(ia, ib);
    };
    auto count = [](const Rig &r, Geo::Type t, bool construction) { int n = 0; for (const Geo &g : r.sk.geometry) n += g.type == t && g.construction == construction; return n; };
    {   // corner click, preserve corner on (the default): arc, corner pieces kept as construction
        Rig r(0, noSnap());
        lCorner(r);
        r.v->setTool(SketchView::Fillet);
        CHECK(r.v->filletPreserve(), "preserve corner on by default");
        r.click({20, 0});
        CHECK(count(r, Geo::Arc, false) == 1 && count(r, Geo::Line, true) == 2 && count(r, Geo::Line, false) == 2, "fillet at the corner, corner kept");
        const Geo *arc = r.last(Geo::Arc);
        CHECK(arc && near(arc->r, 10 * 0.2 * std::sin(M_PI / 4)), "FreeCAD's radius (shorter line x 0.2 x sin(half angle)): %g", arc ? arc->r : 0);
        CHECK(r.v->tool() == SketchView::Fillet, "the tool stays on");
    }
    {   // U turns preserve corner off; two picked edges: FreeCAD's suggested radius from the pick points
        Rig r(0, noSnap());
        const auto [ia, ib] = lCorner(r);
        r.v->setTool(SketchView::Fillet);
        r.key(Qt::Key_U, "u");
        CHECK(!r.v->filletPreserve(), "U: preserve off");
        r.click({12, 0});
        CHECK(r.v->selection().size() == 1 && r.v->selection()[0] == (Ref{ia, Edge}), "first curve picked and selected");
        r.click({20, 7});
        const Geo *arc = r.last(Geo::Arc);
        CHECK(arc && near(arc->r, 7.0710678118654755, 1e-9) && r.sk.geometry.size() == 3, "edge fillet: r %g", arc ? arc->r : 0);
        CHECK(r.count(Constraint::Tangent) == 2 && r.count(Constraint::Coincident) == 0, "tangent to both");
    }
    {   // chamfer by M, picking the two edges (what the user reported broken), and Esc drops the first pick
        Rig r(0, noSnap());
        lCorner(r);
        r.v->setTool(SketchView::Fillet);
        r.key(Qt::Key_M, "m");
        CHECK(r.v->tool() == SketchView::Chamfer && r.v->toolMethod() == 1, "M: chamfer");
        r.click({10, 0});
        r.key(Qt::Key_Escape);
        CHECK(r.v->tool() == SketchView::Chamfer && r.v->selection().isEmpty(), "Esc drops the first pick, keeps the tool");
        r.click({10, 0});
        r.click({20, 5});
        CHECK(count(r, Geo::Arc, true) == 1, "chamfer: the arc is construction");
        int chamferLines = 0;
        for (const Geo &g : r.sk.geometry) if (g.type == Geo::Line && !g.construction && std::abs(g.p1.x() - g.p2.x()) > 1e-6 && std::abs(g.p1.y() - g.p2.y()) > 1e-6) ++chamferLines;
        CHECK(chamferLines == 1, "one slanted chamfer line");
        CHECK(r.count(Constraint::Coincident) >= 2, "tied to the arc");
        CHECK(r.solve().ok, "solves");
    }
    {   // chamfer at a corner point, through the Chamfer tool directly
        Rig r(0, noSnap());
        lCorner(r);
        r.v->setTool(SketchView::Chamfer);
        r.click({20, 0});
        CHECK(count(r, Geo::Arc, true) == 1 && r.sk.geometry.size() == 6, "corner chamfer: %d elements", int(r.sk.geometry.size()));
    }
    {   // edges that don't meet are refused (26.3), nothing changes
        Rig r(0, noSnap());
        Geo a; a.type = Geo::Line; a.p1 = {0, 0}; a.p2 = {20, 0};
        Geo b; b.type = Geo::Line; b.p1 = {10, -5}; b.p2 = {10, 10};
        r.sk.add(a); r.sk.add(b); r.v->syncFromSketch();
        r.v->setTool(SketchView::Fillet);
        r.click({15, 0}); r.click({10, 6});
        CHECK(r.sk.geometry.size() == 2, "crossing lines refused");
    }

    // ---- text (FreeCAD 26.3): two clicks for its line, M height / width, the words in the dialog; drag moves the line ----
    {
        Rig r(0, noSnap());
        r.v->setTool(SketchView::DrawText);
        CHECK(r.v->toolMethod() == 0, "height mode first");
        r.key(Qt::Key_M, "m");
        CHECK(r.v->toolMethod() == 1, "M: width");
        QTimer::singleShot(0, [] {
            if (auto *d = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                if (auto *e = d->findChild<QPlainTextEdit *>()) e->setPlainText("Hello");
                d->accept();
            }
        });
        r.click({5, 5}); r.click({35, 5});
        const Geo *t = r.last(Geo::Text), *h = r.last(Geo::Line);
        CHECK(t && h && t->textHandle == h->id && h->construction && !t->textHeightMode && t->text == "Hello", "text on its line");
        CHECK(r.count(Constraint::Horizontal) == 1, "the line got its auto horizontal");
        QRectF b = TextPath::outline(*t).boundingRect();
        CHECK(near(b.left(), 5, 1e-6) && near(b.top(), 5, 1e-6) && near(b.width(), 30, 1e-6), "width %g", b.width());
        // drag the text: its line moves, the text follows
        r.v->setTool(SketchView::Select);
        const QPointF grab(b.left() + 3, b.center().y());   // (the middle has the line's Horizontal icon)
        r.move(grab);
        QMouseEvent p(QEvent::MouseButtonPress, r.px(grab), r.px(grab), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(r.v, &p);
        for (int k = 1; k <= 5; ++k) { const QPointF at = grab + QPointF(0, 2 * k); QMouseEvent m(QEvent::MouseMove, r.px(at), r.px(at), Qt::NoButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(r.v, &m); }
        QMouseEvent rel(QEvent::MouseButtonRelease, r.px(grab + QPointF(0, 10)), r.px(grab + QPointF(0, 10)), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(r.v, &rel);
        h = r.last(Geo::Line); t = r.last(Geo::Text);
        b = TextPath::outline(*t).boundingRect();
        CHECK(near(h->p1.y(), 15, 1e-6) && near(b.top(), 15, 1e-6), "dragged: line %g text %g", h->p1.y(), b.top());
    }

    // ---- auto-constraints while dragging (FreeCAD 26.3): hold the point still, then release ----
    {
        auto dragPoint = [](Rig &r, QPointF from, QPointF to, bool wait) {
            r.move(from);
            QMouseEvent p(QEvent::MouseButtonPress, r.px(from), r.px(from), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(r.v, &p);
            for (int k = 1; k <= 6; ++k) {
                const QPointF at = from + (to - from) * k / 6.0;
                QMouseEvent m(QEvent::MouseMove, r.px(at), r.px(at), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
                QApplication::sendEvent(r.v, &m);
            }
            if (wait) { QElapsedTimer t; t.start(); while (t.elapsed() < 150) QApplication::processEvents(); }
            QMouseEvent rel(QEvent::MouseButtonRelease, r.px(to), r.px(to), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(r.v, &rel);
        };
        auto twoLines = [](Rig &r) {
            Geo a; a.type = Geo::Line; a.p1 = {5, 5}; a.p2 = {25, 9};
            Geo b; b.type = Geo::Line; b.p1 = {30, 20}; b.p2 = {45, 30};
            const int ia = r.sk.add(a), ib = r.sk.add(b);
            r.v->syncFromSketch();
            return QPair<int, int>(ia, ib);
        };
        {   // onto another line's end: coincident (delay 0: at once)
            Rig r(0, noSnap());
            const auto [ia, ib] = twoLines(r);
            r.v->setDragAutoConstraintDelay(0);
            dragPoint(r, {25, 9}, {30.3, 20.2}, false);
            const Constraint *c = r.find(Constraint::Coincident);
            CHECK(c && c->refs.contains(Ref{ia, End}) && c->refs.contains(Ref{ib, Start}), "dropped on an end: coincident");
            CHECK(near(r.sk.find(ia)->p2, r.sk.find(ib)->p1), "joined");   // (both are free: the solver moves both, as FreeCAD)
        }
        {   // nearly level: horizontal; held still past the delay (FreeCAD's 400 ms here 50)
            Rig r(0, noSnap());
            const auto [ia, ib] = twoLines(r); (void)ib;
            r.v->setDragAutoConstraintDelay(50);
            dragPoint(r, {25, 9}, {25, 5.3}, true);
            CHECK(r.count(Constraint::Horizontal) == 1 && near(r.sk.find(ia)->p2.y(), 5), "horizontal");
        }
        {   // near a circle: on it; and with auto-constraints off: nothing
            for (bool on : {true, false}) {
                Rig r(0, noSnap());
                Geo c; c.type = Geo::Circle; c.center = {-20, 0}; c.r = 6;
                const int ic = r.sk.add(c);
                Geo a; a.type = Geo::Line; a.p1 = {0, 10}; a.p2 = {5, 20};
                const int ia = r.sk.add(a);
                r.v->syncFromSketch();
                r.v->setAutoConstraints(on);
                r.v->setDragAutoConstraintDelay(0);
                dragPoint(r, {0, 10}, {-14.2, 0.5}, false);
                const Constraint *k = r.find(Constraint::PointOnObject);
                if (on) CHECK(k && k->refs == (QVector<Ref>{Ref{ia, Start}, Ref{ic, Edge}}) && near(QLineF(r.sk.find(ia)->p1, r.sk.find(ic)->center).length(), r.sk.find(ic)->r), "on the circle: %d constraints, first %s",
                              int(r.sk.constraints.size()), r.sk.constraints.isEmpty() ? "-" : qPrintable(Constraint::typeName(r.sk.constraints[0].type)));
                else CHECK(r.sk.constraints.isEmpty(), "auto-constraints off: none");
            }
        }
    }

    // ---- m31: circular distances and arc length through the Distance command (FreeCAD 26.3) ----
    {
        Rig r(1, noSnap());
        auto add = [&](Geo g) { return r.sk.add(g); };
        Geo c1; c1.type = Geo::Circle; c1.center = {0, 0}; c1.r = 5;
        Geo c2; c2.type = Geo::Circle; c2.center = {15, 0}; c2.r = 3;
        Geo c3; c3.type = Geo::Circle; c3.center = {1, 0}; c3.r = 2;         // inside c1
        Geo ln; ln.type = Geo::Line; ln.p1 = {-10, -12}; ln.p2 = {20, -12};
        Geo pt; pt.type = Geo::Point; pt.p1 = {0, 10};
        Geo ar; ar.type = Geo::Arc; ar.center = {30, 0}; ar.r = 4; ar.a0 = 0; ar.a1 = M_PI / 2;
        const int a = add(c1), b = add(c2), c = add(c3), l = add(ln), p = add(pt), arc = add(ar);
        r.v->syncFromSketch();
        auto dist = [&](QVector<Ref> sel) {
            const int before = r.sk.nextConstraintId;
            r.v->setSelection(sel);
            QTimer::singleShot(0, [] { if (auto *d = qobject_cast<QDialog *>(QApplication::activeModalWidget())) d->accept(); });
            r.v->applyConstraint(Constraint::Distance);
            return r.sk.nextConstraintId > before ? &r.sk.constraints.last() : nullptr;
        };
        using K = Sketch::DistanceKind;
        const Constraint *k;
        k = dist({Ref{a, Edge}, Ref{b, Edge}});
        CHECK(k && r.sk.distanceKind(*k) == K::CircleCircle && std::abs(k->value - 7) < 1e-9 && k->orientation == 0, "circle to circle: 15 - 5 - 3");
        k = dist({Ref{a, Edge}, Ref{c, Edge}});
        CHECK(k && r.sk.distanceKind(*k) == K::CircleCircle && std::abs(k->value - 2) < 1e-9 && k->orientation == Constraint::External, "circle inside circle: 5 - 2 - 1");
        k = dist({Ref{l, Edge}, Ref{b, Edge}});   // line picked first: the circle goes first (FreeCAD)
        CHECK(k && r.sk.distanceKind(*k) == K::CircleLine && k->refs[0].geo == b && std::abs(k->value - 9) < 1e-9
              && k->orientation == (Constraint::CounterClockwise | Constraint::External), "circle to line: 12 - 3");
        k = dist({Ref{p, Start}, Ref{a, Edge}});
        CHECK(k && r.sk.distanceKind(*k) == K::PointCircle && std::abs(k->value - 5) < 1e-9, "point to circle: 10 - 5");
        k = dist({Ref{arc, Edge}});
        CHECK(k && r.sk.distanceKind(*k) == K::ArcLength && std::abs(k->value - 2 * M_PI) < 1e-4, "arc length: 4 * pi / 2");
        CHECK(!dist({Ref{c, Edge}}), "a whole circle has no arc length");
        SolveResult res = r.solve();
        CHECK(res.ok && res.conflicting.isEmpty() && res.redundant.isEmpty(), "all solve");
        // a new value moves the circle: 7 -> 10 mm apart
        for (Constraint &x : r.sk.constraints) if (r.sk.distanceKind(x) == K::CircleCircle && x.orientation == 0) x.value = 10;
        Solver::solve(r.sk);
        CHECK(std::abs(r.sk.measure(r.sk.constraints.first()) - 10) < 1e-6, "circle to circle: 10 after solving");
        r.v->grab();   // draws every kind of dimension
    }
    // ---- m31: rigid group (FreeCAD 26.3 Group): K, G; picks and drags by its handle ----
    {
        Rig r(1, noSnap());
        Geo ci; ci.type = Geo::Circle; ci.center = {10, 10}; ci.r = 3;
        Geo ln; ln.type = Geo::Line; ln.p1 = {0, 0}; ln.p2 = {8, 2};
        const int ccc = r.sk.add(ci), lll = r.sk.add(ln);
        r.v->syncFromSketch();
        r.v->setSelection({Ref{ccc, Edge}});
        r.v->applyConstraint(Constraint::RigidGroup);
        CHECK(r.count(Constraint::RigidGroup) == 0, "one element: no group");
        r.v->setSelection({Ref{ccc, Edge}, Ref{lll, Edge}});
        r.v->applyConstraint(Constraint::RigidGroup);
        const Constraint *g = r.find(Constraint::RigidGroup);
        CHECK(g && g->refs.size() == 3, "group made");
        const int h = g ? g->refs[0].geo : 0;
        const Geo *hg = r.sk.find(h);
        CHECK(hg && hg->construction && near(hg->p1, {0, 0}) && near(hg->p2, {0, 13}), "handle: left side of the box, up");
        SolveResult res = r.solve();
        CHECK(res.ok && res.dof == 4, "only the handle is free: dof %d", res.dof);
        // a click on a member selects the handle
        r.v->setTool(SketchView::Select);
        r.click({4, 1});
        CHECK(r.v->selectedGeometry() == QVector<int>{h}, "member click selects the handle");
        r.v->setSelection({});
        // dragging a member moves the whole group
        r.move({4, 1});
        QMouseEvent pr(QEvent::MouseButtonPress, r.px({4, 1}), r.px({4, 1}), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(r.v, &pr);
        for (int k = 1; k <= 5; ++k) {
            const QPointF at = QPointF(4, 1) + QPointF(10, 5) * k / 5.0;
            QMouseEvent m(QEvent::MouseMove, r.px(at), r.px(at), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(r.v, &m);
        }
        QMouseEvent rl(QEvent::MouseButtonRelease, r.px({14, 6}), r.px({14, 6}), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(r.v, &rl);
        CHECK(near(r.sk.find(ccc)->center, {20, 15}) && std::abs(r.sk.find(ccc)->r - 3) < 1e-9 && near(r.sk.find(lll)->p1, {10, 5}),
              "dragged with its handle: circle at (%g, %g)", r.sk.find(ccc)->center.x(), r.sk.find(ccc)->center.y());
        // a constraint on a member is left out
        Constraint rad; rad.type = Constraint::Radius; rad.refs = {Ref{ccc, Edge}}; rad.value = 6;
        r.sk.addConstraint(rad);
        Solver::solve(r.sk);
        CHECK(std::abs(r.sk.find(ccc)->r - 3) < 1e-9, "member's radius constraint left out");
        // turning and lengthening the handle turns and scales the members
        Constraint len; len.type = Constraint::Distance; len.refs = {Ref{h, Edge}}; len.value = 26; r.sk.addConstraint(len);
        Constraint ang; ang.type = Constraint::Angle; ang.refs = {Ref{h, Edge}}; ang.value = 0; r.sk.addConstraint(ang);
        Constraint lk; lk.type = Constraint::DistanceX; lk.refs = {Ref{kHAxis, Start}, Ref{h, Start}}; lk.value = 10; r.sk.addConstraint(lk);
        Constraint lk2; lk2.type = Constraint::DistanceY; lk2.refs = {Ref{kHAxis, Start}, Ref{h, Start}}; lk2.value = 5; r.sk.addConstraint(lk2);
        res = Solver::solve(r.sk);
        CHECK(res.ok && res.dof == 0, "handle placed: dof %d", res.dof);
        CHECK(std::abs(r.sk.find(ccc)->r - 6) < 1e-6 && near(r.sk.find(ccc)->center, {10 + 20, 5 - 20}),
              "scaled x2, turned -90: circle r %g at (%g, %g)", r.sk.find(ccc)->r, r.sk.find(ccc)->center.x(), r.sk.find(ccc)->center.y());
        // copy / paste takes the handle and the group along
        const QJsonObject frag = Tools::copyFragment(r.sk, {h});
        const QVector<int> pasted = Tools::pasteFragment(r.sk, frag, {50, 0});
        CHECK(pasted.size() == 3 && r.count(Constraint::RigidGroup) == 2, "pasted: %d elements, %d groups", int(pasted.size()), r.count(Constraint::RigidGroup));
        // mirror too
        QString err;
        const QVector<int> mir = Tools::mirror(r.sk, {ccc}, Ref{kVAxis, Edge}, &err);
        CHECK(r.count(Constraint::RigidGroup) == 3, "mirrored group (%s)", qPrintable(err));
        res = Solver::solve(r.sk);
        CHECK(res.ok && res.conflicting.isEmpty() && res.redundant.isEmpty(), "all still solve");
        // deleting the handle frees the members (FreeCAD)
        r.sk.remove(h);
        CHECK(r.count(Constraint::RigidGroup) == 2 && r.sk.find(ccc) && r.sk.rigidHandleOf(ccc) == ccc, "handle deleted: group gone, members kept");
        r.v->grab();
    }

    // ---- m31: tangency with arcs of hyperbola / parabola through a new point (FreeCAD's Tangent
    //      command), and the hyperbola tool's vertex click on a curve ----
    {
        // on the whole curves (the point may lie beyond the drawn piece, as in FreeCAD)
        auto whole = [](Geo g) { if (g.type == Geo::ArcOfHyperbola) { g.a0 = -6; g.a1 = 6; } else if (g.type == Geo::ArcOfParabola) { g.a0 = -60; g.a1 = 60; } else if (g.type == Geo::Line) { const QPointF d = g.p2 - g.p1; g.p1 -= 50 * d; g.p2 += 50 * d; } return g; };
        auto tangentAt = [&](const Geo &g, QPointF p) { const Geo w = whole(g); return Curves::unitTangent(w, Curves::closestParam(w, p)); };
        auto parallel = [](QPointF a, QPointF b) { return std::abs(a.x() * b.y() - a.y() * b.x()) < 1e-6; };
        auto onCurve = [&](const Geo &g, QPointF p) { const Geo w = whole(g); return QLineF(Curves::value(w, Curves::closestParam(w, p)), p).length() < 1e-6; };
        for (int kase = 0; kase < 3; ++kase) {
            Rig r(1, noSnap());
            Geo conic;
            if (kase == 0 || kase == 2) { conic.type = Geo::ArcOfHyperbola; conic.center = {0, 0}; conic.r = 3; conic.r2 = 2; conic.rot = 0; conic.a0 = -1; conic.a1 = 1; }
            else { conic.type = Geo::ArcOfParabola; conic.center = {0, 0}; conic.r = 1; conic.rot = 0; conic.a0 = -3; conic.a1 = 3; }
            const int cid = Tools::addEllipse(r.sk, conic);
            Geo o;
            if (kase == 0) { o.type = Geo::Line; o.p1 = {6, -6}; o.p2 = {7, 6}; }                // hyperbola + line
            else if (kase == 1) { o.type = Geo::Circle; o.center = {6, 4}; o.r = 3; }             // parabola + circle
            else { o.type = Geo::ArcOfParabola; o.center = {9, 0}; o.r = 1; o.rot = M_PI; o.a0 = -3; o.a1 = 3; }   // hyperbola + parabola
            const int oid = kase == 2 ? Tools::addEllipse(r.sk, o) : r.sk.add(o);
            r.v->syncFromSketch();
            r.v->setSelection({Ref{oid, Edge}, Ref{cid, Edge}});
            r.v->applyConstraint(Constraint::Tangent);
            const Constraint *t = nullptr;
            for (const Constraint &c : r.sk.constraints) if (c.type == Constraint::Tangent) t = &c;
            CHECK(t && t->refs.size() == 3, "case %d: tangent via a new point", kase);
            // FreeCAD's order: a parabola goes first against a hyperbola, else the conic
            if (t) CHECK(t->refs[0].geo == (kase == 2 ? oid : cid), "case %d: curve order", kase);
            SolveResult res = Solver::solve(r.sk);
            CHECK(res.ok && res.conflicting.isEmpty() && res.redundant.isEmpty(), "case %d: solves", kase);
            if (t) {
                const QPointF p = r.sk.pointAt(t->refs[2]);
                const Geo &A = *r.sk.find(t->refs[0].geo), &B = *r.sk.find(t->refs[1].geo);
                CHECK(onCurve(A, p) && onCurve(B, p) && parallel(tangentAt(A, p), tangentAt(B, p)), "case %d: tangent at (%g, %g)", kase, p.x(), p.y());
            }
        }
        // the vertex click on a circle: tangency through a point (FreeCAD 26.3 makes an unusable one)
        Rig r(1, SketchView::SnapSettings{});
        Geo ci; ci.type = Geo::Circle; ci.center = {10, 0}; ci.r = 4;
        const int circ = r.sk.add(ci);
        r.v->syncFromSketch();
        r.v->setTool(SketchView::DrawArcHyperbola);
        r.click({0, 0}); r.click({6, 0});   // centre, vertex on the circle (its leftmost point)
        r.click({9, 3}); r.click({9, -3});
        const Geo *h = r.last(Geo::ArcOfHyperbola);
        const Constraint *t = nullptr;
        for (const Constraint &c : r.sk.constraints) if (c.type == Constraint::Tangent) t = &c;
        CHECK(h && t && t->refs.size() == 3 && ((t->refs[0].geo == h->id && t->refs[1].geo == circ) || (t->refs[1].geo == h->id && t->refs[0].geo == circ)),
              "vertex on a circle: tangent through a point");
        SolveResult res = Solver::solve(r.sk);
        CHECK(res.ok && res.conflicting.isEmpty() && res.redundant.isEmpty(), "vertex tangency solves");
        // on a point: the point goes on the hyperbola
        Rig q(1, SketchView::SnapSettings{});
        Geo pt; pt.type = Geo::Point; pt.p1 = {5, 0};
        const int pid = q.sk.add(pt);
        q.v->syncFromSketch();
        q.v->setTool(SketchView::DrawArcHyperbola);
        q.click({0, 0}); q.click({5, 0}); q.click({8, 3}); q.click({8, -3});
        bool on = false;
        for (const Constraint &c : q.sk.constraints) on = on || (c.type == Constraint::PointOnObject && c.refs[0] == Ref{pid, Start});
        CHECK(on, "vertex on a point: point on the hyperbola");
    }

    // ---- m32: FreeCAD's Dimension tool (D): pick, cursor zones, M cycling, finish, Esc ----
    {
        auto autoAccept = [] {   // the value dialog of each new driving dimension: accept as shown
            for (int i = 0; i < 6; ++i)
                QTimer::singleShot(20 * (i + 1), [] { if (auto *d = qobject_cast<QDialog *>(QApplication::activeModalWidget())) d->accept(); });
        };
        auto pending = [](Rig &r) {   // the constraints shown but not yet added (sketch minus base)
            QVector<Constraint::Type> t;
            for (const Constraint &c : r.sk.constraints) t << c.type;
            return t;
        };
        Rig r(1, noSnap());
        Geo ln; ln.type = Geo::Line; ln.p1 = {0, 0}; ln.p2 = {20, 10};
        const int line = r.sk.add(ln);
        r.v->syncFromSketch();
        int undoSteps = 0;
        QObject::connect(r.v, &SketchView::aboutToModify, [&] { ++undoSteps; });
        r.v->setTool(SketchView::Dimension);
        // one slanted line: its length; the cursor above its middle makes it horizontal, beside it vertical
        r.move({10, 5}); r.click({10, 5});
        CHECK(pending(r) == QVector<Constraint::Type>{Constraint::Distance} && r.v->dimensionBusy(), "line: length shown");
        r.move({10, 25});
        CHECK(pending(r) == QVector<Constraint::Type>{Constraint::DistanceX} && std::abs(r.sk.constraints[0].value - 20) < 1e-9, "above: horizontal distance 20");
        shot(r.v, "dimension_line_above");
        r.move({35, 5});
        CHECK(pending(r) == QVector<Constraint::Type>{Constraint::DistanceY} && std::abs(r.sk.constraints[0].value - 10) < 1e-9, "beside: vertical distance 10");
        r.move({30, 25});
        CHECK(pending(r) == QVector<Constraint::Type>{Constraint::Distance}, "diagonal: length again");
        CHECK(QLineF(r.sk.find(line)->p1, {0, 0}).length() < 1e-9 && QLineF(r.sk.find(line)->p2, {20, 10}).length() < 1e-9, "nothing moved");
        // M: horizontal, vertical, block, then the length again
        r.key(Qt::Key_M, "m");
        CHECK(pending(r) == QVector<Constraint::Type>{Constraint::Horizontal} && std::abs(r.sk.find(line)->p1.y() - r.sk.find(line)->p2.y()) < 1e-6, "M: horizontal (solved at once)");
        r.key(Qt::Key_M, "m");
        CHECK(pending(r) == QVector<Constraint::Type>{Constraint::Vertical}, "M: vertical");
        r.key(Qt::Key_M, "m");
        CHECK(pending(r) == QVector<Constraint::Type>{Constraint::Block}, "M: block");
        r.key(Qt::Key_M, "m");
        CHECK(pending(r) == QVector<Constraint::Type>{Constraint::Distance} && QLineF(r.sk.find(line)->p2, {20, 10}).length() < 1e-9, "M: length again, the line back");
        // Esc drops it (tool stays); a second Esc leaves the tool
        r.key(Qt::Key_Escape);
        CHECK(r.sk.constraints.isEmpty() && !r.v->dimensionBusy() && r.v->tool() == SketchView::Dimension && undoSteps == 0, "Esc: dropped, tool kept");
        // pick, place the label, click empty space: the value is asked, added in one undo step
        r.click({10, 5});
        r.move({10, 25});
        autoAccept();
        r.click({10, 25});
        CHECK(r.count(Constraint::DistanceX) == 1 && !r.v->dimensionBusy() && undoSteps == 1, "finished: horizontal distance added (%d undo steps)", undoSteps);
        const Constraint *dx = r.find(Constraint::DistanceX);
        CHECK(dx && dx->refs.size() == 2 && dx->driving, "as two points, driving");
        CHECK(r.v->tool() == SketchView::Dimension, "continuous: tool still on");
        r.key(Qt::Key_Escape);
        CHECK(r.v->tool() == SketchView::Select, "Esc with nothing picked leaves the tool");

        // two points, point + line, circles, arcs
        Rig q(1, noSnap());
        auto addG = [&](Geo g) { return q.sk.add(g); };
        Geo l2; l2.type = Geo::Line; l2.p1 = {0, 0}; l2.p2 = {0, 20};
        Geo pt; pt.type = Geo::Point; pt.p1 = {10, 8};
        Geo c1; c1.type = Geo::Circle; c1.center = {40, 0}; c1.r = 5;
        Geo c2; c2.type = Geo::Circle; c2.center = {60, 0}; c2.r = 3;
        Geo ar; ar.type = Geo::Arc; ar.center = {40, 30}; ar.r = 6; ar.a0 = 0; ar.a1 = M_PI / 2;
        const int vl = addG(l2), p = addG(pt), ca = addG(c1), cb = addG(c2), arc = addG(ar);
        q.v->syncFromSketch();
        q.v->setTool(SketchView::Dimension);
        auto ptypes = [&] { QVector<Constraint::Type> t; for (const Constraint &c : q.sk.constraints) t << c.type; return t; };
        // point + line: distance; M: the line's ends symmetric about the point
        q.click({10, 8}); q.click({0, 10});
        CHECK(ptypes() == QVector<Constraint::Type>{Constraint::Distance} && std::abs(q.sk.constraints[0].value - 10) < 1e-9, "point + line: distance 10");
        q.key(Qt::Key_M, "m");
        CHECK(ptypes() == QVector<Constraint::Type>{Constraint::Symmetric}, "M: symmetry");
        q.key(Qt::Key_Escape);
        // two points: distance by zone; M horizontal, vertical
        q.click({10, 8}); q.click({0, 0});
        CHECK(ptypes().size() == 1 && (ptypes()[0] == Constraint::Distance || ptypes()[0] == Constraint::DistanceX || ptypes()[0] == Constraint::DistanceY), "two points: a distance");
        q.key(Qt::Key_M, "m");
        CHECK(ptypes() == QVector<Constraint::Type>{Constraint::Horizontal}, "M: horizontal");
        q.key(Qt::Key_M, "m");
        CHECK(ptypes() == QVector<Constraint::Type>{Constraint::Vertical}, "M: vertical");
        q.key(Qt::Key_Escape);
        // a circle: diameter first (auto); M radius
        q.click({45, 0});
        CHECK(ptypes() == QVector<Constraint::Type>{Constraint::Diameter} && std::abs(q.sk.constraints[0].value - 10) < 1e-9, "circle: diameter");
        q.key(Qt::Key_M, "m");
        CHECK(ptypes() == QVector<Constraint::Type>{Constraint::Radius}, "M: radius");
        q.key(Qt::Key_M, "m");
        CHECK(ptypes() == QVector<Constraint::Type>{Constraint::Diameter}, "M: diameter again");
        // un-pick by clicking it again: nothing left
        q.click({45, 0});
        CHECK(ptypes().isEmpty() && !q.v->dimensionBusy(), "picked again: un-picked");
        // two circles: distance, concentric distance, equal
        q.click({45, 0}); q.click({63, 0});
        CHECK(ptypes() == QVector<Constraint::Type>{Constraint::Distance} && std::abs(q.sk.constraints[0].value - 12) < 1e-9, "two circles: 20 - 5 - 3");
        q.key(Qt::Key_M, "m");
        shot(q.v, "dimension_two_circles");
        CHECK((ptypes() == QVector<Constraint::Type>{Constraint::Coincident, Constraint::Distance}) && QLineF(q.sk.find(ca)->center, q.sk.find(cb)->center).length() < 1e-6, "M: concentric");
        q.key(Qt::Key_M, "m");
        CHECK(ptypes() == QVector<Constraint::Type>{Constraint::Equal}, "M: equal radius");
        q.key(Qt::Key_Escape);
        // an arc: radius, diameter, arc angle, arc length
        q.click(QPointF(40, 30) + 6 * QPointF(std::cos(0.7), std::sin(0.7)));
        CHECK(ptypes() == QVector<Constraint::Type>{Constraint::Radius}, "arc: radius");
        q.key(Qt::Key_M, "m"); q.key(Qt::Key_M, "m");
        CHECK(ptypes() == QVector<Constraint::Type>{Constraint::Angle} && std::abs(q.sk.constraints[0].value - M_PI / 2) < 1e-9, "M M: arc angle");
        q.key(Qt::Key_M, "m");
        CHECK(ptypes() == QVector<Constraint::Type>{Constraint::Distance} && std::abs(q.sk.constraints[0].value - 3 * M_PI) < 1e-9, "M: arc length");
        q.key(Qt::Key_Escape);
        // an arc whose radius is fixed already: arc angle first (FreeCAD)
        Constraint rad; rad.type = Constraint::Radius; rad.refs = {Ref{arc, Edge}}; rad.value = 6; q.sk.addConstraint(rad);
        q.v->syncFromSketch(); q.v->setTool(SketchView::Dimension);
        q.click(QPointF(40, 30) + 6 * QPointF(std::cos(0.7), std::sin(0.7)));
        CHECK(q.sk.constraints.last().type == Constraint::Angle, "radius fixed: arc angle first");
        q.key(Qt::Key_Escape);
        // radius preference: radius only for a circle
        q.v->setDimensionRadiusMode(2);
        q.click({45, 0});
        CHECK(q.sk.constraints.last().type == Constraint::Radius, "preference radius: circle radius");
        q.key(Qt::Key_M, "m");
        CHECK(q.sk.constraints.last().type == Constraint::Radius, "and nothing else to switch to");
        q.key(Qt::Key_Escape);
        q.v->setDimensionRadiusMode(0);
        // a blocked line: its length is a reference
        Constraint blk; blk.type = Constraint::Block; blk.refs = {Ref{vl, Edge}}; q.sk.addConstraint(blk);
        q.v->syncFromSketch(); q.v->setTool(SketchView::Dimension);
        q.click({0, 10});
        CHECK(q.sk.constraints.last().type == Constraint::DistanceY && !q.sk.constraints.last().driving, "blocked vertical line: reference vertical distance");
        q.key(Qt::Key_M, "m");
        CHECK(q.sk.constraints.last().type == Constraint::DistanceY, "blocked: no horizontal / vertical / block");
        q.key(Qt::Key_Escape); q.key(Qt::Key_Escape);
        // starting with a selection: picked at once
        q.v->setSelection({Ref{cb, Edge}});
        q.v->setTool(SketchView::Dimension);
        CHECK(q.v->dimensionBusy() && q.sk.constraints.last().type == Constraint::Diameter, "selection picked when the tool starts");
        q.v->setTool(SketchView::Select);
        CHECK(!q.v->dimensionBusy() && q.sk.constraints.last().type == Constraint::Block, "another tool drops it");
        // nothing sensible: refused
        q.v->setTool(SketchView::Dimension);
        q.click({45, 0}); q.click({10, 8}); q.click({0, 10});
        CHECK(!(q.sk.constraints.last().type == Constraint::Distance && q.sk.constraints.last().refs.size() == 3), "circle + point + line refused");
        q.key(Qt::Key_Escape);
        (void)p;
    }

    // ---- m32: the Dimension tool's table (FreeCAD DrawSketchHandlerDimension::makeAppropriateConstraint) ----
    {
        Sketch s;
        auto add = [&](Geo g) { return s.add(g); };
        auto L = [&](QPointF a, QPointF b) { Geo g; g.type = Geo::Line; g.p1 = a; g.p2 = b; return add(g); };
        auto Pt = [&](QPointF a) { Geo g; g.type = Geo::Point; g.p1 = a; return add(g); };
        auto Ci = [&](QPointF c, double r) { Geo g; g.type = Geo::Circle; g.center = c; g.r = r; return add(g); };
        const int a = Pt({0, 0}), b = Pt({10, 1}), c = Pt({20, 3}), d = Pt({30, 2});
        const int h1 = L({0, 10}, {20, 10}), h2 = L({0, 20}, {20, 20}), sl = L({0, 30}, {20, 40});
        const int k1 = Ci({50, 0}, 2), k2 = Ci({60, 0}, 3), k3 = Ci({70, 0}, 4);
        Geo el; el.type = Geo::Ellipse; el.center = {0, -30}; el.r = 6; el.r2 = 3; el.rot = 0;
        const int e1 = Tools::addEllipse(s, el);
        el.center = {20, -30}; const int e2 = Tools::addEllipse(s, el);
        Geo ae; ae.type = Geo::ArcOfEllipse; ae.center = {40, -30}; ae.r = 6; ae.r2 = 3; ae.a0 = 0; ae.a1 = 2;
        const int e3 = Tools::addEllipse(s, ae);
        Geo bs; bs.type = Geo::BSpline; bs.degree = 3; bs.poles = {{0, -50}, {5, -45}, {10, -55}, {15, -50}};
        const int sp = s.add(bs);
        using D = Dimension::Proposal;
        auto types = [](const D &p) { QVector<Constraint::Type> t; for (const Constraint &x : p.constraints) t << x.type; return t; };
        auto P = [&](QVector<Ref> picks, int mode = 0) { return Dimension::propose(s, picks, mode, {1000, 1000}); };
        const Ref A{a, Start}, B{b, Start}, Cc{c, Start}, Dd{d, Start}, O{kHAxis, Start};
        using T = Constraint::Type;
        // one point: distance from the origin, M: lock (horizontal + vertical distance)
        CHECK(P({B}).modes == 2 && types(P({B}, 1)) == (QVector<T>{T::DistanceX, T::DistanceY}), "point: distance, lock");
        CHECK(P({O}).allowed && P({O}).constraints.isEmpty(), "the origin alone: allowed, nothing");
        // three points: horizontal chain, vertical chain, symmetry
        CHECK(types(P({A, B, Cc})) == (QVector<T>{T::Horizontal, T::Horizontal}) && types(P({A, B, Cc}, 2)) == QVector<T>{T::Symmetric}, "three points");
        CHECK(P({A, B, Cc, Dd}).modes == 2 && types(P({A, B, Cc, Dd}, 1)).size() == 3, "four points: horizontal / vertical chains");
        // two points + line: symmetry, distances; three points + line: distances
        CHECK(types(P({A, B, Ref{h1, Edge}})) == QVector<T>{T::Symmetric} && types(P({A, B, Ref{h1, Edge}}, 1)) == (QVector<T>{T::Distance, T::Distance}), "two points + line");
        CHECK(types(P({A, B, Cc, Ref{h1, Edge}})) == (QVector<T>{T::Distance, T::Distance, T::Distance}), "three points + line: distances");
        // point + circle
        CHECK(types(P({B, Ref{k1, Edge}})) == QVector<T>{T::Distance}, "point + circle: distance");
        // two lines: angle (or distance when parallel), equal; three lines: equal
        CHECK(types(P({Ref{h1, Edge}, Ref{sl, Edge}})) == QVector<T>{T::Angle}, "two lines: angle");
        const D par = P({Ref{h1, Edge}, Ref{h2, Edge}});
        CHECK(types(par) == QVector<T>{T::Distance} && std::abs(par.constraints[0].value - 10) < 1e-9 && (par.constraints[0].refs[0] == Ref{h2, Start}),
              "parallel lines: distance 10 from the second's start");
        CHECK(types(P({Ref{h1, Edge}, Ref{sl, Edge}}, 1)) == QVector<T>{T::Equal}, "two lines, M: equal");
        CHECK(types(P({Ref{h1, Edge}, Ref{h2, Edge}, Ref{sl, Edge}})) == (QVector<T>{T::Equal, T::Equal}), "three lines: equal");
        // line + circle: distance; line + two circles: symmetry; three circles: equal
        CHECK(types(P({Ref{h1, Edge}, Ref{k1, Edge}})) == QVector<T>{T::Distance} && P({Ref{h1, Edge}, Ref{k1, Edge}}).constraints[0].refs[0].geo == k1, "line + circle: circle first");
        CHECK(types(P({Ref{h1, Edge}, Ref{k1, Edge}, Ref{k2, Edge}})) == QVector<T>{T::Symmetric}, "line + two circles: symmetry");
        CHECK(types(P({Ref{k1, Edge}, Ref{k2, Edge}, Ref{k3, Edge}})) == (QVector<T>{T::Equal, T::Equal}), "three circles: equal");
        // ellipses: one allowed (nothing), two of a kind equal, mixed kinds / with a line / a B-spline refused
        CHECK(P({Ref{e1, Edge}}).allowed && P({Ref{e1, Edge}}).constraints.isEmpty(), "one ellipse: allowed, nothing");
        CHECK(types(P({Ref{e1, Edge}, Ref{e2, Edge}})) == QVector<T>{T::Equal}, "two ellipses: equal");
        CHECK(!P({Ref{e1, Edge}, Ref{e3, Edge}}).allowed, "ellipse + arc of ellipse: refused (FreeCAD: not the same type)");
        CHECK(!P({Ref{h1, Edge}, Ref{e1, Edge}}).allowed && !P({B, Ref{e1, Edge}}).allowed, "ellipse with a line / point: refused");
        CHECK(!P({Ref{sp, Edge}}).allowed, "a B-spline: refused");
        // the zones of a line / two points (FreeCAD updateDistanceType)
        CHECK(Dimension::distanceTypeAt({0, 0}, {10, 5}, {5, 20}) == T::DistanceX && Dimension::distanceTypeAt({0, 0}, {10, 5}, {20, 2}) == T::DistanceY
              && Dimension::distanceTypeAt({0, 0}, {10, 5}, {20, 20}) == T::Distance && Dimension::distanceTypeAt({0, 0}, {10, 0}, {20, 20}) == T::DistanceX, "zones");
    }

    // ---- m34: dimension labels as FreeCAD (anywhere: either side of the points or between) ----
    {
        // older files: the line lay labelDistance beyond the outer point; converted on load, same place
        auto oldFile = [](Constraint::Type t, QPointF pa, QPointF pb, double ld, double lp) {
            Sketch s;
            Geo a; a.type = Geo::Point; a.p1 = pa; const int ia = s.add(a);
            Geo b; b.type = Geo::Point; b.p1 = pb; const int ib = s.add(b);
            Constraint c; c.type = t; c.refs = {Ref{ia, Start}, Ref{ib, Start}}; c.labelDistance = ld; c.labelPosition = lp;
            c.value = t == Constraint::DistanceX ? pb.x() - pa.x() : t == Constraint::DistanceY ? pb.y() - pa.y() : QLineF(pa, pb).length();
            s.addConstraint(c);
            QJsonObject o = s.toJson();
            o.remove("labels");
            Sketch t2; QString err; t2.fromJson(o, &err);
            return std::pair{t2, t2.constraints[0]};
        };
        {   // snowman constraint 17: X distance from (0,-40) to (100,3.5), 23 above the higher point, text 120 left of the middle
            auto [s, c] = oldFile(Constraint::DistanceX, {0, -40}, {100, 3.5}, 23, -120);
            auto L = Dimension::placeLinear(s, c, 10);
            CHECK(near(L.lineA.y(), 26.5) && near(L.lineB.y(), 26.5) && near(L.text, {-70, 26.5}), "old label converted: line %g text (%g, %g)", L.lineA.y(), L.text.x(), L.text.y());
        }
        {   // below the lower point; points right to left (FreeCAD's direction is then -x)
            auto [s, c] = oldFile(Constraint::DistanceX, {50, 10}, {0, 0}, -5, 3);
            auto L = Dimension::placeLinear(s, c, 10);
            CHECK(near(L.lineA.y(), -5) && near(L.lineB.y(), -5) && near(L.text, {28, -5}), "old label, reversed: line %g text (%g, %g)", L.lineA.y(), L.text.x(), L.text.y());
        }
        {   // Y distance downwards, label right of the right point (old normal -x: right = negative)
            auto [s, c] = oldFile(Constraint::DistanceY, {0, 0}, {4, -20}, -6, 2);
            auto L = Dimension::placeLinear(s, c, 10);
            CHECK(near(L.lineA.x(), 10) && near(L.lineB.x(), 10) && near(L.text, {10, -8}), "old Y label: line %g text (%g, %g)", L.lineA.x(), L.text.x(), L.text.y());
        }
        {   // aligned distance: unchanged
            auto [s, c] = oldFile(Constraint::Distance, {0, 0}, {10, 0}, 4, 1);
            auto L = Dimension::placeLinear(s, c, 10);
            CHECK(near(L.lineA, {0, 4}) && near(L.lineB, {10, 4}) && near(L.text, {6, 4}), "old aligned label");
        }
        // the user's snowman (constraint 17, "cantbedragbelowcirclecenter"): drag its label between its points
        Sketch snow; QString err;
        CHECK(snow.load(QString(CV_TEST_DIR) + "/files/snowman.cov", &err), "snowman: %s", qPrintable(err));
        snow.viewCenter = {50, -20}; snow.viewZoom = 4;
        SketchView v(&snow); v.resize(800, 600); v.setSnapSettings(noSnap()); v.syncFromSketch();
        auto px = [](QPointF w) { return QPointF(400 + (w.x() - 50) * 4, 300 - (w.y() + 20) * 4); };
        const Constraint *c17 = snow.findConstraint(17);
        CHECK(c17 && c17->name == "cantbedragbelowcirclecenter", "constraint 17");
        auto L0 = Dimension::placeLinear(snow, *c17, 10);
        CHECK(near(L0.lineA.y(), 3.5 + c17->labelDistance, 1e-9) && c17->labelDistance > 23, "snowman label where it was: %g", L0.lineA.y());
        auto dragLabel = [&](QPointF from, QPointF to) {
            v.grab();   // labels are picked where they were last drawn
            QMouseEvent mm(QEvent::MouseMove, px(from), px(from), Qt::NoButton, Qt::NoButton, Qt::NoModifier); QApplication::sendEvent(&v, &mm);
            QMouseEvent p(QEvent::MouseButtonPress, px(from), px(from), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(&v, &p);
            for (int k = 1; k <= 4; ++k) { QPointF at = from + (to - from) * k / 4.0;
                QMouseEvent m(QEvent::MouseMove, px(at), px(at), Qt::NoButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(&v, &m); }
            QMouseEvent rl(QEvent::MouseButtonRelease, px(to), px(to), Qt::LeftButton, Qt::NoButton, Qt::NoModifier); QApplication::sendEvent(&v, &rl);
        };
        const QPointF from = L0.text;
        dragLabel(from, {from.x(), -10});   // between the wall's bottom (y -40) and the control point (3.5)
        auto L1 = Dimension::placeLinear(snow, *snow.findConstraint(17), 10);
        CHECK(near(L1.lineA.y(), -10, 1e-6) && near(L1.text, {from.x(), -10}, 1e-6), "label between the points: line %g text (%g, %g)", L1.lineA.y(), L1.text.x(), L1.text.y());
        dragLabel(L1.text, {from.x(), -55});   // and on across, below both
        auto L2 = Dimension::placeLinear(snow, *snow.findConstraint(17), 10);
        CHECK(near(L2.lineA.y(), -55, 1e-6), "label below both: %g", L2.lineA.y());
        Sketch back; back.fromJson(snow.toJson(), &err);   // saved files keep it (no second conversion)
        auto L3 = Dimension::placeLinear(back, *back.findConstraint(17), 10);
        CHECK(near(L3.lineA.y(), -55, 1e-9) && near(L3.text, L2.text, 1e-9), "label kept on save / load");
        // FreeCAD's own numbers: LabelDistance from p2 along the normal of p1 -> p2 (p2 = the control point, normal +y)
        CHECK(near(snow.findConstraint(17)->labelDistance, -55 - 3.5, 1e-6), "FreeCAD LabelDistance %g", snow.findConstraint(17)->labelDistance);
    }

    // ---- m34: FreeCAD's creation modes: construction (geometry) and reference (dimensions) ----
    {
        Rig r(1, noSnap());
        bool cSig = false, rSig = false;
        QObject::connect(r.v, &SketchView::constructionModeChanged, [&](bool on) { cSig = on; });
        QObject::connect(r.v, &SketchView::referenceModeChanged, [&](bool on) { rSig = on; });
        r.v->setConstructionMode(true);
        r.v->setReferenceMode(true);
        CHECK(cSig && rSig && r.v->constructionMode() && r.v->referenceMode(), "mode signals (the toolbar icons follow them)");
        r.v->setTool(SketchView::DrawLine);
        r.click({0, 0}); r.click({10, 5});
        const Geo *ln = r.last(Geo::Line);
        CHECK(ln && ln->construction, "construction mode: new line is construction");
        r.v->setTool(SketchView::Select);
        bool asked = false;
        auto noDialog = [&] { QTimer::singleShot(0, [&] { if (auto *d = qobject_cast<QDialog *>(QApplication::activeModalWidget())) { asked = true; d->reject(); } }); };
        r.v->setSelection({Ref{ln->id, Edge}});
        noDialog();
        r.v->applyConstraint(Constraint::Distance);
        const Constraint *d = r.find(Constraint::Distance);
        CHECK(!asked && d && !d->driving && near(d->value, std::hypot(10, 5)), "reference mode: Distance made as reference, nothing asked");
        r.v->setSelection({Ref{ln->id, Start}});
        noDialog();
        r.v->applyConstraint(Constraint::Lock);
        CHECK(!asked && r.count(Constraint::DistanceX) == 1 && !r.find(Constraint::DistanceX)->driving, "reference mode: Lock as reference X / Y");
        // the Dimension tool too
        r.v->setTool(SketchView::Dimension);
        r.click(QPointF(5, 2.5));   // the line
        noDialog();
        r.click({-30, 30});         // empty space finishes
        int refs = 0; for (const Constraint &c : r.sk.constraints) refs += c.isDimensional() && !c.driving;
        CHECK(!asked && refs == 4, "reference mode: Dimension tool makes a reference, nothing asked (%d)", refs);
        r.v->setReferenceMode(false);
        r.v->setConstructionMode(false);
        CHECK(!cSig && !rSig, "modes off");
    }

    // ---- m34: which groups are fully constrained (Groups list names turn green) ----
    {
        Sketch s; QString err;
        CHECK(s.load(QString(CV_TEST_DIR) + "/files/snowman.cov", &err), "snowman");
        Sketch c = s;
        SolveResult r = Solver::solve(c);
        CHECK(r.dof == 0 && fullyConstrainedGroups(s, r) == (QSet<int>{1, 2}), "snowman: both groups done");
        // free the hat (group 2): drop its width
        for (int i = 0; i < s.constraints.size(); ++i) if (s.constraints[i].id == 301) { s.constraints.removeAt(i); break; }
        c = s; r = Solver::solve(c);
        CHECK(r.dof > 0 && fullyConstrainedGroups(s, r) == QSet<int>{1}, "hat free: only the snowman group done (dof %d)", r.dof);
        // a conflict in group 1 takes it off the list
        Constraint extra; extra.type = Constraint::Radius; extra.refs = {Ref{8, Edge}}; extra.value = 31; extra.group = 1;
        s.addConstraint(extra);
        c = s; r = Solver::solve(c);
        CHECK(!fullyConstrainedGroups(s, r).contains(1), "conflict: not done");
    }
    // ---- m34: a solve result the canvas can't draw is never applied ----
    {
        Sketch s;
        Geo g; g.type = Geo::Line; g.p1 = {0, 0}; g.p2 = {10, 0};
        s.add(g);
        CHECK(saneGeometry(s), "sane");
        s.geometry[0].p2 = {std::nan(""), 0};
        CHECK(!saneGeometry(s), "NaN refused");
        s.geometry[0].p2 = {1e12, 0};
        CHECK(!saneGeometry(s), "far away refused");
    }

    // ---- m34b: a drag must never leave a shape that isn't a solution (the user's corrupted snowman).
    // The solver could pass an arc through a negative radius or run it backwards; written back as a
    // normal arc it became a different curve and the sketch was pulled after it. Replayed: the
    // snowman without its dimensions, its ellipse's focus point dragged 30 mm.
    {
        Sketch s; QString err;
        CHECK(s.load(QString(CV_TEST_DIR) + "/files/snowman.cov", &err), "snowman");
        for (int i = s.constraints.size() - 1; i >= 0; --i) if (s.constraints[i].isDimensional()) s.constraints.removeAt(i);
        Solver::solve(s);
        s.viewCenter = {140, 120}; s.viewZoom = 4;
        SketchView v(&s); v.resize(1200, 1000); v.setSnapSettings(noSnap()); v.setDragAutoConstraintDelay(-1); v.syncFromSketch(); v.grab();
        auto px = [](QPointF w) { return QPointF(600 + (w.x() - 140) * 4, 500 - (w.y() - 120) * 4); };
        auto unsolved = [](const Sketch &a) {   // a solution doesn't move when solved again
            Sketch c = a; Solver::solve(c);
            double m = 0;
            for (const Geo &x : a.geometry) if (const Geo *y = c.find(x.id))
                m = std::max({m, QLineF(x.p1, y->p1).length(), QLineF(x.p2, y->p2).length(), QLineF(x.center, y->center).length(), std::abs(x.r - y->r), std::abs(x.r2 - y->r2)});
            return m;
        };
        const QPointF from = s.find(42)->p1, to = from + 30 * QPointF(std::cos(0.287), std::sin(0.287));
        QMouseEvent mm(QEvent::MouseMove, px(from), px(from), Qt::NoButton, Qt::NoButton, Qt::NoModifier); QApplication::sendEvent(&v, &mm);
        QMouseEvent p(QEvent::MouseButtonPress, px(from), px(from), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(&v, &p);
        double worst = 0;
        for (int k = 1; k <= 8; ++k) {
            const QPointF at = from + (to - from) * k / 8.0;
            QMouseEvent m(QEvent::MouseMove, px(at), px(at), Qt::NoButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(&v, &m);
            worst = std::max(worst, unsolved(s));
        }
        QMouseEvent rl(QEvent::MouseButtonRelease, px(to), px(to), Qt::LeftButton, Qt::NoButton, Qt::NoModifier); QApplication::sendEvent(&v, &rl);
        worst = std::max(worst, unsolved(s));
        CHECK(worst < 1e-6, "drag left an unsolved shape (by %g mm)", worst);
    }

    // ---- m34c: a fully constrained shape doesn't follow the cursor, not even during the drag (the
    // user's snowman: the construction line between the buttons moved 30 mm and snapped back on
    // release; the fast drag path took the solver's success while it had left constraints out).
    {
        Sketch s; QString err;
        CHECK(s.load(QString(CV_TEST_DIR) + "/files/snowman.cov", &err), "snowman");
        Solver::solve(s);
        const Sketch base = s;
        s.viewCenter = {140, 120}; s.viewZoom = 4;
        SketchView v(&s); v.resize(1200, 1000); v.setSnapSettings(noSnap()); v.syncFromSketch(); v.grab();
        auto px = [](QPointF w) { return QPointF(600 + (w.x() - 140) * 4, 500 - (w.y() - 120) * 4); };
        auto moved = [&] {
            double m = 0;
            for (const Geo &x : base.geometry) if (const Geo *y = s.find(x.id))
                m = std::max({m, QLineF(x.p1, y->p1).length(), QLineF(x.p2, y->p2).length(), QLineF(x.center, y->center).length(), std::abs(x.r - y->r)});
            return m;
        };
        for (int line : {13, 14, 16}) {
            const QPointF from = (s.find(line)->p1 + s.find(line)->p2) / 2, to = from + QPointF(6, 2);
            QMouseEvent mm(QEvent::MouseMove, px(from), px(from), Qt::NoButton, Qt::NoButton, Qt::NoModifier); QApplication::sendEvent(&v, &mm);
            QMouseEvent p(QEvent::MouseButtonPress, px(from), px(from), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(&v, &p);
            double worst = 0;
            for (int k = 1; k <= 6; ++k) {
                const QPointF at = from + (to - from) * k / 6.0;
                QMouseEvent m(QEvent::MouseMove, px(at), px(at), Qt::NoButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(&v, &m);
                worst = std::max(worst, moved());
            }
            QMouseEvent rl(QEvent::MouseButtonRelease, px(to), px(to), Qt::LeftButton, Qt::NoButton, Qt::NoModifier); QApplication::sendEvent(&v, &rl);
            CHECK(worst < 1e-4, "fully constrained line %d followed the cursor by %g mm", line, worst);
        }
    }

    // ---- m36: FreeCAD main's Sketcher changes since 26.3 ----
    auto arcGeo = [](QPointF c, double r, double a0, double a1) { Geo a; a.type = Geo::Arc; a.center = c; a.r = r; a.a0 = a0; a.a1 = a1; return a; };
    auto lineGeo = [](QPointF a, QPointF b) { Geo l; l.type = Geo::Line; l.p1 = a; l.p2 = b; return l; };
    auto addC = [](Rig &r, Constraint::Type t, QVector<Ref> refs) { Constraint c; c.type = t; c.refs = refs; return r.sk.addConstraint(c); };
    {   // #31824: Perpendicular between two arcs at their shared end (26.3: "one of the edges should be a line")
        Rig r(0, noSnap());
        const int a = r.sk.add(arcGeo({0, 0}, 10, 0, M_PI / 2));          // ends at (0, 10)
        const int b = r.sk.add(arcGeo({-4, 14}, 5.656854, -M_PI / 2, 0)); // starts near (-4, 8.34)
        addC(r, Constraint::Coincident, {Ref{a, End}, Ref{b, Start}});
        r.v->syncFromSketch();
        Solver::solve(r.sk);
        QString msg; QObject::connect(r.v, &SketchView::message, [&](const QString &m) { msg = m; });
        r.v->setSelection({Ref{a, Edge}, Ref{b, Edge}});
        r.v->applyConstraint(Constraint::Perpendicular);
        const Constraint *pc = r.find(Constraint::Perpendicular);
        CHECK(pc && pc->refs.size() == 3 && pc->refs[2] == (Ref{a, End}), "perpendicular via the shared point (first curve's end) %s", qPrintable(msg));
        CHECK(r.solve().ok, "solves");
        const Geo *ga = r.sk.find(a), *gb = r.sk.find(b);
        const QPointF j = ga->arcEnd(), ta = j - ga->center, tb = j - gb->center;   // radii at the joint
        CHECK(std::abs(ta.x() * tb.x() + ta.y() * tb.y()) < 1e-6 * ga->r * gb->r, "the arcs meet at a right angle (radii perpendicular)");
        CHECK(near(j, gb->arcStart(), 1e-6), "still joined");
    }
    {   // the refusals, as FreeCAD main words them
        Rig r(0, noSnap());
        const int a = r.sk.add(arcGeo({0, 0}, 10, 0, M_PI)), b = r.sk.add(arcGeo({30, 0}, 10, 0, M_PI));
        r.v->syncFromSketch();
        QString msg; QObject::connect(r.v, &SketchView::message, [&](const QString &m) { msg = m; });
        r.v->setSelection({Ref{a, Edge}, Ref{b, Edge}});
        r.v->applyConstraint(Constraint::Perpendicular);
        CHECK(msg == "No intersection points found." && r.count(Constraint::Perpendicular) == 0, "unconnected: %s", qPrintable(msg));
        addC(r, Constraint::Coincident, {Ref{a, Mid}, Ref{b, Mid}});
        r.v->setSelection({Ref{a, Edge}, Ref{b, Edge}});
        r.v->applyConstraint(Constraint::Perpendicular);
        CHECK(msg == "Edges are joined by midpoint." && r.count(Constraint::Perpendicular) == 0, "centres: %s", qPrintable(msg));
        addC(r, Constraint::Coincident, {Ref{a, Start}, Ref{b, End}});
        addC(r, Constraint::PointOnObject, {Ref{b, Start}, Ref{a, Edge}});
        r.v->setSelection({Ref{a, Edge}, Ref{b, Edge}});
        r.v->applyConstraint(Constraint::Perpendicular);
        CHECK(msg == "Too many intersection points found." && r.count(Constraint::Perpendicular) == 0, "two points: %s", qPrintable(msg));
    }
    {   // a point-on-object on a B-spline is implied by the new constraint and removed (removeRedundantPointOnObject)
        Rig r(0, noSnap());
        Geo sp; sp.type = Geo::BSpline; sp.degree = 3; sp.poles = {{0, 0}, {10, 10}, {20, 10}, {30, 0}}; sp.weights = {1, 1, 1, 1};
        sp.knots = {0, 1}; sp.mults = {4, 4};
        const int s = r.sk.add(sp);
        const QPointF on = Curves::value(*r.sk.find(s), 0.5);
        const int a = r.sk.add(arcGeo(on + QPointF(0, -8), 8, M_PI / 4, M_PI / 2));   // ends at `on`
        addC(r, Constraint::PointOnObject, {Ref{a, End}, Ref{s, Edge}});
        r.v->syncFromSketch();
        r.v->setSelection({Ref{s, Edge}, Ref{a, Edge}});
        r.v->applyConstraint(Constraint::Perpendicular);
        const Constraint *pc = r.find(Constraint::Perpendicular);
        CHECK(pc && pc->refs.size() == 3 && pc->refs[2] == (Ref{a, End}), "via the arc's end on the spline");
        CHECK(r.count(Constraint::PointOnObject) == 0, "point-on-spline dropped (implied)");
        CHECK(r.solve().ok, "solves");
    }
    {   // 26.3 (cov gap found in m36): line + arc of hyperbola / parabola perpendicular through a new point
        for (Geo::Type t : {Geo::ArcOfHyperbola, Geo::ArcOfParabola}) {
            Rig r(0, noSnap());
            Geo c; c.type = t; c.center = {0, 0}; c.r = 4; c.r2 = 3; c.rot = 0; c.a0 = -1; c.a1 = 1;
            if (t == Geo::ArcOfParabola) { c.r = 2; c.a0 = -4; c.a1 = 4; }
            const int ic = r.sk.add(c), il = r.sk.add(lineGeo({12, -6}, {20, 6}));
            r.v->syncFromSketch();
            r.v->setSelection({Ref{il, Edge}, Ref{ic, Edge}});
            r.v->applyConstraint(Constraint::Perpendicular);
            const Constraint *pc = r.find(Constraint::Perpendicular);
            CHECK(pc && pc->refs.size() == 3 && r.count(Constraint::PointOnObject) == 2, "%s: perpendicular via a new point", t == Geo::ArcOfHyperbola ? "hyperbola" : "parabola");
            CHECK(r.solve().ok, "solves");
        }
    }
    {   // #34581: fillet a split line's piece with the line at the split point (end-to-end tangency + coincidence)
        Rig r(0, noSnap());
        const int a = r.sk.add(lineGeo({0, 10}, {10, 10})), b = r.sk.add(lineGeo({10, 10}, {20, 10})), c = r.sk.add(lineGeo({10, 10}, {10, 20}));
        addC(r, Constraint::Tangent, {Ref{a, End}, Ref{b, Start}});
        addC(r, Constraint::Coincident, {Ref{b, Start}, Ref{c, Start}});
        r.v->syncFromSketch();
        CHECK(Tools::pointsCoincident(r.sk, Ref{a, End}, Ref{c, Start}), "joined through the tangency");
        r.v->setTool(SketchView::Fillet);
        r.click({5, 10});
        r.click({10, 15});
        const Geo *arc = r.last(Geo::Arc);
        CHECK(arc && near(arc->r, 5, 1e-9), "filleted (26.3 refused): r %g", arc ? arc->r : 0);
        CHECK(r.sk.geometry.size() == 6 && r.solve().ok, "corner kept: %d elements", int(r.sk.geometry.size()));
    }
    {   // 487bcfa1e0: a corner point of two curves can be picked, and the click says why it can't be filleted there
        Rig r(0, noSnap());
        const QPointF o{30, 20};   // away from the origin (an axis point would be picked there)
        const int l = r.sk.add(lineGeo(o + QPointF(-15, 0), o)), a = r.sk.add(arcGeo(o + QPointF(10, 0), 10, M_PI / 2, M_PI));
        addC(r, Constraint::Coincident, {Ref{l, End}, Ref{a, End}});
        r.v->syncFromSketch();
        QString msg; QObject::connect(r.v, &SketchView::message, [&](const QString &m) { msg = m; });
        CHECK(Tools::filletCornerPickable(r.sk, Ref{l, End}), "pickable");
        r.v->setTool(SketchView::Fillet);
        r.click(o);
        CHECK(msg.startsWith("Fillet/chamfer not possible") && r.sk.geometry.size() == 2 && r.v->selection().isEmpty(), "explained, nothing picked: %s", qPrintable(msg));
        r.click(o + QPointF(-6, 0)); r.click(o + QPointF(2.92893219, 7.07106781));
        CHECK(r.last(Geo::Arc) && r.sk.geometry.size() > 2, "the two curves still fillet");
    }
    {   // 4223af9208 (#32596): a point dropped after a small drag stays where it was let go
        Rig r(0, noSnap());
        const int l = r.sk.add(lineGeo({0, 0}, {10, 7}));
        r.v->syncFromSketch();
        r.v->setTool(SketchView::Select);
        const QPointF from{10, 7}, to{11.25, 7.5};   // 5 px, past the 3 px drag threshold
        QMouseEvent mm(QEvent::MouseMove, r.px(from), r.px(from), Qt::NoButton, Qt::NoButton, Qt::NoModifier); QApplication::sendEvent(r.v, &mm);
        QMouseEvent p(QEvent::MouseButtonPress, r.px(from), r.px(from), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(r.v, &p);
        QMouseEvent m(QEvent::MouseMove, r.px(to), r.px(to), Qt::NoButton, Qt::LeftButton, Qt::NoModifier); QApplication::sendEvent(r.v, &m);
        { QEventLoop loop; QTimer::singleShot(500, &loop, &QEventLoop::quit); loop.exec(); }   // past the drag auto-constraint delay
        QMouseEvent rl(QEvent::MouseButtonRelease, r.px(to), r.px(to), Qt::LeftButton, Qt::NoButton, Qt::NoModifier); QApplication::sendEvent(r.v, &rl);
        CHECK(near(r.sk.find(l)->p2, to, 1e-6), "dropped at the cursor: %g %g", r.sk.find(l)->p2.x(), r.sk.find(l)->p2.y());
    }
    {   // 828b41a719: text dialog "Text", "Font", "Size by" Height / Width
        Rig r(0, noSnap());
        r.v->setTool(SketchView::DrawText);
        bool seen = false;
        QTimer::singleShot(0, [&] {
            if (auto *d = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                QStringList labels; for (auto *lb : d->findChildren<QLabel *>()) labels << lb->text();
                QRadioButton *w = nullptr; int radios = 0;
                for (auto *rb : d->findChildren<QRadioButton *>()) { ++radios; if (rb->text() == "&Width") w = rb; }
                seen = labels.contains("&Text") && labels.contains("&Font") && labels.contains("Size by") && radios == 2 && w;
                if (auto *e = d->findChild<QPlainTextEdit *>()) e->setPlainText("Hi");
                if (w) w->setChecked(true);
                d->accept();
            }
        });
        r.click({5, 5}); r.click({35, 5});
        const Geo *t = r.last(Geo::Text);
        CHECK(seen && t && !t->textHeightMode, "FreeCAD main's text dialog; Width picked there");
    }

    {   // m37: the Constraints panel always says how many there are (numbers have gaps after deletions)
        Sketch s;
        Geo l; l.type = Geo::Line; l.p1 = {0, 0}; l.p2 = {10, 3};
        const int a = s.add(l);
        Constraint c; c.type = Constraint::Horizontal; c.refs = {Ref{a, Edge}};
        const int h = s.addConstraint(c);
        c.type = Constraint::Distance; c.value = 10; s.addConstraint(c);
        s.removeConstraint(h);
        c.type = Constraint::Vertical; s.addConstraint(c);   // number 3, two constraints
        ConstraintPanel panel;
        Sketch solved = s;
        panel.refresh(s, Solver::solve(solved));
        bool said = false;
        for (auto *lb : panel.findChildren<QLabel *>()) said |= lb->text().contains("· 2 constraints");
        CHECK(said && s.constraints.last().id == 3, "total shown");
    }

    // ---- m37: reordering groups (Up / Down buttons, Ctrl+Up / Down, context menu, drag and drop) ----
    {
        Sketch s;
        s.groups[0].name = "back";
        const int mid = s.addGroup("middle"), front = s.addGroup("front");
        const int back = s.groups[0].id;
        Geo l; l.type = Geo::Line; l.p1 = {0, 0}; l.p2 = {10, 0};
        for (int g : {back, mid, front}) { l.group = g; s.add(l); l.p1.ry() += 5; l.p2.ry() += 5; }
        auto order = [&] { QVector<int> o; for (const Group &g : s.groups) o << g.id; return o; };
        CHECK(!s.moveGroup(back, 0) && order() == (QVector<int>{back, mid, front}), "no move to its own place");
        CHECK(s.moveGroup(front, 0) && order() == (QVector<int>{front, back, mid}), "front to the top");
        CHECK(s.moveGroup(front, 99) && order() == (QVector<int>{back, mid, front}), "clamped to the bottom");
        GroupPanel panel;
        QObject::connect(&panel, &GroupPanel::moveGroup, [&](int g, int i) { s.moveGroup(g, i); panel.refresh(s); });
        panel.resize(400, 300);
        panel.show();
        panel.refresh(s);
        auto *tree = panel.findChild<QTreeWidget *>();
        auto *up = panel.findChild<QToolButton *>("groupUp");
        auto *down = panel.findChild<QToolButton *>("groupDown");
        auto settle = [] { QEventLoop loop; QTimer::singleShot(20, &loop, &QEventLoop::quit); loop.exec(); };
        tree->setCurrentItem(tree->topLevelItem(2));   // "front"
        up->click(); settle();
        CHECK(order() == (QVector<int>{back, front, mid}), "Up button");
        CHECK(tree->currentItem() && tree->currentItem()->data(0, Qt::UserRole).toInt() == front, "the moved group stays current");
        up->click(); settle();
        CHECK(order() == (QVector<int>{front, back, mid}), "Up again");
        up->click(); settle();
        CHECK(order() == (QVector<int>{front, back, mid}), "at the top: nothing");
        down->click(); settle();
        CHECK(order() == (QVector<int>{back, front, mid}), "Down button");
        {   // Ctrl+Down / Ctrl+Up on the list
            panel.activateWindow(); tree->setFocus(); settle();
            auto ctrl = [&](int k) {
                QKeyEvent so(QEvent::ShortcutOverride, k, Qt::ControlModifier); QApplication::sendEvent(tree, &so);
                QKeyEvent kp(QEvent::KeyPress, k, Qt::ControlModifier); QApplication::sendEvent(tree, &kp);
                settle();
            };
            ctrl(Qt::Key_Down);
            CHECK(order() == (QVector<int>{back, mid, front}), "Ctrl+Down");
            ctrl(Qt::Key_Up);
            CHECK(order() == (QVector<int>{back, front, mid}), "Ctrl+Up");
        }
        {   // context menu: Move to bottom (front), then Move to top (back)
            auto viaMenu = [&](const QString &what) {
                bool found = false;
                QTimer::singleShot(30, [&] {
                    if (auto *m = qobject_cast<QMenu *>(QApplication::activePopupWidget())) {
                        for (QAction *a : m->actions()) if (a->text() == what && a->isEnabled()) { found = true; a->trigger(); }
                        m->close();
                    }
                });
                emit tree->customContextMenuRequested(tree->visualItemRect(tree->currentItem()).center());
                settle();
                return found;
            };
            CHECK(viaMenu("Move to bottom (front)") && order() == (QVector<int>{back, mid, front}), "menu: to the bottom");
            CHECK(viaMenu("Move to top (back)") && order() == (QVector<int>{front, back, mid}), "menu: to the top");
            CHECK(viaMenu("Move down") && order() == (QVector<int>{back, front, mid}), "menu: down");
            tree->setCurrentItem(tree->topLevelItem(2));
        }
        // drag and drop: "middle" (row 2) dropped above row 0
        tree->setCurrentItem(tree->topLevelItem(2));
        auto *mime = new QMimeData; mime->setData("application/x-qabstractitemmodeldatalist", QByteArray());
        const QRect r0 = tree->visualItemRect(tree->topLevelItem(0));
        const QPointF at(r0.center().x(), r0.top() + 1);
        QDragEnterEvent de(at.toPoint(), Qt::MoveAction, mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(tree->viewport(), &de);   // makes the list the drop target
        QDragMoveEvent dm(at.toPoint(), Qt::MoveAction, mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(tree->viewport(), &dm);   // sets the drop indicator
        QDropEvent drop(at, Qt::MoveAction, mime, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(tree->viewport(), &drop);
        settle();
        CHECK(order() == (QVector<int>{mid, back, front}), "dragged to the top: %d %d %d", order()[0], order()[1], order()[2]);
        delete mime;
        // saved and loaded in that order; the SVG export stacks them so
        Sketch back2; QString err;
        CHECK(back2.fromJson(s.toJson(), &err) && back2.groups.size() == 3 && back2.groups[0].id == mid && back2.groups[2].id == front, "order saved");
        ExportOptions eo;
        const QString svg = exportSvg(s, eo);
        CHECK(svg.indexOf("id=\"middle\"") < svg.indexOf("id=\"back\"") && svg.indexOf("id=\"back\"") < svg.indexOf("id=\"front\""), "export follows the list");
    }

    {   // m41: Help > Associate .cov files (written to a temporary folder; no desktop tools run)
        QTemporaryDir tmp;
        const QString data = tmp.path() + "/share", program = "/home/me/Apps/Constraint Vector \"test\".AppImage";
        // installed icon themes: one with file-type folders (fixed 16 and 48, scalable, a 2x one and an
        // app folder that are left alone), a cursor theme, and hicolor (handled on its own)
        const QString sys = tmp.path() + "/sysicons";
        auto theme = [&](const QString &name, const QByteArray &index) {
            QDir().mkpath(sys + "/" + name);
            QFile f(sys + "/" + name + "/index.theme"); f.open(QIODevice::WriteOnly); f.write(index);
        };
        theme("Mint-Y", "[Icon Theme]\nName=Mint-Y\nInherits=Adwaita,hicolor\nDirectories=mimes/16,mimes@2/16,mimes/48,mimes/scalable,apps/48\n\n"
                        "[mimes/16]\nSize=16\nContext=MimeTypes\nType=Fixed\n\n[mimes@2/16]\nSize=16\nScale=2\nContext=MimeTypes\nType=Fixed\n\n"
                        "[mimes/48]\nSize=48\nContext=MimeTypes\nType=Fixed\n\n[mimes/scalable]\nSize=64\nContext=MimeTypes\nType=Scalable\n\n"
                        "[apps/48]\nSize=48\nContext=Applications\nType=Fixed\n");
        theme("DMZ-White", "[Icon Theme]\nName=DMZ (White)\nComment=cursors\n");
        theme("hicolor", "[Icon Theme]\nDirectories=48x48/mimetypes\n[48x48/mimetypes]\nSize=48\nContext=MimeTypes\nType=Fixed\n");
        CHECK(!DesktopIntegration::isAssociated(program, data), "not associated yet");
        const DesktopIntegration::Result r = DesktopIntegration::associate(program, data, false, {sys});
        CHECK(r.ok && r.ran.isEmpty(), "associated: %s", qPrintable(r.error));
        CHECK(r.written.size() == 2 * 10 + 2 + 3, "files written: %d", int(r.written.size()));
        const QImage t16(data + "/icons/Mint-Y/mimes/16/application-x-constraint-vector.png"), t48(data + "/icons/Mint-Y/mimes/48/application-x-constraint-vector.png");
        CHECK(t16.width() == 16 && t48.width() == 48 && QFile::exists(data + "/icons/Mint-Y/mimes/scalable/application-x-constraint-vector.svg")
              && !QDir(data + "/icons/Mint-Y/mimes@2").exists() && !QDir(data + "/icons/Mint-Y/apps").exists() && !QDir(data + "/icons/DMZ-White").exists(),
              "the .cov icon inside the installed theme's file-type folders only");
        QFile d(data + "/applications/constraint-vector.desktop");
        const QString entry = d.open(QIODevice::ReadOnly) ? QString::fromUtf8(d.readAll()) : QString();
        CHECK(entry.contains("\nExec=\"/home/me/Apps/Constraint Vector \\\"test\\\".AppImage\" %f\n")
              && entry.contains("\nX-ConstraintVector-Program=" + program + "\n") && !entry.contains("TryExec") && entry.contains("\nIcon=constraint-vector\n")
              && entry.contains("MimeType=application/x-constraint-vector;") && entry.count("Exec=") == 1,
              "menu entry: %s", qPrintable(entry));
        QFile m(data + "/mime/packages/constraint-vector.xml");
        CHECK(m.open(QIODevice::ReadOnly) && m.readAll().contains("<icon name=\"application-x-constraint-vector\"/>"), "file type with its icon");
        bool icons = true;
        for (int size : {16, 22, 24, 32, 48, 64, 128, 256, 512})
            for (const QString kind : {"apps/constraint-vector", "mimetypes/application-x-constraint-vector"}) {
                const QImage img(QString("%1/icons/hicolor/%2x%2/%3.png").arg(data).arg(size).arg(kind));
                icons = icons && img.width() == size && img.height() == size && qAlpha(img.pixel(size / 2, size / 2)) > 0;
            }
        CHECK(icons && QFile::exists(data + "/icons/hicolor/scalable/mimetypes/application-x-constraint-vector.svg"), "icons, every size");
        CHECK(DesktopIntegration::isAssociated(program, data) && !DesktopIntegration::isAssociated("/elsewhere/cov.AppImage", data),
              "associated with that program only");
        CHECK(DesktopIntegration::associate("/elsewhere/cov.AppImage", data, false, {sys}).ok
              && DesktopIntegration::isAssociated("/elsewhere/cov.AppImage", data), "again from a new place");
        CHECK(DesktopIntegration::integratedProgram(data) == "/elsewhere/cov.AppImage", "integrated program read back");
        // Remove: everything written goes, and only our own default line in mimeapps.list
        const QString apps = tmp.path() + "/mimeapps.list";
        { QFile f(apps); f.open(QIODevice::WriteOnly); f.write("[Default Applications]\ntext/plain=gedit.desktop\napplication/x-constraint-vector=constraint-vector.desktop\n"); }
        const DesktopIntegration::Result gone = DesktopIntegration::remove(data, false, apps);
        QStringList left;
        QDirIterator it(data, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) left << it.next();
        QFile fa(apps); fa.open(QIODevice::ReadOnly);
        const QByteArray appsNow = fa.readAll();
        CHECK(gone.ok && left.isEmpty() && DesktopIntegration::integratedProgram(data).isEmpty() && !QDir(data + "/icons/Mint-Y").exists(),
              "removed: %d files left", int(left.size()));
        CHECK(appsNow.contains("text/plain=gedit.desktop") && !appsNow.contains("constraint-vector"), "other defaults kept: %s", appsNow.constData());
        CHECK(DesktopIntegration::remove(data, false, apps).ok, "remove twice is fine");
        // when it starts: offered once to an AppImage, follows a moved AppImage, never automatic otherwise
        using SA = DesktopIntegration::StartAction;
        CHECK(DesktopIntegration::startAction(true, false, "", "/a.AppImage", false) == SA::Ask, "first start: ask");
        CHECK(DesktopIntegration::startAction(true, true, "", "/a.AppImage", false) == SA::Nothing, "asked before: no");
        CHECK(DesktopIntegration::startAction(false, false, "", "/build/cov", false) == SA::Nothing, "not an AppImage: no");
        CHECK(DesktopIntegration::startAction(true, true, "/a.AppImage", "/a.AppImage", true) == SA::Nothing, "already this one");
        CHECK(DesktopIntegration::startAction(true, true, "/old/a.AppImage", "/new/a.AppImage", false) == SA::Refresh, "moved: follow");
        CHECK(DesktopIntegration::startAction(true, true, "/other/a.AppImage", "/new/a.AppImage", true) == SA::Nothing, "another copy still there: leave it");
        qputenv("APPIMAGE", "/x/Constraint_Vector-x86_64.AppImage");
        CHECK(DesktopIntegration::programPath() == "/x/Constraint_Vector-x86_64.AppImage", "starts the AppImage");
        qunsetenv("APPIMAGE");
        CHECK(DesktopIntegration::programPath() == QCoreApplication::applicationFilePath(), "else this program");
    }

    if (failures) { std::printf("%d drawing test(s) FAILED\n", failures); return 1; }
    std::printf("all drawing tests passed\n");
    return 0;
}
