// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
// Drag stress test (m34d, the user's request after two drag bugs found by hand in the snowman).
// Every element of the robot and the snowman is grabbed with the mouse (its middle, its ends, its
// centre) and dragged a few steps in a random (seeded) direction, in three versions of each
// drawing: as it is (fully constrained), with half its dimensions removed, and with all of them
// removed (as it would be while being drawn). After every drag:
//   - the drawing must be a solution: solving it again moves nothing (m34b: an arc flipped to the
//     other side of its centre left the sketch unsolved);
//   - fully constrained: nothing may move, not even in the middle of the drag (m34c: the fast
//     drag path let constrained parts follow the cursor and snap back on release).
// CV_DRAG_ALL=1: every grab at four distances (about 10 minutes); CV_DRAG_SEED=n: other directions;
// CV_DRAG_LABEL=text: only drawings whose label contains it; CV_DRAG_ONLY=id: one element, with
// CV_DRAG_DEBUG=1 printing every step; CV_DRAG_SAVE=dir: save each failing state there.
#include "Curves.h"
#include "Sketch.h"
#include "SketchView.h"
#include "Solver.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QMouseEvent>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>

static int failures = 0;

// largest change of any coordinate or radius between two versions of the same drawing
static double moved(const Sketch &a, const Sketch &b)
{
    double m = 0;
    for (const Geo &x : a.geometry) {
        const Geo *y = b.find(x.id);
        if (!y) continue;
        m = std::max({m, QLineF(x.p1, y->p1).length(), QLineF(x.p2, y->p2).length(), QLineF(x.center, y->center).length(),
                      std::abs(x.r - y->r), std::abs(x.r2 - y->r2)});
        for (int i = 0; i < x.poles.size() && i < y->poles.size(); ++i) m = std::max(m, QLineF(x.poles[i], y->poles[i]).length());
    }
    return m;
}

// a solution doesn't move when solved again
static double unsolved(const Sketch &s)
{
    Sketch c = s;
    Solver::solve(c);
    return moved(s, c);
}

// where the mouse grabs an element: 0 its middle (a point on a curve), 1 / 2 its ends, 3 a centre
static bool grabPoint(const Geo &g, int pos, QPointF *at)
{
    switch (g.type) {
    case Geo::Point: if (pos) return false; *at = g.p1; return true;
    case Geo::Line: *at = pos == 0 ? (g.p1 + g.p2) / 2 : pos == 1 ? g.p1 : pos == 2 ? g.p2 : QPointF(); return pos <= 2;
    case Geo::Circle: if (pos == 1 || pos == 2) return false; *at = pos == 3 ? g.center : g.center + QPointF(g.r, 0); return true;
    case Geo::Text: return false;   // moved by its handle line, which is a line
    default: {
        if (pos == 3) { if (g.type == Geo::BSpline) return false; *at = g.center; return true; }
        if (pos == 0) { const QVector<QPointF> pl = Curves::polyline(g, 0.01); if (pl.size() < 2) return false; *at = pl[pl.size() / 2]; return true; }
        if (g.isClosed()) return false;
        *at = g.point(pos == 1 ? Start : End);
        return true;
    }
    }
}

static void run(const char *label, const Sketch &drawing, double keepDims, unsigned seed, bool all, int stride)
{
    QElapsedTimer t;
    t.start();
    // the version to drag: some dimensions removed (seeded), solved
    Sketch base = drawing;
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> uni(0, 1);
    for (int i = base.constraints.size() - 1; i >= 0; --i)
        if (base.constraints[i].isDimensional() && base.constraints[i].driving && uni(rng) >= keepDims) base.constraints.removeAt(i);
    SolveResult r0 = Solver::solve(base);
    if (!r0.ok) { std::printf("FAIL %s: does not solve before dragging\n", label); ++failures; return; }
    const bool full = r0.dof == 0;
    QRectF box;
    for (const Geo &g : base.geometry) box |= Curves::bounds(g);
    const double size = std::max(box.width(), box.height());

    Sketch sk = base;
    SketchView v(&sk);
    v.resize(1200, 1000);
    SketchView::SnapSettings snap;
    snap.enabled = false;
    v.setSnapSettings(snap);
    v.setDragAutoConstraintDelay(-1);   // dropping adds nothing: the drawing stays the same one
    const double zoom = 900 / size;
    const QPointF c = box.center();
    auto px = [&](QPointF w) { return QPointF(600 + (w.x() - c.x()) * zoom, 500 - (w.y() - c.y()) * zoom); };
    auto send = [&](QEvent::Type type, QPointF w, Qt::MouseButton b, Qt::MouseButtons bs) {
        QMouseEvent e(type, px(w), px(w), b, bs, Qt::NoModifier);
        QApplication::sendEvent(&v, &e);
    };

    int drags = 0, bad = 0;
    double worstMoved = 0, worstUnsolved = 0;
    // default (in the build): one distance per grab, short or long by turns, and every `stride`-th
    // grab of a big drawing; CV_DRAG_ALL: every grab, four distances
    const QVector<double> allDistances{0.01, 0.05, 0.2, 0.6};
    const int only = qEnvironmentVariableIntValue("CV_DRAG_ONLY");   // one element (debugging)
    for (const Geo &g0 : base.geometry) {
        if (only && g0.id != only) continue;
        for (int pos = 0; pos <= 3; ++pos) {
            QPointF from;
            if (!grabPoint(g0, pos, &from)) continue;
            const int caseNo = g0.id * 4 + pos;
            if (!all && caseNo % stride) continue;
            const QVector<double> distances = all ? allDistances : QVector<double>{(caseNo / stride) % 2 ? 0.25 : 0.03};
            for (double frac : distances) {
                // from the drawing as it was (each drag starts fresh)
                sk = base;
                sk.viewCenter = c;
                sk.viewZoom = zoom;
                v.syncFromSketch();
                if (!grabPoint(*sk.find(g0.id), pos, &from)) continue;
                // the direction from the case itself, so one case can be rerun alone (CV_DRAG_ONLY)
                std::mt19937 caseRng(seed * 1000003u + unsigned(g0.id) * 101u + unsigned(pos) * 7u + unsigned(frac * 1000));
                const double ang = std::uniform_real_distribution<double>(0, 2 * M_PI)(caseRng);
                const QPointF to = from + size * frac * QPointF(std::cos(ang), std::sin(ang));
                send(QEvent::MouseMove, from, Qt::NoButton, Qt::NoButton);
                send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
                double during = 0;
                const bool debug = only && qEnvironmentVariableIsSet("CV_DRAG_DEBUG");
                for (int k = 1; k <= 6; ++k) {
                    send(QEvent::MouseMove, from + (to - from) * k / 6.0, Qt::NoButton, Qt::LeftButton);
                    if (full) during = std::max(during, moved(base, sk));
                    if (debug) std::printf("  pos %d frac %g step %d: unsolved %g\n", pos, frac, k, unsolved(sk));
                }
                send(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
                v.waitForCheck();
                ++drags;
                const double after = full ? std::max(during, moved(base, sk)) : 0;
                const double left = unsolved(sk);
                worstMoved = std::max(worstMoved, after);
                worstUnsolved = std::max(worstUnsolved, left);
                if (after > 1e-4 || left > 1e-4) {
                    if (qEnvironmentVariableIsSet("CV_DRAG_SAVE")) {   // the state it left, to look at
                        QString e2;
                        sk.save(qEnvironmentVariable("CV_DRAG_SAVE") + QString("/%1-%2-%3.cov").arg(QString(label).section(',', 0, 0)).arg(g0.id).arg(pos), &e2);
                    }
                    if (++bad <= 5)
                        std::printf("FAIL %s: element %d (type %d) grabbed at %d, dragged %.3g mm at %.0f deg: %s %g mm\n", label, g0.id,
                                    int(g0.type), pos, size * frac, ang * 180 / M_PI,
                                    after > 1e-4 ? "fully constrained, but moved" : "left unsolved by", after > 1e-4 ? after : left);
                }
            }
        }
    }
    failures += bad;
    std::printf("%-28s %s, %4d drags, %d bad; moved %.1e, unsolved %.1e mm (%.0f s)\n", label, full ? "fully constrained" : "partly free      ",
                drags, bad, worstMoved, worstUnsolved, t.elapsed() / 1000.0);
}

int main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    const bool all = qEnvironmentVariableIntValue("CV_DRAG_ALL") > 0;
    const unsigned seed = qEnvironmentVariableIsSet("CV_DRAG_SEED") ? qEnvironmentVariableIntValue("CV_DRAG_SEED") : 1;
    struct F { const char *name, *path; int stride; };
    for (F f : {F{"snowman", CV_TEST_DIR "/files/snowman.cov", 2}, F{"robot", CV_EXAMPLES_DIR "/robot/robot.cov", 3}}) {
        Sketch s;
        QString err;
        if (!s.load(f.path, &err)) { std::printf("FAIL %s: %s\n", f.name, qPrintable(err)); ++failures; continue; }
        for (auto [what, keep] : {std::pair{"as drawn", 1.0}, std::pair{"half the dimensions", 0.5}, std::pair{"no dimensions", 0.0}}) {
            const QByteArray label = QByteArray(f.name) + ", " + what;
            if (qEnvironmentVariableIsSet("CV_DRAG_LABEL") && !label.contains(qgetenv("CV_DRAG_LABEL"))) continue;
            run(label.constData(), s, keep, seed, all, f.stride);
        }
    }
    if (failures) { std::printf("%d drag test(s) FAILED\n", failures); return 1; }
    std::printf("all drag tests passed\n");
    return 0;
}
