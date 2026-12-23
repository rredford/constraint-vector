// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
// The final test drawing: a 1960s robot, full body, built the way a person would build it. The
// drawing tools are driven through the canvas with mouse clicks (and the M key / tool options),
// the editing tools (fillet, chamfer, trim, split, extend, offset, mirror, copy/paste, group move)
// are the same functions the canvas calls, and constraints are added through the canvas's
// selection + Constrain command where that's natural. After every part the whole sketch must
// solve with no conflicting or redundant constraints and nothing left free; at the end every
// group must also be fully constrained on its own (edit only that group), every tool and every
// constraint type must have been used, and the result is saved to examples/robot/.
#include <functional>
#include "Export.h"
#include "Curves.h"
#include "FcstdExport.h"
#include "FcstdImport.h"
#include <QTemporaryDir>
#include "Sketch.h"
#include "SketchTools.h"
#include "SketchView.h"
#include "DimensionTool.h"
#include "Solver.h"
#include <QApplication>
#include <QDialog>
#include <QCheckBox>
#include <QPlainTextEdit>
#include <QDir>
#include <QTimer>
#include <QFile>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QRadioButton>
#include "GroupPanel.h"
#include <QTreeWidget>
#include <QToolButton>
#include <QMenu>
#include <QEventLoop>
#include <cmath>
#include <cstdio>

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { ++failures; std::printf("FAIL %s:%d: %s  ", __FILE__, __LINE__, #cond); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

namespace {
constexpr double kDeg = M_PI / 180;

struct Robot {
    Sketch sk;
    SketchView *v;
    QPointF viewCenter{0, 10};
    double zoom = 8;   // 8 px/mm: the 8 px pick radius is 1 mm, so clicks only join what they mean to
    QSet<QString> toolsUsed;

    Robot()
    {
        sk.viewCenter = viewCenter;
        sk.viewZoom = zoom;
        v = new SketchView(&sk);
        v->resize(800, 600);
        v->setOnViewParameters(0);
        SketchView::SnapSettings snap; snap.enabled = false;   // exact clicks; constraints are added on purpose
        v->setSnapSettings(snap);
    }
    ~Robot() { delete v; }

    // ---- the canvas ----
    QPointF px(QPointF w) const { return {400 + (w.x() - viewCenter.x()) * zoom, 300 - (w.y() - viewCenter.y()) * zoom}; }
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
    void key(int k, const QString &text = {})
    {
        QKeyEvent e(QEvent::KeyPress, k, Qt::NoModifier, text);
        QApplication::sendEvent(v, &e);
    }
    // Draw with a tool: the clicks, returns the ids of what it made.
    QVector<int> draw(SketchView::Tool t, const QVector<QPointF> &clicks, const QString &name, bool enter = false)
    {
        v->setTool(t);
        const int before = sk.nextId, cBefore = sk.nextConstraintId;
        for (QPointF c : clicks) click(c);
        if (enter) key(Qt::Key_Return, "\r");
        toolsUsed << name;
        if (qEnvironmentVariableIsSet("CV_ROBOT_DEBUG"))
            for (int i = 0; i < sk.constraints.size(); ++i)
                if (sk.constraints[i].id >= cBefore) std::printf("  %s made #%d %s\n", qPrintable(name), sk.constraints[i].id, qPrintable(Constraint::typeName(sk.constraints[i].type)));
        return made(before);
    }
    QVector<int> made(int before) const
    {
        QVector<int> out;
        for (int id = before; id < sk.nextId; ++id) if (sk.find(id)) out << id;
        return out;
    }
    // Look at a part (as a person would pan there before drawing it).
    void view(QPointF c) { viewCenter = c; sk.viewCenter = c; sk.viewZoom = zoom; v->syncFromSketch(); }
    int group(const QString &name) { const int g = sk.addGroup(name); sk.activeGroup = g; return g; }

    // ---- constraints ----
    Constraint &last() { return sk.constraints.last(); }
    // Directly, as the tools themselves do.
    int add(Constraint::Type t, QVector<Ref> refs, double value = 0, const QString &name = {}, const QString &expr = {})
    {
        Constraint c; c.type = t; c.refs = refs; c.value = value; c.name = name; c.expression = expr;
        if (t == Constraint::Angle) c.value = value * kDeg;
        return sk.addConstraint(c);
    }
    // Through the canvas: select, then the Constrain command (dimensions take the measured value,
    // then the wanted one is set, as typing it in the dialog would).
    int ui(Constraint::Type t, QVector<Ref> refs, double value = NAN, const QString &name = {}, const QString &expr = {})
    {
        const int before = sk.nextConstraintId;
        v->setTool(SketchView::Select);
        v->setSelection(refs);
        // the value dialog: OK as it opens (the measured value), the wanted value is set below
        QTimer::singleShot(0, [] { if (auto *d = qobject_cast<QDialog *>(QApplication::activeModalWidget())) d->accept(); });
        v->applyConstraint(t);
        if (sk.nextConstraintId == before) { std::printf("  ui: %s on %d refs made nothing\n", qPrintable(Constraint::typeName(t)), int(refs.size())); ++failures; return 0; }
        Constraint &c = last();
        if (!std::isnan(value)) c.value = t == Constraint::Angle ? value * kDeg : value;
        if (!name.isEmpty()) c.name = name;
        if (!expr.isEmpty()) c.expression = expr;
        v->setSelection({});
        return c.id;
    }
    // A spot near `want` at least 2 mm from every element (so a click there hits nothing); `ok`
    // can demand more of it.
    QPointF emptySpot(QPointF want, const std::function<bool(QPointF)> &ok = {})
    {
        for (double r = 0; r < 40; r += 0.5)
            for (int k = 0; k < 16; ++k) {
                const QPointF p = want + r * QPointF(std::cos(k * M_PI / 8), std::sin(k * M_PI / 8));
                if (ok && !ok(p)) continue;
                bool clear = true;
                for (const Geo &g : sk.geometry) if (g.distanceTo(p) < 2.0) { clear = false; break; }
                if (clear) return p;
            }
        return want;
    }
    // FreeCAD's Dimension tool (D), with the mouse: click the picks, press M `presses` times,
    // click empty space at `finish` (where the label goes); the value dialogs are OK'd as they
    // open. Returns the new constraints.
    QVector<int> dimension(const QVector<QPointF> &picks, int presses, QPointF finish)
    {
        const int before = sk.nextConstraintId;
        v->setTool(SketchView::Dimension);
        for (QPointF p : picks) click(p);
        for (int i = 0; i < presses; ++i) key(Qt::Key_M, "m");
        move(finish);
        for (int i = 0; i < 4; ++i)
            QTimer::singleShot(10 * (i + 1), [] { if (auto *d = qobject_cast<QDialog *>(QApplication::activeModalWidget())) d->accept(); });
        click(finish);
        v->setTool(SketchView::Select);
        QVector<int> ids;
        for (const Constraint &c : sk.constraints) if (c.id >= before) ids << c.id;
        if (ids.isEmpty()) { std::printf("  dimension tool made nothing\n"); ++failures; }
        toolsUsed << "dimension tool";
        return ids;
    }
    // Drag a point and drop it (press, a few moves, release), as with the mouse.
    void dragPoint(QPointF from, QPointF to)
    {
        move(from);
        QMouseEvent p(QEvent::MouseButtonPress, px(from), px(from), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(v, &p);
        for (int k = 1; k <= 6; ++k) {
            const QPointF at = from + (to - from) * k / 6.0;
            QMouseEvent m(QEvent::MouseMove, px(at), px(at), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(v, &m);
        }
        QMouseEvent r(QEvent::MouseButtonRelease, px(to), px(to), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(v, &r);
    }
    // Fill the text tool's dialog when it opens (words, bold), as a person would type them.
    // sizeBy (m36, FreeCAD main's dialog): "&Height" or "&Width" picked there, empty: as the tool set it
    void typeInTextDialog(const QString &words, bool bold, const QString &sizeBy = {})
    {
        QApplication::processEvents();   // an earlier "accept the dialog" timer that found none must not take this one
        QTimer::singleShot(0, [words, bold, sizeBy] {
            auto *d = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!d) return;
            if (auto *e = d->findChild<QPlainTextEdit *>()) e->setPlainText(words);
            for (QCheckBox *c : d->findChildren<QCheckBox *>()) if (c->text() == "Bold") c->setChecked(bold);
            for (QRadioButton *r : d->findChildren<QRadioButton *>()) if (r->text() == sizeBy) r->setChecked(true);
            d->accept();
        });
    }
    void lock(Ref r) { const QPointF p = sk.pointAt(r); Constraint c; c.type = Constraint::Lock; c.refs = {r}; c.value = p.x(); c.value2 = p.y(); sk.addConstraint(c); }
    double len(int line) const { const Geo *g = sk.find(line); return QLineF(g->p1, g->p2).length(); }
    QPointF pt(Ref r) const { return sk.pointAt(r); }

    // ---- checks ----
    // The whole sketch: solves, nothing conflicting or redundant, nothing free.
    void step(const char *part)
    {
        Sketch c = sk;
        SolveResult r = Solver::solve(c);
        const bool ok = r.ok && r.conflicting.isEmpty() && r.redundant.isEmpty() && r.dof == 0 && r.exprErrors.isEmpty() && r.paramErrors.isEmpty();
        for (auto it = r.exprErrors.begin(); it != r.exprErrors.end(); ++it) std::printf("    formula #%d: %s\n", it.key(), qPrintable(it.value()));
        if (!ok) {
            std::printf("FAIL after %s: ok %d dof %d conflicting %d redundant %d\n", part, r.ok, r.dof, int(r.conflicting.size()), int(r.redundant.size()));
            for (int id : r.redundant) if (const Constraint *k = sk.findConstraint(id)) {
                std::printf("    redundant #%d %s:", id, qPrintable(Constraint::typeName(k->type)));
                for (const Ref &x : k->refs) std::printf(" %d.%d(%s)", x.geo, x.pos, sk.find(x.geo) ? qPrintable(Sketch::typeLabel(*sk.find(x.geo))) : "axis");
                std::printf("\n");
            }
            for (int id : r.conflicting) if (const Constraint *k = sk.findConstraint(id)) std::printf("    conflicting #%d %s\n", id, qPrintable(Constraint::typeName(k->type)));
            for (int id : r.freeGeos) if (const Geo *g = sk.find(id)) std::printf("    free: %d %s\n", id, qPrintable(Sketch::typeLabel(*g)));
            ++failures;
        }
        double moved = 0;   // the drawing is already where its constraints put it
        for (int i = 0; i < sk.geometry.size(); ++i) {
            const Geo &a = sk.geometry[i], &b = c.geometry[i];
            for (QPointF d : {a.p1 - b.p1, a.p2 - b.p2, a.center - b.center}) {
                const double m = std::hypot(d.x(), d.y());
                if (m > 1e-6) std::printf("    moved: %d %s by %g\n", a.id, qPrintable(Sketch::typeLabel(a)), m);
                moved = std::max(moved, m);
            }
        }
        if (moved > 1e-6) { std::printf("FAIL after %s: solving moved the drawing by %g mm\n", part, moved); ++failures; }
        sk = c;   // keep the solved values (ids unchanged)
        view(viewCenter);
    }
};
} // namespace

int main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    Robot R;
    Sketch &sk = R.sk;
    const Ref V{kVAxis, Edge};
    using C = Constraint;
    using T = SketchView::Tool;
    auto E = [](int id) { return Ref{id, Edge}; };
    auto S = [](int id) { return Ref{id, Start}; };
    auto En = [](int id) { return Ref{id, End}; };
    auto M = [](int id) { return Ref{id, Mid}; };

    // Main sizes (Parameters panel): the rest follows by formulas.
    sk.parameters << Parameter{"torso_w", "80 mm", 80} << Parameter{"torso_h", "70 mm", 70} << Parameter{"eye_r", "7 mm", 7}
                  << Parameter{"leg_h", "46 mm", 46};   // lengths: FreeCAD checks units in formulas
    sk.groups[0].name = "feet";
    sk.activeGroup = sk.groups[0].id;

    // ---------------- feet: rounded rectangles, mirrored ----------------
    QVector<int> foot;
    {
        R.v->setTool(T::DrawRect);
        R.v->setToolMethod(0);
        R.v->setRectOptions(true, false);   // rounded corners
        foot = R.draw(T::DrawRect, {{-38, 0}, {-8, 12}, {-8, 9}}, "rectangle (rounded)");
        CHECK(foot.size() == 8, "foot: %d pieces", int(foot.size()));
        R.lock(M(foot[4]));
        R.add(C::Radius, {E(foot[4])}, 3, "foot_r");
        R.add(C::DistanceX, {M(foot[4]), M(foot[5])}, 24);
        R.add(C::DistanceY, {M(foot[5]), M(foot[6])}, 6);
        R.step("left foot");
        QString err;
        const QVector<int> right = Tools::mirror(sk, foot, V, &err);
        R.toolsUsed << "mirror";
        CHECK(right.size() == 8, "mirrored foot: %s", qPrintable(err));
        R.step("feet");
    }
    R.v->setRectOptions(false, false);

    // ---------------- legs: rectangle, knee band (trim), hip chamfer, mirrored ----------------
    const int legsG = R.group("legs");
    R.view({0, 35});
    {
        QVector<int> leg = R.draw(T::DrawRect, {{-30, 12}, {-16, 58}}, "rectangle");
        CHECK(leg.size() == 4, "leg");
        R.lock(S(leg[0]));
        R.add(C::Distance, {E(leg[0])}, 14, "leg_w");
        R.add(C::Distance, {E(leg[1])}, 46, "leg_len", "leg_h");
        R.step("leg");
        // knee band: a line drawn across, trimmed back to the leg's sides
        const QVector<int> band = R.draw(T::DrawLine, {{-34, 36}, {-12, 36}}, "line");
        QString err;
        CHECK(Tools::trim(sk, band[0], {-33, 36}, &err) && Tools::trim(sk, band[0], {-13, 36}, &err), "trim: %s", qPrintable(err));
        R.toolsUsed << "trim";
        R.add(C::DistanceY, {S(band[0])}, 36);
        R.step("knee band");
        // hip: chamfer the outer top corner
        const int before = sk.nextId;
        CHECK(Tools::chamfer(sk, Ref{leg[2], End}, Tools::chamferSizeForSetback(sk, Ref{leg[2], End}, 3), &err), "chamfer: %s", qPrintable(err));
        R.toolsUsed << "chamfer";
        QVector<int> ch = R.made(before);
        for (int id : ch) if (const Geo *g = sk.find(id); g && g->type == Geo::Line && !g->construction) R.add(C::Distance, {E(id)}, R.len(id));
        R.step("hip chamfer");
        QVector<int> all;
        for (const Geo &g : sk.geometry) if (g.group == legsG) all << g.id;
        CHECK(!Tools::mirror(sk, all, V, &err).isEmpty(), "mirror legs: %s", qPrintable(err));
        R.step("legs");
    }

    // ---------------- torso ----------------
    R.group("torso");
    R.view({0, 95});
    {
        // body: rounded rectangle with an inner frame
        R.v->setTool(T::DrawRect);
        R.v->setRectOptions(true, true);
        QVector<int> body = R.draw(T::DrawRect, {{-40, 60}, {40, 130}, {40, 122}, {0, 63}}, "rectangle (rounded frame)");
        R.v->setRectOptions(false, false);
        CHECK(body.size() == 16, "body: %d", int(body.size()));
        R.lock(M(body[4]));
        R.add(C::Radius, {E(body[4])}, 8, "torso_r");
        R.add(C::DistanceX, {M(body[4]), M(body[5])}, 64, {}, "torso_w - 2 * torso_r");
        R.add(C::DistanceY, {M(body[5]), M(body[6])}, 54, {}, "torso_h - 2 * torso_r");
        R.add(C::Radius, {E(body[12])}, 5, {}, "torso_r - 3 mm");
        R.step("body");
        // chest panel: centre-and-corner rectangle (key M switches the method)
        R.v->setTool(T::DrawRect);
        R.v->setToolMethod(0);
        R.key(Qt::Key_M, "m");
        CHECK(R.v->toolMethod() == 1, "M: centre and corner");
        QVector<int> panel = R.draw(T::DrawRect, {{0, 108}, {20, 120}}, "rectangle (centre)");
        R.v->setToolMethod(0);
        CHECK(panel.size() == 5, "panel");
        R.ui(C::PointOnObject, {S(panel[4]), V});
        R.add(C::DistanceY, {S(panel[4])}, 108);
        R.add(C::Distance, {E(panel[0])}, 40);
        R.add(C::Distance, {E(panel[1])}, 24);
        R.step("chest panel");
        // dial: circle by 3 rim points, a needle, an offset ring
        R.v->setTool(T::DrawCircle);
        R.v->setToolMethod(1);
        const int dial = R.draw(T::DrawCircle, {{-18, 106}, {-12, 112}, {-6, 106}}, "circle (3 points)").value(0);
        R.v->setToolMethod(0);
        R.lock(M(dial));
        R.ui(C::Diameter, {E(dial)}, 12, "dial_d");
        const int needle = R.draw(T::DrawLine, {{-12, 106}, {-8, 110}}, "line").value(0);
        CHECK(sk.constraints.last().type == C::Coincident, "needle starts on the dial centre (auto constraint)");
        R.ui(C::Angle, {E(needle)}, 45);
        R.add(C::Distance, {E(needle)}, R.len(needle));
        R.step("dial");
        QString err;
        const QVector<int> ring = Tools::offset(sk, {dial}, -1.5, true, &err);   // a ring 1.5 mm outside (the side is the sign)
        R.toolsUsed << "offset";
        CHECK(!ring.isEmpty(), "offset: %s", qPrintable(err));
        if (!ring.isEmpty()) R.add(C::Radius, {E(ring[0])}, sk.find(ring[0])->r);
        R.step("dial ring");
        // meter: arc slot
        const QPointF mc(10, 104);
        R.v->setTool(T::DrawArcSlot);
        const int before = sk.nextId;
        R.click(mc);
        R.click(mc + 7 * QPointF(std::cos(30 * kDeg), std::sin(30 * kDeg)));
        for (int a = 40; a <= 150; a += 10) R.move(mc + 7 * QPointF(std::cos(a * kDeg), std::sin(a * kDeg)));
        R.click(mc + 7 * QPointF(std::cos(150 * kDeg), std::sin(150 * kDeg)));
        R.click(mc + QPointF(0, 9));
        R.toolsUsed << "arc slot";
        const QVector<int> meter = R.made(before);
        CHECK(meter.size() == 4, "meter: %d", int(meter.size()));
        R.lock(M(meter[0]));
        R.lock(S(meter[0]));
        R.ui(C::Angle, {E(meter[0])}, 120);
        R.add(C::Radius, {E(meter[1])}, sk.find(meter[1])->r);
        R.step("meter");
        // buttons: one circle, copied and pasted twice
        const int b1 = R.draw(T::DrawCircle, {{-10, 88}, {-7, 88}}, "circle").value(0);
        const QJsonObject frag = Tools::copyFragment(sk, {b1});
        const int b2 = Tools::pasteFragment(sk, frag, {10, 0}).value(0), b3 = Tools::pasteFragment(sk, frag, {20, 0}).value(0);
        R.toolsUsed << "copy/paste";
        R.lock(M(b1));
        R.add(C::Radius, {E(b1)}, 3);
        R.add(C::Equal, {E(b1), E(b2)});
        R.add(C::Equal, {E(b1), E(b3)});
        R.ui(C::Distance, {E(b1), E(b2)}, 4);   // circle to circle: 4 mm apart (so the middle one is on the axis)
        R.add(C::Horizontal, {M(b1), M(b2)});
        R.ui(C::Symmetric, {M(b1), M(b3), M(b2)});
        R.step("buttons");
        // belt: a line across the frame, split in the middle; a strap extended up to it
        const int belt = R.draw(T::DrawLine, {{-37, 74}, {37, 74}}, "line").value(0);
        R.add(C::PointOnObject, {S(belt), E(body[11])});
        R.add(C::PointOnObject, {En(belt), E(body[9])});
        R.add(C::DistanceY, {S(belt)}, 74);
        R.step("belt");
        CHECK(Tools::split(sk, belt, {0, 74}, &err), "split: %s", qPrintable(err));
        R.toolsUsed << "split";
        R.add(C::PointOnObject, {En(belt), V});   // the split point: on the centre line
        R.step("belt split");
        const int strap = R.draw(T::DrawLine, {{25, 64}, {25, 70}}, "line").value(0);
        CHECK(Tools::extend(sk, strap, {25, 70}, &err), "extend: %s", qPrintable(err));
        R.toolsUsed << "extend";
        R.lock(S(strap));
        R.step("strap");
        // a periodic B-spline light (control points) and rivets (points)
        const QVector<int> light = R.draw(T::DrawBSplinePeriodic, {{24, 110}, {28, 116}, {32, 110}, {28, 104}}, "periodic B-spline", true);
        CHECK(light.size() == 1, "light");
        for (int k = 0; k < 4; ++k) R.lock(Ref{light[0], kPoleBase + k});
        QVector<int> rivets;
        for (QPointF p : {QPointF(-30, 100), QPointF(-30, 80)}) { const int id = R.draw(T::DrawPoint, {p}, "point").value(0); R.lock(S(id)); rivets << id; }
        CHECK(!Tools::mirror(sk, rivets, V, &err).isEmpty(), "mirror rivets: %s", qPrintable(err));
        R.step("torso details");
    }

    // ---------------- badge: a text with a frame, built at the origin, then the group moved ----------------
    const int badgeG = R.group("badge");
    R.view({0, -27});
    {
        // the text tool (FreeCAD 26.3): two clicks for its line (width mode: along the bottom), then
        // the words and the style in the dialog
        // (m36: width picked in the dialog's "Size by", FreeCAD main's text dialog; the tool is in height mode)
        R.v->setTool(T::DrawText);
        R.v->setToolMethod(0);
        R.typeInTextDialog("RX-60", true, "&Width");
        const QVector<int> badge = R.draw(T::DrawText, {{-8, -29}, {8, -29}}, "text (width)");
        R.toolsUsed << "text dialog (size by)";
        int text = 0, handle = 0;
        for (int id : badge) { const Geo *g = sk.find(id); if (g->type == Geo::Text) text = id; if (g->type == Geo::Line) handle = id; }
        CHECK(text && handle && sk.find(text)->text == "RX-60" && sk.find(text)->bold && sk.find(text)->textHandle == handle && !sk.find(text)->textHeightMode,
              "badge text: %d %d '%s' bold %d handle %d height %d", text, handle, text ? qPrintable(sk.find(text)->text) : "", text ? sk.find(text)->bold : 0, text ? sk.find(text)->textHandle : 0, text ? sk.find(text)->textHeightMode : 0);
        R.toolsUsed << "text";
        R.ui(C::Block, {E(handle)});   // its line is the text's place and size
        const QVector<int> frame = R.draw(T::DrawRect, {{-11, -30}, {11, -25}}, "rectangle");   // built below the feet, out of the way
        R.lock(S(frame[0]));
        R.add(C::Distance, {E(frame[0])}, 22);
        R.add(C::Distance, {E(frame[1])}, 5);
        R.step("badge");
        QStringList notes;
        Tools::transformGroup(sk, badgeG, {0, 151.5}, 0, Tools::groupCenter(sk, badgeG), &notes);
        R.toolsUsed << "group move";
        R.step("badge moved");
    }

    // ---------------- neck: two slots ----------------
    R.group("neck");
    R.view({0, 140});
    {
        const QVector<int> s1 = R.draw(T::DrawSlot, {{-8, 135}, {8, 135}, {0, 138}}, "slot");
        CHECK(s1.size() == 4, "slot");
        R.lock(M(s1[0]));
        R.add(C::DistanceX, {M(s1[0]), M(s1[1])}, 16);
        R.add(C::Radius, {E(s1[0])}, 3);
        const QVector<int> s2 = R.draw(T::DrawSlot, {{-6, 141}, {6, 141}, {0, 143.5}}, "slot");
        R.add(C::DistanceX, {M(s2[0])}, -6);
        R.add(C::DistanceX, {M(s2[0]), M(s2[1])}, 12);
        R.add(C::DistanceY, {M(s2[0])}, 141);
        R.add(C::Radius, {E(s2[0])}, 2.5);
        R.step("neck");
    }

    // ---------------- head ----------------
    R.group("head");
    R.view({0, 180});
    {
        // box: rounded rectangle by 3 corners (parallel / perpendicular sides)
        R.v->setTool(T::DrawRect);
        R.v->setToolMethod(2);
        R.v->setRectOptions(true, false);
        QVector<int> head = R.draw(T::DrawRect, {{-30, 146}, {30, 146}, {0, 190}, {30, 184}}, "rectangle (3 corners, rounded)");
        R.v->setRectOptions(false, false);
        R.v->setToolMethod(0);
        CHECK(head.size() == 8, "head: %d", int(head.size()));
        R.lock(M(head[4]));
        R.ui(C::Horizontal, {E(head[0])});
        R.add(C::Radius, {E(head[4])}, 6);
        R.add(C::DistanceX, {M(head[4]), M(head[5])}, 48, {}, "torso_w - 32 mm");
        R.add(C::DistanceY, {M(head[5]), M(head[6])}, 32);
        R.step("head box");
        // eye, pupil, brow (3-point arc): left, then mirrored
        const int eye = R.draw(T::DrawCircle, {{-13, 172}, {-6, 172}}, "circle").value(0);
        R.lock(M(eye));
        R.add(C::Radius, {E(eye)}, 7, {}, "eye_r");
        const int pupil = R.draw(T::DrawCircle, {{-13, 172}, {-10, 172}}, "circle").value(0);
        CHECK(sk.constraints.last().type == C::Coincident, "pupil on the eye centre (auto constraint)");
        R.ui(C::Distance, {E(eye), E(pupil)}, NAN, {}, "eye_r * 4 / 7");   // circle inside circle: the pupil's size (r 3)
        const int brow = R.draw(T::DrawArc3, {{-20, 182}, {-6, 182}, {-13, 185}}, "arc (3 points)").value(0);
        R.lock(S(brow));
        R.lock(En(brow));
        R.add(C::Radius, {E(brow)}, sk.find(brow)->r);
        R.step("eye");
        QString err;
        CHECK(!Tools::mirror(sk, {eye, pupil, brow}, V, &err).isEmpty(), "mirror eye: %s", qPrintable(err));
        R.step("eyes");
        // mouth: a framed rectangle and a zigzag polyline
        R.v->setRectOptions(false, true);
        QVector<int> mouth = R.draw(T::DrawRect, {{-16, 151}, {16, 161}, {0, 152.5}}, "rectangle (frame)");
        R.v->setRectOptions(false, false);
        CHECK(mouth.size() == 12, "mouth: %d", int(mouth.size()));
        R.lock(S(mouth[0]));
        R.add(C::Distance, {E(mouth[0])}, 32);
        R.add(C::Distance, {E(mouth[1])}, 10);
        R.add(C::DistanceX, {S(mouth[0]), S(mouth[4])}, 1.5);
        R.step("mouth");
        R.v->setTool(T::DrawPolyline);
        const int zb = sk.nextId;
        for (QPointF p : {QPointF(-12, 154), QPointF(-8, 158), QPointF(-4, 154), QPointF(0, 158), QPointF(4, 154), QPointF(8, 158), QPointF(12, 154)}) R.click(p);
        R.key(Qt::Key_Escape);
        R.toolsUsed << "polyline";
        const QVector<int> zig = R.made(zb);
        CHECK(zig.size() == 6, "zigzag: %d", int(zig.size()));
        R.lock(S(zig[0]));
        for (int id : zig) R.lock(En(id));
        R.step("teeth");
        // ears: hexagons
        R.v->setPolygonSides(6);
        const QVector<int> ear = R.draw(T::DrawPolygon, {{-35, 168}, {-35, 173}}, "polygon");
        CHECK(ear.size() == 7, "ear");
        R.lock(M(ear.last()));
        R.lock(S(ear[0]));
        CHECK(!Tools::mirror(sk, ear, V, &err).isEmpty(), "mirror ear: %s", qPrintable(err));
        R.step("ears");
        // antenna: a line, a ball, a parabolic dish
        const int mast = R.draw(T::DrawLine, {{0, 190}, {0, 203}}, "line").value(0);
        R.ui(C::PointOnObject, {S(mast), E(head[2])});
        R.add(C::PointOnObject, {S(mast), V});
        R.add(C::Distance, {E(mast)}, 13);
        const int ball = R.draw(T::DrawCircle, {{0, 206}, {0, 209}}, "circle").value(0);
        R.ui(C::Distance, {En(mast), E(ball)}, 0.5);   // point to circle: the ball floats over the mast
        R.add(C::PointOnObject, {M(ball), V});
        {   // the ball's radius by the Dimension tool: a circle gives its diameter first, M switches to radius
            const Geo &bg = *sk.find(ball);
            const QVector<int> d = R.dimension({bg.center + bg.r * QPointF(std::cos(0.8), std::sin(0.8))}, 1, R.emptySpot(bg.center + QPointF(9, -1)));
            const Constraint *rc = d.size() == 1 ? sk.findConstraint(d[0]) : nullptr;
            CHECK(rc && rc->type == C::Radius && std::abs(rc->value - 3) < 1e-6 && rc->driving, "dimension tool: ball radius 3");
        }
        // a rivet beside the mast: circle to line distance
        const int rivet = R.draw(T::DrawCircle, {{4, 196}, {5, 196}}, "circle").value(0);
        R.add(C::Radius, {E(rivet)}, 1);
        R.add(C::DistanceY, {M(rivet)}, 196);
        R.ui(C::Distance, {E(rivet), E(mast)}, 3);
        const int dishB = sk.nextId;
        R.draw(T::DrawArcParabola, {{0, 215}, {0, 211}, {-6, 215}, {6, 215}}, "arc of parabola");
        int dish = 0, axis = 0;
        for (int id : R.made(dishB)) { const Geo *g = sk.find(id); if (g->type == Geo::ArcOfParabola) dish = id; if (g->type == Geo::Line) axis = id; }
        R.lock(M(dish));
        R.add(C::Distance, {E(axis)}, 4);
        R.add(C::Vertical, {E(axis)});
        R.add(C::DistanceX, {S(dish)}, R.pt(S(dish)).x());
        R.add(C::DistanceX, {En(dish)}, R.pt(En(dish)).x());
        R.step("antenna");
        // forehead lamp: periodic B-spline through points
        const int lb = sk.nextId;
        R.draw(T::DrawBSplineInterpPeriodic, {{-3, 184}, {0, 187}, {3, 184}, {0, 181}}, "periodic B-spline through points", true);
        int lamp = 0;
        for (int id : R.made(lb)) { const Geo *g = sk.find(id); if (g->type == Geo::Point) R.lock(S(id)); else lamp = id; }
        R.lock(Ref{lamp, kPoleBase + 1});
        R.step("lamp");
        // a speaker on the right cheek: a line and a circle made one rigid group (FreeCAD 26.3
        // Group, K G); only its handle line is constrained, the parts follow it
        const int grille = R.draw(T::DrawLine, {{20, 152}, {26, 152}}, "line").value(0);
        const int cone = R.draw(T::DrawCircle, {{23, 156}, {24.5, 156}}, "circle").value(0);
        const int rg = R.ui(C::RigidGroup, {E(grille), E(cone)});
        const Constraint *rgc = sk.findConstraint(rg);
        CHECK(rgc && rgc->refs.size() == 3, "rigid group");
        const int speaker = rgc ? rgc->refs[0].geo : 0;
        CHECK(speaker && sk.find(speaker)->construction && sk.rigidMembers(speaker).size() == 2, "rigid group handle");
        R.lock(S(speaker));
        R.add(C::Distance, {E(speaker)}, 6);   // 5.5 drawn: the group grows a little
        R.add(C::Angle, {E(speaker)}, 95);     // and leans
        const QPointF coneWas = sk.find(cone)->center;
        CHECK(Solver::solve(sk).ok, "speaker placed");   // the parts follow (the step then checks it stays put)
        CHECK(QLineF(coneWas, sk.find(cone)->center).length() > 0.1 && std::abs(sk.find(cone)->r - 1.5 * 6 / 5.5) < 1e-6, "parts followed the handle");
        R.v->syncFromSketch();
        R.toolsUsed << "rigid group";
        R.step("speaker");
    }

    // ---------------- arms: left arm, then mirrored ----------------
    const int armsG = R.group("arms");
    R.view({-50, 90});
    {
        // shoulder: ellipse (with its axis and focus helpers)
        const int sb = sk.nextId;
        R.draw(T::DrawEllipse, {{-46, 122}, {-40, 122}, {-46, 126}}, "ellipse");
        int shoulder = 0, major = 0, minor = 0;
        for (int id : R.made(sb)) {
            const Geo *g = sk.find(id);
            if (g->type == Geo::Ellipse) shoulder = id;
            for (const Constraint &c : sk.constraints)
                if (c.type == C::InternalAlignment && c.refs[0].geo == id) { if (c.alignment == C::EllipseMajorDiameter) major = id; if (c.alignment == C::EllipseMinorDiameter) minor = id; }
        }
        R.lock(M(shoulder));
        R.add(C::Distance, {E(major)}, 12);
        R.add(C::Distance, {E(minor)}, 8);
        R.add(C::Horizontal, {E(major)});
        R.step("shoulder");
        // upper arm: a slanted slot; elbow: a circle on its end
        const QVector<int> upper = R.draw(T::DrawSlot, {{-48, 116}, {-56, 98}, {-48 - 4 * 18 / std::hypot(8.0, 18.0), 116 + 4 * 8 / std::hypot(8.0, 18.0)}}, "slot");
        R.lock(M(upper[0]));
        R.lock(M(upper[1]));
        R.add(C::Radius, {E(upper[0])}, 4);
        const int elbow = R.draw(T::DrawCircle, {{-56, 98}, {-56, 95}}, "circle").value(0);
        CHECK(sk.constraints.last().type == C::Coincident, "elbow on the slot end (auto constraint)");
        R.add(C::Radius, {E(elbow)}, 3);
        R.step("upper arm");
        // forearm hoses: a B-spline by control points and one through points
        const QVector<int> hose = R.draw(T::DrawBSpline, {{-56, 95}, {-62, 88}, {-52, 82}, {-58, 76}}, "B-spline", true);
        CHECK(hose.size() == 1, "hose");
        R.add(C::PointOnObject, {S(hose[0]), E(elbow)});
        R.add(C::DistanceX, {S(hose[0])}, -56);   // x: at the circle's bottom the y would only touch it
        for (int k = 1; k < 4; ++k) R.lock(Ref{hose[0], kPoleBase + k});
        const int hb = sk.nextId;
        R.draw(T::DrawBSplineInterp, {{-53.5, 95.6}, {-57, 88}, {-50, 82}, {-55, 76}}, "B-spline through points", true);
        int hose2 = 0;
        for (int id : R.made(hb)) { const Geo *g = sk.find(id); if (g->type == Geo::Point) R.lock(S(id)); else hose2 = id; }
        R.lock(Ref{hose2, kPoleBase + 1});
        R.lock(Ref{hose2, kPoleBase + 4});
        R.step("forearm");
        // palm: a polyline box, one corner rounded (fillet), one cut (chamfer)
        R.v->setTool(T::DrawPolyline);
        const int pb = sk.nextId;
        for (QPointF p : {QPointF(-62, 76), QPointF(-62, 68), QPointF(-50, 68), QPointF(-50, 76)}) R.click(p);
        R.key(Qt::Key_Escape);
        const QVector<int> palm = R.made(pb);
        CHECK(palm.size() == 3, "palm: %d", int(palm.size()));
        R.lock(S(palm[0]));
        // round one corner, cut the other, then the sizes (of the lines as they are now)
        QString err;
        const int fil = Tools::fillet(sk, Ref{palm[0], End}, 2, &err);
        R.toolsUsed << "fillet";
        CHECK(fil, "fillet: %s", qPrintable(err));
        R.add(C::Radius, {E(fil)}, 2);
        const int cb = sk.nextId;
        CHECK(Tools::chamfer(sk, Ref{palm[1], End}, Tools::chamferSizeForSetback(sk, Ref{palm[1], End}, 2), &err), "chamfer: %s", qPrintable(err));
        for (int id : R.made(cb)) if (const Geo *g = sk.find(id); g && g->type == Geo::Line && !g->construction) R.add(C::Distance, {E(id)}, R.len(id));
        R.add(C::Distance, {E(palm[0])}, R.len(palm[0]));
        R.add(C::Distance, {E(palm[1])}, R.len(palm[1]));
        R.add(C::Equal, {E(palm[0]), E(palm[2])});
        R.step("palm corners");
        // claws: an arc of hyperbola and an arc of ellipse
        const int kb = sk.nextId;
        R.draw(T::DrawArcHyperbola, {{-55, 62}, {-59, 62}, {-62, 66}, {-62, 58}}, "arc of hyperbola");
        int claw1 = 0, hmaj = 0, hmin = 0;
        for (int id : R.made(kb)) {
            const Geo *g = sk.find(id);
            if (g->type == Geo::ArcOfHyperbola) claw1 = id;
            for (const Constraint &c : sk.constraints)
                if (c.type == C::InternalAlignment && c.refs[0].geo == id) { if (c.alignment == C::HyperbolaMajor) hmaj = id; if (c.alignment == C::HyperbolaMinor) hmin = id; }
        }
        CHECK(claw1 && hmaj && hmin, "hyperbola helpers");
        R.lock(M(claw1));
        R.add(C::Distance, {E(hmaj)}, R.len(hmaj));
        R.add(C::Distance, {E(hmin)}, R.len(hmin));
        R.add(C::Horizontal, {E(hmaj)});
        R.add(C::DistanceY, {S(claw1)}, R.pt(S(claw1)).y());
        R.add(C::DistanceY, {En(claw1)}, R.pt(En(claw1)).y());
        R.step("claw 1");
        // a finger tangent to the claw: Tangent on a line and an arc of hyperbola adds a point on
        // both and a tangent-via-point constraint (FreeCAD's Tangent command)
        const int finger = R.draw(T::DrawLine, {{-56, 73}, {-58.5, 69}}, "line").value(0);
        R.lock(S(finger));
        const int ftan = R.ui(C::Tangent, {E(finger), E(claw1)});
        const Constraint *ft = sk.findConstraint(ftan);
        CHECK(ft && ft->refs.size() == 3 && ft->refs[0].geo == claw1, "finger: tangent via a new point");
        CHECK(Solver::solve(sk).ok, "finger turned tangent");
        {   // the finger's length by the Dimension tool, the label placed diagonally off its end (a length, not dX / dY)
            const Geo &fg = *sk.find(finger);
            const QRectF box = QRectF(fg.p1, fg.p2).normalized();
            auto diagonal = [&](QPointF p) { return (p.x() < box.left() || p.x() > box.right()) && (p.y() < box.top() || p.y() > box.bottom()); };
            const QVector<int> d = R.dimension({(fg.p1 + fg.p2) / 2}, 0, R.emptySpot(QPointF(box.left() - 4, box.bottom() + 4), diagonal));
            const Constraint *lc = d.size() == 1 ? sk.findConstraint(d[0]) : nullptr;
            CHECK(lc && lc->type == C::Distance && lc->refs.size() == 1 && std::abs(lc->value - R.len(finger)) < 1e-6, "dimension tool: finger length");
        }
        {   // m34: FreeCAD's creation modes and label placement
            // reference mode (Toggle driving/reference with nothing selected): the finger's height as a reference, nothing asked
            R.v->setReferenceMode(true);
            const int ref = R.ui(C::DistanceY, {S(finger), Ref{finger, End}});
            R.v->setReferenceMode(false);
            const Constraint *rc = sk.findConstraint(ref);
            CHECK(rc && !rc->driving && std::abs(std::abs(rc->value) - std::abs(sk.find(finger)->p2.y() - sk.find(finger)->p1.y())) < 1e-9, "reference mode: finger height");
            R.toolsUsed << "reference mode";
            // its label dragged to between the finger's ends (FreeCAD places labels anywhere)
            R.v->syncFromSketch();
            R.v->grab();   // labels are picked where they were drawn
            const Dimension::LinearPlacement L = Dimension::placeLinear(sk, *rc, 44.0 / R.zoom);
            const QPointF fa = sk.find(finger)->p1, fb = sk.find(finger)->p2;
            const QPointF between((fa.x() + fb.x()) / 2, L.text.y());
            R.dragPoint(L.text, between);
            const Dimension::LinearPlacement L2 = Dimension::placeLinear(sk, *sk.findConstraint(ref), 44.0 / R.zoom);
            CHECK(std::abs(L2.lineA.x() - between.x()) < 1e-6 && L2.lineA.x() < std::max(fa.x(), fb.x()) && L2.lineA.x() > std::min(fa.x(), fb.x()),
                  "label between the points: %g", L2.lineA.x());
            R.toolsUsed << "label between points";
            // construction mode (Toggle construction with nothing selected): a construction line along the finger's side
            R.v->setConstructionMode(true);
            const int cl = R.draw(T::DrawLine, {{-61, 73}, {-63, 69.5}}, "line").value(0);
            R.v->setConstructionMode(false);
            CHECK(cl && sk.find(cl)->construction, "construction mode: construction line");
            R.lock(S(cl)); R.lock(Ref{cl, End});
            R.toolsUsed << "construction mode";
        }
        R.v->syncFromSketch();
        R.toolsUsed << "tangent via point (arc of hyperbola)";
        R.step("finger");
        {   // m36 (FreeCAD 26.3's Perpendicular, missing in cov until m36): a thumb perpendicular to the claw
            const int thumb = R.draw(T::DrawLine, {{-64, 63}, {-69, 64}}, "line").value(0);
            R.lock(S(thumb));
            const int tp = R.ui(C::Perpendicular, {E(thumb), E(claw1)});
            const Constraint *tc = sk.findConstraint(tp);
            CHECK(tc && tc->refs.size() == 3 && tc->refs[0].geo == claw1, "thumb: perpendicular via a new point");
            CHECK(Solver::solve(sk).ok, "thumb turned perpendicular");
            R.add(C::Distance, {E(thumb)}, R.len(thumb));
            R.toolsUsed << "perpendicular via point (arc of hyperbola)";
            R.step("thumb");
        }
        const int eb = sk.nextId, ecb = sk.nextConstraintId;
        R.v->setTool(T::DrawArcEllipse);
        R.click({-52, 62}); R.click({-48, 62}); R.click({-50, 62 + std::sqrt(3.0)});   // a rim point off the minor axis (the arc starts there)
        for (int a = 50; a >= -60; a -= 10) R.move(QPointF(-52, 62) + QPointF(4 * std::cos(a * kDeg), 2 * std::sin(a * kDeg)));
        R.click(QPointF(-52, 62) + QPointF(4 * std::cos(-60 * kDeg), 2 * std::sin(-60 * kDeg)));
        R.toolsUsed << "arc of ellipse";
        if (qEnvironmentVariableIsSet("CV_ROBOT_DEBUG")) for (const Constraint &c : sk.constraints) if (c.id >= ecb) std::printf("  arc of ellipse made #%d %s\n", c.id, qPrintable(Constraint::typeName(c.type)));
        int claw2 = 0, emaj = 0, emin = 0;
        for (int id : R.made(eb)) {
            const Geo *g = sk.find(id);
            if (g->type == Geo::ArcOfEllipse) claw2 = id;
            for (const Constraint &c : sk.constraints)
                if (c.type == C::InternalAlignment && c.refs[0].geo == id) { if (c.alignment == C::EllipseMajorDiameter) emaj = id; if (c.alignment == C::EllipseMinorDiameter) emin = id; }
        }
        CHECK(claw2 && emaj && emin, "arc of ellipse helpers");
        R.lock(M(claw2));
        R.add(C::Distance, {E(emaj)}, R.len(emaj));
        R.add(C::Distance, {E(emin)}, R.len(emin));
        R.add(C::Horizontal, {E(emaj)});
        R.add(C::DistanceX, {S(claw2)}, R.pt(S(claw2)).x());
        R.add(C::DistanceX, {En(claw2)}, R.pt(En(claw2)).x());
        R.step("claw 2");
        // the right arm: mirror the whole left arm
        QVector<int> arm;
        for (const Geo &g : sk.geometry) if (g.group == armsG) arm << g.id;
        CHECK(!Tools::mirror(sk, arm, V, &err).isEmpty(), "mirror arm: %s", qPrintable(err));
        R.step("arms");
    }

    // ---------------- plinth: a stand under the feet, made with the transform and B-spline tools ----------------
    R.group("plinth");
    R.view({0, -18});
    {
        QString err;
        // plate: rectangle by its centre and 2 corners; sizes by formulas with units
        R.v->setTool(T::DrawRect);
        R.v->setToolMethod(3);
        const QVector<int> plate = R.draw(T::DrawRect, {{0, -14}, {56, -6}, {56, -22}}, "rectangle (centre, 2 corners)");
        R.v->setToolMethod(0);
        int plateLines = 0, plateCentre = 0;
        for (int id : plate) { const Geo *g = sk.find(id); if (g->type == Geo::Line && !g->construction) ++plateLines; if (g->type == Geo::Point) plateCentre = id; }
        CHECK(plateLines == 4, "plate: %d lines of %d pieces", plateLines, int(plate.size()));
        if (plateCentre) R.lock(S(plateCentre));
        R.ui(C::Horizontal, {E(plate[1])});
        R.add(C::Distance, {E(plate[1])}, 112, "plinth_w", "torso_w + 32 mm");
        R.add(C::Distance, {E(plate[0])}, 16, {}, "0.63 in - 0.002 mm");   // inches in a formula
        R.step("plate");
        // a rim 2 mm outside: offset with the corners extended (intersection join)
        const QVector<int> rim = Tools::offset(sk, plate.mid(0, 4), -2, true, &err, true);
        R.toolsUsed << "offset (intersection)";
        CHECK(rim.size() >= 4, "rim: %s", qPrintable(err));
        R.step("plate rim");
        // bolt holes: one circle, then Translate: 2 copies (U, U) in 2 rows, sizes tied by Equal
        const int hole = R.draw(T::DrawCircle, {{-48, -10}, {-46.5, -10}}, "circle").value(0);
        R.lock(M(hole));
        {   // as FreeCAD's expressions: the unit belongs to the number next to it
            Sketch probe; probe.parameters << Parameter{"a", "1/16 in", 0} << Parameter{"b", "1 in / 16", 0};
            Solver::solve(probe);
            CHECK(std::abs(probe.parameters[0].value - 1 / 406.4) < 1e-12 && std::abs(probe.parameters[1].value - 1.5875) < 1e-12, "1/16 in %g, 1 in / 16 %g", probe.parameters[0].value, probe.parameters[1].value);
        }
        R.add(C::Radius, {E(hole)}, 1.5875, {}, "1 in / 16");   // FreeCAD: "1/16 in" is 1 / (16 in)
        R.v->selectGeometry({hole});
        R.v->setXfCopies(0);
        R.v->setXfEqual(true);
        R.v->setTool(T::TranslateTool);
        R.key(Qt::Key_U, "u"); R.key(Qt::Key_U, "u"); R.key(Qt::Key_U, "u"); R.key(Qt::Key_J, "j");   // copies: 2
        R.key(Qt::Key_R, "r");                                                                        // rows: 2
        CHECK(R.v->xfCopies() == 2 && R.v->xfRows() == 2, "copies %d rows %d", R.v->xfCopies(), R.v->xfRows());
        const int hb = sk.nextId;
        R.click({-48, -10}); R.click({0, -10}); R.click({-48, -18});
        R.toolsUsed << "translate (copies, rows)";
        const QVector<int> holes = R.made(hb);
        CHECK(holes.size() == 5, "holes: %d", int(holes.size()));
        for (int id : holes) R.lock(M(id));
        R.v->setXfEqual(false); R.v->setXfRows(1);
        R.step("bolt holes");
        // a hub with spokes: Rotate makes 3 copies over half a turn (H is dropped, the length kept)
        const int hub = R.draw(T::DrawCircle, {{-24, -14}, {-20, -14}}, "circle").value(0);
        R.lock(M(hub));
        R.add(C::Radius, {E(hub)}, 4);
        const int spoke = R.draw(T::DrawLine, {{-22, -14}, {-20.5, -14}}, "line").value(0);
        CHECK(sk.constraints.last().type == C::Horizontal, "spoke: horizontal (auto constraint)");
        R.lock(S(spoke));
        R.add(C::Distance, {E(spoke)}, 1.5);
        R.v->selectGeometry({spoke});
        R.v->setXfCopies(3);
        R.v->setTool(T::RotateTool);
        const int rb = sk.nextId;
        R.click({-24, -14}); R.click({-21, -14});
        for (int a = 10; a <= 170; a += 10) R.move(QPointF(-24, -14) + 3 * QPointF(std::cos(a * kDeg), std::sin(a * kDeg)));
        R.click({-27, -14});
        R.toolsUsed << "rotate (polar copies)";
        const QVector<int> spokes = R.made(rb);
        CHECK(spokes.size() == 3, "spokes: %d", int(spokes.size()));
        for (int i = 0; i < spokes.size(); ++i) { R.lock(S(spokes[i])); R.add(C::Angle, {E(spokes[i])}, 60 * (i + 1), {}, QString("%1 * 60 deg").arg(i + 1)); }
        R.step("hub");
        // a washer, and Scale x2 about its centre keeping the original (U toggles keep)
        const int washer = R.draw(T::DrawCircle, {{24, -14}, {26, -14}}, "circle").value(0);
        R.lock(M(washer));
        R.add(C::Radius, {E(washer)}, 2);
        R.v->selectGeometry({washer});
        R.v->setScaleKeep(false);
        R.v->setTool(T::ScaleTool);
        R.key(Qt::Key_U, "u");
        CHECK(R.v->scaleKeep(), "U: keep the originals");
        const int sb = sk.nextId;
        R.click({24, -14}); R.click({26.5, -14}); R.click({29, -14});
        R.toolsUsed << "scale (keep originals)";
        const int washer2 = R.made(sb).value(0);
        CHECK(washer2 && std::abs(sk.find(washer2)->r - 4) < 1e-9, "scaled washer");
        R.lock(M(washer2));
        R.step("washers");
        // a pointer at the washer: perpendicular line-circle (the line through its centre)
        const int pointer = R.draw(T::DrawLine, {{16, -8}, {19, -10}}, "line").value(0);
        R.lock(S(pointer));
        R.ui(C::Perpendicular, {E(pointer), E(washer)});
        R.add(C::Distance, {E(pointer)}, R.len(pointer));
        R.step("pointer");
        // name plate: ellipse by its axis ends and a rim point; a tick perpendicular to it (via a new point)
        R.v->setTool(T::DrawEllipse);
        R.v->setToolMethod(1);
        const int eb = sk.nextId;
        R.draw(T::DrawEllipse, {{-15, -14}, {-5, -14}, {-10, -11.5}}, "ellipse (axis ends)");
        R.v->setToolMethod(0);
        int plateE = 0, pmaj = 0, pmin = 0;
        for (int id : R.made(eb)) {
            const Geo *g = sk.find(id);
            if (g->type == Geo::Ellipse) plateE = id;
            for (const Constraint &c : sk.constraints)
                if (c.type == C::InternalAlignment && c.refs[0].geo == id) { if (c.alignment == C::EllipseMajorDiameter) pmaj = id; if (c.alignment == C::EllipseMinorDiameter) pmin = id; }
        }
        CHECK(plateE && pmaj && pmin, "name plate");
        R.lock(M(plateE));
        R.add(C::Distance, {E(pmaj)}, R.len(pmaj));
        R.add(C::Distance, {E(pmin)}, R.len(pmin));
        R.add(C::Horizontal, {E(pmaj)});
        const int tick = R.draw(T::DrawLine, {{-4, -9}, {-2, -7}}, "line").value(0);
        const int tb = sk.nextId;
        R.ui(C::Perpendicular, {E(tick), E(plateE)});
        CHECK(sk.nextId > tb, "perpendicular line-ellipse: a new point");
        R.add(C::Distance, {E(tick)}, R.len(tick));
        R.lock(En(tick));
        R.step("name plate");
        // a label on the name plate: text by its height (the line goes up the text)
        R.v->setTool(T::DrawText);
        R.v->setToolMethod(0);
        R.typeInTextDialog("CV", false);
        const QVector<int> label = R.draw(T::DrawText, {{-12.5, -15.5}, {-12.5, -12.5}}, "text (height)");
        int lh = 0;
        for (int id : label) if (sk.find(id)->type == Geo::Line) lh = id;
        CHECK(lh && sk.constraints.last().type == C::Vertical, "label line: vertical (auto constraint)");
        R.lock(S(lh));
        R.add(C::Distance, {E(lh)}, 3);
        R.step("name plate label");
        // a strut drawn with auto-constraints off (nothing tied, not even horizontal), then its end
        // dragged onto the hub: dropping it there ties it to the circle (FreeCAD 26.3)
        R.v->setAutoConstraints(false);
        const int strut = R.draw(T::DrawLine, {{-36, -10}, {-31, -10}}, "line (auto-constraints off)").value(0);
        R.v->setAutoConstraints(true);
        CHECK(strut && std::none_of(sk.constraints.begin(), sk.constraints.end(), [&](const Constraint &c) { return c.refs.contains(Ref{strut, Edge}); }), "no auto horizontal");
        R.v->setTool(T::Select);
        R.v->setDragAutoConstraintDelay(0);
        R.dragPoint({-31, -10}, {-27.8, -12.6});
        R.toolsUsed << "drag auto-constraint";
        CHECK(std::any_of(sk.constraints.begin(), sk.constraints.end(), [&](const Constraint &c) { return c.type == C::PointOnObject && c.refs == (QVector<Ref>{Ref{strut, End}, Ref{hub, Edge}}); }), "strut end on the hub");
        R.v->setDragAutoConstraintDelay(400);
        R.lock(S(strut));
        R.add(C::Distance, {E(strut)}, R.len(strut));
        R.step("strut");
        // a gauge: arc slot with straight ends (rectangle slot)
        R.v->setTool(T::DrawArcSlot);
        R.v->setToolMethod(1);
        const QPointF gc(10, -18);
        const int gb = sk.nextId;
        R.click(gc);
        R.click(gc + 5 * QPointF(std::cos(30 * kDeg), std::sin(30 * kDeg)));
        for (int a = 40; a <= 150; a += 10) R.move(gc + 5 * QPointF(std::cos(a * kDeg), std::sin(a * kDeg)));
        R.click(gc + 5 * QPointF(std::cos(150 * kDeg), std::sin(150 * kDeg)));
        R.click(gc + QPointF(0, 7));
        R.v->setToolMethod(0);
        R.toolsUsed << "arc slot (straight ends)";
        const QVector<int> gauge = R.made(gb);
        CHECK(gauge.size() == 4, "gauge: %d", int(gauge.size()));
        R.lock(M(gauge[0]));
        R.lock(S(gauge[0]));
        R.add(C::Angle, {E(gauge[0])}, 120);
        for (int id : gauge.mid(1)) if (sk.find(id)->type == Geo::Arc) R.ui(C::Distance, {E(id)});   // the inner arc: its arc length
        R.step("gauge");
        // feet of the plinth: lines by width / height and by 2 points
        R.v->setTool(T::DrawLine);
        R.v->setToolMethod(1);
        const int f1 = R.draw(T::DrawLine, {{-50, -24}, {-46, -27}}, "line (width, height)").value(0);
        R.v->setToolMethod(2);
        const int f2 = R.draw(T::DrawLine, {{50, -24}, {46, -27}}, "line (2 points)").value(0);
        R.v->setToolMethod(0);
        for (int id : {f1, f2}) { R.lock(S(id)); R.lock(En(id)); }
        R.step("plinth feet");

        // a cable: a degree 4 B-spline (U while drawing), then degree +1, a knot inserted, its
        // multiplicity raised and lowered, the degree lowered again (an approximation)
        R.v->setTool(T::DrawBSpline);
        R.v->setSplineDegree(3);
        R.key(Qt::Key_U, "u");
        CHECK(R.v->splineDegree() == 4, "U: degree %d", R.v->splineDegree());
        const int cable = R.draw(T::DrawBSpline, {{-40, -30}, {-30, -36}, {-20, -28}, {-10, -36}, {0, -30}}, "B-spline (degree 4)", true).value(0);
        R.v->setSplineDegree(3);
        CHECK(cable && sk.find(cable)->degree == 4, "cable degree");
        R.v->selectGeometry({cable});
        R.v->bsplineDegreeOnSelection(+1);
        R.toolsUsed << "B-spline degree +1";
        CHECK(sk.find(cable)->degree == 5, "degree +1");
        const int knots = sk.find(cable)->knots.size();
        auto at = [&](double f) { const Geo &g = *sk.find(cable); return Curves::value(g, Curves::paramStart(g) + f * (Curves::paramEnd(g) - Curves::paramStart(g))); };
        R.v->setTool(T::InsertKnot);
        R.click(at(0.5));
        R.toolsUsed << "insert knot";
        CHECK(sk.find(cable)->knots.size() == knots + 1, "knot inserted");
        const QPointF knotPt = Curves::value(*sk.find(cable), sk.find(cable)->knots[1]);
        R.v->setTool(T::KnotMultUp);
        R.click(knotPt);
        R.toolsUsed << "knot multiplicity +1";
        CHECK(sk.find(cable)->mults.value(1) == 2, "multiplicity 2");
        R.v->setTool(T::KnotMultDown);
        R.click(knotPt);
        R.toolsUsed << "knot multiplicity -1";
        CHECK(sk.find(cable)->mults.value(1) == 1, "multiplicity 1");
        R.v->setTool(T::Select);
        R.v->selectGeometry({cable});
        R.v->bsplineDegreeOnSelection(-1);
        R.toolsUsed << "B-spline degree -1";
        CHECK(sk.find(cable)->degree == 4, "degree -1: %d", sk.find(cable)->degree);
        for (int k = 0; k < sk.find(cable)->poles.size(); ++k) R.lock(Ref{cable, kPoleBase + k});
        R.step("cable");
        // a hook: a line and an arc, the arc converted to a B-spline, then the two joined
        const int shank = R.draw(T::DrawLine, {{50, -30}, {40, -30}}, "line").value(0);
        R.v->setTool(T::DrawArc);
        R.v->setToolMethod(0);
        const int ab = sk.nextId;
        R.click({35, -30}); R.click({40, -30});
        for (int a = 10; a <= 170; a += 10) R.move(QPointF(35, -30) + 5 * QPointF(std::cos(a * kDeg), -std::sin(a * kDeg)));
        R.click({30, -30});
        R.toolsUsed << "arc";
        const int hookArc = R.made(ab).value(0);
        CHECK(hookArc && sk.find(hookArc)->type == Geo::Arc, "hook arc");
        R.v->selectGeometry({hookArc});
        R.v->convertSelectionToBSpline();
        R.toolsUsed << "convert to B-spline";
        CHECK(sk.find(hookArc) && sk.find(hookArc)->type == Geo::BSpline, "converted");
        const QPointF joint(40, -30);
        auto endAt = [&](int id) { for (int pos : {Start, End}) if (QLineF(R.pt(Ref{id, pos}), joint).length() < 1e-6) return Ref{id, pos}; return Ref{id, Start}; };
        R.v->setSelection({endAt(shank), endAt(hookArc)});
        R.v->joinSelection();
        R.toolsUsed << "join curves";
        const int hook = shank;   // FreeCAD 26.3: the joined curve keeps the first curve's number
        CHECK(sk.find(hook) && sk.find(hook)->type == Geo::BSpline && !sk.find(hookArc), "joined");
        if (hook) for (int k = 0; k < sk.find(hook)->poles.size(); ++k) R.lock(Ref{hook, kPoleBase + k});
        R.step("hook");

        // a bracket: a polyline, then FreeCAD's Fillet / Chamfer tool through the canvas: a fillet by
        // clicking its corner (preserve corner on: the corner stays as construction), then M (chamfer),
        // U (preserve corner off) and a chamfer by picking its two lines
        R.v->setTool(T::DrawPolyline);
        const int bb = sk.nextId;
        for (QPointF p : {QPointF(8, -27), QPointF(8, -35), QPointF(24, -35), QPointF(24, -27)}) R.click(p);
        R.key(Qt::Key_Escape);
        R.toolsUsed << "polyline";
        const QVector<int> br = R.made(bb);
        CHECK(br.size() == 3, "bracket: %d", int(br.size()));
        R.lock(S(br[0]));
        R.add(C::Distance, {E(br[0])}, 8);
        R.add(C::Distance, {E(br[1])}, 16);
        R.add(C::Distance, {E(br[2])}, 8);
        R.step("bracket");
        R.v->setTool(T::Fillet);
        CHECK(R.v->filletPreserve(), "preserve corner: on by default");
        const int fb = sk.nextId;
        R.click({8, -35});
        R.toolsUsed << "fillet (corner click, preserve corner)";
        int bend = 0, kept = 0;
        for (int id : R.made(fb)) { const Geo *g = sk.find(id); if (g && g->type == Geo::Arc) bend = id; }
        for (int id : br) if (sk.find(id) && sk.find(id)->construction) ++kept;
        CHECK(bend && kept == 2, "bend %d, corner pieces kept %d", bend, kept);
        if (bend) R.add(C::Radius, {E(bend)}, sk.find(bend)->r);
        R.step("bracket bend");
        R.v->setTool(T::Fillet);   // (checking the sketch reloads the view)
        R.key(Qt::Key_M, "m");
        CHECK(R.v->tool() == T::Chamfer, "M: chamfer");
        R.key(Qt::Key_U, "u");
        CHECK(!R.v->filletPreserve(), "U: preserve corner off");
        const int cb2 = sk.nextId;
        R.click({20, -35});
        R.click({24, -31});
        R.toolsUsed << "chamfer (two curves)";
        int cut = 0, cutArc = 0;
        for (int id : R.made(cb2)) { const Geo *g = sk.find(id); if (!g) continue; if (g->type == Geo::Line) cut = id; if (g->type == Geo::Arc) cutArc = id; }
        CHECK(cut && cutArc && sk.find(cutArc)->construction, "chamfer: line %d, construction arc %d", cut, cutArc);
        if (cutArc) R.add(C::Radius, {E(cutArc)}, sk.find(cutArc)->r);
        // without preserve corner FreeCAD drops the two lines' lengths: give them back
        R.add(C::Distance, {E(br[2])}, R.len(br[2]));
        for (const Geo &g : sk.geometry)
            if (g.type == Geo::Line && !g.construction && g.group == sk.activeGroup && std::abs(g.p1.y() + 35) < 1e-6 && std::abs(g.p2.y() + 35) < 1e-6) R.add(C::Distance, {E(g.id)}, R.len(g.id));
        R.v->setFilletPreserve(true);
        R.v->setTool(T::Select);
        R.step("bracket chamfer");

        // m36: FreeCAD main's Sketcher changes since 26.3, on a skid under the plinth
        // (a) #34581: a fillet between a split line's piece and a line from the split point: they meet
        //     only through the split's end-to-end tangency and a coincidence (26.3 refuses)
        const int skid = R.draw(T::DrawLine, {{-48, -42}, {-28, -42}}, "line").value(0);
        CHECK(Tools::split(sk, skid, {-38, -42}, &err), "skid split: %s", qPrintable(err));
        int skidB = 0;
        for (const Geo &g : sk.geometry) if (g.type == Geo::Line && g.id != skid && QLineF(g.p1, QPointF(-38, -42)).length() < 1e-6) skidB = g.id;
        CHECK(skidB, "skid split in two");
        const int leg = R.draw(T::DrawLine, {{-38, -42}, {-38, -50}}, "line").value(0);
        // 4223af9208 (#32596): a small drag of the leg's foot (4 px) leaves it where it is let go
        const QPointF foot0(-38, -50), foot1(-38, -50.5);   // straight down (the line tool made it vertical)
        R.v->setTool(T::Select);
        R.dragPoint(foot0, foot1);
        CHECK(QLineF(R.pt(En(leg)), foot1).length() < 1e-6, "dropped where let go: %g %g", R.pt(En(leg)).x(), R.pt(En(leg)).y());
        R.toolsUsed << "small drag stays";
        int legOn = 0;   // which piece the leg's top was tied to (the auto-constraint at the click)
        for (const Constraint &c : sk.constraints)
            if (c.type == C::Coincident && c.refs.contains(S(leg))) legOn = c.refs[0].geo == leg ? c.refs[1].geo : c.refs[0].geo;
        CHECK(legOn == skid || legOn == skidB, "leg on the split point: %d", legOn);
        const int other = legOn == skid ? skidB : skid;   // the piece the leg meets only through the chain
        CHECK(Tools::pointsCoincident(sk, S(leg), other == skid ? En(skid) : S(skidB)), "joined through the tangency");
        auto has = [&](C::Type t, int id) { for (const Constraint &c : sk.constraints) if (c.type == t && c.refs.size() == 1 && c.refs[0].geo == id) return true; return false; };
        R.lock(S(skid));
        if (!has(C::Horizontal, skid)) R.add(C::Horizontal, {E(skid)});   // the line tool's auto-constraint, if it made one
        R.add(C::Distance, {E(skid)}, 10);
        R.add(C::Distance, {E(skidB)}, 10);
        if (!has(C::Vertical, leg)) R.add(C::Vertical, {E(leg)});
        R.add(C::Distance, {E(leg)}, R.len(leg));
        R.step("skid");
        R.v->setTool(T::Fillet);
        CHECK(R.v->filletPreserve(), "preserve corner on");
        const int sfb = sk.nextId;
        R.click(other == skid ? QPointF(-43, -42) : QPointF(-33, -42));
        R.click({-38, -46});
        int skidArc = 0;
        for (int id : R.made(sfb)) if (const Geo *g = sk.find(id); g && g->type == Geo::Arc) skidArc = id;
        CHECK(skidArc, "fillet through the chain (FreeCAD main #34581)");
        if (skidArc) R.add(C::Radius, {E(skidArc)}, sk.find(skidArc)->r);
        R.toolsUsed << "fillet (curves joined by tangency)";
        R.v->setTool(T::Select);
        R.step("skid fillet");
        // (b) #31824: two arcs perpendicular where they meet (26.3: "one of the edges should be a line")
        // the arc tool: centre, start, then the sweep follows the mouse to the end
        auto arcBy = [&](QPointF c, QPointF start, double sweepDeg) {
            R.v->setTool(T::DrawArc);
            R.v->setToolMethod(0);
            const int before = sk.nextId;
            R.click(c); R.click(start);
            const QPointF d = start - c;
            const double r = std::hypot(d.x(), d.y()), a0 = std::atan2(d.y(), d.x());
            for (int k = 1; k < 9; ++k) R.move(c + r * QPointF(std::cos(a0 + sweepDeg * kDeg * k / 9), std::sin(a0 + sweepDeg * kDeg * k / 9)));
            R.click(c + r * QPointF(std::cos(a0 + sweepDeg * kDeg), std::sin(a0 + sweepDeg * kDeg)));
            R.toolsUsed << "arc";
            return R.made(before).value(0);
        };
        const int ra = arcBy({-20, -48}, {-14, -48}, 90);   // ends at (-20, -42)
        CHECK(ra && sk.find(ra)->type == Geo::Arc, "runner arc");
        const QPointF raEnd = R.pt(En(ra));
        const int rarc = arcBy(raEnd + QPointF(-4, 0), raEnd, 90);   // starts on ra's end
        bool tied = false;
        for (const Constraint &c : sk.constraints) if (c.type == C::Coincident && c.refs.size() == 2 && (c.refs[0].geo == rarc || c.refs[1].geo == rarc) && (c.refs[0].geo == ra || c.refs[1].geo == ra)) tied = true;
        CHECK(rarc && tied, "second arc starts on the first's end (auto coincidence)");
        const int perp = R.ui(C::Perpendicular, {E(ra), E(rarc)});
        const Constraint *pc = sk.findConstraint(perp);
        CHECK(pc && pc->refs.size() == 3 && pc->refs[2].geo == ra, "perpendicular via the shared point");
        R.toolsUsed << "perpendicular (two curves)";
        // 487bcfa1e0: the fillet tool picks the two arcs' corner and says why it can't fillet there
        {
            QString said;
            const auto conn = QObject::connect(R.v, &SketchView::message, [&](const QString &m) { said = m; });
            R.v->setTool(T::Fillet);
            const int n = sk.geometry.size();
            R.click(R.pt(En(ra)));
            QObject::disconnect(conn);
            CHECK(said.startsWith("Fillet/chamfer not possible") && int(sk.geometry.size()) == n && R.v->selection().isEmpty(), "corner of two curves explained: %s", qPrintable(said));
            R.key(Qt::Key_Escape);
            R.v->setTool(T::Select);
            R.toolsUsed << "fillet corner of curves (explained)";
        }
        R.lock(M(ra));
        R.lock(S(ra));
        R.add(C::Angle, {E(ra)}, 90);
        R.lock(QLineF(R.pt(S(rarc)), raEnd).length() < 1e-6 ? En(rarc) : S(rarc));   // its free end
        R.step("runner");
    }

    // ---------------- m37: the plinth goes to the back (Groups list: Move to top), so in the SVG
    // export the feet are drawn over it; then one step down and up again with the buttons ----------------
    {
        GroupPanel panel;
        QObject::connect(&panel, &GroupPanel::moveGroup, [&](int g, int i) { sk.moveGroup(g, i); panel.refresh(sk); });
        panel.resize(400, 300);
        panel.show();
        panel.refresh(sk);
        auto settle = [] { QEventLoop loop; QTimer::singleShot(20, &loop, &QEventLoop::quit); loop.exec(); };
        auto *tree = panel.findChild<QTreeWidget *>();
        const int plinthG = sk.groups.last().id;
        CHECK(sk.groups.last().name == "plinth", "plinth last");
        tree->setCurrentItem(tree->topLevelItem(tree->topLevelItemCount() - 1));
        bool found = false;
        QTimer::singleShot(30, [&] {
            if (auto *m = qobject_cast<QMenu *>(QApplication::activePopupWidget())) {
                for (QAction *a : m->actions()) if (a->text() == "Move to top (back)") { found = true; a->trigger(); }
                m->close();
            }
        });
        emit tree->customContextMenuRequested(tree->visualItemRect(tree->currentItem()).center());
        settle();
        CHECK(found && sk.groups.first().id == plinthG, "plinth moved to the back");
        panel.findChild<QToolButton *>("groupDown")->click(); settle();
        CHECK(sk.groups[1].id == plinthG, "down one");
        panel.findChild<QToolButton *>("groupUp")->click(); settle();
        CHECK(sk.groups[0].id == plinthG, "and back up");
        const QString svg = exportSvg(sk, ExportOptions());
        CHECK(svg.indexOf("id=\"plinth\"") < svg.indexOf("id=\"feet\""), "exported behind the feet");
        R.toolsUsed << "group order";
        R.step("group order");
    }

    // ---------------- finishing: hide the locks (FreeCAD's virtual space) ----------------
    for (Constraint &c : sk.constraints) if (c.type == C::Lock || c.type == C::InternalAlignment) c.hidden = true;

    // ---------------- saved for FreeCAD (File > Save as FreeCAD file), read back ----------------
    {
        QTemporaryDir tmp;
        QString err; QStringList notes;
        CHECK(writeFcstd(sk, tmp.filePath("robot.FCStd"), &err, &notes), "FCStd: %s", qPrintable(err));
        R.toolsUsed << "save as FreeCAD file";
        QVector<FcSketch> back;
        CHECK(readFcstd(tmp.filePath("robot.FCStd"), &back, &err) && back.size() == 1, "FCStd read back: %s", qPrintable(err));
        if (back.size() == 1) {
            Sketch b; QStringList log;
            mergeImported(b, back[0], &log);
            SolveResult r = Solver::solve(b);
            CHECK(r.ok && r.dof == 0 && r.conflicting.isEmpty() && r.redundant.isEmpty(), "FCStd back: dof %d redundant %d conflicting %d", r.dof, int(r.redundant.size()), int(r.conflicting.size()));
        }
    }

    // ---------------- checks ----------------
    {   // every group on its own (edit only that group)
        for (const Group &g : sk.groups) {
            Sketch one = sk;
            for (Group &h : one.groups) h.edit = h.id == g.id;
            SolveResult r = Solver::solve(one);
            CHECK(r.ok && r.dof == 0 && r.redundant.isEmpty() && r.conflicting.isEmpty(), "group %s alone: dof %d redundant %d", qPrintable(g.name), r.dof, int(r.redundant.size()));
        }
        // every constraint type and every tool
        QSet<int> types;
        for (const Constraint &c : sk.constraints) types << int(c.type);
        for (int t = C::Coincident; t <= C::Angle; ++t) CHECK(types.contains(t), "constraint type not used: %s", qPrintable(Constraint::typeName(C::Type(t))));
        const QStringList tools = {"point", "polyline", "line", "arc (3 points)", "circle", "circle (3 points)", "ellipse", "arc of ellipse",
                                   "arc of hyperbola", "arc of parabola", "B-spline", "periodic B-spline", "B-spline through points",
                                   "periodic B-spline through points", "rectangle", "rectangle (rounded)", "rectangle (centre)",
                                   "rectangle (3 corners, rounded)", "rectangle (frame)", "rectangle (rounded frame)", "polygon", "slot",
                                   "arc slot", "text", "fillet", "chamfer", "trim", "split", "extend", "offset", "mirror", "copy/paste", "group move",
                                   // m28
                                   "rectangle (centre, 2 corners)", "ellipse (axis ends)", "arc slot (straight ends)", "arc",
                                   "line (width, height)", "line (2 points)", "offset (intersection)", "translate (copies, rows)",
                                   "rotate (polar copies)", "scale (keep originals)", "B-spline (degree 4)", "B-spline degree +1",
                                   "B-spline degree -1", "insert knot", "knot multiplicity +1", "knot multiplicity -1",
                                   "convert to B-spline", "join curves", "save as FreeCAD file",
                                   // m29
                                   "fillet (corner click, preserve corner)", "chamfer (two curves)",
                                   // m30
                                   "text (width)", "text (height)", "line (auto-constraints off)", "drag auto-constraint",
                                   // m31
                                   "rigid group", "tangent via point (arc of hyperbola)",
                                   // m32
                                   "dimension tool",
                                   // m34
                                   "reference mode", "construction mode", "label between points",
                                   // m35
                                   "enclosed areas export",
                                   // m36 (FreeCAD main after 26.3)
                                   "fillet (curves joined by tangency)", "perpendicular (two curves)", "fillet corner of curves (explained)",
                                   "small drag stays", "perpendicular via point (arc of hyperbola)", "text dialog (size by)",
                                   // m37
                                   "group order"};
        {   // m35: the SVG export's enclosed areas: every group has some, each a closed path in its group
            ExportOptions o;
            const QString svg = exportSvg(sk, o);
            const int n = svg.count("class=\"area\"");
            int groupsWith = 0;
            for (const Group &g : sk.groups) {
                QString id = g.name.toHtmlEscaped();
                id.replace(' ', '_');
                groupsWith += svg.contains("id=\"" + id + "_area1\"");
            }
            CHECK(n >= 40 && groupsWith == sk.groups.size(), "enclosed areas: %d, groups with areas %d of %d", n, groupsWith, int(sk.groups.size()));
            o.areas = false;
            CHECK(!exportSvg(sk, o).contains("class=\"area\""), "areas off");
            std::printf("robot: %d enclosed areas\n", n);
            R.toolsUsed << "enclosed areas export";
        }
        for (const QString &t : tools) CHECK(R.toolsUsed.contains(t), "tool not used: %s", qPrintable(t));
        // m31: every kind of distance (FreeCAD 26.3: point/circle to circle, circle to line, arc length)
        QSet<int> kinds;
        for (const Constraint &c : sk.constraints) if (c.type == C::Distance) kinds << int(sk.distanceKind(c));
        for (int k = int(Sketch::DistanceKind::Length); k <= int(Sketch::DistanceKind::CircleLine); ++k)
            CHECK(kinds.contains(k), "distance kind not used: %d", k);
        // a change through a parameter: the torso widens, all stays solved
        Sketch wide = sk;
        for (Parameter &p : wide.parameters) if (p.name == "torso_w") p.expression = "90 mm";
        SolveResult r = Solver::solve(wide);
        for (auto it = r.exprErrors.begin(); it != r.exprErrors.end(); ++it) std::printf("    formula #%d: %s\n", it.key(), qPrintable(it.value()));
        CHECK(r.ok && r.dof == 0 && r.exprErrors.isEmpty(), "parameter change: ok %d dof %d", r.ok, r.dof);
        // saved and loaded: the same
        Sketch back; QString err;
        CHECK(back.fromJson(sk.toJson(), &err) && back.geometry.size() == sk.geometry.size() && back.constraints.size() == sk.constraints.size(), "round trip");
        std::printf("robot: %d elements, %d constraints, %d groups, %d parameters\n", int(sk.geometry.size()), int(sk.constraints.size()), int(sk.groups.size()), int(sk.parameters.size()));
    }
    {   // save the example (CV_ROBOT_OUT=dir; the build writes it to examples/robot)
        const QByteArray dir = qgetenv("CV_ROBOT_OUT");
        if (!dir.isEmpty()) {
            QDir().mkpath(QString::fromUtf8(dir));
            QString err;
            sk.activeGroup = sk.groups[0].id;
            sk.viewCenter = {0, 105}; sk.viewZoom = 2.5;
            CHECK(sk.save(QString::fromUtf8(dir) + "/robot.cov", &err), "save: %s", qPrintable(err));
            ExportOptions o;
            CHECK(exportCoreFile(sk, QString::fromUtf8(dir) + "/robot.svg", o, &err), "svg: %s", qPrintable(err));
            CHECK(writeFcstd(sk, QString::fromUtf8(dir) + "/robot.FCStd", &err), "FCStd: %s", qPrintable(err));
            // the rivets (points) are dots exactly as wide as the line
            const QString svg = exportSvg(sk, o);
            CHECK(svg.count("r=\"0.125\" fill=") == 4, "rivet dots: %d", int(svg.count("r=\"0.125\" fill=")));
        }
    }
    if (failures) { std::printf("%d robot test(s) FAILED\n", failures); return 1; }
    std::printf("robot test passed\n");
    return 0;
}
