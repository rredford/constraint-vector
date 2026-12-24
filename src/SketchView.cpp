// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
// SPDX-FileCopyrightText: FreeCAD contributors (portions ported from FreeCAD's Sketcher)
#include "SketchView.h"
#include "DimensionTool.h"
#include <QPainterPath>
#include <QHBoxLayout>
#include <QDialogButtonBox>
#include <QCheckBox>
#include <QComboBox>
#include <QFontComboBox>
#include <QDoubleSpinBox>
#include <QPlainTextEdit>
#include <QFormLayout>
#include <QDialog>
#include <QRadioButton>
#include <QLabel>
#include "Curves.h"
#include "TextPath.h"
#include "Icons.h"
#include "ViewSettings.h"
#include "Expression.h"
#include "SketchTools.h"
#include "ConstraintDialog.h"
#include <QMessageBox>
#include <QElapsedTimer>
#include <QPointer>
#include <QThreadPool>
#include <QHash>
#include <QApplication>
#include <QClipboard>
#include <QJsonDocument>
#include <QMimeData>
#include <utility>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLineF>
#include <QMouseEvent>
#include <QPainter>
#include <QRegularExpression>
#include <QWheelEvent>
#include <cmath>

static constexpr double kPickPx = 8.0;

// Arc from centre, radius, start angle and a signed sweep (negative = clockwise, as drawn).
static Geo arcFromSweep(QPointF c, double r, double start, double sweep)
{
    Geo g; g.type = Geo::Arc; g.center = c; g.r = r;
    if (sweep >= 0) { g.a0 = start; g.a1 = start + std::max(sweep, 1e-6); }
    else { g.a0 = start + sweep; g.a1 = start; }
    return g;
}

SketchView::SketchView(Sketch *sketch, QWidget *parent) : QWidget(parent), m_sketch(sketch)
{
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setMinimumSize(400, 300);
    m_dwellTimer = new QTimer(this);
    m_dwellTimer->setSingleShot(true);
    connect(m_dwellTimer, &QTimer::timeout, this, &SketchView::updateDragSuggestions);
    syncFromSketch();
}

void SketchView::syncFromSketch()
{
    if (m_dimActive) { m_dimActive = false; m_dimPicks.clear(); m_dimIds.clear(); }   // the sketch was replaced (undo, open): drop the dimension being made
    m_center = m_sketch->viewCenter;
    m_zoom = m_sketch->viewZoom;
    m_selected.clear();
    m_hover = {};
    m_highlight = 0;
    cancelTool();
    resolve();
    update();
}

void SketchView::storeViewInSketch()
{
    m_sketch->viewCenter = m_center;
    m_sketch->viewZoom = m_zoom;
}

void SketchView::resolve()
{
    ++m_solveGen;
    QElapsedTimer t; t.start();
    m_result = Solver::solve(*m_sketch);
    m_lastSolveMs = t.nsecsElapsed() / 1e6;
    emit solved(m_result);
    update();
}

// The check of a big sketch on a worker thread, on a copy; its result replaces the shown one
// only if nothing has changed meanwhile.
void SketchView::checkLater()
{
    const int gen = m_solveGen;
    m_checkPending = true;
    QPointer<SketchView> self(this);
    QThreadPool::globalInstance()->start([copy = *m_sketch, gen, self]() mutable {
        QElapsedTimer t; t.start();
        const SolveResult r = Solver::solve(copy);
        const double ms = t.nsecsElapsed() / 1e6;
        QMetaObject::invokeMethod(qApp, [self, r, gen, ms] {
            if (!self) return;
            self->m_checkPending = false;
            if (gen != self->m_solveGen) return;   // changed meanwhile: that change has its own result
            self->m_lastSolveMs = ms;
            self->m_result = r;
            emit self->solved(self->m_result);
            self->update();
        }, Qt::QueuedConnection);
    });
}

void SketchView::waitForCheck()
{
    while (m_checkPending) QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
}

void SketchView::commit()
{
    resolve();
    emit modified();
}

void SketchView::setTool(Tool t)
{
    if (m_tool == Dimension && (m_dimActive || !m_dimPicks.isEmpty())) dimCancel();   // FreeCAD: leaving drops it
    if (t != Mirror) m_mirrorIds.clear();
    m_offsetIds.clear(); m_offsetPreview.clear();
    if (t == TranslateTool || t == RotateTool || t == ScaleTool) {   // act on the selection (FreeCAD)
        m_xfIds.clear();
        for (int id : selectedGeometry()) if (!isAxis(id) && m_sketch->isEditable(id)) m_xfIds << id;
        if (m_xfIds.isEmpty()) { emit message("Select the elements first, then choose " + QString(t == TranslateTool ? "Translate" : t == RotateTool ? "Rotate" : "Scale") + "."); t = Select; }
    }
    if (t == Offset) {
        for (int id : selectedGeometry())
            if (const Geo *g = m_sketch->find(id); g && (g->type == Geo::Line || g->type == Geo::Arc || g->type == Geo::Circle)) m_offsetIds << id;
        if (m_offsetIds.isEmpty()) { emit message("Offset: select lines, arcs or circles first, then choose Offset."); t = Select; }
        else emit message("Offset: move the mouse to set the distance and side, then click.");
    }
    m_extendGeo = 0;
    m_filletFirst = {};
    m_tool = t;
    m_clicks.clear();
    m_clickRefs.clear();
    m_ovpLog.clear();
    ovpReset();
    setCursor(t == Select ? Qt::ArrowCursor : Qt::CrossCursor);
    if (t == Dimension) dimStart();
    emit toolChanged(t);
    emit toolOptionsChanged();
    update();
}

QStringList SketchView::toolMethods() const
{
    switch (m_tool) {
    case DrawLine: case DrawPolyline: return {"Point, length, angle", "Point, width, height", "2 points"};
    case DrawCircle: return {"Centre and rim point", "3 rim points"};
    case DrawArc: case DrawArc3: return {"Centre, start, end", "3 points (ends, then a point on it)"};
    case DrawRect: return {"Diagonal corners", "Centre and corner", "3 corners (any angle)", "Centre and 2 corners (any angle)"};
    case DrawEllipse: return {"Centre, axis end, rim point", "Axis ends and a rim point"};
    case DrawArcSlot: return {"Arc slot (round ends)", "Rectangle slot (straight ends)"};
    case Offset: return {"Arc join (corners rounded)", "Intersection join (corners extended)"};
    case Fillet: case Chamfer: return {"Fillet", "Chamfer"};   // FreeCAD: one tool, M switches
    case DrawText: return {"Height (the line goes up the text)", "Width (the line runs along its bottom)"};   // FreeCAD 26.3
    case ScaleTool: return {};
    case KnotMultUp: case KnotMultDown: case InsertKnot: return {};
    default: return {};
    }
}

int SketchView::toolMethod() const { return m_tool == DrawArc3 || m_tool == Chamfer ? 1 : m_tool == DrawArc || m_tool == Fillet ? 0 : method(m_tool); }

void SketchView::setToolMethod(int i)
{
    if (m_tool == DrawArc || m_tool == DrawArc3) { setTool(i == 1 ? DrawArc3 : DrawArc); return; }
    if (isFilletTool()) {   // keeps the first picked curve
        const Ref first = m_filletFirst; const QPointF at = m_filletFirstAt;
        setTool(i == 1 ? Chamfer : Fillet);
        m_filletFirst = first; m_filletFirstAt = at;
        if (first.geo) m_selected = {first};
        emit message(QString("Method: ") + (i == 1 ? "Chamfer" : "Fillet") + "  (M switches)");
        return;
    }
    if (i < 0 || i >= toolMethods().size()) return;
    m_methods[int(m_tool == DrawPolyline ? DrawLine : m_tool)] = i;
    if (m_tool == DrawPolyline) m_methods[int(DrawPolyline)] = i;
    m_clicks.clear(); m_clickRefs.clear(); m_ovpLog.clear();
    ovpReset();
    emit toolOptionsChanged();
    emit message("Method: " + toolMethods().value(i) + "  (M switches)");
    update();
}

QString SketchView::toolHint() const
{
    const int n = m_clicks.size();
    switch (m_tool) {
    case DrawRect: {
        const int m = method(DrawRect), corners = rectCornerClicks();
        if (n < corners) {
            static const char *steps[4][3] = {{"first corner", "opposite corner", ""}, {"centre", "a corner", ""}, {"first corner", "next corner (sets the angle)", "a point across (sets the width)"},
                                              {"centre", "a corner (sets the angle)", "the next corner"}};
            return QString("Click the ") + steps[m][n] + ".";
        }
        if (m_rectRounded && n == corners) return "Move to set the corner radius, then click.";
        return "Move to set the frame thickness (outside or inside), then click.";
    }
    case DrawCircle: return method(DrawCircle) == 1 ? QString("Click 3 points on the circle (%1 of 3).").arg(n + 1) : n == 0 ? "Click the centre." : "Click a point on the circle.";
    case DrawText: return n == 0 ? "Click where the text's line starts (its bottom-left corner)." : QString("Click the line's end: ") + (method(DrawText) == 0 ? "the text's height (M: width)." : "the text's width (M: height).");
    case Fillet: case Chamfer:
        return QString(m_filletFirst.geo ? "Click the second curve." : "Click a corner point of two lines, or the first of two curves that meet.")
             + "  M: " + (m_tool == Chamfer ? "chamfer" : "fillet") + ", U: preserve corner " + (m_filletPreserve ? "on" : "off") + ".";
    case KnotMultUp: return "Click a B-spline next to the knot to raise (the same curve).";
    case KnotMultDown: return "Click a B-spline next to the knot to lower (to 0 removes it; the curve may change a little).";
    case InsertKnot: return "Click a B-spline where the new knot goes (the same curve).";
    case TranslateTool:
        return n == 0 ? QString("Click the reference point. Copies %1 (0 = move; U / J), rows %2 (R / F).").arg(m_xfCopies).arg(m_xfRows)
             : n == 1 ? "Click where the reference point goes." : "Click the second row's offset.";
    case RotateTool:
        return n == 0 ? QString("Click the centre. Copies %1 (0 = rotate; U / J).").arg(m_xfCopies) : n == 1 ? "Click the start of the angle." : "Click the end of the angle (the copies share it).";
    case ScaleTool:
        return n == 0 ? QString("Click the reference point. Keep the originals: %1 (U).").arg(m_scaleKeep ? "yes" : "no")
             : n == 1 ? "Click a point: its distance is the size now." : "Click a point at the new size.";
    case DrawBSpline: case DrawBSplinePeriodic:
        return QString("Click the control points; Enter or a double-click finishes. Degree %1 (U raises, J lowers).").arg(m_splineDegree);
    case DrawEllipse:
        if (method(DrawEllipse) == 1) return n == 0 ? "Click one end of an axis." : n == 1 ? "Click the other end of the axis." : "Click a point on the ellipse.";
        return n == 0 ? "Click the centre." : n == 1 ? "Click an axis end." : "Click a point on the ellipse.";
    default: return {};
    }
}

void SketchView::cancelTool()
{
    if (m_tool == Dimension && (m_dimActive || !m_dimPicks.isEmpty())) { dimCancel(); return; }   // FreeCAD: Esc drops the dimension, keeps the tool
    if (!m_clicks.isEmpty()) { m_clicks.clear(); m_clickRefs.clear(); }
    else if (m_filletFirst.geo) { m_filletFirst = {}; m_selected.clear(); emit toolOptionsChanged(); }
    else if (m_tool != Select) setTool(Select);
    else m_selected.clear();
    m_ovpLog.clear();
    ovpReset();
    update();
}

// ---- coordinate helpers (world: mm, Y up; screen: px, Y down) ----
QTransform SketchView::worldToScreen() const
{
    QTransform t;
    t.translate(width() / 2.0, height() / 2.0);
    t.scale(m_zoom, -m_zoom);
    t.translate(-m_center.x(), -m_center.y());
    return t;
}

QPointF SketchView::toWorld(const QPointF &s) const { return worldToScreen().inverted().map(s); }

double SketchView::gridStep() const
{
    if (!m_grid.automatic && m_grid.size > 0) return m_grid.size;
    // Pick a 1/2/5 x 10^n step so minor grid lines are ~12-30 px apart.
    double target = 12.0 / m_zoom;
    double mag = std::pow(10.0, std::floor(std::log10(target)));
    for (double m : {1.0, 2.0, 5.0, 10.0})
        if (m * mag >= target) return m * mag;
    return 10 * mag;
}

Ref SketchView::pick(const QPointF &w, bool editableOnly) const
{
    auto can = [&](int id) { return editableOnly ? m_sketch->isEditable(id) : m_sketch->isVisible(id); };   // edit off: still a reference
    double tol = kPickPx / m_zoom;
    Ref best;
    double bestD = tol;
    // FreeCAD 26.3: a rigid group's members have no points to pick, and picking one picks the handle
    const QHash<int, int> member = m_sketch->rigidHandleMap();
    for (const Geo &g : m_sketch->geometry)             // points first
        for (int pos : g.pointPositions()) {
            if (!can(g.id) || member.contains(g.id)) break;
            double d = QLineF(g.point(pos), w).length() - (m_selected.contains(Ref{g.id, pos}) || m_selected.contains(Ref{g.id, Edge}) ? 1e-9 : 0);
            if (d < bestD) { bestD = d; best = Ref{g.id, pos}; }
        }
    {
        double d = QLineF(QPointF(0, 0), w).length();
        if (d < bestD) { bestD = d; best = Ref{kHAxis, Start}; }
    }
    if (best.geo) return best;
    for (const Geo &g : m_sketch->geometry) {
        if (g.type == Geo::Point || !can(g.id)) continue;
        double d = g.distanceTo(w) - (m_selected.contains(Ref{g.id, Edge}) ? 1e-9 : 0);   // ties: prefer selected (pasted copies)
        if (d < bestD) { bestD = d; best = Ref{member.value(g.id, g.id), Edge}; }
    }
    return best;   // axes are drawn only, like the grid (FreeCAD 1.x): just the origin point is pickable
}

// FreeCAD's arc of hyperbola tool: centre, a point on the major axis (the vertex: major radius),
// then a point on the curve (minor radius; the arc starts there). Returns the hyperbolic parameter
// of p on it, or fails if p can't be on a hyperbola with that vertex.
static bool hyperbolaFrom(QPointF c, QPointF axisPt, QPointF p, Geo *out, double *u)
{
    const QPointF d = axisPt - c;
    const double a = std::hypot(d.x(), d.y());
    if (a < 1e-9) return false;
    Geo h; h.type = Geo::ArcOfHyperbola; h.center = c; h.r = a; h.rot = std::atan2(d.y(), d.x());
    const QPointF q = p - c;
    const double x = q.x() * h.majorDir().x() + q.y() * h.majorDir().y(), y = q.x() * h.minorDir().x() + q.y() * h.minorDir().y();
    const double denom = x * x / (a * a) - 1.0;
    if (denom <= 1e-9 || x <= 0) return false;
    h.r2 = std::sqrt(y * y / denom);
    if (h.r2 < 1e-9) return false;
    *u = std::atanh(y * a / (x * h.r2));
    *out = h;
    return true;
}
// Parameter of p on hyperbola h (its branch), or false if p is outside the asymptotes.
static bool hyperbolaParam(const Geo &h, QPointF p, double *u)
{
    const QPointF q = p - h.center;
    const double x = q.x() * h.majorDir().x() + q.y() * h.majorDir().y(), y = q.x() * h.minorDir().x() + q.y() * h.minorDir().y();
    const double ratio = y * h.r / (x * h.r2);
    if (x <= 0 || std::abs(ratio) >= 1) return false;
    *u = std::atanh(ratio);
    return true;
}
// FreeCAD's arc of parabola tool: focus, vertex, then points across the axis (u = offset across it).
static Geo parabolaFrom(QPointF focus, QPointF vertex)
{
    Geo g; g.type = Geo::ArcOfParabola; g.center = vertex;
    const QPointF d = focus - vertex;
    g.r = std::hypot(d.x(), d.y()); g.rot = std::atan2(d.y(), d.x());
    return g;
}
static double parabolaParam(const Geo &g, QPointF p) { const QPointF q = p - g.center; return q.x() * g.minorDir().x() + q.y() * g.minorDir().y(); }


// FreeCAD 1.1's rectangle with its options: corners from the method's clicks, then the corner radius
// and the frame thickness from the extra clicks (or the cursor, for the preview).
static void rectSpecFrom(int method, bool rounded, bool frame, const QVector<QPointF> &clicks, QPointF cursor, Tools::RectSpec *r, bool *ok)
{
    const int corners = method >= 2 ? 3 : 2;
    QVector<QPointF> k = clicks;
    if (k.size() < corners) k << cursor;
    *ok = Tools::rectangleCorners(method, k, r->c);
    if (!*ok) return;
    r->aligned = method < 2;
    r->centerPoint = method == 1 || method == 3;
    const double minSide = std::min(QLineF(r->c[0], r->c[1]).length(), QLineF(r->c[1], r->c[2]).length());
    int next = corners;
    auto at = [&](int i) { return i < clicks.size() ? clicks[i] : cursor; };
    if (rounded) {
        if (clicks.size() < next) { r->radius = 0; return; }
        double d = 1e300;   // distance from the nearest corner (FreeCAD: the radius follows the cursor)
        for (const QPointF &c : r->c) d = std::min(d, QLineF(c, at(next)).length());
        r->radius = std::min(d, minSide * 0.49);
        ++next;
    }
    if (frame) {
        if (clicks.size() < next) { r->thickness = 0; return; }
        const QPointF p = at(next);
        double d = 1e300;   // signed distance to the outline: outside positive
        for (int i = 0; i < 4; ++i) {
            const QPointF a = r->c[i], b = r->c[(i + 1) % 4], ab = b - a;
            const double t = std::clamp(((p - a).x() * ab.x() + (p - a).y() * ab.y()) / (ab.x() * ab.x() + ab.y() * ab.y()), 0.0, 1.0);
            d = std::min(d, QLineF(p, a + t * ab).length());
        }
        const QPolygonF poly({r->c[0], r->c[1], r->c[2], r->c[3]});
        const bool inside = poly.containsPoint(p, Qt::OddEvenFill);
        r->thickness = inside ? -std::min(d, minSide * 0.49) : d;
        // an inner frame as thick as the radius puts the inner corners on the arcs' centres
        if (inside && r->radius > 0 && std::abs(r->thickness + r->radius) < 0.02 * r->radius) r->thickness = -r->radius;
    }
}

// FreeCAD's B-spline information layer: degree (at the control points' centre), knot multiplicity
// "(m)" at each knot, weights "[w]" at the control points, and the curvature comb. Two differences
// from FreeCAD keep large drawings responsive (docs/freecad-differences.md): each spline's comb is
// scaled on its own (half the spline's largest distance from its control points' centre over its
// largest curvature; FreeCAD uses the largest scale of all splines, which gave other splines teeth
// thousands of pixels long), and it has 16 teeth per control point (FreeCAD's sampling for the
// scale; FreeCAD draws 64 per span). Combs are kept per spline until the spline changes.
void SketchView::paintBSplineInfo(QPainter &p, const QTransform &t)
{
    if (!(m_bsInfo & InfoComb)) m_combCache.clear();
    if (!(m_bsInfo & (InfoDegree | InfoComb | InfoMultiplicity | InfoWeight))) return;
    QFont f = font(); f.setPointSizeF(S().numberTextPt);
    p.setFont(f);
    QSet<int> combIds;   // the B-splines whose combs are drawn
    for (const Geo &g : m_sketch->geometry) {
        if (g.type != Geo::BSpline || g.poles.size() < 2 || !m_sketch->isVisible(g.id) || g.knots.size() < 2) continue;
        QPointF mid;
        for (QPointF q : g.poles) mid += q;
        mid /= g.poles.size();
        p.setPen(S().constraintNumber);
        if (m_bsInfo & InfoDegree) p.drawText(t.map(mid) + QPointF(4, -4), QString::number(g.degree));
        if (m_bsInfo & InfoMultiplicity)
            for (int i = 0; i < g.knots.size(); ++i) {
                if (g.periodic && i == g.knots.size() - 1) continue;
                p.drawText(t.map(Curves::value(g, g.knots[i])) + QPointF(4, 12), QString("(%1)").arg(g.mults.value(i)));
            }
        if ((m_bsInfo & InfoWeight) && Curves::isRational(g))
            for (int i = 0; i < g.poles.size(); ++i) p.drawText(t.map(g.poles[i]) + QPointF(4, -4), QString("[%1]").arg(g.weights.value(i, 1), 0, 'g', 4));
        if (!(m_bsInfo & InfoComb)) continue;
        combIds << g.id;
        size_t key = qHash(g.degree) ^ (size_t(g.periodic) << 1);   // the spline's shape
        auto mix = [&key](double v) { key ^= qHash(v) + 0x9e3779b97f4a7c15ULL + (key << 6) + (key >> 2); };
        for (QPointF q : g.poles) { mix(q.x()); mix(q.y()); }
        for (double w : g.weights) mix(w);
        for (double k : g.knots) mix(k);
        for (int m : g.mults) mix(m);
        CombCache &cc = m_combCache[g.id];
        if (cc.key == key && !cc.at.isEmpty()) continue;
        cc = CombCache();
        cc.key = key;
        const int spans = g.knots.size() - 1;
        const int per = std::max(2, int(std::ceil((g.poles.size() > 4 ? g.poles.size() * 16 : 64) / double(spans))));
        cc.at.reserve(spans * per);
        cc.curv.reserve(spans * per);
        double maxCurv = 0, maxDist = 0;
        for (int k = 0; k < spans; ++k) {
            const double a = g.knots[k], b = g.knots[k + 1], e = 1e-9 * (b - a);
            for (int i = 0; i < per; ++i) {
                const double u = a + e + (b - a - 2 * e) * i / double(per - 1), h = (b - a) * 1e-4;
                const double u0 = std::max(u - h, a + e), u1 = std::min(u + h, b - e);
                const QPointF d1 = Curves::derivative(g, u);
                const QPointF d2 = (Curves::derivative(g, u1) - Curves::derivative(g, u0)) / (u1 - u0);
                const double v = std::hypot(d1.x(), d1.y());
                const double kappa = v > 1e-12 ? (d1.x() * d2.y() - d1.y() * d2.x()) / (v * v * v) : 0;   // signed
                const QPointF at = Curves::value(g, u), left = v > 1e-12 ? QPointF(-d1.y() / v, d1.x() / v) : QPointF();
                cc.at << at;
                cc.curv << left * kappa;   // tip = at - scale * this (the convex side)
                maxCurv = std::max(maxCurv, std::abs(kappa));
                maxDist = std::max(maxDist, QLineF(at, mid).length());
            }
        }
        cc.scale = maxCurv > 0 ? 0.5 * maxDist / maxCurv : 0;
    }
    for (auto it = m_combCache.begin(); it != m_combCache.end();)   // splines deleted or hidden
        it = combIds.contains(it.key()) ? std::next(it) : m_combCache.erase(it);
    if (combIds.isEmpty()) return;
    QColor col = S().constraintNumber; col.setAlpha(120);
    p.setPen(QPen(col, 1));
    // teeth are cut to the visible area (when zoomed in they can run far off screen)
    const QRectF view = QRectF(rect()).adjusted(-4, -4, 4, 4);
    auto clip = [&view](QPointF a, QPointF b, QLineF *out) {   // Liang-Barsky
        double t0 = 0, t1 = 1;
        const double dx = b.x() - a.x(), dy = b.y() - a.y();
        const double pq[4][2] = {{-dx, a.x() - view.left()}, {dx, view.right() - a.x()},
                                 {-dy, a.y() - view.top()}, {dy, view.bottom() - a.y()}};
        for (const auto &e : pq) {
            if (e[0] == 0) { if (e[1] < 0) return false; continue; }
            const double r = e[1] / e[0];
            if (e[0] < 0) { if (r > t1) return false; t0 = std::max(t0, r); }
            else { if (r < t0) return false; t1 = std::min(t1, r); }
        }
        *out = QLineF(a + t0 * QPointF(dx, dy), a + t1 * QPointF(dx, dy));
        return true;
    };
    QVector<QLineF> teeth, outline;
    for (int id : std::as_const(combIds)) {
        const CombCache &c = m_combCache[id];
        QPointF prevTip;
        for (int i = 0; i < c.at.size(); ++i) {
            const QPointF a = t.map(c.at[i]), tip = t.map(c.at[i] - c.scale * c.curv[i]);
            QLineF l;
            if (clip(a, tip, &l)) teeth << l;
            if (i > 0 && clip(prevTip, tip, &l)) outline << l;   // the line joining the tips
            prevTip = tip;
        }
    }
    p.drawLines(teeth);   // one call each, not one per tooth
    p.drawLines(outline);
}

QHash<int, QVector<QLineF>> SketchView::combTeeth() const
{
    QHash<int, QVector<QLineF>> out;
    for (auto it = m_combCache.begin(); it != m_combCache.end(); ++it)
        for (int i = 0; i < it->at.size(); ++i) out[it.key()] << QLineF(it->at[i], it->at[i] - it->scale * it->curv[i]);
    return out;
}

// ---- painting ----
void SketchView::drawGeo(QPainter &p, const Geo &g, const QTransform &t) const
{
    switch (g.type) {
    case Geo::Line:
        p.drawLine(t.map(g.p1), t.map(g.p2));
        break;
    case Geo::Circle:
        p.drawEllipse(t.map(g.center), g.r * m_zoom, g.r * m_zoom);
        break;
    case Geo::Point:
        break;   // drawn as a vertex
    case Geo::Arc: {
        QPointF c = t.map(g.center);
        double rr = g.r * m_zoom;
        QRectF rect(c.x() - rr, c.y() - rr, 2 * rr, 2 * rr);
        p.drawArc(rect, int(std::lround(g.a0 * 180 / M_PI * 16)), int(std::lround((g.a1 - g.a0) * 180 / M_PI * 16)));
        break;
    }
    case Geo::Ellipse:
    case Geo::ArcOfEllipse:
    case Geo::ArcOfHyperbola:
    case Geo::ArcOfParabola:
    case Geo::BSpline: {
        if (g.type == Geo::BSpline && g.poles.size() >= 2 && (m_bsInfo & InfoPolygon)) {   // control polygon, faint (as FreeCAD)
            QPen keep = p.pen(), faint = keep;
            QColor c = faint.color(); c.setAlpha(90);
            faint.setColor(c); faint.setWidthF(1); faint.setStyle(Qt::DashLine);
            p.setPen(faint);
            QPolygonF poly;
            for (QPointF q : g.poles) poly << t.map(q);
            if (g.periodic) poly << poly.first();
            p.drawPolyline(poly);
            p.setPen(keep);
        }
        const QVector<QPointF> pts = Curves::polyline(g, 0.25 / m_zoom);
        QPolygonF poly;
        for (QPointF q : pts) poly << t.map(q);
        p.drawPolyline(poly);
        break;
    }
    case Geo::Text: {
        QPainterPath path = t.map(TextPath::outline(g));
        if (path.isEmpty() || g.text.trimmed().isEmpty()) p.drawPolygon(t.map(TextPath::frame(g)));
        else p.drawPath(path);
        break;
    }
    }
}

// Ellipse through three clicks: centre, end of the major axis, a point on the ellipse.
static Geo ellipseFromClicks(QPointF c, QPointF majorEnd, QPointF onCurve, double *param = nullptr)
{
    Geo g; g.type = Geo::Ellipse; g.center = c;
    QPointF d = majorEnd - c;
    g.r = std::hypot(d.x(), d.y());
    g.rot = std::atan2(d.y(), d.x());
    const double x = QPointF::dotProduct(onCurve - c, g.majorDir()), y = QPointF::dotProduct(onCurve - c, g.minorDir());
    const double q = g.r > 0 ? x / g.r : 0;
    g.r2 = std::abs(q) < 0.999 ? std::abs(y) / std::sqrt(1 - q * q) : std::abs(y);
    if (param) *param = std::atan2(g.r2 > 0 ? y / g.r2 : 0, g.r > 0 ? x / g.r : 1);
    return g;
}
Geo cvEllipseFromClicks(QPointF c, QPointF majorEnd, QPointF onCurve, double *param) { return ellipseFromClicks(c, majorEnd, onCurve, param); }

QVector<DragTarget> SketchView::wholeTargets(int id, const Geo &g0, QPointF delta) const
{
    QVector<DragTarget> out;
    switch (g0.type) {
    case Geo::Text:   // moves its handle line
        if (const Geo *h = m_sketch->find(g0.textHandle)) {
            const Geo *h0 = m_dragBackup.find(g0.textHandle);
            out.push_back({{h->id, Start}, (h0 ? h0->p1 : h->p1) + delta}); out.push_back({{h->id, End}, (h0 ? h0->p2 : h->p2) + delta});
        } else out.push_back({{id, Start}, g0.p1 + delta});
        break;
    case Geo::Point: out.push_back({{id, Start}, g0.p1 + delta}); break;
    case Geo::Line: out.push_back({{id, Start}, g0.p1 + delta}); out.push_back({{id, End}, g0.p2 + delta}); break;
    case Geo::Circle: case Geo::Arc:
        out.push_back({{id, Mid}, g0.center + delta});
        out.push_back({{id, Edge}, g0.center + QPointF(0, g0.r) + delta});
        if (g0.type == Geo::Arc) { out.push_back({{id, Start}, g0.arcStart() + delta}); out.push_back({{id, End}, g0.arcEnd() + delta}); }
        break;
    case Geo::Ellipse: case Geo::ArcOfEllipse:
        out.push_back({{id, Mid}, g0.center + delta});
        out.push_back({{id, Edge}, g0.ellipsePoint(0) + delta});
        out.push_back({{id, Edge}, g0.ellipsePoint(M_PI / 2) + delta});
        if (g0.type == Geo::ArcOfEllipse) { out.push_back({{id, Start}, g0.point(Start) + delta}); out.push_back({{id, End}, g0.point(End) + delta}); }
        break;
    case Geo::ArcOfHyperbola: case Geo::ArcOfParabola:   // centre / vertex and both ends: moved as a whole
        for (int pos : {int(Mid), int(Start), int(End)}) out.push_back({{id, pos}, g0.point(pos) + delta});
        break;
    case Geo::BSpline:
        for (int i = 0; i < g0.poles.size(); ++i) out.push_back({{id, kPoleBase + i}, g0.poles[i] + delta});
        break;
    }
    return out;
}

static QString fmt(double v) { return QString::number(v, 'f', 2).remove(QRegularExpression("\\.?0+$")); }

void SketchView::drawConstraintLabels(QPainter &p, const QTransform &t) const
{
    // Geometric constraints: FreeCAD icons beside each involved curve (with the constraint number).
    // Dimensions: value text. Icons for the same geometry are placed side by side.
    m_iconHits.clear();
    QHash<int, int> iconSlots, textSlots;
    QFont f = font();
    f.setPointSizeF(S().numberTextPt);
    p.setFont(f);
    const int kIcon = S().iconSize;
    const QHash<int, int> rigidMember = m_sketch->rigidHandleMap();

    for (const Constraint &c : m_sketch->constraints) {
        if (c.refs.isEmpty()) continue;
        if (c.hidden != m_showHidden) continue;   // the other "space" (FreeCAD virtual space)
        if (!c.visible && c.id != m_highlight) continue;   // FreeCAD's visibility (e.g. "display only filtered")
        if (m_hideAllConstraints && c.id != m_highlight) continue;   // panel override: only the selected one
        if (std::any_of(c.refs.begin(), c.refs.end(), [&](const Ref &r) { return !m_sketch->isVisible(r.geo); })) continue;
        if (m_sketch->constraintFrozen(c) && c.id != m_highlight) continue;   // groups with edit off show no constraints
        const bool bad = m_result.conflicting.contains(c.id) || m_result.redundant.contains(c.id) || m_result.invalid.contains(c.id);
        const bool hi = c.id == m_highlight;
        const QColor off = QColor(128, 128, 128);   // switched off (FreeCAD's deactivated colour is grey too)
        // on a rigid group's member: left out by the solver, shown like a switched-off one
        const bool leftOut = c.type != Constraint::RigidGroup && std::any_of(c.refs.begin(), c.refs.end(), [&](const Ref &r) { return rigidMember.contains(r.geo); });
        const QColor tint = bad ? S().conflict : hi ? S().select : !c.active || leftOut ? off : QColor();
        p.setOpacity((c.active && !leftOut) || hi ? 1.0 : 0.6);

        if (!c.isDimensional()) {
            if ((c.type == Constraint::Coincident || c.type == Constraint::InternalAlignment) && !bad && !hi) continue;   // FreeCAD hides these too
            // One icon per referenced curve; constraints on points use the first ref only.
            QVector<Ref> where;
            const bool atPoint = c.type == Constraint::PointOnObject
                || ((c.type == Constraint::Tangent || c.type == Constraint::Perpendicular) && (c.refs[0].isPoint() || c.refs.value(1).isPoint()));
            if (c.type == Constraint::RigidGroup) where << c.refs[0];   // one icon, on the handle
            else if (atPoint) { for (const Ref &r : c.refs) if (r.isPoint()) { where << r; break; } }   // icon at the point (FreeCAD)
            else for (const Ref &r : c.refs) if (!r.isPoint()) where << r;
            if (where.isEmpty()) where << c.refs[0];
            for (const Ref &r : where) {
                const Geo *g = std::as_const(*m_sketch).find(r.geo);
                if (!g) continue;
                QPointF a = t.map(r.isPoint() ? g->point(r.pos) : g->labelAnchor());
                int n = iconSlots[r.geo]++;
                const double numW = QFontMetricsF(f).horizontalAdvance(QString::number(c.id)) + 4;
                QRectF box(a.x() + 6 + n * (kIcon + numW), a.y() + 6, kIcon, kIcon);
                p.drawPixmap(box.topLeft(), Icons::pixmap(Icons::forConstraint(c), kIcon, tint.isValid() ? tint : S().iconTint));
                p.setPen(bad ? S().conflict : hi ? S().select : S().constraintNumber);
                p.drawText(box.topRight() + QPointF(1, kIcon - 2), QString::number(c.id));
                m_iconHits.push_back({box.adjusted(-2, -2, 12, 2), c.id});
            }
            continue;
        }

        const QColor col = hi ? S().select : bad ? S().conflict : !c.active ? off : !c.driving ? S().dimensionReference
                         : !c.expression.isEmpty() ? S().dimensionFormula : S().dimension;
        QRectF hit = drawDimension(p, t, c, col);
        if (!hit.isNull()) m_iconHits.push_back({hit.adjusted(-3, -3, 3, 3), c.id});
        p.setFont(f);
    }
    p.setOpacity(1.0);
    if (m_showHidden) {   // say so: otherwise constraints seem to have vanished
        QFont bf = font(); bf.setBold(true); p.setFont(bf);
        p.setPen(S().select);
        p.drawText(QRectF(8, 6, width() - 16, 24), Qt::AlignLeft | Qt::AlignTop,
                   "Showing hidden constraints only (Z, Z with nothing selected to go back)");
        p.setFont(f);
    }
}

int SketchView::iconAt(const QPointF &s) const
{
    for (auto it = m_iconHits.crbegin(); it != m_iconHits.crend(); ++it)
        if (it->first.contains(s)) return it->second;
    return 0;
}

void SketchView::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), S().background);
    const QTransform t = worldToScreen();

    // Grid
    double s = gridStep();
    QPointF w0 = toWorld(QPointF(0, height())), w1 = toWorld(QPointF(width(), 0));
    for (int pass = 0; m_grid.show && pass < 2; ++pass) {
        double step = pass == 0 ? s : s * std::max(1, m_grid.majorEvery);
        if (step * m_zoom < 4) continue;   // a fixed spacing too fine to draw at this zoom
        p.setPen(QPen(pass == 0 ? S().gridMinor : S().gridMajor, 1));
        for (double x = std::floor(w0.x() / step) * step; x <= w1.x(); x += step)
            p.drawLine(t.map(QPointF(x, w0.y())), t.map(QPointF(x, w1.y())));
        for (double y = std::floor(w0.y() / step) * step; y <= w1.y(); y += step)
            p.drawLine(t.map(QPointF(w0.x(), y)), t.map(QPointF(w1.x(), y)));
    }
    // Sketch axes and origin: selectable, usable in constraints (as in FreeCAD).
    auto axisColor = [&](int id, QColor base) {
        Ref r{id, Edge};
        return m_selected.contains(r) ? S().select : m_hover == r ? S().preselect : base;
    };
    p.setPen(QPen(axisColor(kHAxis, S().axisH), m_hover == Ref{kHAxis, Edge} || m_selected.contains(Ref{kHAxis, Edge}) ? 2.5 : 1.5));
    p.drawLine(t.map(QPointF(w0.x(), 0)), t.map(QPointF(w1.x(), 0)));
    p.setPen(QPen(axisColor(kVAxis, S().axisV), m_hover == Ref{kVAxis, Edge} || m_selected.contains(Ref{kVAxis, Edge}) ? 2.5 : 1.5));
    p.drawLine(t.map(QPointF(0, w0.y())), t.map(QPointF(0, w1.y())));
    {
        Ref o{kHAxis, Start};
        bool os = m_selected.contains(o), oh = m_hover == o;
        p.setPen(Qt::NoPen);
        p.setBrush(os ? S().select : oh ? S().preselect : S().origin);
        p.drawEllipse(t.map(QPointF(0, 0)), os || oh ? 5.5 : 4, os || oh ? 5.5 : 4);
        p.setBrush(Qt::NoBrush);
    }

    // Which geometry is involved in bad or highlighted constraints?
    QSet<int> badGeo, hiGeo;
    for (const Constraint &c : m_sketch->constraints) {
        bool bad = m_result.conflicting.contains(c.id) || m_result.redundant.contains(c.id);
        for (const Ref &r : c.refs) {
            if (bad && !m_sketch->isFrozen(r.geo)) badGeo.insert(r.geo);   // edit off: never shown as an error

        }
    }
    paintBSplineInfo(p, t);
    const bool full = m_result.fullyConstrained() && !m_sketch->geometry.isEmpty();
    QVector<QPair<QPointF, bool>> marked;   // selected / hovered points, drawn last so a coincident point can't cover them

    const QHash<int, int> rigidMember = m_sketch->rigidHandleMap();
    for (const Geo &g : m_sketch->geometry) {
        if (!m_sketch->isVisible(g.id)) continue;
        const bool frozen = m_sketch->isFrozen(g.id);   // edit off: plain colours, whatever its state
        // FreeCAD 26.3: a rigid group's members take their handle's colours and show no points
        const int cid = rigidMember.value(g.id, g.id);
        const bool isMember = cid != g.id;
        bool sel = m_selected.contains(Ref{cid, Edge});
        // Per element, as in FreeCAD: light green once it can no longer move.
        const bool done = !frozen && (full || m_result.isGeoConstrained(cid));
        QColor c = sel || hiGeo.contains(g.id) ? S().select
                 : m_hover == Ref{cid, Edge} ? S().preselect
                 : badGeo.contains(g.id) ? S().conflict
                 : g.construction ? (done ? S().constructionDone : S().construction)
                 : done ? S().fullyConstrained : S().geometry;
        QPen pen(c, S().lineWidth);
        if (g.construction) pen.setStyle(Qt::DashLine);
        p.setPen(pen);
        drawGeo(p, g, t);
        p.setPen(Qt::NoPen);
        for (int pos : isMember ? QVector<int>{} : g.pointPositions()) {
            Ref r{g.id, pos};
            bool ps = m_selected.contains(r), ph = m_hover == r;
            if (ps || ph) { marked << qMakePair(t.map(g.point(pos)), ps); continue; }
            p.setBrush(ps ? S().select : ph ? S().preselect : badGeo.contains(g.id) ? S().conflict
                       : !frozen && (full || m_result.isPointConstrained(r)) ? S().fullyConstrained : S().vertex);
            double rad = ps || ph ? S().vertexSize * 1.5 : S().vertexSize;
            p.drawEllipse(t.map(g.point(pos)), rad, rad);
        }
        p.setBrush(Qt::NoBrush);
    }
    for (const auto &[pt, sel] : marked) {
        p.setPen(Qt::NoPen);
        p.setBrush(sel ? S().select : S().preselect);
        p.drawEllipse(pt, S().vertexSize * 1.5, S().vertexSize * 1.5);
    }
    p.setBrush(Qt::NoBrush);
    p.setOpacity(1.0);

    drawConstraintLabels(p, t);

    // Preview of the geometry being drawn
    if (!m_clicks.isEmpty()) {
        p.setPen(QPen(S().preselect, 1.5, Qt::DashLine));
        Geo g;
        if (m_tool == DrawLine) { g.type = Geo::Line; g.p1 = m_clicks[0]; g.p2 = m_cursor; drawGeo(p, g, t); }
        else if (m_tool == DrawText && QLineF(m_clicks[0], m_cursor).length() > 1e-6) {   // the line, and a sample text on it
            g.type = Geo::Line; g.p1 = m_clicks[0]; g.p2 = m_cursor; drawGeo(p, g, t);
            Geo tx; tx.type = Geo::Text; tx.text = "Text"; tx.textHeightMode = method(DrawText) == 0; tx.textHandle = -1;
            TextPath::placeOnHandle(tx, g);
            drawGeo(p, tx, t);
        }
        else if (m_tool == DrawPolyline) { g.type = Geo::Line; g.p1 = m_clicks[0]; g.p2 = m_cursor; drawGeo(p, g, t); }
        else if (m_tool == DrawRect) {
            Tools::RectSpec r; bool ok;
            rectSpecFrom(method(DrawRect), m_rectRounded, m_rectFrame, m_clicks, m_cursor, &r, &ok);
            Sketch scratch;
            if (ok && !Tools::addRectangleShape(scratch, r).isEmpty()) for (const Geo &gg : scratch.geometry) drawGeo(p, gg, t);
            else if (m_clicks.size() >= 1) p.drawLine(t.map(m_clicks.last()), t.map(m_cursor));
        }
        else if (m_tool == DrawPolygon) {
            for (const Geo &pg : Tools::polygonPreview(m_clicks[0], m_cursor, m_polygonSides)) drawGeo(p, pg, t);
            p.drawEllipse(t.map(m_clicks[0]), QLineF(m_clicks[0], m_cursor).length() * m_zoom, QLineF(m_clicks[0], m_cursor).length() * m_zoom);
        } else if (m_tool == DrawSlot) {
            if (m_clicks.size() == 1) for (const Geo &sg : Tools::slotPreview(m_clicks[0], m_cursor)) drawGeo(p, sg, t);
            else {   // third click sets the thickness: distance from the cursor to the centre line
                QLineF axis(m_clicks[0], m_clicks[1]);
                QPointF u = (m_clicks[1] - m_clicks[0]) / std::max(axis.length(), 1e-12), n(-u.y(), u.x());
                double r = std::max(std::abs(QPointF::dotProduct(m_cursor - m_clicks[0], n)), 1e-3);
                for (const Geo &sg : Tools::slotPreview(m_clicks[0], m_clicks[1], r)) drawGeo(p, sg, t);
            }
        }
        else if (m_tool == DrawCircle && method(DrawCircle) == 1) {
            Geo a; bool st;
            if (m_clicks.size() == 2 && Tools::arc3Points(m_clicks[0], m_cursor, m_clicks[1], &a, &st)) { g.type = Geo::Circle; g.center = a.center; g.r = a.r; drawGeo(p, g, t); }
            else p.drawLine(t.map(m_clicks.last()), t.map(m_cursor));
        }
        else if (m_tool == DrawCircle) { g.type = Geo::Circle; g.center = m_clicks[0]; g.r = QLineF(m_clicks[0], m_cursor).length(); drawGeo(p, g, t); }
        else if (m_tool == DrawEllipse && method(DrawEllipse) == 1) {   // axis ends, then a rim point
            if (m_clicks.size() == 1) {
                p.drawLine(t.map(m_clicks[0]), t.map(m_cursor));
                const QPointF c = (m_clicks[0] + m_cursor) / 2;
                p.drawEllipse(t.map(c), QLineF(c, m_cursor).length() * m_zoom, QLineF(c, m_cursor).length() * m_zoom);
            } else {
                drawGeo(p, ellipseFromClicks((m_clicks[0] + m_clicks[1]) / 2, m_clicks[1], m_cursor), t);
                p.drawLine(t.map(m_clicks[0]), t.map(m_clicks[1]));
            }
        }
        else if (m_tool == DrawEllipse || m_tool == DrawArcEllipse) {
            if (m_clicks.size() == 1) {
                p.drawLine(t.map(m_clicks[0]), t.map(m_cursor));
                double r = QLineF(m_clicks[0], m_cursor).length() * m_zoom;
                p.drawEllipse(t.map(m_clicks[0]), r, r);
            } else if (m_clicks.size() == 2) {
                drawGeo(p, ellipseFromClicks(m_clicks[0], m_clicks[1], m_cursor), t);
                p.drawLine(t.map(m_clicks[0]), t.map(m_clicks[1]));
            } else {
                double u0;
                Geo e = ellipseFromClicks(m_clicks[0], m_clicks[1], m_clicks[2], &u0);
                QPen keep = p.pen(); QPen faint = keep; QColor fc = faint.color(); fc.setAlpha(80); faint.setColor(fc);
                p.setPen(faint); drawGeo(p, e, t); p.setPen(keep);
                e.type = Geo::ArcOfEllipse;
                e.a0 = std::min(u0, u0 + m_arcSweep); e.a1 = std::max(u0, u0 + m_arcSweep);
                if (e.a1 - e.a0 > 1e-6) drawGeo(p, e, t);
            }
        } else if (m_tool == DrawArcHyperbola || m_tool == DrawArcParabola) {
            const bool hyp = m_tool == DrawArcHyperbola;
            if (m_clicks.size() == 1) p.drawLine(t.map(m_clicks[0]), t.map(m_cursor));
            else {
                p.drawLine(t.map(m_clicks[0]), t.map(m_clicks[1]));
                Geo g; double u0 = 0, u1 = 0; bool ok = true;
                const QPointF third = m_clicks.size() >= 3 ? m_clicks[2] : m_cursor;
                if (hyp) ok = hyperbolaFrom(m_clicks[0], m_clicks[1], third, &g, &u0);
                else { g = parabolaFrom(m_clicks[0], m_clicks[1]); ok = g.r > 1e-9; u0 = parabolaParam(g, third); }
                if (ok) {
                    if (m_clicks.size() == 2) { g.a0 = -std::abs(u0); g.a1 = std::abs(u0); }   // symmetric, through the cursor
                    else {
                        if (hyp) ok = hyperbolaParam(g, m_cursor, &u1); else u1 = parabolaParam(g, m_cursor);
                        g.a0 = std::min(u0, u1); g.a1 = std::max(u0, u1);
                    }
                    if (ok && g.a1 - g.a0 > 1e-9) drawGeo(p, g, t);
                }
            }
        } else if (m_tool == DrawArc3) {
            if (m_clicks.size() == 1) p.drawLine(t.map(m_clicks[0]), t.map(m_cursor));
            else { Geo a; bool st; if (Tools::arc3Points(m_clicks[0], m_clicks[1], m_cursor, &a, &st)) drawGeo(p, a, t); else p.drawLine(t.map(m_clicks[0]), t.map(m_clicks[1])); }
        } else if (m_tool == DrawArcSlot) {
            const double R = QLineF(m_clicks[0], m_clicks.value(1, m_cursor)).length();
            if (m_clicks.size() == 1) { p.drawLine(t.map(m_clicks[0]), t.map(m_cursor)); p.drawEllipse(t.map(m_clicks[0]), R * m_zoom, R * m_zoom); }
            else {
                const double start = std::atan2(m_clicks[1].y() - m_clicks[0].y(), m_clicks[1].x() - m_clicks[0].x());
                if (m_clicks.size() == 2) drawGeo(p, arcFromSweep(m_clicks[0], R, start, m_arcSweep), t);
                else if (method(DrawArcSlot) == 1) {
                    for (const Geo &sg : Tools::arcRectSlotPreview(m_clicks[0], R, start, m_arcSweep, QLineF(m_clicks[0], m_cursor).length())) drawGeo(p, sg, t);
                } else {
                    const double w = std::min(R, std::abs(R - QLineF(m_clicks[0], m_cursor).length()));
                    for (const Geo &sg : Tools::arcSlotPreview(m_clicks[0], R, start, m_arcSweep, std::max(w, 1e-3))) drawGeo(p, sg, t);
                }
            }
        } else if (isSplineTool()) {
            QVector<QPointF> pts = m_clicks;
            if (QLineF(pts.last(), m_cursor).length() > 1e-9) pts << m_cursor;
            Geo b;
            if (splineThroughPoints()) {
                if (pts.size() == 2 || !Curves::interpolateBSpline(pts, splinePeriodic() && pts.size() >= 3, &b)) p.drawLine(t.map(pts.first()), t.map(pts.last()));
                else drawGeo(p, b, t);
            } else {
                b.type = Geo::BSpline; b.poles = pts; b.degree = m_splineDegree; b.periodic = splinePeriodic() && pts.size() >= 3;
                Curves::normaliseBSpline(b);
                drawGeo(p, b, t);
            }
        }
        else if (m_tool == DrawArc) {
            if (m_clicks.size() == 1) {   // sizing: whole circle + radius, as FreeCAD shows it
                p.drawLine(t.map(m_clicks[0]), t.map(m_cursor));
                double r = QLineF(m_clicks[0], m_cursor).length() * m_zoom;
                p.drawEllipse(t.map(m_clicks[0]), r, r);
            } else {
                double r = QLineF(m_clicks[0], m_clicks[1]).length();
                double start = std::atan2(m_clicks[1].y() - m_clicks[0].y(), m_clicks[1].x() - m_clicks[0].x());
                drawGeo(p, arcFromSweep(m_clicks[0], r, start, m_arcSweep), t);
            }
        }
    }
    ovpPaint(p, t);
    if (isTransformTool() && !m_clicks.isEmpty()) {   // the copies where they would go
        TransformSpecOut out;
        p.setPen(QPen(S().preselect, 1, Qt::DashLine));
        const int n = m_clicks.size();
        p.drawLine(t.map(m_clicks[0]), t.map(n >= 2 && m_tool != RotateTool ? m_clicks[1] : m_cursor));
        if (n >= 2) p.drawLine(t.map(m_clicks[0]), t.map(m_cursor));
        if (xfSpec(true, &out)) {
            p.setPen(QPen(S().preselect, 1.5));
            for (const Geo &og : Tools::transformPreview(*m_sketch, m_xfIds, out.spec)) drawGeo(p, og, t);
        }
    }
    if (m_tool == Offset && !m_offsetPreview.isEmpty()) {
        p.setPen(QPen(S().preselect, 1.5, Qt::DashLine));
        for (const Geo &og : m_offsetPreview) drawGeo(p, og, t);
    }
    if (m_tool == Extend && m_extendGeo) {
        p.setPen(QPen(S().preselect, 2, Qt::DashLine));
        drawGeo(p, m_extendPreview, t);
        p.setBrush(S().preselect); p.setPen(Qt::NoPen);
        p.drawEllipse(t.map(m_extendPreview.point(m_extendPos)), 4, 4);
        p.setBrush(Qt::NoBrush);
    }
    if (m_tool == Mirror && (m_hover.geo == kHAxis || m_hover.geo == kVAxis) && !m_hover.isPoint()) {   // highlight the axis
        p.setPen(QPen(S().preselect, 2.5));
        if (m_hover.geo == kHAxis) p.drawLine(QPointF(0, t.map(QPointF(0, 0)).y()), QPointF(width(), t.map(QPointF(0, 0)).y()));
        else p.drawLine(QPointF(t.map(QPointF(0, 0)).x(), 0), QPointF(t.map(QPointF(0, 0)).x(), height()));
    }
    if (m_boxing) {
        QRect r = QRect(m_boxStart, m_boxEnd).normalized();
        bool window = m_boxEnd.x() >= m_boxStart.x();
        p.setPen(QPen(window ? QColor(90, 160, 255) : QColor(110, 230, 130), 1, window ? Qt::SolidLine : Qt::DashLine));
        p.setBrush(window ? QColor(90, 160, 255, 40) : QColor(110, 230, 130, 30));
        p.drawRect(r);
        p.setBrush(Qt::NoBrush);
    }
    if (m_dragging && !m_dragSuggest.isEmpty()) {   // what dropping the dragged point here adds (FreeCAD 26.3)
        const int sz = std::max(12, S().iconSize);
        for (int k = 0; k < m_dragSuggest.size(); ++k)
            p.drawPixmap(t.map(m_lastWorld) + QPointF(12 + k * (sz + 2), 10), Icons::get(Icons::forConstraint(m_dragSuggest[k])).pixmap(sz, sz));
    }
    if (m_tool != Select && m_tool != Trim && m_tool != Fillet && m_tool != Chamfer && m_tool != Split && m_tool != Extend && m_tool != Offset) {
        p.setPen(QPen(m_cursorRef.geo ? S().select : S().preselect, 1.5));
        p.drawEllipse(t.map(m_cursor), m_cursorRef.geo ? 6 : 4, m_cursorRef.geo ? 6 : 4);
        // Icons of the constraints this click would add, beside the cursor (as FreeCAD).
        int k = 0;
        const int sz = std::max(12, S().iconSize);
        for (Constraint::Type ty : suggestedConstraints()) {
            Constraint c; c.type = ty;
            const QPointF at = t.map(m_cursor) + QPointF(12 + k * (sz + 2), 10);
            p.drawPixmap(QPointF(at.x(), at.y()), Icons::get(Icons::forConstraint(c)).pixmap(sz, sz));
            ++k;
        }
    }
}

bool SketchView::singlePointDrag() const
{
    return m_dragging && m_dragRef.isPoint() && !isAxis(m_dragRef.geo) && !(m_pressWasSelected && m_selected.size() > 1);
}

// FreeCAD 26.3 DrawSketchHandlerDragAutoConstraint::updateSuggestions: the nearest other point
// (or the origin) -> coincident; else the nearest curve -> point on it (a line's middle: symmetric);
// else an axis; and horizontal / vertical for a line within 2 degrees. Existing ones are left out.
void SketchView::updateDragSuggestions()
{
    m_dragSuggest.clear();
    if (!singlePointDrag() || !m_autoConstraints) return;
    const Ref d = m_dragRef;
    const QPointF at = m_sketch->pointAt(d);
    if (QLineF(at, m_dragPointStart).length() < 1e-7) return;
    const double snap = kPickPx / m_zoom;
    auto make = [&](Constraint::Type t, QVector<Ref> refs) { Constraint c; c.type = t; c.refs = refs; return c; };
    Ref bestPt; double bestD = snap;
    for (const Geo &g : m_sketch->geometry)
        for (int pos : g.pointPositions()) {
            if (Ref{g.id, pos} == d || !m_sketch->isVisible(g.id)) continue;
            const double dist = QLineF(g.point(pos), at).length();
            if (dist < bestD) { bestD = dist; bestPt = Ref{g.id, pos}; }
        }
    if (bestPt.geo) m_dragSuggest << make(Constraint::Coincident, {d, bestPt});
    else if (QLineF(at, QPointF(0, 0)).length() < snap) m_dragSuggest << make(Constraint::Coincident, {d, Ref{kHAxis, Start}});
    else {
        int bestCurve = 0; double cd = 1e300; bool centre = false;
        for (const Geo &g : m_sketch->geometry) {
            if (g.id == d.geo || !g.isCurve() || !m_sketch->isVisible(g.id)) continue;
            double dist; bool mid = false;
            if (g.type == Geo::Line) {
                const QPointF ab = g.p2 - g.p1;
                const double l2 = QPointF::dotProduct(ab, ab);
                if (l2 < 1e-14) continue;
                const double tt = std::clamp(QPointF::dotProduct(at - g.p1, ab) / l2, 0.0, 1.0);
                dist = QLineF(at, g.p1 + ab * tt).length();
                mid = QLineF(at, (g.p1 + g.p2) / 2).length() < std::sqrt(l2) * 0.05;
            } else dist = Curves::distance(g, at);
            if (dist < snap && dist < cd) { cd = dist; bestCurve = g.id; centre = mid; }
        }
        if (bestCurve) m_dragSuggest << (centre ? make(Constraint::Symmetric, {Ref{bestCurve, Start}, Ref{bestCurve, End}, d}) : make(Constraint::PointOnObject, {d, Ref{bestCurve, Edge}}));
        else if (std::abs(at.y()) < snap) m_dragSuggest << make(Constraint::PointOnObject, {d, Ref{kHAxis, Edge}});
        else if (std::abs(at.x()) < snap) m_dragSuggest << make(Constraint::PointOnObject, {d, Ref{kVAxis, Edge}});
    }
    if (const Geo *g = m_sketch->find(d.geo); g && g->type == Geo::Line) {
        const double a = std::abs(std::atan2(g->p2.y() - g->p1.y(), g->p2.x() - g->p1.x())), dev = 2 * M_PI / 180;
        if (a < dev || M_PI - a < dev) m_dragSuggest << make(Constraint::Horizontal, {Ref{d.geo, Edge}});
        else if (std::abs(a - M_PI / 2) < dev) m_dragSuggest << make(Constraint::Vertical, {Ref{d.geo, Edge}});
    }
    // leave out what is already there
    m_dragSuggest.removeIf([&](const Constraint &n) {
        for (const Constraint &c : m_sketch->constraints) {
            if (c.type != n.type) continue;
            if (n.type == Constraint::Coincident && c.refs.size() == 2 && c.refs.contains(n.refs[0]) && c.refs.contains(n.refs[1])) return true;
            if (n.type == Constraint::PointOnObject && c.refs == n.refs) return true;
            if (n.type == Constraint::Symmetric && c.refs.size() == 3 && c.refs[2] == d && c.refs[0].geo == n.refs[0].geo && c.refs[1].geo == n.refs[0].geo) return true;
            if ((n.type == Constraint::Horizontal || n.type == Constraint::Vertical) && c.refs.size() == 1 && c.refs[0].geo == n.refs[0].geo) return true;
        }
        return false;
    });
    update();
}

// ---- drawing tools ----

// FreeCAD's seekTangentAutoConstraint: the curve the segment start -> end touches (a circle, arc,
// ellipse or arc of ellipse), within a few pixels; the nearest wins. 0 if none.
int SketchView::tangentCandidate(QPointF start, QPointF end, int skip) const
{
    const QPointF dir = end - start;
    const double len = std::hypot(dir.x(), dir.y());
    if (len < 1e-9) return 0;
    double best = 6.0 / m_zoom;   // FreeCAD: 0.1 x the view's scale factor
    int found = 0;
    auto dotp = [](QPointF a, QPointF b) { return a.x() * b.x() + a.y() * b.y(); };
    for (const Geo &g : m_sketch->geometry) {
        if (g.id == skip || !m_sketch->isVisible(g.id)) continue;
        if (g.type == Geo::Circle || g.type == Geo::Arc) {
            if (dotp(dir, g.center - end) > 0 || dotp(dir, g.center - start) < 0) continue;   // touches between the ends
            const QPointF rel = g.center - end;
            const QPointF proj = rel - dotp(rel, dir) / (len * len) * dir;   // centre to the line, perpendicular
            const double dev = std::abs(std::hypot(proj.x(), proj.y()) - g.r);
            if (dev >= best) continue;
            if (g.type == Geo::Arc) {   // the touching point must be on the arc
                const QPointF touch = -proj;
                double ang = std::atan2(touch.y(), touch.x());
                while (ang < g.a0) ang += 2 * M_PI;
                if (ang > g.a1) continue;
            }
            best = dev; found = g.id;
        } else if (g.type == Geo::Ellipse || g.type == Geo::ArcOfEllipse) {
            const double cf = g.focusDistance();
            const QPointF f1 = g.center + cf * g.majorDir(), f2 = g.center - cf * g.majorDir();
            const QPointF n(dir.y() / len, -dir.x() / len);
            const double d = dotp(n, end - f1);
            const QPointF m = f1 + 2 * d * n;   // focus 1 mirrored in the line
            const double dev = std::abs(std::hypot((m - f2).x(), (m - f2).y()) - 2 * g.r);
            if (dev >= best) continue;
            if (g.type == Geo::ArcOfEllipse) {   // the touching point (on the line towards focus 2's mirror) on the arc
                // where the line from focus 2 to the mirrored focus 1 crosses the drawn line
                const QPointF e = m - f2;
                const double den = n.x() * e.x() + n.y() * e.y();
                if (std::abs(den) < 1e-12) continue;
                const QPointF touch = f2 + (dotp(n, end - f2) / den) * e;
                const QPointF q = touch - g.center;
                double u = std::atan2(dotp(q, g.minorDir()) / g.r2, dotp(q, g.majorDir()) / g.r);
                while (u < g.a0) u += 2 * M_PI;
                if (u > g.a1) continue;
            }
            best = dev; found = g.id;
        }
    }
    return found;
}

void SketchView::finishGeometry(const Geo &g, const Geo *attachText)
{
    emit aboutToModify();
    int id = m_sketch->add(g);
    auto coincide = [&](int i, int pos) {
        if (i < m_clickRefs.size() && m_clickRefs[i].geo) {
            addSnapConstraint(Ref{id, pos}, m_clickRefs[i]);
        }
    };
    if (g.type == Geo::Point || g.type == Geo::Text) {
        coincide(0, Start);
    } else if (g.type == Geo::Line) {
        coincide(0, Start);
        coincide(1, End);
        // Auto horizontal / vertical within 2 degrees (FreeCAD seekAlignmentAutoConstraint),
        // unless an angle was typed (that adds its own constraint).
        bool typedAngle = false;
        for (const Ovp &o : m_ovpLog) typedAngle = typedAngle || o.kind == Ovp::Angle;
        const double a = std::abs(std::atan2(g.p2.y() - g.p1.y(), g.p2.x() - g.p1.x())), dev = 2 * M_PI / 180;
        Constraint hv; hv.refs = {Ref{id, Edge}};
        if (m_autoConstraints && !typedAngle && (a < dev || M_PI - a < dev)) { hv.type = Constraint::Horizontal; m_sketch->addConstraint(hv); }
        else if (m_autoConstraints && !typedAngle && std::abs(a - M_PI / 2) < dev) { hv.type = Constraint::Vertical; m_sketch->addConstraint(hv); }
        // Tangent to a circle, arc, ellipse or arc of ellipse it just touches (FreeCAD seekTangentAutoConstraint).
        if (m_autoConstraints && m_snapSettings.enabled && m_snapSettings.objects) {
            const int t = tangentCandidate(g.p1, g.p2, id);
            if (t) { Constraint tc; tc.type = Constraint::Tangent; tc.refs = {Ref{id, Edge}, Ref{t, Edge}}; m_sketch->addConstraint(tc); }
        }
    } else {
        coincide(0, Mid);
        if (g.type == Geo::Arc) coincide(1, m_arcReversed ? End : Start);
    }
    if (attachText) {   // FreeCAD 26.3: the text follows this handle line
        Geo t = *attachText;
        t.textHandle = id;
        if (const Geo *h = m_sketch->find(id)) TextPath::placeOnHandle(t, *h);
        m_sketch->add(t);
    }
    commit();
    m_clicks.clear();
    m_clickRefs.clear();
    if (g.type == Geo::Line && m_tool == DrawPolyline) {   // chain: next segment starts at this end
        const Geo *ng = m_sketch->find(id);
        m_clicks.push_back(ng ? ng->p2 : g.p2);
        m_clickRefs.push_back(Ref{id, End});
    }
}

void SketchView::finishRectangle(QPointF a, QPointF b)
{
    emit aboutToModify();
    QPointF c[4] = {a, QPointF(b.x(), a.y()), b, QPointF(a.x(), b.y())};
    int id[4];
    for (int i = 0; i < 4; ++i) {
        Geo g; g.type = Geo::Line; g.construction = m_construction; g.p1 = c[i]; g.p2 = c[(i + 1) % 4];
        id[i] = m_sketch->add(g);
    }
    auto add = [&](Constraint::Type t, QVector<Ref> refs) { Constraint k; k.type = t; k.refs = refs; m_sketch->addConstraint(k); };
    for (int i = 0; i < 4; ++i) add(Constraint::Coincident, {Ref{id[i], End}, Ref{id[(i + 1) % 4], Start}});
    add(Constraint::Horizontal, {Ref{id[0], Edge}});
    add(Constraint::Horizontal, {Ref{id[2], Edge}});
    add(Constraint::Vertical, {Ref{id[1], Edge}});
    add(Constraint::Vertical, {Ref{id[3], Edge}});
    addSnapConstraint(Ref{id[0], Start}, m_clickRefs.value(0));
    addSnapConstraint(Ref{id[2], Start}, m_clickRefs.value(1));
    commit();
    m_clicks.clear();
    m_clickRefs.clear();
}

void SketchView::finishRectangleShape()
{
    Tools::RectSpec r;
    bool ok;
    rectSpecFrom(method(DrawRect), m_rectRounded, m_rectFrame, m_clicks, m_cursor, &r, &ok);
    r.construction = m_construction;
    if (!ok) { m_clicks.clear(); m_clickRefs.clear(); update(); return; }
    emit aboutToModify();
    QString err;
    const QVector<int> ids = Tools::addRectangleShape(*m_sketch, r, &err);
    if (ids.isEmpty()) { emit message(err); m_clicks.removeLast(); m_clickRefs.removeLast(); update(); return; }
    // Snapped clicks (corners only exist as points without rounded corners)
    const int m = method(DrawRect);
    if (m == 1) addSnapConstraint(Ref{ids.last(), Start}, m_clickRefs.value(0));
    if (r.radius <= 0) {
        if (m == 0) { addSnapConstraint(Ref{ids[0], Start}, m_clickRefs.value(0)); addSnapConstraint(Ref{ids[2], Start}, m_clickRefs.value(1)); }
        if (m == 1) addSnapConstraint(Ref{ids[0], Start}, m_clickRefs.value(1));
        if (m == 2) { addSnapConstraint(Ref{ids[0], Start}, m_clickRefs.value(0)); addSnapConstraint(Ref{ids[1], Start}, m_clickRefs.value(1)); }
    }
    commit();
    m_clicks.clear(); m_clickRefs.clear();
    update();
}

// ---- input ----
// Did an operation change or remove anything in a group with edit off? (Such groups are only
// references: tools that would alter them are undone.)
static bool frozenChanged(const Sketch &before, const Sketch &after)
{
    for (const Geo &g : before.geometry) {
        if (!before.isFrozen(g.id)) continue;
        const Geo *n = after.find(g.id);
        if (!n) return true;
        auto ne = [](QPointF a, QPointF b) { return QLineF(a, b).length() > 1e-9; };
        if (n->type != g.type || n->group != g.group || n->construction != g.construction || ne(n->p1, g.p1) || ne(n->p2, g.p2)
            || ne(n->center, g.center) || std::abs(n->r - g.r) > 1e-9 || std::abs(n->r2 - g.r2) > 1e-9 || std::abs(n->rot - g.rot) > 1e-9
            || std::abs(n->a0 - g.a0) > 1e-9 || std::abs(n->a1 - g.a1) > 1e-9 || n->poles.size() != g.poles.size())
            return true;
        for (int i = 0; i < g.poles.size(); ++i) if (ne(n->poles[i], g.poles[i])) return true;
    }
    return false;
}
static const char *kFrozenMsg = "That would change a group with edit off, so it was not done.";

void SketchView::mousePressEvent(QMouseEvent *e)
{
    struct Notify { SketchView *v; ~Notify() { v->notifySelection(); } } notifyOnExit{this};
    if (e->button() == Qt::MiddleButton) { m_panning = true; m_panLast = e->pos(); setCursor(Qt::ClosedHandCursor); return; }
    if (e->button() == Qt::RightButton) {
        if (isSplineTool() && m_clicks.size() >= 2) { finishBSpline(); return; }
        cancelTool(); return;
    }
    if (e->button() != Qt::LeftButton) return;
    if (int i = ovpAt(e->position()); i >= 0) { m_ovpFocus = i; update(); return; }   // focus a typed-value box

    if (m_tool == Select) {
        if (int cid = iconAt(e->position())) {   // constraint icons/labels sit on top of geometry
            m_highlight = cid;
            emit constraintClicked(cid);
            const Constraint *c = m_sketch->findConstraint(cid);
            if (c && c->isDimensional()) { m_labelDrag = cid; m_labelMoved = false; }
        } else if (m_hover.geo) {
            // Clicking adds to the selection (FreeCAD style); clicking a selected item again removes it.
            m_pressWasSelected = m_selected.contains(m_hover);
            if (!m_pressWasSelected) m_selected.push_back(m_hover);
            m_dragRef = m_hover;
            m_dragStart = toWorld(e->position());
            m_dragStartPx = e->pos();
            m_dragGeo = *std::as_const(*m_sketch).find(m_hover.geo);
        } else if (int cid = iconAt(e->position())) {
            m_highlight = cid;
            emit constraintClicked(cid);
            const Constraint *c = m_sketch->findConstraint(cid);
            if (c && c->isDimensional()) { m_labelDrag = cid; m_labelMoved = false; }
        } else {
            if (!(e->modifiers() & Qt::ControlModifier)) m_selected.clear();
            m_highlight = 0;
            emit constraintClicked(0);
            m_boxing = true;
            m_boxStart = m_boxEnd = e->pos();
        }
        update();
        return;
    }

    if (m_tool == Dimension) { dimClick(toWorld(e->position())); update(); return; }
    if (m_tool == Extend && m_extendGeo) {   // step 2: apply the previewed length, attach to what's under the cursor
        int id = m_extendGeo;
        m_extendGeo = 0;
        emit aboutToModify();
        if (Geo *g = m_sketch->find(id)) { int keepGroup = g->group; *g = m_extendPreview; g->group = keepGroup; }
        Ref end{id, m_extendPos};
        Constraint c;
        if (m_cursorRef.geo && m_cursorRef.geo != id) addSnapConstraint(end, m_cursorRef);
        else if (m_hover.geo && m_hover.geo != id && !m_hover.isPoint() && !isAxis(m_hover.geo)) {
            c.type = Constraint::PointOnObject; c.refs = {end, Ref{m_hover.geo, Edge}}; m_sketch->addConstraint(c);
        }
        m_hover = {};
        commit();
        return;
    }
    if (m_tool == Split || m_tool == Extend) {
        if (!m_hover.geo || m_hover.isPoint() || isAxis(m_hover.geo)) {
            emit message(m_tool == Split ? "Click a line, circle or arc where it should be split." : "Click a line or arc near the end to change.");
            return;
        }
        if (m_tool == Extend) {   // step 1: pick the element and the end nearest the click (FreeCAD)
            const Geo *g = m_sketch->find(m_hover.geo);
            if (!g || (g->type != Geo::Line && g->type != Geo::Arc)) { emit message("Extend works on lines and arcs."); return; }
            QPointF w = toWorld(e->position());
            m_extendGeo = g->id;
            m_extendFromStart = QLineF(w, g->point(Start)).length() < QLineF(w, g->point(End)).length();
            m_extendPreview = Tools::extendPreview(*g, m_extendFromStart, w, &m_extendPos);
            emit message("Move to set the new end (longer or shorter), click to finish. Clicking on a point or curve attaches to it.");
            update();
            return;
        }
        Sketch backup = *m_sketch;
        QString err;
        emit aboutToModify();
        if (!Tools::split(*m_sketch, m_hover.geo, toWorld(e->position()), &err)) { *m_sketch = backup; emit message(err); return; }
        if (frozenChanged(backup, *m_sketch)) { *m_sketch = backup; emit message(kFrozenMsg); return; }
        m_hover = {};
        m_selected.clear();
        commit();
        return;
    }
    if (m_tool == Mirror) {   // click the mirror line, point or axis
        Ref axis = m_hover;
        if (!axis.geo) { emit message("Click a line, a point, or an axis to mirror about."); return; }
        Sketch backup = *m_sketch;
        QString err;
        emit aboutToModify();
        QVector<int> made = Tools::mirror(*m_sketch, m_mirrorIds, axis, &err, m_mirrorConstraints);
        if (made.isEmpty()) { *m_sketch = backup; emit message(err); return; }
        if (m_mirrorDelete) for (int id : m_mirrorIds) if (m_sketch->isEditable(id)) m_sketch->remove(id);
        m_selected.clear();
        for (int id : made) m_selected << Ref{id, Edge};
        m_mirrorIds.clear();
        setTool(Select);
        commit();
        emit message(QString("Mirrored %1 element(s).").arg(made.size()));
        return;
    }
    if (m_tool == KnotMultUp || m_tool == KnotMultDown || m_tool == InsertKnot) {   // FreeCAD's knot tools: click on a B-spline
        const Geo *g = m_hover.geo ? std::as_const(*m_sketch).find(m_hover.geo) : nullptr;
        if (!g || g->type != Geo::BSpline) { emit message(m_tool == InsertKnot ? "Click a B-spline where the knot goes." : "Click a B-spline next to the knot."); return; }
        const QPointF w = toWorld(e->position());
        Sketch backup = *m_sketch;
        QString err;
        emit aboutToModify();
        bool ok;
        if (m_tool == InsertKnot) ok = Tools::bsplineInsertKnot(*m_sketch, g->id, Curves::closestParam(*g, w), &err);
        else {
            const int k = Tools::nearestKnot(*m_sketch, g->id, w);
            ok = k >= 0 && Tools::bsplineMultiplicity(*m_sketch, g->id, k, m_tool == KnotMultUp ? 1 : -1, &err);
            if (k < 0) err = "This B-spline has no inner knot.";
        }
        if (!ok) { *m_sketch = backup; emit message(err); return; }
        if (!err.isEmpty()) emit message(err);
        m_hover = {};
        commit();
        return;
    }
    if (m_tool == Trim) {
        if (!m_hover.geo || m_hover.isPoint() || isAxis(m_hover.geo)) { emit message("Click the piece of a line, circle or arc to remove."); return; }
        Sketch backup = *m_sketch;
        QString err;
        emit aboutToModify();
        if (!Tools::trim(*m_sketch, m_hover.geo, toWorld(e->position()), &err)) { *m_sketch = backup; emit message(err); return; }
        if (frozenChanged(backup, *m_sketch)) { *m_sketch = backup; emit message(kFrozenMsg); return; }
        m_hover = {};
        m_selected.clear();
        commit();
        return;
    }
    if (m_tool == Fillet || m_tool == Chamfer) {   // FreeCAD 26.3: a corner point, or two curves (radius guessed)
        Tools::FilletOptions o; o.chamfer = m_tool == Chamfer; o.preserveCorner = m_filletPreserve;
        const QPointF w = toWorld(e->position());
        if (!m_hover.geo || isAxis(m_hover.geo)) { emit message(m_filletFirst.geo ? "Click the second curve." : "Click a corner point of two lines, or a curve."); return; }
        Sketch backup = *m_sketch;
        QString err;
        int made = 0;
        if (!m_filletFirst.geo && m_hover.isPoint()) {
            emit aboutToModify();
            made = Tools::filletCorner(*m_sketch, m_hover, -1, o, &err);
        } else if (!m_filletFirst.geo) {   // first curve: wait for the second
            m_filletFirst = m_hover; m_filletFirstAt = w;
            m_selected = {m_hover};
            emit toolOptionsChanged();
            update();
            return;
        } else {
            if (m_hover.geo == m_filletFirst.geo || m_hover.isPoint()) { emit message("Click a second, different curve."); return; }
            emit aboutToModify();
            const double r = Tools::edgesFilletRadius(*m_sketch, m_filletFirst.geo, m_hover.geo, m_filletFirstAt, w);
            made = Tools::filletEdges(*m_sketch, m_filletFirst.geo, m_hover.geo, m_filletFirstAt, w, r, o, &err);
            m_filletFirst = {};
            m_selected.clear();
        }
        if (!made) { *m_sketch = backup; emit message(err); emit toolOptionsChanged(); update(); return; }
        if (frozenChanged(backup, *m_sketch)) { *m_sketch = backup; emit message(kFrozenMsg); return; }
        m_hover = {};
        commit();
        emit toolOptionsChanged();
        emit message(o.chamfer ? "Chamfer added: a construction arc defines it (change its radius to resize the chamfer)." : "Fillet added: change its radius by adding a Radius constraint.");
        return;
    }
    if (m_tool == Offset) {
        QDialog dlg(this);
        dlg.setWindowTitle("Offset");
        auto *form = new QFormLayout(&dlg);
        auto *dist = new QDoubleSpinBox; dist->setRange(-1e6, 1e6); dist->setDecimals(4); dist->setSuffix(" mm"); dist->setValue(m_offsetDistance);
        auto *keep = new QCheckBox("Add offset constraints (keep the distance)");
        auto *join = new QComboBox; join->addItems({"Arc (corners rounded)", "Intersection (corners extended)"}); join->setCurrentIndex(method(Offset));
        form->addRow("Distance (sign = side)", dist);
        form->addRow("Outside corners", join);
        form->addRow("", keep);
        auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        form->addRow(bb);
        connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        if (dlg.exec() != QDialog::Accepted) return;
        Sketch backup = *m_sketch;
        QString err;
        emit aboutToModify();
        m_methods[int(Offset)] = join->currentIndex();
        QVector<int> made = Tools::offset(*m_sketch, m_offsetIds, dist->value(), keep->isChecked(), &err, join->currentIndex() == 1);
        if (made.isEmpty()) { *m_sketch = backup; emit message(err); return; }
        m_selected.clear();
        for (int id : made) m_selected << Ref{id, Edge};
        setTool(Select);
        commit();
        return;
    }
    placeClick();
}

// A click of a drawing tool at m_cursor, then the constraints for typed values (on-view parameters).
void SketchView::placeClick()
{
    if (const Group *ag = m_sketch->group(m_sketch->activeGroup); ag && !ag->edit && m_clicks.isEmpty()) {
        emit message(QString("Edit is off for the active group '%1': tick its Edit box, or click a group you can edit.").arg(ag->name));
        return;
    }
    ovpCommitStep();
    const int before = m_sketch->nextId;
    placeClickImpl();
    emit toolOptionsChanged();   // the tool panel's hint follows the steps
    QVector<int> made;
    for (int id = before; id < m_sketch->nextId; ++id) if (m_sketch->find(id)) made << id;
    if (!made.isEmpty()) {
        if (!m_ovpLog.isEmpty()) { ovpAddConstraints(made); commit(); }
        m_ovpLog.clear();
    } else {   // refused, or only a step further: keep the values of the steps still in place
        for (int i = m_ovpLog.size() - 1; i >= 0; --i) if (m_ovpLog[i].step >= m_clicks.size()) m_ovpLog.remove(i);
    }
    ovpReset();
    update();
}

void SketchView::bsplineDegreeOnSelection(int delta)
{
    QVector<int> ids;
    for (int id : selectedGeometry()) if (const Geo *g = m_sketch->find(id); g && g->type == Geo::BSpline && m_sketch->isEditable(id)) ids << id;
    if (ids.isEmpty()) { emit message("Select B-splines first."); return; }
    Sketch backup = *m_sketch;
    emit aboutToModify();
    QStringList notes;
    for (int id : ids) {
        QString err;
        if (!Tools::bsplineDegree(*m_sketch, id, delta, &err)) { *m_sketch = backup; emit message(err); return; }
        if (!err.isEmpty()) notes << err;
    }
    commit();
    emit message(notes.isEmpty() ? QString("Degree %1.").arg(delta > 0 ? "raised" : "lowered") : notes.join(" "));
}

void SketchView::convertSelectionToBSpline()
{
    QVector<int> ids;
    for (int id : selectedGeometry()) if (const Geo *g = m_sketch->find(id); g && g->type != Geo::BSpline && g->type != Geo::Point && g->type != Geo::Text && m_sketch->isEditable(id)) ids << id;
    if (ids.isEmpty()) { emit message("Select lines, arcs, circles or conics to convert."); return; }
    Sketch backup = *m_sketch;
    emit aboutToModify();
    for (int id : ids) {
        QString err;
        if (!Tools::convertToBSpline(*m_sketch, id, &err)) { *m_sketch = backup; emit message(err); return; }
    }
    m_selected.clear();
    for (int id : ids) m_selected << Ref{id, Edge};
    commit();
}

void SketchView::joinSelection()
{
    // FreeCAD: two end points, or one point where exactly two curves end
    QVector<Ref> pts;
    for (const Ref &r : m_selected) if (r.pos == Start || r.pos == End) pts << r;
    if (pts.size() == 1) {
        const QPointF at = m_sketch->pointAt(pts[0]);
        for (const Geo &g : m_sketch->geometry)
            for (int pos : {Start, End})
                if (g.id != pts[0].geo && g.type != Geo::Point && !(g.isClosed()) && QLineF(m_sketch->pointAt(Ref{g.id, pos}), at).length() < 1e-7) pts << Ref{g.id, pos};
    }
    if (pts.size() != 2) { emit message("Select two end points, or one point where exactly two curves end."); return; }
    Sketch backup = *m_sketch;
    emit aboutToModify();
    QString err;
    const int id = Tools::joinCurves(*m_sketch, pts[0], pts[1], &err);
    if (!id) { *m_sketch = backup; emit message(err); return; }
    m_selected = {Ref{id, Edge}};
    commit();
}

// Translate / Rotate / Scale from the clicks (and the cursor for the preview).
bool SketchView::xfSpec(bool withCursor, TransformSpecOut *out) const
{
    QVector<QPointF> k = m_clicks;
    if (withCursor) k << m_cursor;
    Tools::TransformSpec &t = out->spec;
    t.copies = m_xfCopies; t.equal = m_xfEqual;
    if (m_tool == TranslateTool) {
        if (k.size() < 2) return false;
        t.kind = Tools::TransformSpec::Translate;
        t.vector1 = k[1] - k[0];
        t.rows = m_xfRows;
        t.vector2 = k.size() >= 3 ? k[2] - k[0] : QPointF();
        if (m_xfRows > 1 && k.size() < 3) t.rows = 1;
        return QLineF(k[0], k[1]).length() > 1e-9;
    }
    if (m_tool == RotateTool) {
        if (k.size() < 3) return false;
        t.kind = Tools::TransformSpec::Rotate; t.centre = k[0]; t.angle = m_arcSweep;
        return std::abs(m_arcSweep) > 1e-9;
    }
    if (m_tool == ScaleTool) {
        if (k.size() < 3) return false;
        t.kind = Tools::TransformSpec::Scale; t.centre = k[0]; t.keepOriginal = m_scaleKeep;
        const double l1 = QLineF(k[0], k[1]).length(), l2 = QLineF(k[0], k[2]).length();
        if (l1 < 1e-9 || l2 < 1e-9) return false;
        t.factor = l2 / l1;
        return true;
    }
    return false;
}

void SketchView::transformClick()
{
    const int n = m_clicks.size();
    if (m_tool == RotateTool && n == 2) {   // the angle follows the cursor from here
        if (QLineF(m_clicks[0], m_clicks[1]).length() < 1e-9) { m_clicks.removeLast(); m_clickRefs.removeLast(); return; }
        m_arcSweep = 0;
        m_arcLastAngle = std::atan2(m_clicks[1].y() - m_clicks[0].y(), m_clicks[1].x() - m_clicks[0].x());
        return;
    }
    const bool done = (m_tool == TranslateTool && ((n == 2 && m_xfRows <= 1) || n == 3)) || (m_tool != TranslateTool && n == 3);
    if (!done) return;
    TransformSpecOut out;
    if (!xfSpec(false, &out)) { m_clicks.removeLast(); m_clickRefs.removeLast(); return; }
    Sketch backup = *m_sketch;
    QString err;
    emit aboutToModify();
    const QVector<int> made = Tools::transformCopies(*m_sketch, m_xfIds, out.spec, &err);
    m_ovpLog.clear();
    if (made.isEmpty()) { *m_sketch = backup; emit message(err); m_clicks.clear(); m_clickRefs.clear(); return; }
    m_selected.clear();
    for (int id : made) if (const Geo *g = m_sketch->find(id); g && !g->construction) m_selected << Ref{id, Edge};
    setTool(Select);
    commit();
}

void SketchView::placeClickImpl()
{
    m_clicks.push_back(m_cursor);
    m_clickRefs.push_back(m_cursorRef);
    if (isTransformTool()) { transformClick(); return; }
    Geo g;
    g.construction = m_construction;
    if (m_tool == DrawSlot && m_clicks.size() == 2 && QLineF(m_clicks[0], m_clicks[1]).length() < 1e-9) {
        m_clicks.removeLast(); m_clickRefs.removeLast(); update(); return;
    }
    if ((m_tool == DrawPolygon && m_clicks.size() == 2) || (m_tool == DrawSlot && m_clicks.size() == 3)) {
        if (QLineF(m_clicks[0], m_clicks[1]).length() < 1e-9) { m_clicks.removeLast(); m_clickRefs.removeLast(); update(); return; }
        double slotR = -1;
        if (m_tool == DrawSlot) {
            QLineF axis(m_clicks[0], m_clicks[1]);
            QPointF u = (m_clicks[1] - m_clicks[0]) / axis.length(), n(-u.y(), u.x());
            slotR = std::abs(QPointF::dotProduct(m_clicks[2] - m_clicks[0], n));
            if (slotR < 1e-6) { m_clicks.removeLast(); m_clickRefs.removeLast(); update(); return; }
        }
        emit aboutToModify();
        QVector<int> ids = m_tool == DrawPolygon ? Tools::addPolygon(*m_sketch, m_clicks[0], m_clicks[1], m_polygonSides, m_construction)
                                                 : Tools::addSlot(*m_sketch, m_clicks[0], m_clicks[1], m_construction, slotR);
        auto pin = [&](int click, Ref target) {
            if (m_clickRefs[click].geo) { addSnapConstraint(target, m_clickRefs[click]); }
        };
        if (m_tool == DrawPolygon && !ids.isEmpty()) { pin(0, Ref{ids.last(), Mid}); pin(1, Ref{ids[0], Start}); }
        if (m_tool == DrawSlot && ids.size() == 4) { pin(0, Ref{ids[0], Mid}); pin(1, Ref{ids[1], Mid}); }
        commit();
        m_clicks.clear();
        m_clickRefs.clear();
        update();
        return;
    }
    auto undoClick = [&] { m_clicks.removeLast(); m_clickRefs.removeLast(); update(); };
    if (m_tool == DrawEllipse || m_tool == DrawArcEllipse) {
        if (m_clicks.size() == 2 && QLineF(m_clicks[0], m_clicks[1]).length() < 1e-9) return undoClick();
        if (m_clicks.size() == 3 && m_tool == DrawEllipse && method(DrawEllipse) == 1) {   // FreeCAD ThreeRim
            Geo e = ellipseFromClicks((m_clicks[0] + m_clicks[1]) / 2, m_clicks[1], m_clicks[2]);
            if (e.r2 < 1e-6) return undoClick();
            e.construction = m_construction;
            emit aboutToModify();
            const int id = Tools::addEllipse(*m_sketch, e);
            for (const Ref &snap : m_clickRefs)   // a clicked point lies on the ellipse
                if (snap.geo && snap.isPoint() && snap.pos > 0) m_sketch->addConstraint([&] { Constraint c; c.type = Constraint::PointOnObject; c.refs = {snap, Ref{id, Edge}}; return c; }());
            commit();
            m_clicks.clear(); m_clickRefs.clear();
            update();
            return;
        }
        if (m_clicks.size() == 3) {
            double u0;
            Geo e = ellipseFromClicks(m_clicks[0], m_clicks[1], m_clicks[2], &u0);
            if (e.r2 < 1e-6) return undoClick();
            if (m_tool == DrawArcEllipse) { m_arcSweep = 0; m_arcLastAngle = u0; update(); return; }
            e.construction = m_construction;
            emit aboutToModify();
            int id = Tools::addEllipse(*m_sketch, e);
            if (m_clickRefs[0].geo) { addSnapConstraint(Ref{id, Mid}, m_clickRefs[0]); }
            commit();
            m_clicks.clear(); m_clickRefs.clear();
            update();
            return;
        }
        if (m_clicks.size() == 4) {   // arc of ellipse: the sweep followed the cursor from the 3rd click
            double u0;
            Geo e = ellipseFromClicks(m_clicks[0], m_clicks[1], m_clicks[2], &u0);
            if (std::abs(m_arcSweep) < 1e-6) return undoClick();
            e.type = Geo::ArcOfEllipse; e.construction = m_construction;
            e.a0 = std::min(u0, u0 + m_arcSweep); e.a1 = std::max(u0, u0 + m_arcSweep);
            emit aboutToModify();
            int id = Tools::addEllipse(*m_sketch, e);
            auto pin = [&](int click, int pos) {
                if (m_clickRefs[click].geo) { addSnapConstraint(Ref{id, pos}, m_clickRefs[click]); }
            };
            pin(0, Mid);
            pin(2, m_arcSweep < 0 ? End : Start);
            pin(3, m_arcSweep < 0 ? Start : End);
            commit();
            m_clicks.clear(); m_clickRefs.clear();
            update();
            return;
        }
        update();
        return;
    }
    if (m_tool == DrawArcHyperbola || m_tool == DrawArcParabola) {
        const bool hyp = m_tool == DrawArcHyperbola;
        if (m_clicks.size() == 2 && QLineF(m_clicks[0], m_clicks[1]).length() < 1e-9) return undoClick();
        Geo g; double u0 = 0, u1 = 0;
        if (m_clicks.size() == 3 && hyp && !hyperbolaFrom(m_clicks[0], m_clicks[1], m_clicks[2], &g, &u0)) {
            emit message("Click a point on the curve: further out along the axis than the vertex.");
            return undoClick();
        }
        if (m_clicks.size() < 4) { update(); return; }
        if (hyp) {
            hyperbolaFrom(m_clicks[0], m_clicks[1], m_clicks[2], &g, &u0);
            if (!hyperbolaParam(g, m_clicks[3], &u1) || std::abs(u1 - u0) < 1e-9) { emit message("Click the end between the asymptotes."); return undoClick(); }
        } else {
            g = parabolaFrom(m_clicks[0], m_clicks[1]);
            if (g.r < 1e-9) { m_clicks.clear(); m_clickRefs.clear(); update(); return; }
            u0 = parabolaParam(g, m_clicks[2]); u1 = parabolaParam(g, m_clicks[3]);
            if (std::abs(u1 - u0) < 1e-9) return undoClick();
        }
        const bool ccw = u1 > u0;
        g.a0 = std::min(u0, u1); g.a1 = std::max(u0, u1);
        g.construction = m_construction;
        emit aboutToModify();
        const int id = Tools::addEllipse(*m_sketch, g);
        auto pin = [&](int click, Ref target) { if (m_clickRefs[click].geo) addSnapConstraint(target, m_clickRefs[click]); };
        if (hyp) {
            pin(0, Ref{id, Mid});   // the centre
            // the vertex click (FreeCAD AutoConstraint::CURVE): a point there goes on the curve; a
            // curve other than a line becomes tangent. FreeCAD 26.3 adds a plain edge tangency, which
            // its solver can't use (a malformed constraint); here it is made through a point on both,
            // as FreeCAD's Tangent command does.
            const Ref v = m_clickRefs[1];
            const Geo *vg = v.geo && !isAxis(v.geo) ? m_sketch->find(v.geo) : nullptr;
            if (m_autoConstraints && v.geo && v.pos != -100) {   // -100: kMidSnap (SketchViewInput.cpp)
                if (v.isPoint()) { Constraint c; c.type = Constraint::PointOnObject; c.refs = {v, Ref{id, Edge}}; m_sketch->addConstraint(c); }
                else if (vg && vg->type != Geo::Line) Tools::constrainViaNewPoint(*m_sketch, id, v.geo, false);
            }
        }
        else {   // focus (its helper point), vertex
            for (const Constraint &c : m_sketch->constraints)
                if (c.alignment == Constraint::ParabolaFocus && c.refs.size() == 2 && c.refs[1].geo == id) pin(0, Ref{c.refs[0].geo, Start});
            pin(1, Ref{id, Mid});
        }
        pin(2, Ref{id, ccw ? Start : End});
        pin(3, Ref{id, ccw ? End : Start});
        commit();
        m_clicks.clear(); m_clickRefs.clear();
        update();
        return;
    }
    if (m_tool == DrawArc3) {
        if (m_clicks.size() == 2 && QLineF(m_clicks[0], m_clicks[1]).length() < 1e-9) return undoClick();
        if (m_clicks.size() == 3) {
            Geo a; bool aStart;
            if (!Tools::arc3Points(m_clicks[0], m_clicks[1], m_clicks[2], &a, &aStart)) return undoClick();
            a.construction = m_construction;
            emit aboutToModify();
            int id = m_sketch->add(a);
            auto pin = [&](int click, int pos) {
                if (m_clickRefs[click].geo) { addSnapConstraint(Ref{id, pos}, m_clickRefs[click]); }
            };
            pin(0, aStart ? Start : End);
            pin(1, aStart ? End : Start);
            commit();
            m_clicks.clear(); m_clickRefs.clear();
        }
        update();
        return;
    }
    if (m_tool == DrawArcSlot) {
        const double R = m_clicks.size() >= 2 ? QLineF(m_clicks[0], m_clicks[1]).length() : 0;
        if (m_clicks.size() == 2) {
            if (R < 1e-9) return undoClick();
            m_arcSweep = 0;
            m_arcLastAngle = std::atan2(m_clicks[1].y() - m_clicks[0].y(), m_clicks[1].x() - m_clicks[0].x());
        } else if (m_clicks.size() == 3 && std::abs(m_arcSweep) < 1e-6) return undoClick();
        else if (m_clicks.size() == 4 && method(DrawArcSlot) == 1) {   // rectangle slot: 4th click = second radius
            const double start = std::atan2(m_clicks[1].y() - m_clicks[0].y(), m_clicks[1].x() - m_clicks[0].x());
            const double r2 = QLineF(m_clicks[0], m_clicks[3]).length();
            if (std::abs(r2 - R) < 1e-6) return undoClick();
            emit aboutToModify();
            QVector<int> ids = Tools::addArcRectSlot(*m_sketch, m_clicks[0], R, start, m_arcSweep, r2, m_construction);
            if (m_clickRefs[0].geo && !ids.isEmpty()) { addSnapConstraint(Ref{ids[0], Mid}, m_clickRefs[0]); }
            commit();
            m_clicks.clear(); m_clickRefs.clear();
        }
        else if (m_clicks.size() == 4) {
            const double start = std::atan2(m_clicks[1].y() - m_clicks[0].y(), m_clicks[1].x() - m_clicks[0].x());
            const double w = std::min(R, std::abs(R - QLineF(m_clicks[0], m_clicks[3]).length()));
            if (w < 1e-6) return undoClick();
            emit aboutToModify();
            QVector<int> ids = Tools::addArcSlot(*m_sketch, m_clicks[0], R, start, m_arcSweep, w, m_construction);
            if (m_clickRefs[0].geo && !ids.isEmpty()) { addSnapConstraint(Ref{ids[0], Mid}, m_clickRefs[0]); }
            commit();
            m_clicks.clear(); m_clickRefs.clear();
        }
        update();
        return;
    }
    if (isSplineTool()) {   // poles or points on the curve; finish with a double-click, Enter or right-click
        if (m_clicks.size() >= 2 && QLineF(m_clicks.last(), m_clicks[m_clicks.size() - 2]).length() < 1e-9) return undoClick();
        emit message(QString("%1: %2 %3. Double-click, Enter or right-click to finish; Esc cancels.")
                         .arg(splinePeriodic() ? "Periodic B-spline" : "B-spline").arg(m_clicks.size())
                         .arg(splineThroughPoints() ? "point(s) on the curve" : "control point(s)"));
        update();
        return;
    }
    if (m_tool == DrawText) {   // FreeCAD 26.3: two clicks for the handle line, then the words
        if (m_clicks.size() < 2) { emit message(toolHint()); update(); return; }
        if (QLineF(m_clicks[0], m_clicks[1]).length() < 1e-9) { m_clicks.removeLast(); m_clickRefs.removeLast(); update(); return; }
        Geo tg; tg.type = Geo::Text; tg.construction = m_construction; tg.text = "Text";
        tg.textHeightMode = method(DrawText) == 0;
        tg.textHandle = -1;   // (the dialog: size and angle come from the line)
        if (!editTextGeo(tg, "New text")) { m_clicks.clear(); m_clickRefs.clear(); update(); return; }
        Geo handle; handle.type = Geo::Line; handle.construction = true; handle.p1 = m_clicks[0]; handle.p2 = m_clicks[1];
        finishGeometry(handle, &tg);
        return;
    }
    if (m_tool == DrawPoint) {
        g.type = Geo::Point; g.p1 = m_clicks[0];
        finishGeometry(g);
    } else if (m_tool == DrawRect) {
        QPointF c[4];
        if (m_clicks.size() >= rectCornerClicks() && !Tools::rectangleCorners(method(DrawRect), m_clicks, c)) { m_clicks.removeLast(); m_clickRefs.removeLast(); }
        else if (m_clicks.size() == rectClicks()) {
            if (method(DrawRect) == 0 && !m_rectRounded && !m_rectFrame) finishRectangle(m_clicks[0], m_clicks[1]);   // the classic one (typed width/height)
            else finishRectangleShape();
        } else emit message(toolHint());
    } else if (m_tool == DrawCircle && method(DrawCircle) == 1) {   // 3 rim points
        if (m_clicks.size() == 3) {
            Geo a; bool st;
            if (!Tools::arc3Points(m_clicks[0], m_clicks[2], m_clicks[1], &a, &st)) { m_clicks.removeLast(); m_clickRefs.removeLast(); emit message("The 3 points are on a line."); }
            else {
                g.type = Geo::Circle; g.center = a.center; g.r = a.r; g.construction = m_construction;
                emit aboutToModify();
                const int id = m_sketch->add(g);
                for (int i = 0; i < 3; ++i) if (m_clickRefs[i].geo) {   // FreeCAD: a snapped rim point is tied to the circle
                    Constraint pc; pc.type = Constraint::PointOnObject;
                    if (m_clickRefs[i].isPoint()) { pc.refs = {m_clickRefs[i], Ref{id, Edge}}; m_sketch->addConstraint(pc); }
                }
                commit();
                m_clicks.clear(); m_clickRefs.clear();
            }
        } else emit message(toolHint());
    } else if ((m_tool == DrawLine || m_tool == DrawPolyline) && m_clicks.size() == 2) {
        g.type = Geo::Line; g.p1 = m_clicks[0]; g.p2 = m_clicks[1];
        if (QLineF(g.p1, g.p2).length() > 1e-9) finishGeometry(g);
        else { m_clicks.removeLast(); m_clickRefs.removeLast(); }
    } else if (m_tool == DrawCircle && m_clicks.size() == 2) {
        g.type = Geo::Circle; g.center = m_clicks[0]; g.r = QLineF(m_clicks[0], m_clicks[1]).length();
        if (g.r > 1e-9) finishGeometry(g);
        else { m_clicks.removeLast(); m_clickRefs.removeLast(); }
    } else if (m_tool == DrawArc && m_clicks.size() == 2) {
        // start the sweep at the start point
        m_arcSweep = 0;
        m_arcLastAngle = std::atan2(m_clicks[1].y() - m_clicks[0].y(), m_clicks[1].x() - m_clicks[0].x());
        if (QLineF(m_clicks[0], m_clicks[1]).length() < 1e-9) { m_clicks.removeLast(); m_clickRefs.removeLast(); }
    } else if (m_tool == DrawArc && m_clicks.size() == 3) {
        double r = QLineF(m_clicks[0], m_clicks[1]).length();
        double start = std::atan2(m_clicks[1].y() - m_clicks[0].y(), m_clicks[1].x() - m_clicks[0].x());
        if (std::abs(m_arcSweep) < 1e-6) { m_clicks.removeLast(); m_clickRefs.removeLast(); update(); return; }
        g = arcFromSweep(m_clicks[0], r, start, m_arcSweep);
        g.construction = m_construction;
        m_arcReversed = m_arcSweep < 0;   // drawn clockwise: the clicked start point is the arc's End
        if (r > 1e-9) finishGeometry(g);
        else { m_clicks.clear(); m_clickRefs.clear(); }
        m_arcReversed = false;
    }
    update();
}

void SketchView::mouseMoveEvent(QMouseEvent *e)
{
    if (m_panning) {
        QPoint d = e->pos() - m_panLast;
        m_panLast = e->pos();
        m_center -= QPointF(d.x() / m_zoom, -d.y() / m_zoom);
        update();
        return;
    }
    QPointF w = toWorld(e->position());

    if (m_boxing) { m_boxEnd = e->pos(); update(); return; }
    if (m_labelDrag && (e->buttons() & Qt::LeftButton)) {   // reposition a dimension label
        if (!m_labelMoved) { m_labelMoved = true; emit aboutToModify(); }
        if (Constraint *c = m_sketch->findConstraint(m_labelDrag)) moveLabel(*c, w);
        update();
        return;
    }

    // Drag geometry in Select mode; the solver keeps constraints satisfied.
    if (m_tool == Select && m_dragRef.geo && (e->buttons() & Qt::LeftButton)) {
        if (isAxis(m_dragRef.geo)) return;   // axes and origin can't move
        if (!m_sketch->isEditable(m_dragRef.geo)) {   // group with edit off: a reference only
            if (!m_dragging && (e->pos() - m_dragStartPx).manhattanLength() > 3) { m_dragging = false; m_dragRef = {}; emit message("Edit is off for that group: it can't be moved."); }
            return;
        }
        if (!m_dragging && (e->pos() - m_dragStartPx).manhattanLength() > 3) {
            m_dragging = true;
            // A clean sketch stays clean while dragging: skip the diagnosis on each mouse move.
            Solver::dragTrustClean = m_result.ok && m_result.redundant.isEmpty() && m_result.conflicting.isEmpty();
            ++m_solveGen;   // a check still running is for the shape before this drag
            m_dragBackup = *m_sketch;
            if (m_dragRef.isPoint()) m_dragPointStart = m_sketch->pointAt(m_dragRef);
            m_dragSuggest.clear();
            emit aboutToModify();
        }
        if (m_dragging) {
            QPointF delta = w - m_dragStart;
            QVector<DragTarget> targets;
            if (m_pressWasSelected && m_selected.size() > 1) {
                // Several elements selected and one of them grabbed: move them all by the same offset,
                // as FreeCAD does (circles keep their size: centre + one point on the curve move together).
                QSet<int> whole;
                for (const Ref &r : m_selected) if (!r.isPoint()) whole.insert(r.geo);
                for (const Ref &r : m_selected) {
                    if (isAxis(r.geo) || !m_sketch->isEditable(r.geo)) continue;
                    const Geo *g0 = m_dragBackup.find(r.geo);
                    if (!g0) continue;
                    if (r.isPoint() || g0->type == Geo::Point) {
                        if (whole.contains(r.geo) && g0->type != Geo::Point) continue;   // covered by its element
                        Ref pr{r.geo, r.isPoint() ? r.pos : Start};
                        targets.push_back({pr, g0->point(pr.pos) + delta});
                    } else targets += wholeTargets(r.geo, *g0, delta);
                }
                Solver::solve(*m_sketch, targets);
                emit cursorMoved(w);
                update();
                return;
            }
            if (m_dragGeo.type == Geo::Text) targets = Tools::edgeDragTargets(m_dragBackup, m_dragRef.geo, m_dragStart, delta);   // moves its handle line
            else if (m_dragRef.isPoint() || m_dragGeo.type == Geo::Point) targets.push_back({{m_dragRef.geo, m_dragRef.isPoint() ? m_dragRef.pos : Start}, w});
            else {   // by the edge, as FreeCAD's GUI does (Tools::edgeDragTargets)
                targets = Tools::edgeDragTargets(m_dragBackup, m_dragRef.geo, m_dragStart, delta);
            }
            Solver::solve(*m_sketch, targets);
            // FreeCAD 26.3: hold the dragged point still to see what dropping it here ties it to
            m_dragSuggest.clear();
            if (m_autoConstraints && m_dragAutoDelay >= 0 && singlePointDrag()) {
                if (m_dragAutoDelay == 0) updateDragSuggestions();
                else m_dwellTimer->start(m_dragAutoDelay);
            }
            emit cursorMoved(w);
            update();
        }
        return;
    }

    const bool clickTool = m_tool == Trim || m_tool == Fillet || m_tool == Chamfer || m_tool == Split || m_tool == Extend || m_tool == Offset
                        || m_tool == KnotMultUp || m_tool == KnotMultDown || m_tool == InsertKnot;
    if (m_tool == Select || m_tool == Dimension || clickTool) { m_cursor = w; m_cursorRef = {}; }
    else updateDrawCursor(w);
    if (m_tool == Offset && !m_offsetIds.isEmpty()) {
        m_offsetDistance = Tools::offsetSide(*m_sketch, m_offsetIds, w);
        m_offsetPreview = Tools::offsetPreview(*m_sketch, m_offsetIds, m_offsetDistance);
        emit message(QString("Offset %1 mm: click to set it exactly.").arg(m_offsetDistance, 0, 'f', 3));
    }
    emit cursorMoved(m_cursor);
    if (m_tool == Extend && m_extendGeo) {   // step 2: preview follows the cursor; snap to points to attach
        if (const Geo *g = m_sketch->find(m_extendGeo)) m_extendPreview = Tools::extendPreview(*g, m_extendFromStart, w, &m_extendPos);
        m_cursor = snapped(w, &m_cursorRef);
        if (!m_cursorRef.geo) m_cursor = w;
        Ref r = pick(w);
        m_hover = r.geo != m_extendGeo ? r : Ref{};
        emit cursorMoved(w);
        update();
        return;
    }
    if (m_tool == Mirror) {   // lines, points, the origin and the axes can be the mirror
        Ref r = pick(w);
        if (r.geo) { const Geo *g = m_sketch->find(r.geo); if (!r.isPoint() && (!g || g->type != Geo::Line)) r = {}; }
        if (!r.geo) {
            const double tol = kPickPx / m_zoom;
            if (std::abs(w.y()) < tol) r = Ref{kHAxis, Edge};
            else if (std::abs(w.x()) < tol) r = Ref{kVAxis, Edge};
        }
        m_hover = r;
        update();
        return;
    }
    if (clickTool) {   // highlight what the click would act on (never in a group with edit off)
        Ref r = pick(w, true);
        // fillet / chamfer: a corner point of two lines (before the first curve is picked), else a curve
        const bool cornerOk = isFilletTool() && !m_filletFirst.geo && r.isPoint() && r.pos != Mid && !isAxis(r.geo) && Tools::filletCornerPickable(*m_sketch, r);
        if (r.isPoint() && !cornerOk) {   // trim/split/extend act on curves: look past end points
            double best = kPickPx / m_zoom; r = {};
            for (const Geo &g : m_sketch->geometry)
                if (g.type != Geo::Point && m_sketch->isEditable(g.id)) { double d = g.distanceTo(w); if (d < best) { best = d; r = Ref{g.id, Edge}; } }
        }
        m_hover = (!r.isPoint() || cornerOk) && !isAxis(r.geo) ? r : Ref{};
    } else
        m_hover = (m_tool == Select && !iconAt(e->position())) || m_tool == Dimension ? pick(w) : Ref{};
    if (m_tool == Dimension) { m_lastWorld = w; dimMove(w); }
    if (!(m_hover == m_lastHoverInfo)) {
        m_lastHoverInfo = m_hover;
        QString info;
        if (isAxis(m_hover.geo)) info = "Origin";
        else if (const Geo *g = m_sketch->find(m_hover.geo)) {
            info = QString("%1 %2").arg(Sketch::typeLabel(*g)).arg(g->id);
            if (!g->name.isEmpty()) info += "  '" + g->name + "'";
            if (m_hover.isPoint()) info += m_hover.pos == Start ? "  start point" : m_hover.pos == End ? "  end point" : "  centre";
            if (const Group *gr = m_sketch->group(g->group); gr && m_sketch->groups.size() > 1) info += "   [" + gr->name + "]";
        }
        emit hoverInfo(info);
    }
    update();
}

void SketchView::mouseReleaseEvent(QMouseEvent *e)
{
    struct Notify { SketchView *v; ~Notify() { v->notifySelection(); } } notifyOnExit{this};
    if (e->button() == Qt::MiddleButton && m_panning) {
        m_panning = false;
        setCursor(m_tool == Select ? Qt::ArrowCursor : Qt::CrossCursor);
        storeViewInSketch();
    }
    if (e->button() == Qt::LeftButton) {
        if (m_boxing) {
            m_boxing = false;
            if ((m_boxEnd - m_boxStart).manhattanLength() > 3) finishBoxSelection(e->modifiers() & Qt::ControlModifier);
            update();
        }
        if (m_labelDrag) { if (m_labelMoved) emit modified(); m_labelDrag = 0; }
        if (m_dragging) {
            // A clean big sketch: solve now, check in the background (a drag changes no
            // constraint, so the check almost never changes; it is still redone).
            const bool later = Solver::dragTrustClean && m_lastSolveMs >= asyncCheckMs;
            Solver::dragTrustClean = false;
            if (!m_pressWasSelected) m_selected.removeAll(m_dragRef);   // dragging doesn't select (FreeCAD)
            // Like FreeCAD: if the drag left an invalid shape (doesn't solve, or an element collapsed
            // to nearly nothing), snap back to how it was before the drag.
            QElapsedTimer t; t.start();
            SolveResult check = Solver::solve(*m_sketch, {}, later);
            // m34d: the result must be settled: solving again must not move it. A shape pushed
            // towards collapse (an arc squeezed to almost a point) "solves" a little further each
            // time; solve until it stops (a few times at most), then the collapse check below sees
            // where it is really going (the drag test: the snowman's brim arc went 0.025, 0.016,
            // 0.004 mm, then to nothing).
            for (int k = 0; check.ok && k < 4; ++k) {
                Sketch again = *m_sketch;
                const SolveResult r2 = Solver::solve(again, {}, true);
                double scale = 1, change = 0;
                for (const Geo &g : m_sketch->geometry) {
                    const Geo *n = again.find(g.id);
                    if (!n) continue;
                    scale = std::max({scale, std::abs(g.p1.x()), std::abs(g.p1.y()), std::abs(g.center.x()), std::abs(g.center.y())});
                    change = std::max({change, QLineF(g.p1, n->p1).length(), QLineF(g.p2, n->p2).length(), QLineF(g.center, n->center).length(),
                                       std::abs(g.r - n->r), std::abs(g.r2 - n->r2)});
                    for (int i = 0; i < g.poles.size() && i < n->poles.size(); ++i) change = std::max(change, QLineF(g.poles[i], n->poles[i]).length());
                }
                if (!r2.ok) { check.ok = false; break; }
                if (change <= 1e-9 * scale) break;
                *m_sketch = again;
                if (k == 3) check.ok = false;   // still moving: not a settled shape
            }
            const double ms = t.nsecsElapsed() / 1e6;
            bool collapsed = false;
            for (const Geo &g : m_sketch->geometry) {
                const Geo *before = m_dragBackup.find(g.id);
                if (!before) continue;
                if (g.type == Geo::Line && QLineF(g.p1, g.p2).length() < 1e-2 && QLineF(before->p1, before->p2).length() >= 1e-2) collapsed = true;
                if ((g.type == Geo::Arc || g.type == Geo::Circle) && g.r < 1e-2 && before->r >= 1e-2) collapsed = true;
                if (g.isConic() && g.r2 < 1e-2 && before->r2 >= 1e-2) collapsed = true;
            }
            if (!check.ok || collapsed) {
                *m_sketch = m_dragBackup;
                emit message("That shape is invalid (an element would collapse), so it was returned to where it was.");
                commit();
            } else {   // the solve above is the result (no second solve)
                if (!m_dragSuggest.isEmpty()) {   // FreeCAD 26.3: the dropped point gets tied; redundant ones are left out
                    QVector<int> added;
                    for (const Constraint &c : std::as_const(m_dragSuggest)) added << m_sketch->addConstraint(c);
                    SolveResult r = Solver::solve(*m_sketch);
                    for (int id : added) if (r.redundant.contains(id) || r.conflicting.contains(id) || r.invalid.contains(id)) m_sketch->removeConstraint(id);
                    check = Solver::solve(*m_sketch);
                    m_dragSuggest.clear();
                }
                ++m_solveGen;
                if (later) {
                    m_result.ok = true;   // the previous check stays shown until the new one arrives
                    m_result.status = check.status;
                    checkLater();
                } else {
                    m_result = check;
                    m_lastSolveMs = ms;
                }
                emit solved(m_result);
                emit modified();
                update();
            }
        }
        else if (m_dragRef.geo && m_pressWasSelected) { m_selected.removeAll(m_dragRef); update(); }
        m_pressWasSelected = false;
        m_dragging = false;
        Solver::dragTrustClean = false;
        m_dragRef = {};
        m_dwellTimer->stop();
        m_dragSuggest.clear();
    }
}

void SketchView::wheelEvent(QWheelEvent *e)
{
    QPointF before = toWorld(e->position());
    double f = std::pow(1.0015, e->angleDelta().y());
    m_zoom = std::clamp(m_zoom * f, 0.01, 10000.0);
    QPointF after = toWorld(e->position());
    m_center += before - after;
    storeViewInSketch();
    update();
}

bool SketchView::event(QEvent *ev)
{
    // Typed values go to the on-view parameters before shortcuts (Delete, digits) and focus
    // changes (Tab) take them.
    if (ev->type() == QEvent::ShortcutOverride || ev->type() == QEvent::KeyPress) {
        auto *k = static_cast<QKeyEvent *>(ev);
        if (ovpWantsKey(k)) {
            if (ev->type() == QEvent::ShortcutOverride) { ev->accept(); return true; }
            if (k->key() == Qt::Key_Tab || k->key() == Qt::Key_Backtab) { keyPressEvent(k); return true; }
        }
    }
    if (ev->type() == QEvent::KeyRelease && static_cast<QKeyEvent *>(ev)->key() == Qt::Key_Control && !m_clicks.isEmpty()) {
        updateDrawCursor(m_lastWorld);
        update();
    }
    return QWidget::event(ev);
}

void SketchView::keyPressEvent(QKeyEvent *e)
{
    struct Notify { SketchView *v; ~Notify() { v->notifySelection(); } } notifyOnExit{this};
    if (ovpKey(e)) return;
    if (e->key() == Qt::Key_Control && !m_clicks.isEmpty()) { updateDrawCursor(m_lastWorld); update(); }
    if (m_tool == Dimension && e->key() == Qt::Key_M && e->modifiers() == Qt::NoModifier) {   // FreeCAD: M = the next kind
        if (m_dimActive) { ++m_dimMode; dimRebuild(m_lastWorld); }
        return;
    }
    if (e->key() == Qt::Key_M && e->modifiers() == Qt::NoModifier && toolMethods().size() > 1) { cycleToolMethod(); return; }   // FreeCAD: M
    if (isFilletTool() && e->modifiers() == Qt::NoModifier && e->key() == Qt::Key_U) {   // FreeCAD: U toggles preserve corner
        setFilletPreserve(!m_filletPreserve);
        emit message(m_filletPreserve ? "Preserve corner: on" : "Preserve corner: off");
        return;
    }
    if (isTransformTool() && e->modifiers() == Qt::NoModifier) {   // FreeCAD: U / J copies, R / F rows, U keeps (Scale)
        if (m_tool == ScaleTool && e->key() == Qt::Key_U) { setScaleKeep(!m_scaleKeep); emit message(m_scaleKeep ? "Scale: keep the originals" : "Scale: replace the originals"); return; }
        if (m_tool != ScaleTool && (e->key() == Qt::Key_U || e->key() == Qt::Key_J)) { setXfCopies(m_xfCopies + (e->key() == Qt::Key_U ? 1 : -1)); emit message(QString("Copies: %1").arg(m_xfCopies)); return; }
        if (m_tool == TranslateTool && (e->key() == Qt::Key_R || e->key() == Qt::Key_F)) { setXfRows(m_xfRows + (e->key() == Qt::Key_R ? 1 : -1)); emit message(QString("Rows: %1").arg(m_xfRows)); return; }
    }
    if ((m_tool == DrawBSpline || m_tool == DrawBSplinePeriodic) && e->modifiers() == Qt::NoModifier
        && (e->key() == Qt::Key_U || e->key() == Qt::Key_J)) {   // FreeCAD: U / J raise / lower the degree
        setSplineDegree(m_splineDegree + (e->key() == Qt::Key_U ? 1 : -1));
        emit message(QString("B-spline degree %1 (U raises, J lowers)").arg(m_splineDegree));
        return;
    }
    if (e->key() == Qt::Key_Escape) cancelTool();
    else if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) && isSplineTool() && m_clicks.size() >= 2) finishBSpline();
    else if (e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) deleteSelection();
    else QWidget::keyPressEvent(e);
}

// ---- edit actions ----
void SketchView::deleteSelection()
{
    if (m_selected.isEmpty() && m_highlight) { deleteConstraint(m_highlight); return; }
    if (m_selected.isEmpty()) return;
    QVector<Ref> keep;   // groups with edit off: not deleted, stay selected
    for (const Ref &r : m_selected) if (!isAxis(r.geo) && !m_sketch->isEditable(r.geo)) keep << r;
    if (keep.size() == m_selected.size()) { emit message("Edit is off for the selected group(s): nothing deleted."); return; }
    emit aboutToModify();
    for (const Ref &r : m_selected) if (!keep.contains(r)) m_sketch->remove(r.geo);
    m_selected = keep;
    m_hover = {};
    notifySelection();
    commit();
}

void SketchView::toggleConstructionOnSelection()
{
    if (m_selected.isEmpty()) return;
    emit aboutToModify();
    QSet<int> done;
    for (const Ref &r : m_selected)
        if (!done.contains(r.geo) && m_sketch->isEditable(r.geo)) if (Geo *g = m_sketch->find(r.geo)) { g->construction = !g->construction; done.insert(r.geo); }
    commit();
}

void SketchView::fitAll()
{
    if (m_sketch->geometry.isEmpty()) { m_center = {}; m_zoom = 4; storeViewInSketch(); update(); return; }
    QRectF box;
    for (const Geo &g : m_sketch->geometry) {
        QRectF r = Curves::bounds(g);
        box = box.isNull() ? r : box.united(r);
    }
    m_center = box.center();
    double w = std::max(box.width(), 1e-3), h = std::max(box.height(), 1e-3);
    m_zoom = 0.85 * std::min(width() / w, height() / h);
    storeViewInSketch();
    update();
}

// ---- constraints ----
bool SketchView::askValue(Constraint &c)
{
    ConstraintDialog dlg(*m_sketch, c, this);
    if (dlg.exec() != QDialog::Accepted) return false;
    c = dlg.result();
    return true;
}

void SketchView::mouseDoubleClickEvent(QMouseEvent *e)
{
    if (isSplineTool() && e->button() == Qt::LeftButton) {
        if (m_clicks.size() >= 2) finishBSpline();
        return;
    }
    if (m_tool == Select && e->button() == Qt::LeftButton && m_hover.geo > 0)
        if (const Geo *g = m_sketch->find(m_hover.geo); g && g->type == Geo::Text && m_sketch->isEditable(g->id)) { editText(g->id); return; }
    // Double-click a dimension's value to edit it (as in FreeCAD).
    if (m_tool == Select && e->button() == Qt::LeftButton)
        if (int cid = iconAt(e->position())) {
            const Constraint *c = m_sketch->findConstraint(cid);
            if (c && c->isDimensional()) { m_labelDrag = 0; editConstraintValue(cid); return; }
        }
    QWidget::mouseDoubleClickEvent(e);
}

void SketchView::applyConstraint(Constraint::Type type)
{
    QVector<Ref> pts, edges, lines, curves;
    for (const Ref &r : m_selected) {
        const Geo *g = std::as_const(*m_sketch).find(r.geo);
        if (!g) continue;
        if (r.isPoint()) pts << r;
        else { edges << r; (g->type == Geo::Line ? lines : curves) << r; }
    }
    if (!m_selected.isEmpty() && std::none_of(m_selected.begin(), m_selected.end(), [&](const Ref &r) { return isAxis(r.geo) || m_sketch->isEditable(r.geo); })) {
        emit message("Edit is off for the selected group(s): select at least one element you can edit (it may be constrained to them).");
        return;
    }
    // Curve pairs FreeCAD ties through a new construction point (ellipses and arcs of ellipse).
    if ((type == Constraint::Tangent || type == Constraint::Perpendicular) && edges.size() == 2 && pts.isEmpty()
        && Tools::needsViaPoint(*m_sketch, edges[0].geo, edges[1].geo, type == Constraint::Perpendicular)) {
        emit aboutToModify();
        const int id = Tools::constrainViaNewPoint(*m_sketch, edges[0].geo, edges[1].geo, type == Constraint::Perpendicular);
        m_selected.clear();
        commit();
        if (m_result.conflicting.contains(id) || m_result.redundant.contains(id))
            emit message("The new constraint conflicts with or duplicates existing ones (shown in red). Ctrl+Z to undo.");
        return;
    }
    // FreeCAD main (#31824): two curves that are not lines, perpendicular at the point they share
    if (type == Constraint::Perpendicular && edges.size() == 2 && lines.isEmpty() && pts.isEmpty()) {
        QString err;
        Sketch trial = *m_sketch;
        if (!Tools::perpendicularAtSharedPoint(trial, edges[0].geo, edges[1].geo, &err)) { emit message(err); return; }
        emit aboutToModify();
        const int id = Tools::perpendicularAtSharedPoint(*m_sketch, edges[0].geo, edges[1].geo, &err);
        m_selected.clear();
        commit();
        if (m_result.conflicting.contains(id) || m_result.redundant.contains(id))
            emit message("The new constraint conflicts with or duplicates existing ones (shown in red). Ctrl+Z to undo.");
        return;
    }
    QVector<Constraint> out;
    auto make = [&](Constraint::Type t, QVector<Ref> refs) { Constraint c; c.type = t; c.refs = refs; out << c; };
    QString hint;

    switch (type) {
    case Constraint::Coincident:
        hint = "Select two or more points (or a point and a curve for point-on-object).";
        if (pts.size() >= 2 && edges.isEmpty()) for (int i = 1; i < pts.size(); ++i) make(type, {pts[0], pts[i]});
        else if (!pts.isEmpty() && edges.size() == 1) for (const Ref &p : pts) make(Constraint::PointOnObject, {p, edges[0]});
        break;
    case Constraint::PointOnObject:
        hint = "Select point(s) and one curve.";
        if (!pts.isEmpty() && edges.size() == 1) for (const Ref &p : pts) make(type, {p, edges[0]});
        break;
    case Constraint::Horizontal:
    case Constraint::Vertical:
        hint = "Select line(s), or two points.";
        if (!lines.isEmpty() && curves.isEmpty() && pts.isEmpty()) for (const Ref &l : lines) make(type, {l});
        else if (pts.size() == 2 && edges.isEmpty()) make(type, pts);
        break;
    case Constraint::Parallel:
        hint = "Select two or more lines.";
        if (lines.size() >= 2 && curves.isEmpty()) for (int i = 1; i < lines.size(); ++i) make(type, {lines[0], lines[i]});
        break;
    case Constraint::Perpendicular:
        hint = "Select two lines, a line and a curve (a circle or arc: through its centre; a conic: at a new point), or two curves that share a point.";
        if (lines.size() == 2 && curves.isEmpty()) make(type, lines);
        else if (lines.size() == 1 && curves.size() == 1 && pts.isEmpty()) {   // FreeCAD: the line through the centre
            const Geo *g = m_sketch->find(curves[0].geo);
            if (g && (g->type == Geo::Circle || g->type == Geo::Arc)) make(type, {lines[0], curves[0]});
        }
        break;
    case Constraint::Tangent:
        hint = "Select two curves (at least one circle or arc), two end points, or an end point and a curve.";
        if (edges.size() == 2 && !curves.isEmpty() && pts.isEmpty()) make(type, edges);
        else if (pts.size() == 2 && edges.isEmpty() && pts[0].geo != pts[1].geo && !isAxis(pts[0].geo) && !isAxis(pts[1].geo))
            make(type, pts);                                   // endpoint to endpoint
        else if (pts.size() == 1 && edges.size() == 1 && pts[0].geo != edges[0].geo) make(type, {pts[0], edges[0]});
        break;
    case Constraint::Equal:
        hint = "Select two or more lines, or two or more circles/arcs.";
        if (edges.size() >= 2 && pts.isEmpty() && (lines.isEmpty() || curves.isEmpty()))
            for (int i = 1; i < edges.size(); ++i) make(type, {edges[0], edges[i]});
        break;
    case Constraint::Symmetric:
        hint = "Select two points, then a line or a third (centre) point.";
        if (pts.size() == 3 && edges.isEmpty()) make(type, pts);
        else if (pts.size() == 2 && lines.size() == 1 && curves.isEmpty()) make(type, {pts[0], pts[1], lines[0]});
        break;
    case Constraint::Block: {
        hint = "Select geometry to block (fix in place).";
        QSet<int> done;
        for (const Ref &r : m_selected)
            if (!isAxis(r.geo) && !done.contains(r.geo)) { done.insert(r.geo); make(type, {Ref{r.geo, Edge}}); }
        break;
    }
    case Constraint::Lock:
        // As in FreeCAD: Lock = horizontal + vertical distance of the point from the origin,
        // single-point form, value = the signed coordinate (so it can be negative). No dialog.
        hint = "Select point(s).";
        if (!edges.isEmpty()) break;
        for (const Ref &p : pts) {
            if (isAxis(p.geo)) continue;
            make(Constraint::DistanceX, {p});
            out.last().value = m_sketch->pointAt(p).x();
            make(Constraint::DistanceY, {p});
            out.last().value = m_sketch->pointAt(p).y();
        }
        break;
    case Constraint::Distance: {
        hint = "Select a line or an arc (its length), two points, a point and a line or circle, "
               "two circles/arcs, or a circle/arc and a line.";
        auto circular = [&](const Ref &r) { const Geo *g = m_sketch->find(r.geo); return g && (g->type == Geo::Circle || g->type == Geo::Arc); };
        const bool allCirc = std::all_of(curves.begin(), curves.end(), circular);
        if (lines.size() == 1 && pts.isEmpty() && curves.isEmpty()) make(type, lines);
        else if (pts.size() == 2 && edges.isEmpty()) make(type, pts);
        else if (pts.size() == 1 && lines.size() == 1 && curves.isEmpty())
            pts[0].geo == lines[0].geo ? make(type, lines) : make(type, {pts[0], lines[0]});   // own end: length
        // FreeCAD 26.3 CmdSketcherConstrainDistance / Dimension: the circular cases and arc length
        else if (pts.size() == 1 && lines.isEmpty() && curves.size() == 1 && allCirc && pts[0].geo != curves[0].geo)
            make(type, {pts[0], curves[0]});
        else if (pts.isEmpty() && lines.isEmpty() && curves.size() == 2 && allCirc) make(type, curves);
        else if (pts.isEmpty() && lines.size() == 1 && curves.size() == 1 && allCirc) make(type, {curves[0], lines[0]});
        else if (pts.isEmpty() && lines.isEmpty() && curves.size() == 1 && m_sketch->find(curves[0].geo)->type == Geo::Arc)
            make(type, curves);
        break;
    }
    case Constraint::DistanceX:
    case Constraint::DistanceY:
        hint = "Select a line, two points, or one point (distance from origin).";
        if (lines.size() == 1 && pts.isEmpty() && curves.isEmpty()) make(type, lines);
        else if ((pts.size() == 1 || pts.size() == 2) && edges.isEmpty()) make(type, pts);
        break;
    case Constraint::Radius:
    case Constraint::Diameter:
        hint = "Select circle(s) or arc(s). (Ellipses: dimension their axis lines.)";
        if (!curves.isEmpty() && lines.isEmpty() && pts.isEmpty()
            && std::all_of(curves.begin(), curves.end(), [&](const Ref &c) { const Geo *g = m_sketch->find(c.geo); return g && (g->type == Geo::Circle || g->type == Geo::Arc); }))
            for (const Ref &c : curves) make(type, {c});
        break;
    case Constraint::Angle:
        hint = "Select one line (angle to X axis), two lines, or an arc (its sweep).";
        if ((lines.size() == 1 || lines.size() == 2) && curves.isEmpty() && pts.isEmpty()) make(type, lines);
        else if (lines.isEmpty() && pts.isEmpty() && curves.size() == 1) {
            const Geo *g = m_sketch->find(curves[0].geo);
            if (g && g->type == Geo::Arc) make(type, curves);
        }
        break;
    case Constraint::InternalAlignment:   // made by the tools that create helpers, never from the toolbar
        break;
    case Constraint::RigidGroup: {   // FreeCAD 26.3 Group: a handle line is added; no value
        QVector<int> ids;
        for (const Ref &r : m_selected) if (!isAxis(r.geo) && m_sketch->isEditable(r.geo) && !ids.contains(r.geo)) ids << r.geo;
        Sketch trial = *m_sketch;
        QString err;
        if (!Tools::makeRigidGroup(trial, ids, &err)) { emit message(err); return; }
        emit aboutToModify();
        Tools::makeRigidGroup(*m_sketch, ids, &err);
        m_selected.clear();
        commit();
        emit message("Rigid group: constrain its handle line (dashed, at the left) to place, turn and size it.");
        return;
    }
    }

    if (out.isEmpty()) { emit message(hint); return; }
    for (Constraint &c : out) {   // belongs to the group being edited (its newest editable element's)
        if (c.group) continue;
        int newest = -1;
        for (const Ref &r : c.refs) if (!isAxis(r.geo) && m_sketch->isEditable(r.geo) && r.geo > newest) newest = r.geo;
        if (newest >= 0) c.group = m_sketch->find(newest)->group;
    }
    const int before = out.size();   // nothing may act only on groups with edit off
    out.erase(std::remove_if(out.begin(), out.end(), [&](const Constraint &c) { return m_sketch->constraintFrozen(c); }), out.end());
    if (out.isEmpty()) { emit message("Edit is off for that group: it can be a reference, but can't be constrained on its own."); return; }
    if (out.size() < before) emit message("Constraints only on groups with edit off were left out.");

    // Dimensions: start from the measured value and ask (one dialog per constraint). Reference
    // mode (FreeCAD): made as reference, measured, nothing asked; Lock too.
    for (Constraint &c : out) {
        if (m_referenceMode && c.isDimensional()) { c.driving = false; if (type != Constraint::Lock) orientConstraint(c); c.value = m_sketch->measure(c); continue; }
        if (c.isDimensional() && type != Constraint::Lock) {
            orientConstraint(c);
            c.value = m_sketch->measure(c);
            if (!askValue(c)) return;
        }
    }

    emit aboutToModify();
    QVector<int> ids;
    for (const Constraint &c : out) ids << m_sketch->addConstraint(c);
    m_selected.clear();
    commit();
    for (int id : ids)
        if (m_result.conflicting.contains(id) || m_result.redundant.contains(id)) {
            emit message("The new constraint conflicts with or duplicates existing ones (shown in red). Ctrl+Z to undo.");
            break;
        }
}

void SketchView::editConstraintValue(int id)
{
    Constraint *c = m_sketch->findConstraint(id);
    if (!c || !c->isDimensional()) return;
    if (m_sketch->constraintFrozen(*c)) { emit message("Edit is off for that group: its constraints can't be changed."); emit solved(m_result); return; }
    Constraint copy = *c;
    if (!askValue(copy)) return;
    emit aboutToModify();
    QString err;
    m_sketch->renameDimension(id, copy.name, &err);   // also updates formulas using the old name
    Constraint *k = m_sketch->findConstraint(id);
    k->value = copy.value;
    k->refs = copy.refs;
    k->expression = copy.expression;
    k->driving = copy.driving;
    if (!k->driving) k->value = m_sketch->measure(*k);
    commit();
}

void SketchView::toggleConstraintDriving(int id)
{
    Constraint *c = m_sketch->findConstraint(id);
    if (!c || !c->isDimensional()) return;
    if (m_sketch->constraintFrozen(*c)) { emit message("Edit is off for that group: its constraints can't be changed."); emit solved(m_result); return; }
    emit aboutToModify();
    c->driving = !c->driving;
    if (c->driving) c->value = m_sketch->measure(*c);   // becoming driving: keep current shape
    if (c->driving) m_sketch->setOrientation(*c, true);  // FreeCAD 26.3: the side is read again
    commit();
}

void SketchView::renameConstraint(int id, const QString &name)
{
    Constraint *c = m_sketch->findConstraint(id);
    if (!c || c->name == name) return;
    if (m_sketch->constraintFrozen(*c)) { emit message("Edit is off for that group: its constraints can't be changed."); emit solved(m_result); return; }
    Sketch trial = *m_sketch;
    QString err;
    if (!trial.renameDimension(id, name, &err)) { QMessageBox::warning(this, "Rename", err); return; }
    emit aboutToModify();
    *m_sketch = trial;
    commit();
}

void SketchView::setConstraintsHidden(const QVector<int> &ids, bool hidden)
{
    emit aboutToModify();
    for (int id : ids) if (Constraint *c = m_sketch->findConstraint(id); c && !m_sketch->constraintFrozen(*c)) c->hidden = hidden;
    if (m_highlight && ids.contains(m_highlight)) m_highlight = 0;
    update();
    emit modified();
    emit solved(m_result);   // panels refresh
}

void SketchView::setConstraintsVisible(const QSet<int> &visibleIds)
{
    // View state, like FreeCAD's "display only filtered": saved, but not an undo step.
    bool changed = false;
    for (Constraint &c : m_sketch->constraints) {
        const bool v = visibleIds.contains(c.id);
        if (c.visible != v) { c.visible = v; changed = true; }
    }
    if (!changed) return;
    update();
    emit modified();
}

void SketchView::setConstraintsActive(const QVector<int> &ids, bool active)
{
    emit aboutToModify();
    for (int id : ids)
        if (Constraint *c = m_sketch->findConstraint(id); c && !m_sketch->constraintFrozen(*c)) {
            c->active = active;
            if (active && c->isDimensional() && !c->driving) c->value = m_sketch->measure(*c);
            if (active) m_sketch->setOrientation(*c, true);   // FreeCAD 26.3: the side is read again
        }
    commit();
}

void SketchView::deleteConstraint(int id)
{
    if (const Constraint *c = m_sketch->findConstraint(id); c && m_sketch->constraintFrozen(*c)) { emit message("Edit is off for that group: its constraints can't be changed."); return; }
    emit aboutToModify();
    m_sketch->removeConstraint(id);
    if (m_highlight == id) m_highlight = 0;
    commit();
}

void SketchView::finishBoxSelection(bool additive)
{
    Q_UNUSED(additive);   // selection was already cleared on press unless Ctrl was held
    const QRectF box = QRectF(m_boxStart, m_boxEnd).normalized();
    const bool window = m_boxEnd.x() >= m_boxStart.x();   // window: fully inside; crossing: touching
    const QTransform t = worldToScreen();
    auto add = [this](const Ref &r) { if (!m_selected.contains(r)) m_selected.push_back(r); };

    QSet<int> edgeGeos;
    for (const Geo &g : m_sketch->geometry) {
        if (g.type == Geo::Point || !m_sketch->isEditable(g.id)) continue;
        // Sample the curve on screen.
        QVector<QPointF> pts;
        if (g.type == Geo::Line) for (int i = 0; i <= 32; ++i) pts << t.map(g.p1 + (g.p2 - g.p1) * (i / 32.0));
        else {
            double a0 = g.type == Geo::Arc ? g.a0 : 0, a1 = g.type == Geo::Arc ? g.a1 : 2 * M_PI;
            for (int i = 0; i <= 64; ++i) {
                double a = a0 + (a1 - a0) * i / 64.0;
                pts << t.map(g.center + QPointF(g.r * std::cos(a), g.r * std::sin(a)));
            }
        }
        int inside = 0;
        for (const QPointF &q : pts) inside += box.contains(q);
        if (window ? inside == pts.size() : inside > 0) { add(Ref{g.id, Edge}); edgeGeos.insert(g.id); }
    }
    if (box.contains(t.map(QPointF(0, 0)))) add(Ref{kHAxis, Start});   // the origin dot (ignored when dragging)
    // Points: only for curves not already selected as a whole (so a boxed rectangle is 4 lines,
    // ready for H/V/Equal, while boxing two corners gives two points, ready for Coincident).
    for (const Geo &g : m_sketch->geometry) {
        if (edgeGeos.contains(g.id) || !m_sketch->isEditable(g.id)) continue;
        for (int pos : g.pointPositions())
            if (box.contains(t.map(g.point(pos)))) add(Ref{g.id, pos});
    }
}

// ---------------- FreeCAD-style dimensions ----------------
static double dot(QPointF a, QPointF b) { return a.x() * b.x() + a.y() * b.y(); }
static QPointF unit(QPointF v) { double l = std::hypot(v.x(), v.y()); return l > 1e-12 ? v / l : QPointF(1, 0); }

bool SketchView::linearDim(const Constraint &c, QPointF *a, QPointF *b, QPointF *u) const
{
    return Dimension::linearDim(std::as_const(*m_sketch), c, a, b, u);
}

bool SketchView::angleDim(const Constraint &c, QPointF *v, double *a0, double *sweep) const
{
    const Sketch &SK = std::as_const(*m_sketch);
    if (c.refs.isEmpty()) return false;
    const Geo *g0 = SK.find(c.refs[0].geo);
    if (g0 && g0->type == Geo::Arc && c.refs.size() == 1) {   // an arc's sweep (FreeCAD Angle on an arc)
        *v = g0->center; *a0 = g0->a0; *sweep = g0->a1 - g0->a0;
        return true;
    }
    if (!g0 || g0->type != Geo::Line) return false;
    QPointF d1 = SK.lineDir(c.refs[0]);
    if (c.refs.size() == 1) {
        *v = g0->p1; *a0 = 0; *sweep = std::atan2(d1.y(), d1.x());
        return true;
    }
    const Geo *g1 = SK.find(c.refs[1].geo);
    if (!g1 || g1->type != Geo::Line) return false;
    QPointF d2 = SK.lineDir(c.refs[1]);
    // Vertex: intersection of the two lines, or the first line's chosen end if parallel.
    QPointF p = c.refs[0].pos == End ? g0->p2 : g0->p1, q = c.refs[1].pos == End ? g1->p2 : g1->p1;
    double den = d1.x() * d2.y() - d1.y() * d2.x();
    *v = std::abs(den) > 1e-12 ? p + d1 * (((q - p).x() * d2.y() - (q - p).y() * d2.x()) / den) : p;
    *a0 = std::atan2(d1.y(), d1.x());
    *sweep = std::atan2(den, dot(d1, d2));
    return true;
}

QRectF SketchView::drawDimText(QPainter &p, QPointF at, double angleDeg, const QString &s, const QColor &col) const
{
    while (angleDeg >= 90) angleDeg -= 180;    // keep text readable; vertical reads bottom-up
    while (angleDeg < -90) angleDeg += 180;
    QFont f = font();
    f.setPointSizeF(S().dimensionTextPt);
    p.setFont(f);
    QRectF r = QFontMetricsF(f).boundingRect(s);
    r.moveCenter(QPointF(0, 0));
    r.adjust(-4, -1, 4, 1);
    p.save();
    p.translate(at);
    p.rotate(angleDeg);
    p.fillRect(r, S().background);   // gap in the dimension line
    p.setPen(col);
    p.drawText(r, Qt::AlignCenter, s);
    p.restore();
    QTransform tr;
    tr.translate(at.x(), at.y());
    tr.rotate(angleDeg);
    return tr.mapRect(r);
}

static void drawArrow(QPainter &p, QPointF tip, QPointF dir /* screen, toward tip */, const QColor &col)
{
    dir = unit(dir);
    QPointF n(-dir.y(), dir.x());
    p.setBrush(col);
    p.setPen(Qt::NoPen);
    p.drawPolygon(QPolygonF{tip, tip - dir * 10 + n * 3.2, tip - dir * 10 - n * 3.2});
    p.setBrush(Qt::NoBrush);
}

QRectF SketchView::drawDimension(QPainter &p, const QTransform &t, const Constraint &c, const QColor &col) const
{
    const Sketch &SK = std::as_const(*m_sketch);
    QString val;
    switch (c.type) {
    case Constraint::Radius: val = "R" + fmt(c.value) + " mm"; break;
    case Constraint::Diameter: val = "⌀" + fmt(c.value) + " mm"; break;
    case Constraint::Angle: val = fmt(c.value * 180 / M_PI) + "°"; break;
    default: val = fmt(c.type == Constraint::Distance ? std::abs(c.value) : c.value) + " mm"; break;
    }
    if (!c.name.isEmpty()) val = c.name + " = " + val;
    if (!c.expression.isEmpty() && c.driving) val = "ƒ " + val;   // driven by a formula
    if (!c.driving) val = "(" + val + ")";
    const QPen pen(col, 1.2);

    if (c.type == Constraint::Distance && SK.distanceKind(c) == Sketch::DistanceKind::ArcLength) {
        // FreeCAD SoDatumLabel ARCLENGTH: an arc beside the arc, "◠ " before the value.
        const Geo *g = SK.find(c.refs[0].geo);
        const double off = c.labelDistance != 0 ? c.labelDistance : 22.0 / m_zoom;
        const double R = std::max(g->r + off, 1e-6);
        const QPointF sc = t.map(g->center);
        const double rs = R * m_zoom;
        auto at = [&](double a, double r) { return g->center + r * QPointF(std::cos(a), std::sin(a)); };
        p.setPen(pen);
        p.drawLine(t.map(at(g->a0, g->r)), t.map(at(g->a0, R + 5 / m_zoom)));   // extension lines
        p.drawLine(t.map(at(g->a1, g->r)), t.map(at(g->a1, R + 5 / m_zoom)));
        p.drawArc(QRectF(sc.x() - rs, sc.y() - rs, 2 * rs, 2 * rs), int(std::lround(g->a0 * 180 / M_PI * 16)),
                  int(std::lround((g->a1 - g->a0) * 180 / M_PI * 16)));
        const QPointF e0 = t.map(at(g->a0, R)), e1 = t.map(at(g->a1, R));
        auto tangentAt = [&](double a, double sgn) { return t.map(at(a, R) + sgn * QPointF(-std::sin(a), std::cos(a))) - t.map(at(a, R)); };
        drawArrow(p, e0, tangentAt(g->a0, -1), col);
        drawArrow(p, e1, tangentAt(g->a1, 1), col);
        const double mid = (g->a0 + g->a1) / 2 + c.labelPosition;
        const QPointF tp = t.map(at(mid, R)), dir = tangentAt(mid, 1);
        return drawDimText(p, tp, std::atan2(dir.y(), dir.x()) * 180 / M_PI, "◠ " + val, col);
    }

    if (c.type == Constraint::Distance || c.type == Constraint::DistanceX || c.type == Constraint::DistanceY) {
        const Dimension::LinearPlacement L = Dimension::placeLinear(SK, c, (c.type == Constraint::Distance ? 22.0 : 44.0) / m_zoom);
        if (!L.ok) return {};
        const QPointF a = L.a, b = L.b, n = L.normal, a2 = L.lineA, b2 = L.lineB;
        auto over = [&](QPointF from, QPointF to) { return n * (dot(to - from, n) < 0 ? -5.0 : 5.0) / m_zoom; };
        p.setPen(pen);
        p.drawLine(t.map(a), t.map(a2 + over(a, a2)));     // extension lines (FreeCAD: from p1 to the line, from p2)
        p.drawLine(t.map(b), t.map(b2 + over(b, b2)));
        QPointF sa = t.map(a2), sb = t.map(b2);
        QPointF mid = L.text;
        QPointF ds = sb - sa;
        double ang = QLineF(sa, sb).length() > 1e-6 ? std::atan2(ds.y(), ds.x()) * 180 / M_PI : 0;
        // Is the text outside the extension lines? Then draw FreeCAD's "outside" style.
        QFont tf = font(); tf.setPointSizeF(S().dimensionTextPt);
        double halfText = (QFontMetricsF(tf).horizontalAdvance(val) / 2 + 6) / m_zoom;
        double half = QLineF(a2, b2).length() / 2;
        double along = dot(mid - (a2 + b2) / 2, unit(b2 - a2));
        if (std::abs(along) > half + halfText) {
            QPointF dir = unit(sb - sa);                       // screen, a -> b
            bool beyondB = along > 0;
            QPointF near = beyondB ? sb : sa, far = beyondB ? sa : sb;
            QPointF textEdge = t.map(mid - unit(b2 - a2) * (beyondB ? halfText : -halfText));
            p.drawLine(near, textEdge);                        // from the near extension line out to the text
            QPointF farOut = far + (beyondB ? -dir : dir) * 22;
            p.drawLine(far, farOut);                           // short stub outside the far extension line
            drawArrow(p, near, beyondB ? -dir : dir, col);     // both arrows point inward
            drawArrow(p, far, beyondB ? dir : -dir, col);
        } else {
            p.drawLine(sa, sb);
            if (QLineF(sa, sb).length() > 24) { drawArrow(p, sa, sa - sb, col); drawArrow(p, sb, sb - sa, col); }
        }
        return drawDimText(p, t.map(mid), ang, val, col);
    }

    if (c.type == Constraint::Radius || c.type == Constraint::Diameter) {
        const Geo *g = SK.find(c.refs.value(0).geo);
        if (!g || (g->type != Geo::Circle && g->type != Geo::Arc)) return {};
        // Label = a free point: angle (labelPosition) + distance from the centre (labelDistance).
        QFont tf = font(); tf.setPointSizeF(S().dimensionTextPt);
        const double halfText = (QFontMetricsF(tf).horizontalAdvance(val) / 2 + 6) / m_zoom;
        const bool autoPos = c.labelDistance == 0 && c.labelPosition == 0;
        const double th = autoPos ? (g->type == Geo::Arc ? (g->a0 + g->a1) / 2 : M_PI / 4) : c.labelPosition;
        const double L = autoPos ? g->r + halfText + 4 / m_zoom : c.labelDistance;
        const QPointF dir(std::cos(th), std::sin(th));
        const QPointF pe = g->center + dir * g->r;                      // arrow on the curve
        const QPointF textAt = g->center + dir * L;
        const bool dia = c.type == Constraint::Diameter;
        const QPointF ps = dia ? g->center - dir * g->r : g->center;    // other end of the leader
        const double reach = std::max(g->r, L - halfText);              // leader runs out to the text if outside
        p.setPen(pen);
        p.drawLine(t.map(ps), t.map(g->center + dir * reach));
        drawArrow(p, t.map(pe), t.map(pe) - t.map(g->center), col);    // outward
        if (dia) drawArrow(p, t.map(ps), t.map(ps) - t.map(g->center), col);

        // Arc: if the leader misses the arc, extend it with a red arc from the nearest end (FreeCAD style).
        if (g->type == Geo::Arc) {
            auto extendTo = [&](double ang) {
                double a = ang;
                while (a < g->a0) a += 2 * M_PI;
                while (a >= g->a0 + 2 * M_PI) a -= 2 * M_PI;
                if (a <= g->a1) return;                                    // on the arc already
                double toEnd = a - g->a1, toStart = g->a0 + 2 * M_PI - a;
                double from = toEnd < toStart ? g->a1 : g->a0;
                double sweep = toEnd < toStart ? toEnd : -toStart;
                sweep += (sweep > 0 ? 1 : -1) * 0.12;                      // run slightly past the arrow
                QPointF sc = t.map(g->center);
                double rs = g->r * m_zoom;
                p.setPen(pen);
                p.drawArc(QRectF(sc.x() - rs, sc.y() - rs, 2 * rs, 2 * rs), int(std::lround(from * 180 / M_PI * 16)),
                          int(std::lround(sweep * 180 / M_PI * 16)));
            };
            extendTo(th);
            if (dia) extendTo(th + M_PI);
        }
        QPointF sd = t.map(pe) - t.map(g->center);
        return drawDimText(p, t.map(textAt), std::atan2(sd.y(), sd.x()) * 180 / M_PI, val, col);
    }

    if (c.type == Constraint::Angle) {
        QPointF v; double a0, sw;
        if (!angleDim(c, &v, &a0, &sw)) return {};
        double r = c.labelDistance != 0 ? std::abs(c.labelDistance) : 45.0 / m_zoom;
        QPointF sv = t.map(v);
        double rs = r * m_zoom;
        p.setPen(pen);
        p.drawArc(QRectF(sv.x() - rs, sv.y() - rs, 2 * rs, 2 * rs), int(std::lround(a0 * 180 / M_PI * 16)),
                  int(std::lround(sw * 180 / M_PI * 16)));
        auto at = [&](double a) { return v + r * QPointF(std::cos(a), std::sin(a)); };
        double eps = (sw >= 0 ? 1 : -1) * 0.02;
        if (rs * std::abs(sw) > 24) {
            drawArrow(p, t.map(at(a0)), t.map(at(a0)) - t.map(at(a0 + eps)), col);
            drawArrow(p, t.map(at(a0 + sw)), t.map(at(a0 + sw)) - t.map(at(a0 + sw - eps)), col);
        }
        double am = a0 + sw / 2;
        QPointF tp = t.map(v + (r + 14.0 / m_zoom) * QPointF(std::cos(am), std::sin(am)));
        return drawDimText(p, tp, 0, val, col);
    }
    return {};
}

void SketchView::moveLabel(Constraint &c, QPointF w)
{
    if (c.type == Constraint::Distance && std::as_const(*m_sketch).distanceKind(c) == Sketch::DistanceKind::ArcLength) {
        const Geo *g = std::as_const(*m_sketch).find(c.refs[0].geo);
        double off = QLineF(g->center, w).length() - g->r;
        c.labelDistance = std::abs(off) < 1e-6 ? 1e-6 : off;
        double a = std::atan2(w.y() - g->center.y(), w.x() - g->center.x()) - (g->a0 + g->a1) / 2;
        c.labelPosition = std::remainder(a, 2 * M_PI);
        return;
    }
    if (c.type == Constraint::Distance || c.type == Constraint::DistanceX || c.type == Constraint::DistanceY) {
        Dimension::labelAt(std::as_const(*m_sketch), c, w);   // FreeCAD: anywhere, either side or between
    } else if (c.type == Constraint::Radius || c.type == Constraint::Diameter) {
        const Geo *g = std::as_const(*m_sketch).find(c.refs.value(0).geo);
        if (!g) return;
        c.labelPosition = std::atan2(w.y() - g->center.y(), w.x() - g->center.x());
        c.labelDistance = std::max(QLineF(g->center, w).length(), 1e-6);
    } else if (c.type == Constraint::Angle) {
        QPointF v; double a0, sw;
        if (angleDim(c, &v, &a0, &sw)) c.labelDistance = std::max(QLineF(v, w).length(), 1e-3);
    }
}

void SketchView::orientConstraint(Constraint &c) const { Dimension::orient(std::as_const(*m_sketch), c); }

QVector<int> SketchView::selectedGeometry() const
{
    QVector<int> ids;
    for (const Ref &r : m_selected) if (!isAxis(r.geo) && !ids.contains(r.geo)) ids << r.geo;
    return ids;
}

void SketchView::selectGeometry(const QVector<int> &ids)
{
    m_selected.clear();
    for (int id : ids) if (m_sketch->isEditable(id)) m_selected << Ref{id, Edge};
    m_lastNotified = selectedGeometry();   // came from outside: don't echo it back
    update();
}

void SketchView::notifySelection()
{
    QVector<int> now = selectedGeometry();
    if (now == m_lastNotified) return;
    m_lastNotified = now;
    emit selectionChanged(now);
}

// ---- mirror, copy, cut, paste ----
void SketchView::mirrorSelection()
{
    QVector<int> ids = selectedGeometry();
    if (ids.isEmpty()) { emit message("Select the elements to mirror first, then use Mirror and click the mirror line, point or axis."); return; }
    m_mirrorIds = ids;
    setTool(Mirror);
    emit message(QString("Mirror %1 element(s): click a line, a point or an axis to mirror about (Esc cancels).").arg(ids.size()));
}

static const char *kMime = "application/x-constraint-vector-fragment";

void SketchView::copySelection()
{
    QVector<int> ids = selectedGeometry();
    if (ids.isEmpty()) { emit message("Nothing selected to copy."); return; }
    auto *md = new QMimeData;
    QByteArray json = QJsonDocument(Tools::copyFragment(*m_sketch, ids)).toJson(QJsonDocument::Compact);
    md->setData(kMime, json);
    md->setText(QString::fromUtf8(json));
    QApplication::clipboard()->setMimeData(md);
    emit message(QString("Copied %1 element(s).").arg(ids.size()));
}

void SketchView::cutSelection()
{
    if (selectedGeometry().isEmpty()) { emit message("Nothing selected to cut."); return; }
    for (int id : selectedGeometry()) if (!m_sketch->isEditable(id)) { emit message("Edit is off for part of the selection: copy it instead."); return; }
    copySelection();
    deleteSelection();
}

void SketchView::paste()
{
    const QMimeData *md = QApplication::clipboard()->mimeData();
    QByteArray json = md && md->hasFormat(kMime) ? md->data(kMime) : QByteArray();
    if (json.isEmpty()) { emit message("The clipboard has no sketch elements."); return; }
    emit aboutToModify();
    QVector<int> made = Tools::pasteFragment(*m_sketch, QJsonDocument::fromJson(json).object(), QPointF(0, 0));
    m_selected.clear();
    for (int id : made) m_selected << Ref{id, Edge};
    commit();
    notifySelection();
    emit message(QString("Pasted %1 element(s) in place. Drag one of them to move the copy.").arg(made.size()));
}

// ---- B-spline and text tools ----
void SketchView::finishBSpline()
{
    QVector<QPointF> poles = m_clicks;
    QVector<Ref> refs = m_clickRefs;
    // a double-click adds its last point twice
    while (poles.size() >= 2 && QLineF(poles.last(), poles[poles.size() - 2]).length() < 1e-9) { poles.removeLast(); refs.removeLast(); }
    const bool periodic = splinePeriodic();
    if (poles.size() < (periodic ? 3 : 2)) {
        if (poles.size() >= 2) { emit message("A periodic B-spline needs at least 3 points."); return; }
        m_clicks.clear(); m_clickRefs.clear(); update(); return;
    }
    if (splineThroughPoints()) {   // FreeCAD "B-spline from knots"
        Geo test;
        if (!Curves::interpolateBSpline(poles, periodic, &test)) { emit message("No B-spline goes through these points (two of them are the same)."); return; }
        m_clicks.clear(); m_clickRefs.clear();
        emit aboutToModify();
        QVector<int> ptIds;
        const int id = Tools::addBSplineThroughPoints(*m_sketch, poles, periodic, m_construction, &ptIds);
        // As FreeCAD: snaps on the first / last point of an open curve go to the curve's ends.
        for (int i = 0; i < refs.size(); ++i) {
            if (!refs[i].geo) continue;
            if (!periodic && i == 0) addSnapConstraint(Ref{id, Start}, refs[i]);
            else if (!periodic && i == refs.size() - 1) addSnapConstraint(Ref{id, End}, refs[i]);
            else addSnapConstraint(Ref{ptIds[i], Start}, refs[i]);
        }
        commit();
        emit message("B-spline added. Drag its points to shape it.");
        update();
        return;
    }
    m_clicks.clear(); m_clickRefs.clear();
    Geo g; g.type = Geo::BSpline; g.poles = poles;
    g.degree = std::min(m_splineDegree, int(poles.size()) - (periodic ? 0 : 1));   // FreeCAD's maxDegree
    g.periodic = periodic;
    g.construction = m_construction;
    Curves::normaliseBSpline(g);
    emit aboutToModify();
    int id = m_sketch->add(g);
    for (int i = 0; i < refs.size(); ++i)
        if (refs[i].geo) { addSnapConstraint(Ref{id, kPoleBase + i}, refs[i]); }
    commit();
    emit message("B-spline added. Drag its control points to shape it.");
    update();
}

bool SketchView::editTextGeo(Geo &g, const QString &title)
{
    QDialog dlg(this);
    dlg.setWindowTitle(title);
    auto *form = new QFormLayout(&dlg);
    auto *text = new QPlainTextEdit(g.text);
    text->setMinimumSize(320, 70);
    auto *height = new QDoubleSpinBox; height->setRange(0.01, 10000); height->setDecimals(3); height->setSuffix(" mm"); height->setValue(g.r > 0 ? g.r : 5);
    auto *angle = new QDoubleSpinBox; angle->setRange(-360, 360); angle->setDecimals(3); angle->setSuffix(" °"); angle->setValue(g.rot * 180 / M_PI);
    auto *fontBox = new QFontComboBox; if (!g.font.isEmpty()) fontBox->setCurrentFont(QFont(g.font));
    auto *bold = new QCheckBox("Bold"); bold->setChecked(g.bold);
    auto *italic = new QCheckBox("Italic"); italic->setChecked(g.italic);
    auto *style = new QHBoxLayout; style->addWidget(bold); style->addWidget(italic); style->addStretch();
    // FreeCAD main 828b41a719: "Text" / "Font" with mnemonics, "Size by" Height / Width
    auto *byHeight = new QRadioButton("&Height"), *byWidth = new QRadioButton("&Width");
    (g.textHeightMode ? byHeight : byWidth)->setChecked(true);
    auto *sizeBy = new QHBoxLayout; sizeBy->addWidget(byHeight); sizeBy->addWidget(byWidth); sizeBy->addStretch();
    auto *textLabel = new QLabel("&Text"); textLabel->setBuddy(text);
    auto *fontLabel = new QLabel("&Font"); fontLabel->setBuddy(fontBox);
    form->addRow(textLabel, text);
    if (g.textHandle) form->addRow("Size by", sizeBy);   // FreeCAD 26.3: size and angle come from the handle
    else { delete byHeight; delete byWidth; delete sizeBy; form->addRow("Height (capitals)", height); form->addRow("Angle", angle); }
    form->addRow(fontLabel, fontBox);
    form->addRow("", style);
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    form->addRow(bb);
    connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted || text->toPlainText().trimmed().isEmpty()) return false;
    g.text = text->toPlainText();
    if (g.textHandle) g.textHeightMode = byHeight->isChecked();
    else { g.r = height->value(); g.rot = angle->value() * M_PI / 180; }
    g.font = fontBox->currentFont().family();
    g.bold = bold->isChecked();
    g.italic = italic->isChecked();
    return true;
}

void SketchView::editText(int id)
{
    Geo *g = m_sketch->find(id);
    if (!g || g->type != Geo::Text) return;
    Geo copy = *g;
    if (!editTextGeo(copy, "Edit text")) return;
    emit aboutToModify();
    *m_sketch->find(id) = copy;
    m_sketch->updateTexts();
    commit();
}
