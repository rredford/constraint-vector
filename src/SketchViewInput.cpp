// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
// SPDX-FileCopyrightText: FreeCAD contributors (portions ported from FreeCAD's Sketcher)
// Drawing input of the sketch view: snapping and on-view parameters, following FreeCAD 1.1.2
// (Sketcher/Gui SnapManager, DrawSketchController, the DrawSketchHandler* tools).
#include "SketchView.h"
#include "Curves.h"
#include "Expression.h"
#include "SketchTools.h"
#include "ViewSettings.h"
#include <QGuiApplication>
#include <QKeyEvent>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <cmath>

static constexpr double kSnapPx = 8.0;
static constexpr int kMidSnap = -100;   // m_cursorRef.pos: snapped to the middle of a line/arc (Symmetric)
static double deg(double rad) { return rad * 180.0 / M_PI; }
static double rad(double d) { return d * M_PI / 180.0; }
static double len(QPointF p) { return std::hypot(p.x(), p.y()); }
static QPointF unit(QPointF p, QPointF fallback = QPointF(1, 0)) { const double l = len(p); return l > 1e-12 ? p / l : fallback; }
static double dot(QPointF a, QPointF b) { return a.x() * b.x() + a.y() * b.y(); }
Geo cvEllipseFromClicks(QPointF c, QPointF majorEnd, QPointF onCurve, double *param);   // SketchView.cpp

static bool isDrawTool(SketchView::Tool t)
{
    switch (t) {
    case SketchView::DrawPoint: case SketchView::DrawLine: case SketchView::DrawPolyline: case SketchView::DrawCircle:
    case SketchView::DrawArc: case SketchView::DrawRect: case SketchView::DrawPolygon: case SketchView::DrawSlot:
    case SketchView::DrawEllipse: case SketchView::DrawArcEllipse: case SketchView::DrawBSpline: case SketchView::DrawText:
    case SketchView::DrawBSplinePeriodic: case SketchView::DrawBSplineInterp: case SketchView::DrawBSplineInterpPeriodic:
    case SketchView::DrawArc3: case SketchView::DrawArcSlot: case SketchView::DrawArcHyperbola: case SketchView::DrawArcParabola:
        return true;
    default:
        return false;
    }
}

// ============================================================================================
// Snapping (FreeCAD SnapManager::snap): 1. angle (Ctrl), 2. objects, 3. grid.
// ============================================================================================
QPointF SketchView::snapped(const QPointF &w, Ref *hit) const
{
    *hit = {};
    const double tol = kSnapPx / m_zoom;
    // What is under the cursor (FreeCAD's preselection): points first, then the origin, then curves.
    // Auto-constraints come from it even when snapping is off (the solver then pulls the point there).
    Ref point;
    QPointF pointAt;
    double best = tol;
    for (const Geo &g : m_sketch->geometry) {
        if (!m_sketch->isVisible(g.id)) continue;
        for (int pos : g.pointPositions()) {
            const double d = QLineF(g.point(pos), w).length();
            if (d < best) { best = d; pointAt = g.point(pos); point = Ref{g.id, pos}; }
        }
    }
    if (const double d = QLineF(QPointF(0, 0), w).length(); d < best) { best = d; pointAt = QPointF(0, 0); point = Ref{kHAxis, Start}; }
    bool clickPoint = false;
    for (const QPointF &c : m_clicks)   // this tool's own earlier clicks (close a polyline, a B-spline)
        if (const double d = QLineF(c, w).length(); d < best) { best = d; pointAt = c; point = {}; clickPoint = true; }

    const SnapSettings &S = m_snapSettings;
    if (!S.enabled) { *hit = point; return w; }

    // 1 - angle snap: Ctrl held, from the previous point of the shape
    const bool angleTool = m_tool == DrawLine || m_tool == DrawPolyline || m_tool == DrawArc || m_tool == DrawArcSlot
                        || m_tool == DrawPolygon || m_tool == DrawSlot || m_tool == DrawEllipse || m_tool == DrawArcEllipse
                        || isSplineTool() || m_tool == DrawCircle;
    if (angleTool && !m_clicks.isEmpty() && QGuiApplication::keyboardModifiers() == Qt::ControlModifier && S.angleDeg > 0) {
        const QPointF ref = isSplineTool() ? m_clicks.last() : ovpAnchor();
        const double step = rad(S.angleDeg), a = std::atan2(w.y() - ref.y(), w.x() - ref.x());
        const double snappedA = std::round(a / step) * step;
        return ref + len(w - ref) * QPointF(std::cos(snappedA), std::sin(snappedA));
    }

    // 2 - objects
    QPointF p = w;
    bool lockX = false, lockY = false;
    if (S.objects) {
        if (point.geo || clickPoint) { *hit = point; return pointAt; }
        // curves: closest point, or the middle of a line (within 5 % of its length) or an arc
        // (within 10 % of its sweep), as FreeCAD
        Ref curve;
        double bestC = tol;
        for (const Geo &g : m_sketch->geometry) {
            if (!m_sketch->isVisible(g.id) || g.type == Geo::Point || g.type == Geo::Text) continue;
            const double d = g.distanceTo(w);
            if (d < bestC) { bestC = d; curve = Ref{g.id, Edge}; }
        }
        if (curve.geo) {
            const Geo &g = *m_sketch->find(curve.geo);
            QPointF on = Curves::value(g, Curves::closestParam(g, w));
            Ref r = curve;
            if (g.type == Geo::Line) {
                const QPointF mid = (g.p1 + g.p2) / 2;
                if (len(on - mid) < len(g.p2 - g.p1) * 0.05) { on = mid; r.pos = kMidSnap; }
            } else if (g.type == Geo::Arc) {
                const double sweep = g.a1 - g.a0, m = (g.a0 + g.a1) / 2;
                const double a = std::atan2(w.y() - g.center.y(), w.x() - g.center.x());
                if (std::abs(std::remainder(a - m, 2 * M_PI)) < 0.10 * sweep) { on = g.center + g.r * QPointF(std::cos(m), std::sin(m)); r.pos = kMidSnap; }
            }
            *hit = r;
            return on;
        }
        // the axes fix one coordinate; the grid may still set the other (FreeCAD)
        if (std::abs(w.y()) < tol) { p.setY(0); lockY = true; *hit = Ref{kHAxis, Edge}; }
        else if (std::abs(w.x()) < tol) { p.setX(0); lockX = true; *hit = Ref{kVAxis, Edge}; }
    } else *hit = point;

    // 3 - grid: each coordinate within a fifth of the grid step
    if (S.grid) {
        const double s = gridStep(), t = s / 5;
        const double gx = std::round(p.x() / s) * s, gy = std::round(p.y() / s) * s;
        if (!lockX && std::abs(p.x() - gx) < t) p.setX(gx);
        if (!lockY && std::abs(p.y() - gy) < t) p.setY(gy);
    }
    return p;
}

// The auto-constraint for a point of new geometry placed where the cursor snapped (FreeCAD
// DrawSketchHandler::seekPreselectionAutoConstraint): coincident on a point, point-on-object on
// a curve or an axis, symmetric at the middle of a line.
QVector<Constraint::Type> SketchView::suggestedConstraints() const
{
    QVector<Constraint::Type> out;
    if (!isDrawTool(m_tool) || !m_autoConstraints) return out;
    // Steps whose click isn't tied to anything: the rectangle's radius / frame clicks, the
    // hyperbola's vertex, the arc's sweep end handled below.
    const bool extraRectStep = m_tool == DrawRect && m_clicks.size() >= rectCornerClicks();
    const bool hypVertex = m_tool == DrawArcHyperbola && m_clicks.size() == 1;
    if (hypVertex && m_cursorRef.geo && m_cursorRef.pos != kMidSnap) {
        // FreeCAD (DrawSketchHandlerArcOfHyperbola, AutoConstraint::CURVE): a point there goes on the
        // curve; another curve (not a line) gets tangency
        const Geo *g = m_sketch->find(m_cursorRef.geo);
        if (m_cursorRef.isPoint()) out << Constraint::PointOnObject;
        else if (g && g->type != Geo::Line) out << Constraint::Tangent;
    }
    if (m_cursorRef.geo && !extraRectStep && !hypVertex) {
        if (m_cursorRef.pos == kMidSnap) {
            const Geo *g = m_sketch->find(m_cursorRef.geo);
            out << (g && g->type == Geo::Line ? Constraint::Symmetric : Constraint::PointOnObject);
        } else out << (m_cursorRef.isPoint() ? Constraint::Coincident : Constraint::PointOnObject);
    }
    if ((m_tool == DrawLine || m_tool == DrawPolyline) && m_clicks.size() == 1) {   // as finishGeometry adds them
        bool typedAngle = false;
        for (const Ovp &o : m_ovpLog) typedAngle = typedAngle || o.kind == Ovp::Angle;
        for (const Ovp &o : m_ovp) typedAngle = typedAngle || (o.kind == Ovp::Angle && o.set);
        const QPointF a = m_clicks[0], b = m_cursor;
        if (QLineF(a, b).length() > 1e-9) {
            const double ang = std::abs(std::atan2(b.y() - a.y(), b.x() - a.x())), dev = 2 * M_PI / 180;
            if (!typedAngle && (ang < dev || M_PI - ang < dev)) out << Constraint::Horizontal;
            else if (!typedAngle && std::abs(ang - M_PI / 2) < dev) out << Constraint::Vertical;
            if (m_snapSettings.enabled && m_snapSettings.objects && tangentCandidate(a, b, 0)) out << Constraint::Tangent;
        }
    }
    return out;
}

void SketchView::addSnapConstraint(Ref pt, Ref snap)
{
    if (!m_autoConstraints || !snap.geo || snap.geo == pt.geo) return;
    Constraint c;
    if (snap.pos == kMidSnap) {
        const Geo *g = m_sketch->find(snap.geo);
        if (g && g->type == Geo::Line) { c.type = Constraint::Symmetric; c.refs = {Ref{snap.geo, Start}, Ref{snap.geo, End}, pt}; }
        else { c.type = Constraint::PointOnObject; c.refs = {pt, Ref{snap.geo, Edge}}; }   // arc middle: on the arc
    } else if (snap.isPoint()) { c.type = Constraint::Coincident; c.refs = {pt, snap}; }
    else { c.type = Constraint::PointOnObject; c.refs = {pt, snap}; }
    m_sketch->addConstraint(c);
}

// Cursor for a drawing tool: snapping, then typed values, then the arc sweep.
void SketchView::updateDrawCursor(QPointF w)
{
    m_lastWorld = w;
    if (m_ovpStep != m_clicks.size()) ovpReset();
    m_cursor = snapped(w, &m_cursorRef);
    const QPointF e = ovpEnforce(m_cursor);
    if (QLineF(e, m_cursor).length() > 1e-12) { m_cursor = e; m_cursorRef = {}; }
    if (m_tool == DrawArcEllipse && m_clicks.size() == 3) {   // sweep in the ellipse's parameter angle
        double u0;
        Geo el = cvEllipseFromClicks(m_clicks[0], m_clicks[1], m_clicks[2], &u0);
        const double x = dot(m_cursor - el.center, el.majorDir()), y = dot(m_cursor - el.center, el.minorDir());
        const double u = std::atan2(el.r2 > 0 ? y / el.r2 : 0, el.r > 0 ? x / el.r : 1);
        m_arcSweep = std::clamp(m_arcSweep + std::remainder(u - m_arcLastAngle, 2 * M_PI), -2 * M_PI + 1e-6, 2 * M_PI - 1e-6);
        m_arcLastAngle = u;
    }
    if ((m_tool == DrawArc || m_tool == DrawArcSlot || m_tool == RotateTool) && m_clicks.size() == 2) {   // follow the cursor around the centre
        const double a = std::atan2(m_cursor.y() - m_clicks[0].y(), m_cursor.x() - m_clicks[0].x());
        m_arcSweep = std::clamp(m_arcSweep + std::remainder(a - m_arcLastAngle, 2 * M_PI), -2 * M_PI + 1e-6, 2 * M_PI - 1e-6);
        m_arcLastAngle = a;
        for (const Ovp &o : m_ovp)
            if (o.kind == Ovp::Sweep && o.set && o.value > 0) {   // typed sweep: keep the side the cursor is on
                const double sw = std::min(rad(o.value), 2 * M_PI - 1e-6);
                m_arcSweep = m_arcSweep < 0 ? -sw : sw;
                const double R = QLineF(m_clicks[0], m_clicks[1]).length();
                const double s0 = std::atan2(m_clicks[1].y() - m_clicks[0].y(), m_clicks[1].x() - m_clicks[0].x());
                m_cursor = m_clicks[0] + R * QPointF(std::cos(s0 + m_arcSweep), std::sin(s0 + m_arcSweep));
                m_cursorRef = {};
            }
    }
    ovpUpdateLive();
}

// ============================================================================================
// On-view parameters
// ============================================================================================
QVector<SketchView::Ovp::Kind> SketchView::ovpKinds(int step) const
{
    using K = Ovp::Kind;
    const QVector<K> xy{K::X, K::Y};
    switch (m_tool) {
    case DrawPoint: return step == 0 ? xy : QVector<K>{};
    case DrawText: return step <= 1 ? xy : QVector<K>{};
    case DrawLine: case DrawPolyline:   // FreeCAD's methods: length + angle, width + height, or 2 points
        if (step == 1 && method(m_tool) == 1) return {K::Width, K::Height};
        if (step == 1 && method(m_tool) == 2) return xy;
        return step == 0 ? xy : step == 1 ? QVector<K>{K::Length, K::Angle} : QVector<K>{};
    case DrawPolygon:
        return step == 0 ? xy : step == 1 ? QVector<K>{K::Length, K::Angle} : QVector<K>{};
    case DrawCircle:
        if (method(DrawCircle) == 1) return step < 3 ? xy : QVector<K>{};
        return step == 0 ? xy : step == 1 ? QVector<K>{K::Radius} : QVector<K>{};
    case DrawArc: return step == 0 ? xy : step == 1 ? QVector<K>{K::Radius, K::Angle} : step == 2 ? QVector<K>{K::Sweep} : QVector<K>{};
    case DrawArcSlot:
        return step == 0 ? xy : step == 1 ? QVector<K>{K::Radius, K::Angle} : step == 2 ? QVector<K>{K::Sweep}
             : step == 3 ? QVector<K>{K::Radius} : QVector<K>{};
    case DrawRect:
        if (method(DrawRect) == 0 && !m_rectRounded && !m_rectFrame) return step == 0 ? xy : step == 1 ? QVector<K>{K::Width, K::Height} : QVector<K>{};
        return step < rectCornerClicks() ? xy : QVector<K>{};
    case DrawSlot: return step == 0 ? xy : step == 1 ? QVector<K>{K::Length, K::Angle} : step == 2 ? QVector<K>{K::Radius} : QVector<K>{};
    case DrawEllipse: case DrawArcEllipse:
        if (m_tool == DrawEllipse && method(DrawEllipse) == 1) return {};   // rim points only (no boxes)
        return step == 0 ? xy : step == 1 ? QVector<K>{K::Radius, K::Angle} : step == 2 ? QVector<K>{K::Radius} : QVector<K>{};
    case DrawArc3: return step < 3 ? xy : QVector<K>{};
    case TranslateTool: return step == 0 ? xy : step == 1 ? QVector<K>{K::Length, K::Angle} : QVector<K>{};
    case RotateTool: case ScaleTool: return step == 0 ? xy : QVector<K>{};
    case DrawBSpline: case DrawBSplinePeriodic: case DrawBSplineInterp: case DrawBSplineInterpPeriodic: return xy;
    default: return {};
    }
}

bool SketchView::ovpVisible(const Ovp &o) const
{
    return m_ovpMode == 2 || (m_ovpMode == 1 && o.dimensional);
}

QPointF SketchView::ovpAnchor() const
{
    if (m_clicks.isEmpty()) return {};
    if (m_tool == DrawLine || m_tool == DrawPolyline || isSplineTool()) return m_clicks.last();
    return m_clicks[0];
}

void SketchView::ovpReset()
{
    m_ovpStep = m_clicks.size();
    m_ovp.clear();
    m_ovpFocus = -1;
    m_lengthSign = m_widthSign = m_sideSign = 0;
    if (!isDrawTool(m_tool)) return;
    for (Ovp::Kind k : ovpKinds(m_ovpStep)) {
        Ovp o;
        o.kind = k;
        o.dimensional = k != Ovp::X && k != Ovp::Y;
        o.step = m_ovpStep;
        m_ovp << o;
    }
    for (int i = 0; i < m_ovp.size(); ++i) if (ovpVisible(m_ovp[i])) { m_ovpFocus = i; break; }
    ovpUpdateLive();
}

QPointF SketchView::ovpEnforce(QPointF p)
{
    if (m_ovp.isEmpty()) return p;
    auto setv = [&](Ovp::Kind k) -> const Ovp * {
        for (const Ovp &o : m_ovp) if (o.kind == k && o.set) return &o;
        return nullptr;
    };
    const int step = m_clicks.size();
    if (const Ovp *o = setv(Ovp::X)) p.setX(o->value);
    if (const Ovp *o = setv(Ovp::Y)) p.setY(o->value);
    if (step == 0 || m_clicks.isEmpty()) return p;
    const QPointF A = ovpAnchor();
    const Ovp *L = setv(Ovp::Length), *ang = setv(Ovp::Angle), *R = setv(Ovp::Radius);
    if (L && L->value <= 0) L = nullptr;
    if (R && R->value <= 0) R = nullptr;

    const bool widthHeight = m_tool == DrawRect || ((m_tool == DrawLine || m_tool == DrawPolyline) && method(m_tool) == 1);
    if (step == 1 && ((m_tool == DrawCircle && method(DrawCircle) == 0) || ((ang || L || R) && !widthHeight))) {   // length/radius and angle from the anchor
        const Ovp *D = L ? L : R;
        QPointF dir = unit(p - A);
        if (ang) dir = QPointF(std::cos(rad(ang->value)), std::sin(rad(ang->value)));
        if (D) p = A + D->value * dir;
        else if (ang) p = A + dir * dot(p - A, dir);   // only the angle: project onto that direction
        return p;
    }
    if (step == 1 && widthHeight) {
        if (const Ovp *w = setv(Ovp::Width)) {
            if (!m_lengthSign) m_lengthSign = p.x() - A.x() >= 0 ? 1 : -1;
            p.setX(A.x() + (m_tool != DrawRect && w->value < 0 ? w->value : m_lengthSign * std::abs(w->value)));   // a line: a negative value goes left
        } else m_lengthSign = 0;
        if (const Ovp *h = setv(Ovp::Height)) {
            if (!m_widthSign) m_widthSign = p.y() - A.y() >= 0 ? 1 : -1;
            p.setY(A.y() + (m_tool != DrawRect && h->value < 0 ? h->value : m_widthSign * std::abs(h->value)));
        } else m_widthSign = 0;
        return p;
    }
    if (!R) { m_sideSign = 0; return p; }
    if (step == 2 && (m_tool == DrawEllipse || m_tool == DrawArcEllipse)) {   // minor radius
        const QPointF n = unit(QPointF(-(m_clicks[1] - A).y(), (m_clicks[1] - A).x()), QPointF(0, 1));
        if (!m_sideSign) m_sideSign = dot(p - A, n) >= 0 ? 1 : -1;
        return A + n * (m_sideSign * R->value);
    }
    if (step == 2 && m_tool == DrawSlot) {   // end radius: the side the cursor is on
        const QPointF n = unit(QPointF(-(m_clicks[1] - A).y(), (m_clicks[1] - A).x()), QPointF(0, 1));
        if (!m_sideSign) m_sideSign = dot(p - A, n) >= 0 ? 1 : -1;
        return A + n * (m_sideSign * R->value);
    }
    if (step == 3 && m_tool == DrawArcSlot && method(DrawArcSlot) == 1) return A + unit(p - A) * std::abs(R->value);   // second radius
    if (step == 3 && m_tool == DrawArcSlot) {   // cap radius: outside or inside the centre line
        const double Rc = QLineF(m_clicks[0], m_clicks[1]).length();
        if (!m_sideSign) m_sideSign = len(p - A) >= Rc ? 1 : -1;
        return A + unit(p - A) * (Rc + m_sideSign * std::min(R->value, Rc));
    }
    return p;
}

void SketchView::ovpUpdateLive()
{
    if (m_ovp.isEmpty()) return;
    const QPointF p = m_cursor;
    const int step = m_clicks.size();
    const QPointF A = ovpAnchor();
    for (Ovp &o : m_ovp) {
        double v = 0;
        o.ang0 = o.ang1 = 0;
        switch (o.kind) {
        case Ovp::X: v = p.x(); o.a = QPointF(0, p.y()); o.b = p; break;
        case Ovp::Y: v = p.y(); o.a = QPointF(p.x(), 0); o.b = p; break;
        case Ovp::Length: v = len(p - A); o.a = A; o.b = p; break;
        case Ovp::Angle: {
            const double a = std::atan2(p.y() - A.y(), p.x() - A.x());
            v = deg(a); o.a = A; o.b = p; o.ang0 = 0; o.ang1 = a;
            break;
        }
        case Ovp::Width: v = std::abs(p.x() - A.x()); o.a = A; o.b = QPointF(p.x(), A.y()); break;
        case Ovp::Height: v = std::abs(p.y() - A.y()); o.a = QPointF(p.x(), A.y()); o.b = p; break;
        case Ovp::Sweep: {
            const double s0 = m_clicks.size() >= 2 ? std::atan2(m_clicks[1].y() - A.y(), m_clicks[1].x() - A.x()) : 0;
            v = deg(std::abs(m_arcSweep)); o.a = A; o.b = p; o.ang0 = s0; o.ang1 = m_arcSweep;
            break;
        }
        case Ovp::Radius:
            if (step == 2 && (m_tool == DrawEllipse || m_tool == DrawArcEllipse)) {
                const QPointF n = unit(QPointF(-(m_clicks[1] - A).y(), (m_clicks[1] - A).x()), QPointF(0, 1));
                v = cvEllipseFromClicks(A, m_clicks[1], p, nullptr).r2;
                o.a = A; o.b = A + n * (dot(p - A, n) >= 0 ? v : -v);
            } else if (step == 2 && m_tool == DrawSlot) {
                const QPointF u = unit(m_clicks[1] - A), n(-u.y(), u.x());
                v = std::abs(dot(p - A, n));
                o.b = p; o.a = p - n * dot(p - A, n);
            } else if (step == 3 && m_tool == DrawArcSlot && method(DrawArcSlot) == 1) {
                v = len(p - A); o.a = A; o.b = p;
            } else if (step == 3 && m_tool == DrawArcSlot) {
                const double Rc = QLineF(m_clicks[0], m_clicks[1]).length();
                v = std::abs(len(p - A) - Rc); o.a = A + unit(p - A) * Rc; o.b = p;
            } else { v = len(p - A); o.a = A; o.b = p; }
            break;
        }
        if (!o.set) o.value = v;
    }
}

void SketchView::ovpCommitStep()
{
    for (Ovp o : m_ovp)
        if (o.set) { o.click = m_cursor; m_ovpLog << o; }
}

// Enter on every parameter of the step = the click (FreeCAD computeNextDrawSketchHandlerMode).
void SketchView::ovpAfterChange()
{
    updateDrawCursor(m_lastWorld);
    bool any = false, all = true;
    for (const Ovp &o : m_ovp)
        if (ovpVisible(o)) { any = true; all = all && o.finished; }
    if (any && all && !m_ovpBusy) {
        m_ovpBusy = true;
        placeClick();
        m_ovpBusy = false;
        updateDrawCursor(m_lastWorld);
    }
    update();
}

// Keys that start typing a value: digits and the like, as FreeCAD's DrawSketchKeyboardManager;
// '=' starts a formula (FreeCAD's spin boxes open their formula editor with it).
static bool startsValue(const QKeyEvent *e)
{
    const QString t = e->text();
    return t.size() == 1 && QString("0123456789.,-+*/()^=").contains(t[0]) && !(e->modifiers() & (Qt::ControlModifier | Qt::AltModifier));
}

bool SketchView::ovpEditing() const
{
    return m_ovpFocus >= 0 && m_ovpFocus < m_ovp.size() && !m_ovp[m_ovpFocus].finished
        && (!m_ovp[m_ovpFocus].text.isEmpty() || m_ovp[m_ovpFocus].formula);
}

bool SketchView::ovpWantsKey(const QKeyEvent *k) const
{
    if (m_ovpMode == 0 || !isDrawTool(m_tool) || m_ovp.isEmpty()
        || !std::any_of(m_ovp.begin(), m_ovp.end(), [this](const Ovp &o) { return ovpVisible(o); })) return false;
    const int key = k->key();
    if (key == Qt::Key_Tab || key == Qt::Key_Backtab || key == Qt::Key_Backspace || key == Qt::Key_Delete
        || key == Qt::Key_Return || key == Qt::Key_Enter || startsValue(k)) return true;
    // Once typing has started, every key goes to the box (units, names) until Enter, Tab or Esc,
    // so letters don't start tools in the middle of a value.
    if (ovpEditing()) {
        if (key == Qt::Key_Escape) return true;
        const QString t = k->text();
        return t.size() == 1 && t[0].isPrint() && !(k->modifiers() & (Qt::ControlModifier | Qt::AltModifier));
    }
    return false;
}

bool SketchView::ovpKey(QKeyEvent *e)
{
    if (!ovpWantsKey(e)) return false;
    QVector<int> vis;
    for (int i = 0; i < m_ovp.size(); ++i) if (ovpVisible(m_ovp[i])) vis << i;
    if (!vis.contains(m_ovpFocus)) m_ovpFocus = vis[0];
    const bool editing = ovpEditing();
    Ovp &o = m_ovp[m_ovpFocus];
    const QString t = e->text();
    const bool enter = e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter;
    const bool angleBox = o.kind == Ovp::Angle || o.kind == Ovp::Sweep;
    auto next = [&](bool onlyUnfinished) {
        const int at = vis.indexOf(m_ovpFocus);
        for (int k = 1; k <= vis.size(); ++k) {
            const int i = vis[(at + k) % vis.size()];
            if (!onlyUnfinished || !m_ovp[i].finished) { m_ovpFocus = i; return; }
        }
    };
    auto reeval = [&] {
        o.error.clear();
        QString expr = o.text.trimmed();
        expr.replace(',', '.');
        if (expr.isEmpty()) { o.set = false; o.finished = false; return; }
        // units must suit the box: lengths in mm cm m in ft, angles in deg rad (results: mm, degrees)
        static const QRegularExpression unitRx(R"((?<=[0-9.)])\s*(mm|cm|m|in|ft|deg|rad)\b)");
        for (auto it = unitRx.globalMatch(expr); it.hasNext();) {
            const QString u = it.next().captured(1);
            const bool angleUnit = u == "deg" || u == "rad";
            if (angleUnit != angleBox) { o.set = false; o.error = angleBox ? "angle: use deg or rad" : "length: use mm cm m in ft"; return; }
        }
        double v;
        QString err;
        const Expr::Resolver res = [this](const QString &name, double *out, QString *e2) {
            if (m_sketch->lookupName(name, out)) return true;
            *e2 = "unknown name '" + name + "'";
            return false;
        };
        o.set = Expr::evaluate(expr, res, &v, &err, [this](const QString &nm) { return m_sketch->nameUnit(nm); });
        o.formula = !Expr::names(expr).isEmpty();
        if (o.set) o.value = v;
        else o.error = err;
    };
    if (e->key() == Qt::Key_Escape) {   // drop what was typed into this box (a second Esc cancels as usual)
        o.text.clear(); o.formula = false;
        reeval();
    } else if (!enter && e->key() != Qt::Key_Tab && e->key() != Qt::Key_Backtab && e->key() != Qt::Key_Backspace
               && e->key() != Qt::Key_Delete && t.size() == 1 && (startsValue(e) || editing)) {
        if (o.finished) { o.text.clear(); o.finished = false; o.formula = false; }   // typing over a locked value starts it again
        if (t == "=" && o.text.isEmpty()) { o.formula = true; o.set = false; o.error.clear(); }   // a formula follows
        else { o.text += t; reeval(); }
    } else if (e->key() == Qt::Key_Backspace) {
        o.finished = false;
        o.text.chop(1);
        if (o.text.isEmpty()) o.formula = false;
        reeval();
    } else if (e->key() == Qt::Key_Delete) {
        o.text.clear(); o.formula = false;
        reeval();
    } else if (enter) {
        bool anySet = false;
        for (int i : vis) anySet = anySet || m_ovp[i].set || !m_ovp[i].text.isEmpty();
        if (isSplineTool() && !anySet) return false;   // Enter finishes the B-spline
        if (!o.text.isEmpty() && !o.set) { update(); return true; }   // not a value yet: stay (the box shows why)
        if (e->modifiers() & Qt::ControlModifier) {   // accept every value of the step as it is
            for (int i : vis) if (m_ovp[i].text.isEmpty() || m_ovp[i].set) { m_ovp[i].set = true; m_ovp[i].finished = true; }
        } else {
            o.set = true;
            o.finished = true;
            if (o.text.isEmpty()) o.text = QString::number(o.value, 'g', 12);
            next(true);
        }
    } else if (e->key() == Qt::Key_Tab || e->key() == Qt::Key_Backtab) {
        if (o.set) o.finished = true;   // Tab after typing locks too; without typing it only moves
        if (e->key() == Qt::Key_Backtab) {
            const int at = vis.indexOf(m_ovpFocus);
            m_ovpFocus = vis[(at + vis.size() - 1) % vis.size()];
        } else next(false);
    } else return false;
    ovpAfterChange();
    return true;
}

int SketchView::ovpAt(QPointF screen) const
{
    for (const auto &r : m_ovpRects) if (r.first.contains(screen)) return r.second;
    return -1;
}

static QString fmtValue(double v, bool angle)
{
    QString s = QString::number(v, 'f', angle ? 2 : 3);
    if (s.contains('.')) { while (s.endsWith('0')) s.chop(1); if (s.endsWith('.')) s.chop(1); }
    if (s == "-0") s = "0";
    return s + (angle ? " °" : " mm");
}

void SketchView::ovpPaint(QPainter &p, const QTransform &t)
{
    m_ovpRects.clear();
    if (m_ovpMode == 0 || !isDrawTool(m_tool) || m_ovp.isEmpty()) return;
    QFont f = font();
    f.setPointSizeF(S().dimensionTextPt);
    p.setFont(f);
    const QFontMetricsF fm(f);
    const QPointF cursorPx = t.map(m_cursor);
    QVector<QRectF> placed;
    for (int i = 0; i < m_ovp.size(); ++i) {
        const Ovp &o = m_ovp[i];
        if (!ovpVisible(o)) continue;
        const bool focus = i == m_ovpFocus;
        const bool isAngle = o.kind == Ovp::Angle || o.kind == Ovp::Sweep;
        QColor guide = o.set ? S().dimension : S().dimension.darker(160);
        guide.setAlpha(o.set ? 230 : 150);
        p.setPen(QPen(guide, 1, Qt::DashLine));
        p.setBrush(Qt::NoBrush);
        QPointF at, alt;   // label centre, and the other side of the dimension line
        const QPointF A = t.map(o.a), B = t.map(o.b);
        if (isAngle) {   // arc from the start direction, around the anchor
            const double r = 38;
            p.drawLine(A, A + QPointF(r * 1.25 * std::cos(o.ang0), -r * 1.25 * std::sin(o.ang0)));
            QPainterPath arc;
            arc.arcMoveTo(QRectF(A.x() - r, A.y() - r, 2 * r, 2 * r), deg(o.ang0));
            arc.arcTo(QRectF(A.x() - r, A.y() - r, 2 * r, 2 * r), deg(o.ang0), deg(o.ang1));
            p.drawPath(arc);
            // middle of the arc; for a small angle, outside it so the label clears the line
            double m = o.ang0 + o.ang1 / 2;
            if (std::abs(o.ang1) < 0.5) m = o.ang0 - (o.ang1 < 0 ? -1 : 1) * 0.45;
            at = A + QPointF((r + 22) * std::cos(m), -(r + 22) * std::sin(m));
            alt = A + QPointF((r + 22) * std::cos(m + M_PI), -(r + 22) * std::sin(m + M_PI));
        } else {
            p.drawLine(A, B);
            QPointF d = B - A;
            const double l = len(d);
            QPointF n = l > 1e-9 ? QPointF(-d.y(), d.x()) / l : QPointF(0, -1);
            if (n.y() > 0) n = -n;   // above the line on screen
            if ((o.kind == Ovp::Width || o.kind == Ovp::Height) && dot(n, cursorPx - (A + B) / 2) > 0) n = -n;   // outside the shape
            at = (A + B) / 2 + n * 14;
            alt = (A + B) / 2 - n * 14;
            if (o.kind == Ovp::X) { at = QPointF((A.x() + B.x()) / 2, B.y() + 16); alt = QPointF(at.x(), B.y() - 16); }
            if (o.kind == Ovp::Y) {
                const double w2 = 8 + fm.horizontalAdvance("-000.000 mm") / 2;
                at = QPointF(B.x() + w2, (A.y() + B.y()) / 2); alt = QPointF(B.x() - w2, at.y());
            }
        }
        QString text;
        if (focus && !o.finished && (o.formula || !o.text.isEmpty()))
            text = (o.formula ? "= " : "") + o.text + (o.set && o.formula ? "  → " + fmtValue(o.value, isAngle)
                                                      : o.set || o.text.isEmpty() ? QString() : "  ?");
        else text = (o.formula && o.set ? "ƒ " : "") + fmtValue(o.value, isAngle);
        QRectF box = fm.boundingRect(text + (o.finished ? "   " : ""));
        box.adjust(-5, -3, 5, 3);
        // keep labels off the cursor and off each other (FreeCAD: avoidMouseCursor): this side of the
        // dimension line, the other side, then further out
        auto clash = [&](const QRectF &b) {
            bool hit = b.adjusted(-2, -2, 2, 2).contains(cursorPx);
            for (const QRectF &r : placed) hit = hit || r.intersects(b);
            return hit;
        };
        box.moveCenter(at);
        if (clash(box)) {
            QRectF other = box; other.moveCenter(alt);
            if (!clash(other)) box = other;
            else for (int k = 0; k < 6 && clash(box); ++k) box.translate(0, box.height() + 2);
        }
        placed << box;
        QColor bg = S().background; bg.setAlpha(225);
        p.setPen(QPen(focus ? S().select : o.set ? S().dimension : S().dimension.darker(170), focus ? 1.6 : 1));
        p.setBrush(bg);
        p.drawRoundedRect(box, 3, 3);
        p.setPen(o.set || focus ? S().dimension : S().dimension.darker(150));
        QRectF tr = box.adjusted(5, 3, o.finished ? -14 : -5, -3);
        p.drawText(tr, Qt::AlignCenter, text);
        if (focus && !o.finished && (!o.text.isEmpty() || o.formula)) {   // caret, after what was typed
            const QString typed = (o.formula ? "= " : "") + o.text;
            const double x = tr.center().x() - fm.horizontalAdvance(text) / 2 + fm.horizontalAdvance(typed) + 1;
            p.drawLine(QPointF(x, tr.top() + 2), QPointF(x, tr.bottom() - 2));
        }
        if (o.finished) {   // padlock
            const QPointF c(box.right() - 8, box.center().y() + 1);
            p.setBrush(S().dimension);
            p.setPen(Qt::NoPen);
            p.drawRect(QRectF(c.x() - 3.5, c.y() - 1, 7, 5));
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(S().dimension, 1.2));
            p.drawArc(QRectF(c.x() - 2.5, c.y() - 5.5, 5, 7), 0, 180 * 16);
        }
        if (focus && !o.error.isEmpty() && !o.text.isEmpty()) {   // why it isn't a value
            QFont small = f; small.setPointSizeF(f.pointSizeF() * 0.85); p.setFont(small);
            const QFontMetricsF sm(small);
            QRectF er(box.left(), box.bottom() + 2, sm.horizontalAdvance(o.error) + 8, sm.height() + 2);
            QColor ebg = S().background; ebg.setAlpha(235);
            p.setPen(Qt::NoPen); p.setBrush(ebg); p.drawRoundedRect(er, 2, 2); p.setBrush(Qt::NoBrush);
            p.setPen(S().conflict);
            p.drawText(er, Qt::AlignCenter, o.error);
            p.setFont(f);
        }
        m_ovpRects << qMakePair(box, i);
    }
}

// Constraints for the values typed while drawing (FreeCAD DSH*Controller::addConstraints),
// added after the snap auto-constraints. Any that would be redundant or conflict are dropped
// (FreeCAD checks the remaining degrees of freedom first, to the same effect).
void SketchView::ovpAddConstraints(const QVector<int> &made)
{
    if (made.isEmpty() || m_ovpLog.isEmpty()) return;
    const Sketch &SK = std::as_const(*m_sketch);
    QVector<int> added;
    const Ovp *from = nullptr;   // the box a constraint comes from: a formula with names is kept on it
    auto add = [&](Constraint::Type type, QVector<Ref> refs, double value = 0) {
        Constraint c; c.type = type; c.refs = refs; c.value = value;
        if (from && from->formula && c.isDimensional()
            && std::abs(Sketch::toDisplay(c, value) - (from->kind == Ovp::X || from->kind == Ovp::Y ? from->value : std::abs(from->value))) < 1e-9) {
            c.expression = from->text.trimmed();
            c.expression.replace(',', '.');
        }
        added << m_sketch->addConstraint(c);
    };
    auto has = [&](Constraint::Type type, int geo) {
        for (const Constraint &c : SK.constraints) if (c.type == type && c.refs.size() == 1 && c.refs[0].geo == geo) return true;
        return false;
    };
    auto lineAngle = [&](int line) {   // FreeCAD ConstraintLineByAngle
        const Geo *g = SK.find(line);
        if (!g) return;
        const double a = std::atan2(g->p2.y() - g->p1.y(), g->p2.x() - g->p1.x());
        if (from && from->formula) { add(Constraint::Angle, {Ref{line, Edge}}, a); return; }   // keep the formula, even at 0 / 90
        if (std::abs(std::remainder(a, M_PI)) < 1e-9) { if (!has(Constraint::Horizontal, line)) add(Constraint::Horizontal, {Ref{line, Edge}}); }
        else if (std::abs(std::remainder(a, M_PI / 2)) < 1e-9) { if (!has(Constraint::Vertical, line)) add(Constraint::Vertical, {Ref{line, Edge}}); }
        else add(Constraint::Angle, {Ref{line, Edge}}, a);
    };
    // Positional values: the new point that sits where that step's click was.
    auto pointAt = [&](QPointF q) -> Ref {
        for (int id : made) {
            const Geo *g = SK.find(id);
            if (!g) continue;
            for (int pos : g->pointPositions()) if (QLineF(g->point(pos), q).length() < 1e-7) return Ref{id, pos};
        }
        return {};
    };
    QHash<int, QPair<const Ovp *, const Ovp *>> xy;   // step -> (X, Y)
    for (const Ovp &o : m_ovpLog) {
        if (o.kind == Ovp::X) xy[o.step].first = &o;
        if (o.kind == Ovp::Y) xy[o.step].second = &o;
    }
    for (auto it = xy.begin(); it != xy.end(); ++it) {
        const Ovp *X = it.value().first, *Y = it.value().second;
        const Ref pt = pointAt((X ? X : Y)->click);
        if (!pt.geo) continue;
        if (X && Y && X->value == 0 && Y->value == 0 && !X->formula && !Y->formula) { add(Constraint::Coincident, {pt, Ref{kHAxis, Start}}); continue; }
        from = X;
        if (X) { if (X->value == 0 && !X->formula) add(Constraint::PointOnObject, {pt, Ref{kVAxis, Edge}}); else add(Constraint::DistanceX, {pt}, X->value); }
        from = Y;
        if (Y) { if (Y->value == 0 && !Y->formula) add(Constraint::PointOnObject, {pt, Ref{kHAxis, Edge}}); else add(Constraint::DistanceY, {pt}, Y->value); }
        from = nullptr;
    }
    const int m0 = made.value(0), m1 = made.value(1), m2 = made.value(2);
    for (const Ovp &o : m_ovpLog) {
        if (!o.dimensional) continue;
        from = &o;
        switch (m_tool) {
        case DrawLine: case DrawPolyline:
            if (o.kind == Ovp::Length) add(Constraint::Distance, {Ref{m0, Edge}}, std::abs(o.value));
            if (o.kind == Ovp::Width || o.kind == Ovp::Height)   // width/height method: horizontal / vertical distance between the ends
                if (const Geo *g = SK.find(m0))
                    add(o.kind == Ovp::Width ? Constraint::DistanceX : Constraint::DistanceY, {Ref{m0, Start}, Ref{m0, End}},
                        o.kind == Ovp::Width ? g->p2.x() - g->p1.x() : g->p2.y() - g->p1.y());
            if (o.kind == Ovp::Angle) lineAngle(m0);
            break;
        case DrawCircle:
            if (o.kind == Ovp::Radius) add(Constraint::Radius, {Ref{m0, Edge}}, std::abs(o.value));
            break;
        case DrawArc:
            if (o.kind == Ovp::Radius) add(Constraint::Radius, {Ref{m0, Edge}}, std::abs(o.value));
            if (o.kind == Ovp::Sweep) if (const Geo *g = SK.find(m0)) add(Constraint::Angle, {Ref{m0, Edge}}, g->a1 - g->a0);
            break;
        case DrawRect:
            if (o.kind == Ovp::Width) add(Constraint::Distance, {Ref{m0, Edge}}, std::abs(o.value));
            if (o.kind == Ovp::Height) add(Constraint::Distance, {Ref{m1, Edge}}, std::abs(o.value));
            break;
        case DrawPolygon:
            if (o.kind == Ovp::Length) add(Constraint::Radius, {Ref{made.last(), Edge}}, std::abs(o.value));
            break;
        case DrawSlot:
            if (o.kind == Ovp::Length) add(Constraint::Distance, {Ref{m0, Mid}, Ref{m1, Mid}}, std::abs(o.value));
            if (o.kind == Ovp::Angle && made.size() > 2) lineAngle(m2);
            if (o.kind == Ovp::Radius) add(Constraint::Radius, {Ref{m0, Edge}}, std::abs(o.value));
            break;
        case DrawArcSlot:
            if (o.kind == Ovp::Radius && o.step == 1) add(Constraint::Distance, {Ref{m0, Mid}, Ref{m1, Mid}}, std::abs(o.value));
            if (o.kind == Ovp::Sweep) if (const Geo *g = SK.find(m0)) add(Constraint::Angle, {Ref{m0, Edge}}, g->a1 - g->a0);
            if (o.kind == Ovp::Radius && o.step == 3) {
                if (method(DrawArcSlot) == 1) { if (made.size() == 4) add(Constraint::Radius, {Ref{made[3], Edge}}, std::abs(o.value)); }
                else add(Constraint::Radius, {Ref{m1, Edge}}, std::abs(o.value));
            }
            break;
        case DrawEllipse: case DrawArcEllipse: {
            const Geo *E = SK.find(m0);
            if (!E || made.size() < 3) break;
            // the helper line that goes with this radius (FreeCAD: the major axis is always made first)
            auto lineFor = [&](double r) { return std::abs(r - E->r) <= std::abs(r - E->r2) ? m1 : m2; };
            if (o.kind == Ovp::Radius) add(Constraint::Distance, {Ref{m0, Mid}, Ref{lineFor(std::abs(o.value)), Start}}, std::abs(o.value));
            if (o.kind == Ovp::Angle) {
                double r1 = 0;
                for (const Ovp &q : m_ovpLog) if (q.kind == Ovp::Radius && q.step == 1) r1 = std::abs(q.value);
                const int line = r1 > 0 ? lineFor(r1) : m1;
                if (const Geo *l = SK.find(line)) add(Constraint::Angle, {Ref{line, Edge}}, std::atan2(l->p2.y() - l->p1.y(), l->p2.x() - l->p1.x()));
            }
            break;
        }
        default:
            break;
        }
    }
    from = nullptr;
    // Drop what the solver reports as redundant or conflicting, newest first.
    for (int guard = 0; guard < added.size(); ++guard) {
        const SolveResult r = Solver::solve(*m_sketch);
        int bad = 0;
        for (int i = added.size() - 1; i >= 0 && !bad; --i)
            if (r.redundant.contains(added[i]) || r.conflicting.contains(added[i]) || r.invalid.contains(added[i])) bad = added[i];
        if (!bad) break;
        m_sketch->removeConstraint(bad);
        added.removeAll(bad);
    }
}
