// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
// SPDX-FileCopyrightText: FreeCAD contributors (portions ported from FreeCAD's Sketcher)
#include <optional>
#include "Solver.h"
#include "SketchTools.h"
#include <QElapsedTimer>
#include <thread>
#include <atomic>
#include <cstdio>
#include "GCS.h"
#include "Curves.h"
#include <cmath>
#include <functional>
#include <deque>
#include <map>


QSet<int> fullyConstrainedGroups(const Sketch &s, const SolveResult &r)
{
    QSet<int> has, bad;
    for (const Geo &g : s.geometry) {
        has.insert(g.group);
        if (r.freeGeos.contains(g.id)) bad.insert(g.group);
    }
    for (const Constraint &c : s.constraints) {
        if (!r.conflicting.contains(c.id) && !r.redundant.contains(c.id) && !r.invalid.contains(c.id)) continue;
        bad.insert(c.group);
        for (const Ref &ref : c.refs) if (const Geo *g = s.find(ref.geo)) bad.insert(g->group);
    }
    return has - bad;
}

// Every coordinate finite and within reach (m34): a solve that ends with NaN / inf or a shape
// thrown kilometres away is not applied (drawing such numbers can bring the program down).
bool saneGeometry(const Sketch &s)
{
    constexpr double kFar = 1e8;   // mm
    auto ok = [](double v) { return std::isfinite(v) && std::abs(v) < kFar; };
    auto okP = [&](QPointF p) { return ok(p.x()) && ok(p.y()); };
    for (const Geo &g : s.geometry) {
        if (!okP(g.p1) || !okP(g.p2) || !okP(g.center) || !ok(g.r) || !ok(g.r2) || !std::isfinite(g.rot) || !ok(g.a0) || !ok(g.a1)) return false;
        for (const QPointF &p : g.poles) if (!okP(p)) return false;
        for (double w : g.weights) if (!std::isfinite(w) || w <= 0) return false;
    }
    return true;
}

namespace {

constexpr int kInternalTag = 0;     // arc rules etc. (tag >= 0 = hard constraint)
constexpr int kDragTag = -1;
constexpr int kFastDragTag = 1 << 29;  // cursor targets as ordinary constraints (fast drag)        // negative tag = low-priority (planegcs convention)

// FreeCAD 26.3 (Sketch.cpp tangentSide / addDistanceConstraint): keep the point or circle centre on
// the recorded side of the line (counter-clockwise from its direction), or where it is now if no
// side is recorded.
bool sideOf(const Constraint &c, const GCS::Line &l, const GCS::Point &p)
{
    if (Sketch::hasOrientation(c)) return c.orientation & Constraint::CounterClockwise;
    const double dx = *l.p2.x - *l.p1.x, dy = *l.p2.y - *l.p1.y, len = std::hypot(dx, dy);
    if (len < 1e-7) return false;
    return (dx * (*p.y - *l.p1.y) - dy * (*p.x - *l.p1.x)) / len > 0.0;
}

struct GGeo {
    Geo::Type type;
    GCS::Line line;
    GCS::Circle circle;
    GCS::Arc arc;
    GCS::Point pt;
    GCS::Ellipse ellipse;
    GCS::ArcOfEllipse aoe;
    GCS::ArcOfHyperbola aoh;
    GCS::ArcOfParabola aop;
    GCS::BSpline bsp;
    double rot = 0;     // ellipse: last major-axis angle (kept when the ellipse becomes a circle)
};

class Builder {
public:
    GCS::System sys;
    std::deque<double> store;       // deque: stable addresses for parameter pointers
    GCS::VEC_pD unknowns;
    std::map<int, GGeo> geos;
    std::map<double *, Ref> owner;  // parameter -> geometry (pos = point it belongs to, or Edge)
    Ref current;
    QSet<int> blocked;              // geometry with all parameters fixed (Block constraint)
    bool isBlocked = false;

    double *fixed(double v) { store.push_back(v); return &store.back(); }
    double *unknown(double v)
    {
        double *p = fixed(v);
        if (!isBlocked) { unknowns.push_back(p); owner[p] = current; }
        return p;
    }

    void addAxes()
    {
        for (int id : {kHAxis, kVAxis}) {
            GGeo &h = geos[id];
            h.type = Geo::Line;
            h.line.p1.x = fixed(0); h.line.p1.y = fixed(0);
            h.line.p2.x = fixed(id == kHAxis ? 1 : 0); h.line.p2.y = fixed(id == kHAxis ? 0 : 1);
        }
    }
    void unknownPoint(GCS::Point &p, QPointF v, int pos = Edge)
    {
        int keep = current.pos;
        current.pos = pos;
        p.x = unknown(v.x()); p.y = unknown(v.y());
        current.pos = keep;
    }

    void addGeo(const Geo &g)
    {
        GGeo &h = geos[g.id];
        h.type = g.type;
        isBlocked = blocked.contains(g.id);
        current = Ref{g.id, Edge};
        switch (g.type) {
        case Geo::Point:
            unknownPoint(h.pt, g.p1, Start);
            break;
        case Geo::Line:
            unknownPoint(h.line.p1, g.p1, Start);
            unknownPoint(h.line.p2, g.p2, End);
            break;
        case Geo::Circle:
            unknownPoint(h.circle.center, g.center, Mid);
            h.circle.rad = unknown(g.r);
            break;
        case Geo::Arc:
            // Same parameter order as FreeCAD (Sketch::addArc): start, end, centre, radius, angles.
            // planegcs merges equal parameters keeping the first declared, so the order decides
            // which element moves when constraints are added; matching it gives FreeCAD's results.
            unknownPoint(h.arc.start, g.arcStart(), Start);
            unknownPoint(h.arc.end, g.arcEnd(), End);
            unknownPoint(h.arc.center, g.center, Mid);
            h.arc.rad = unknown(g.r);
            h.arc.startAngle = unknown(g.a0);
            h.arc.endAngle = unknown(g.a1);
            if (!isBlocked) sys.addConstraintArcRules(h.arc, kInternalTag);
            break;
        case Geo::Ellipse: {
            // FreeCAD (Sketch::addEllipse): centre, focus1, minor radius.
            Geo e = g; normaliseEllipse(e);
            h.rot = e.rot;
            unknownPoint(h.ellipse.center, e.center, Mid);
            unknownPoint(h.ellipse.focus1, e.center + e.focusDistance() * e.majorDir());
            h.ellipse.radmin = unknown(e.r2);
            break;
        }
        case Geo::ArcOfEllipse: {
            // FreeCAD (Sketch::addArcOfEllipse): start, end, centre, focus1, minor radius, angles.
            Geo e = g; normaliseEllipse(e);
            h.rot = e.rot;
            unknownPoint(h.aoe.start, e.ellipsePoint(e.a0), Start);
            unknownPoint(h.aoe.end, e.ellipsePoint(e.a1), End);
            unknownPoint(h.aoe.center, e.center, Mid);
            unknownPoint(h.aoe.focus1, e.center + e.focusDistance() * e.majorDir());
            h.aoe.radmin = unknown(e.r2);
            h.aoe.startAngle = unknown(e.a0);
            h.aoe.endAngle = unknown(e.a1);
            if (!isBlocked) sys.addConstraintArcOfEllipseRules(h.aoe, kInternalTag);
            break;
        }
        case Geo::BSpline: {
            // Poles are the unknowns; weights and knots stay fixed. Not periodic: the end points
            // are the first and last pole (same parameters), as FreeCAD's clamped splines.
            h.bsp.poles.resize(g.poles.size());
            for (int i = 0; i < g.poles.size(); ++i) unknownPoint(h.bsp.poles[i], g.poles[i], kPoleBase + i);
            for (int i = 0; i < g.poles.size(); ++i) h.bsp.weights.push_back(fixed(g.weights.value(i, 1.0)));
            for (double k : g.knots) h.bsp.knots.push_back(fixed(k));
            h.bsp.mult = std::vector<int>(g.mults.begin(), g.mults.end());
            h.bsp.degree = g.degree;
            h.bsp.periodic = g.periodic;
            h.bsp.knotpointGeoids.assign(g.knots.size(), -2000);
            h.bsp.setupFlattenedKnots();
            if (!g.periodic && !g.poles.isEmpty()) { h.bsp.start = h.bsp.poles.front(); h.bsp.end = h.bsp.poles.back(); }
            else {
                QPointF a = g.point(Start), b = g.point(End);
                h.bsp.start.x = fixed(a.x()); h.bsp.start.y = fixed(a.y());
                h.bsp.end.x = fixed(b.x()); h.bsp.end.y = fixed(b.y());
            }
            break;
        }
        case Geo::ArcOfHyperbola:
            // FreeCAD (Sketch::addArcOfHyperbola): start, end, centre, focus1, minor radius, parameters.
            unknownPoint(h.aoh.start, g.hyperbolaPoint(g.a0), Start);
            unknownPoint(h.aoh.end, g.hyperbolaPoint(g.a1), End);
            unknownPoint(h.aoh.center, g.center, Mid);
            unknownPoint(h.aoh.focus1, g.focus());
            h.aoh.radmin = unknown(std::abs(g.r2));
            h.aoh.startAngle = unknown(g.a0);
            h.aoh.endAngle = unknown(g.a1);
            if (!isBlocked) sys.addConstraintArcOfHyperbolaRules(h.aoh, kInternalTag);
            break;
        case Geo::ArcOfParabola:
            // FreeCAD (Sketch::addArcOfParabola): start, end, vertex, focus, parameters.
            unknownPoint(h.aop.start, g.parabolaPoint(g.a0), Start);
            unknownPoint(h.aop.end, g.parabolaPoint(g.a1), End);
            unknownPoint(h.aop.vertex, g.center, Mid);
            unknownPoint(h.aop.focus1, g.focus());
            h.aop.startAngle = unknown(g.a0);
            h.aop.endAngle = unknown(g.a1);
            if (!isBlocked) sys.addConstraintArcOfParabolaRules(h.aop, kInternalTag);
            break;
        case Geo::Text:
            unknownPoint(h.pt, g.p1, Start);
            break;
        }
        isBlocked = false;
    }

    // Major radius >= minor radius (swap axes otherwise), as planegcs expects.
    static void normaliseEllipse(Geo &e)
    {
        e.r = std::abs(e.r); e.r2 = std::abs(e.r2);
        if (e.r2 > e.r) {
            std::swap(e.r, e.r2);
            e.rot += M_PI / 2;
            e.a0 -= M_PI / 2; e.a1 -= M_PI / 2;   // the same points on the swapped parametrisation
        }
    }

    GGeo *geo(const Ref &r) { auto it = geos.find(r.geo); return it == geos.end() ? nullptr : &it->second; }

    GCS::Point *point(const Ref &r)
    {
        GGeo *h = geo(r);
        if (!h || !r.isPoint()) return nullptr;
        switch (h->type) {
        case Geo::Line: return r.pos == Start ? &h->line.p1 : r.pos == End ? &h->line.p2 : nullptr;
        case Geo::Circle: return r.pos == Mid ? &h->circle.center : nullptr;
        case Geo::Arc: return r.pos == Start ? &h->arc.start : r.pos == End ? &h->arc.end : &h->arc.center;
        case Geo::Point: case Geo::Text: return &h->pt;
        case Geo::Ellipse: return r.pos == Mid ? &h->ellipse.center : nullptr;
        case Geo::ArcOfEllipse: return r.pos == Start ? &h->aoe.start : r.pos == End ? &h->aoe.end : r.pos == Mid ? &h->aoe.center : nullptr;
        case Geo::ArcOfHyperbola: return r.pos == Start ? &h->aoh.start : r.pos == End ? &h->aoh.end : r.pos == Mid ? &h->aoh.center : nullptr;
        case Geo::ArcOfParabola: return r.pos == Start ? &h->aop.start : r.pos == End ? &h->aop.end : r.pos == Mid ? &h->aop.vertex : nullptr;
        case Geo::BSpline:
            if (isPolePos(r.pos)) { size_t i = r.pos - kPoleBase; return i < h->bsp.poles.size() ? &h->bsp.poles[i] : nullptr; }
            if (h->bsp.periodic) return nullptr;
            return r.pos == Start ? &h->bsp.start : r.pos == End ? &h->bsp.end : nullptr;
        }
        return nullptr;
    }

    GGeo *edge(const Ref &r, int typeMask = 7)
    {
        GGeo *h = geo(r);
        return h && !r.isPoint() && h->type != Geo::Point && h->type != Geo::Text && (typeMask & (1 << h->type)) ? h : nullptr;
    }

    GCS::Circle &circ(GGeo *g) { return g->type == Geo::Arc ? static_cast<GCS::Circle &>(g->arc) : g->circle; }

    GCS::Curve *curve(GGeo *g)
    {
        if (!g) return nullptr;
        switch (g->type) {
        case Geo::Line: return &g->line;
        case Geo::Circle: return &g->circle;
        case Geo::Arc: return &g->arc;
        case Geo::Ellipse: return &g->ellipse;
        case Geo::ArcOfEllipse: return &g->aoe;
        case Geo::ArcOfHyperbola: return &g->aoh;
        case Geo::ArcOfParabola: return &g->aop;
        case Geo::BSpline: return &g->bsp;
        default: return nullptr;
        }
    }

    // Point on any curve. B-splines need the curve parameter of the point as an extra unknown.
    bool pointOn(GCS::Point &p, GGeo *g, int tag)
    {
        switch (g->type) {
        case Geo::Line: sys.addConstraintPointOnLine(p, g->line, tag); return true;
        case Geo::Circle: sys.addConstraintPointOnCircle(p, g->circle, tag); return true;
        case Geo::Arc: sys.addConstraintPointOnArc(p, g->arc, tag); return true;
        case Geo::Ellipse: sys.addConstraintPointOnEllipse(p, g->ellipse, tag); return true;
        case Geo::ArcOfEllipse: sys.addConstraintPointOnEllipse(p, g->aoe, tag); return true;
        case Geo::ArcOfHyperbola: sys.addConstraintPointOnHyperbolicArc(p, g->aoh, tag); return true;
        case Geo::ArcOfParabola: sys.addConstraintPointOnParabolicArc(p, g->aop, tag); return true;
        case Geo::BSpline: {
            // start from the closest parameter on the current curve
            Geo tmp; tmp.type = Geo::BSpline; tmp.degree = g->bsp.degree; tmp.periodic = g->bsp.periodic;
            for (auto &q : g->bsp.poles) tmp.poles << QPointF(*q.x, *q.y);
            for (double *w : g->bsp.weights) tmp.weights << *w;
            for (double *k : g->bsp.knots) tmp.knots << *k;
            for (int m : g->bsp.mult) tmp.mults << m;
            double *u = fixed(Curves::closestParam(tmp, QPointF(*p.x, *p.y)));
            unknowns.push_back(u);
            sys.addConstraintPointOnBSpline(p, g->bsp, u, tag);
            return true;
        }
        default: return false;
        }
    }

    // FreeCAD-style endpoint tangency / perpendicularity: the curves meet at a point and the angle
    // between them there is fixed (0/180° for tangent, ±90° for perpendicular, nearest to the
    // current shape). Avoids the rank-deficient "coincident + edge tangent" combination.
    bool addAtPoint(const Constraint &c, double base)
    {
        const Ref &a = c.refs[0], &b = c.refs[1];
        GCS::Curve *ca = curve(geo(a)), *cb = curve(geo(b));
        if (!ca || !cb || a.geo == b.geo) return false;
        GCS::Point *p = a.isPoint() ? point(a) : point(b);
        if (!p) return false;
        if (a.isPoint() && b.isPoint()) {
            GCS::Point *q = point(b);
            if (!q) return false;
            sys.addConstraintP2PCoincident(*p, *q, c.id);
        } else {
            const Ref &onto = a.isPoint() ? b : a;
            if (!pointOn(*p, geo(onto), c.id)) return false;
        }
        double now = sys.calculateAngleViaPoint(*ca, *cb, *p);
        double k = std::round((now - base) / M_PI);
        sys.addConstraintAngleViaPoint(*ca, *cb, *p, fixed(base + k * M_PI), c.id);
        return true;
    }

    // FreeCAD's TangentViaPoint / PerpendicularViaPoint: two curves and a point (kept on both by
    // separate point-on-object constraints); fixes the angle between the curves at the point.
    bool addViaPoint(const Constraint &c, double base)
    {
        const Ref &a = c.refs[0], &b = c.refs[1], &q = c.refs[2];
        if (a.isPoint() || b.isPoint() || !q.isPoint() || a.geo == b.geo) return false;
        GGeo *ga = geo(a), *gb = geo(b);
        if (!ga || !gb || ga->type == Geo::BSpline || gb->type == Geo::BSpline) return false;
        GCS::Curve *ca = curve(ga), *cb = curve(gb);
        GCS::Point *p = point(q);
        if (!ca || !cb || !p) return false;
        double now = sys.calculateAngleViaPoint(*ca, *cb, *p);
        double k = std::round((now - base) / M_PI);
        sys.addConstraintAngleViaPoint(*ca, *cb, *p, fixed(base + k * M_PI), c.id);
        return true;
    }

    // Returns false if the refs don't fit the constraint type.
    bool addConstraint(const Constraint &c)
    {
        const int tag = c.id;
        const auto &R = c.refs;
        const int n = R.size();
        constexpr int L = 1 << Geo::Line, C = 1 << Geo::Circle, A = 1 << Geo::Arc;
        auto P = [&](int i) { return i < n ? point(R[i]) : nullptr; };
        auto E = [&](int i, int mask = 7) { return i < n ? edge(R[i], mask) : nullptr; };

        switch (c.type) {
        case Constraint::Coincident:
            if (n == 2 && P(0) && P(1)) return sys.addConstraintP2PCoincident(*P(0), *P(1), tag), true;
            return false;
        case Constraint::PointOnObject:
            if (n != 2 || !P(0) || !E(1, ~0)) return false;
            return pointOn(*P(0), E(1, ~0), tag);
        case Constraint::InternalAlignment: {
            if (n != 2) return false;
            if (c.alignment == Constraint::BSplineKnotPoint) {
                GGeo *q = geo(R[0]);
                GGeo *bs = geo(R[1]);
                if (!q || q->type != Geo::Point || !bs || bs->type != Geo::BSpline) return false;
                if (c.alignIndex < 0 || size_t(c.alignIndex) >= bs->bsp.knots.size()) return false;
                // planegcs ties knot 0 of a periodic spline to its start/end points as well; ours are
                // not unknowns there, so use the plain pole combination (valid for periodic too).
                GCS::BSpline b = bs->bsp;
                b.periodic = false;
                if (bs->bsp.periodic && size_t(c.alignIndex) == b.knots.size() - 1) return false;   // = knot 0
                sys.addConstraintInternalAlignmentKnotPoint(b, q->pt, c.alignIndex, tag);
                return true;
            }
            if (c.alignment >= Constraint::HyperbolaMajor && c.alignment <= Constraint::HyperbolaFocus) {
                GGeo *hb = E(1, 1 << Geo::ArcOfHyperbola);
                if (!hb) return false;
                if (c.alignment == Constraint::HyperbolaFocus) {
                    GGeo *q = geo(R[0]);
                    if (!q || q->type != Geo::Point) return false;
                    sys.addConstraintInternalAlignmentHyperbolaFocus(hb->aoh, q->pt, tag);
                    return true;
                }
                GGeo *l = E(0, L);
                if (!l) return false;
                if (c.alignment == Constraint::HyperbolaMajor) sys.addConstraintInternalAlignmentHyperbolaMajorDiameter(hb->aoh, l->line.p1, l->line.p2, tag);
                else sys.addConstraintInternalAlignmentHyperbolaMinorDiameter(hb->aoh, l->line.p1, l->line.p2, tag);
                return true;
            }
            if (c.alignment == Constraint::ParabolaFocus || c.alignment == Constraint::ParabolaFocalAxis) {
                GGeo *pb = E(1, 1 << Geo::ArcOfParabola);
                if (!pb) return false;
                if (c.alignment == Constraint::ParabolaFocus) {
                    GGeo *q = geo(R[0]);
                    if (!q || q->type != Geo::Point) return false;
                    sys.addConstraintInternalAlignmentParabolaFocus(pb->aop, q->pt, tag);
                    return true;
                }
                GGeo *l = E(0, L);   // FreeCAD: the axis line runs from the vertex to the focus
                if (!l) return false;
                sys.addConstraintP2PCoincident(l->line.p1, pb->aop.vertex, tag);
                sys.addConstraintP2PCoincident(l->line.p2, pb->aop.focus1, tag);
                return true;
            }
            GGeo *e = E(1, (1 << Geo::Ellipse) | (1 << Geo::ArcOfEllipse));
            if (!e) return false;
            GCS::Ellipse &el = e->type == Geo::Ellipse ? e->ellipse : static_cast<GCS::Ellipse &>(e->aoe);
            switch (c.alignment) {
            case Constraint::EllipseMajorDiameter:
            case Constraint::EllipseMinorDiameter: {
                GGeo *l = E(0, L);
                if (!l) return false;
                if (c.alignment == Constraint::EllipseMajorDiameter) sys.addConstraintInternalAlignmentEllipseMajorDiameter(el, l->line.p1, l->line.p2, tag);
                else sys.addConstraintInternalAlignmentEllipseMinorDiameter(el, l->line.p1, l->line.p2, tag);
                return true;
            }
            case Constraint::EllipseFocus1:
            case Constraint::EllipseFocus2: {
                GGeo *q = geo(R[0]);
                if (!q || q->type != Geo::Point) return false;
                if (c.alignment == Constraint::EllipseFocus1) sys.addConstraintInternalAlignmentEllipseFocus1(el, q->pt, tag);
                else sys.addConstraintInternalAlignmentEllipseFocus2(el, q->pt, tag);
                return true;
            }
            default: return false;
            }
        }
        case Constraint::Horizontal:
        case Constraint::Vertical: {
            bool h = c.type == Constraint::Horizontal;
            if (n == 1 && E(0, L)) { h ? sys.addConstraintHorizontal(E(0)->line, tag) : sys.addConstraintVertical(E(0)->line, tag); return true; }
            if (n == 2 && P(0) && P(1)) { h ? sys.addConstraintHorizontal(*P(0), *P(1), tag) : sys.addConstraintVertical(*P(0), *P(1), tag); return true; }
            return false;
        }
        case Constraint::Parallel:
        case Constraint::Perpendicular:
            if (c.type == Constraint::Perpendicular && n == 3) return addViaPoint(c, M_PI / 2);
            if (c.type == Constraint::Perpendicular && n == 2 && (R[0].isPoint() || R[1].isPoint()))
                return addAtPoint(c, M_PI / 2);
            if (c.type == Constraint::Perpendicular && n == 2 && E(0) && E(1) && (!E(0, L) != !E(1, L))) {
                // a line perpendicular to a circle or arc: through its centre (FreeCAD
                // Sketch::addPerpendicularConstraint)
                GGeo *l = E(0, L) ? E(0) : E(1), *o = E(0, L) ? E(1) : E(0);
                if (o->type == Geo::Circle) { sys.addConstraintPointOnLine(o->circle.center, l->line, tag); return true; }
                if (o->type == Geo::Arc) { sys.addConstraintPointOnLine(o->arc.center, l->line, tag); return true; }
                return false;
            }
            if (n != 2 || !E(0, L) || !E(1, L)) return false;
            if (c.type == Constraint::Parallel) sys.addConstraintParallel(E(0)->line, E(1)->line, tag);
            else sys.addConstraintPerpendicular(E(0)->line, E(1)->line, tag);
            return true;
        case Constraint::Tangent: {
            if (n == 3) return addViaPoint(c, 0);
            if (n == 2 && (R[0].isPoint() || R[1].isPoint())) return addAtPoint(c, 0);
            if (n == 2 && E(0, ~0) && E(1, ~0)) {   // line - ellipse
                GGeo *a = E(0, ~0), *b = E(1, ~0);
                if (b->type == Geo::Line) std::swap(a, b);
                if (a->type == Geo::Line && b->type == Geo::Ellipse) { sys.addConstraintTangent(a->line, b->ellipse, tag); return true; }
                if (a->type == Geo::Line && b->type == Geo::ArcOfEllipse) { sys.addConstraintTangent(a->line, static_cast<GCS::Ellipse &>(b->aoe), tag); return true; }
            }
            constexpr int HY = 1 << Geo::ArcOfHyperbola, PA = 1 << Geo::ArcOfParabola;
            if (n == 2 && E(0, HY) && E(1, HY)) { sys.addConstraintEqualRadii(E(0, HY)->aoh, E(1, HY)->aoh, tag); return true; }
            if (n == 2 && E(0, PA) && E(1, PA)) { sys.addConstraintEqualFocus(E(0, PA)->aop, E(1, PA)->aop, tag); return true; }
            if (n != 2 || !E(0) || !E(1)) return false;
            GGeo *a = E(0), *b = E(1);
            if (b->type == Geo::Line || (a->type == Geo::Arc && b->type == Geo::Circle)) std::swap(a, b);
            if (a->type == Geo::Line && b->type == Geo::Line) return false;
            if (a->type == Geo::Line && b->type == Geo::Circle) sys.addConstraintTangent(a->line, b->circle, sideOf(c, a->line, b->circle.center), tag);
            else if (a->type == Geo::Line) sys.addConstraintTangent(a->line, b->arc, sideOf(c, a->line, b->arc.center), tag);
            else if (a->type == Geo::Circle && b->type == Geo::Circle) sys.addConstraintTangent(a->circle, b->circle, tag);
            else if (a->type == Geo::Circle) sys.addConstraintTangent(a->circle, b->arc, tag);
            else sys.addConstraintTangent(a->arc, b->arc, tag);
            return true;
        }
        case Constraint::Equal: {
            constexpr int EL = (1 << Geo::Ellipse) | (1 << Geo::ArcOfEllipse);
            if (n == 2 && E(0, EL) && E(1, EL)) {   // same major and minor radii
                auto ell = [](GGeo *g) -> GCS::Ellipse & { return g->type == Geo::Ellipse ? g->ellipse : static_cast<GCS::Ellipse &>(g->aoe); };
                sys.addConstraintEqualRadii(ell(E(0, EL)), ell(E(1, EL)), tag);
                return true;
            }
            if (n != 2 || !E(0) || !E(1)) return false;
            GGeo *a = E(0), *b = E(1);
            if ((a->type == Geo::Line) != (b->type == Geo::Line)) return false;
            if (a->type == Geo::Line) { sys.addConstraintEqualLength(a->line, b->line, tag); return true; }
            if (a->type == Geo::Arc && b->type == Geo::Circle) std::swap(a, b);
            if (a->type == Geo::Circle && b->type == Geo::Circle) sys.addConstraintEqualRadius(a->circle, b->circle, tag);
            else if (a->type == Geo::Circle) sys.addConstraintEqualRadius(a->circle, b->arc, tag);
            else sys.addConstraintEqualRadius(a->arc, b->arc, tag);
            return true;
        }
        case Constraint::Symmetric:
            if (n != 3 || !P(0) || !P(1)) return false;
            if (P(2)) { sys.addConstraintP2PSymmetric(*P(0), *P(1), *P(2), tag); return true; }
            if (E(2, L)) { sys.addConstraintP2PSymmetric(*P(0), *P(1), E(2)->line, tag); return true; }
            return false;
        case Constraint::RigidGroup:   // the handle is solved as usual; the members follow it afterwards
            return n >= 3 && E(0, L) && std::all_of(R.begin() + 1, R.end(), [&](const Ref &r) { return geo(r) && !r.isPoint(); });
        case Constraint::Block:   // handled when the geometry is added (parameters fixed)
            return n >= 1 && std::all_of(R.begin(), R.end(), [&](const Ref &r) { return geo(r) && !isAxis(r.geo); });
        case Constraint::Lock:
            if (n != 1 || !P(0)) return false;
            sys.addConstraintEqual(P(0)->x, fixed(c.value), tag);
            sys.addConstraintEqual(P(0)->y, fixed(c.value2), tag);
            return true;
        default:
            break;
        }

        // Dimensional constraints. Reference (non-driving) ones are measured, not solved.
        if (!c.driving) return true;
        double *v = fixed(c.value);
        switch (c.type) {
        case Constraint::Distance:
            if (n == 1 && E(0, L)) { sys.addConstraintP2PDistance(E(0)->line.p1, E(0)->line.p2, v, tag); return true; }
            if (n == 1 && E(0, A)) { sys.addConstraintArcLength(E(0)->arc, v, tag); return true; }   // FreeCAD: arc length
            if (n == 2 && P(0) && P(1)) { sys.addConstraintP2PDistance(*P(0), *P(1), v, tag); return true; }
            if (n == 2 && P(0) && E(1, L)) { sys.addConstraintP2LDistance(*P(0), E(1)->line, v, sideOf(c, E(1)->line, *P(0)), tag); return true; }
            // FreeCAD Sketch::addDistanceConstraint: point to circle, circle to line, circle to circle
            if (n == 2 && P(0) && E(1, C | A)) { sys.addConstraintP2CDistance(*P(0), circ(E(1)), v, tag); return true; }
            if (n == 2 && E(0, C | A) && E(1, L)) {
                GCS::Circle &k = circ(E(0));
                GCS::Line &l = E(1)->line;
                bool ccw = c.orientation & Constraint::CounterClockwise, internal = c.orientation & Constraint::Internal;
                if (!Sketch::hasOrientation(c)) {   // no recorded side: where it is now
                    const double dx = *l.p2.x - *l.p1.x, dy = *l.p2.y - *l.p1.y, len = std::hypot(dx, dy);
                    const double sd = len < 1e-7 ? 0.0 : (dx * (*k.center.y - *l.p1.y) - dy * (*k.center.x - *l.p1.x)) / len;
                    ccw = sd > 0.0;
                    internal = std::abs(sd) < *k.rad;
                }
                sys.addConstraintC2LDistance(k, l, v, ccw, internal, tag);
                return true;
            }
            if (n == 2 && E(0, C | A) && E(1, C | A)) {
                std::optional<bool> c1Bigger;
                if (c.orientation & Constraint::Internal) c1Bigger = false;        // first inside second
                else if (c.orientation & Constraint::External) c1Bigger = true;    // second inside first
                sys.addConstraintC2CDistance(circ(E(0)), circ(E(1)), v, c1Bigger, tag);
                return true;
            }
            return false;
        case Constraint::DistanceX:
        case Constraint::DistanceY: {
            bool x = c.type == Constraint::DistanceX;
            auto comp = [x](GCS::Point &p) { return x ? p.x : p.y; };
            if (n == 1 && E(0, L)) { sys.addConstraintDifference(comp(E(0)->line.p1), comp(E(0)->line.p2), v, tag); return true; }
            if (n == 1 && P(0)) { sys.addConstraintDifference(fixed(0), comp(*P(0)), v, tag); return true; }
            if (n == 2 && P(0) && P(1)) { sys.addConstraintDifference(comp(*P(0)), comp(*P(1)), v, tag); return true; }
            return false;
        }
        case Constraint::Radius:
        case Constraint::Diameter: {
            GGeo *g = E(0, C | A);
            if (n != 1 || !g) return false;
            bool rad = c.type == Constraint::Radius;
            if (g->type == Geo::Circle) rad ? sys.addConstraintCircleRadius(g->circle, v, tag) : sys.addConstraintCircleDiameter(g->circle, v, tag);
            else rad ? sys.addConstraintArcRadius(g->arc, v, tag) : sys.addConstraintArcDiameter(g->arc, v, tag);
            return true;
        }
        case Constraint::Angle:
            if (n == 1 && E(0, L)) { sys.addConstraintP2PAngle(E(0)->line.p1, E(0)->line.p2, v, tag); return true; }
            if (n == 1 && geo(R[0]) && geo(R[0])->type == Geo::Arc && !R[0].isPoint()) {   // an arc's sweep (as FreeCAD)
                GCS::Arc &a = geo(R[0])->arc;
                sys.addConstraintL2LAngle(a.center, a.start, a.center, a.end, v, tag);
                return true;
            }
            if (n == 2 && geo(R[0]) && geo(R[1]) && geo(R[0])->type == Geo::Line && geo(R[1])->type == Geo::Line) {
                // Direction per ref: End reverses the line, so the angle is measured from the shared corner.
                auto ends = [&](const Ref &r) -> std::pair<GCS::Point *, GCS::Point *> {
                    GCS::Line &l = geo(r)->line;
                    return r.pos == End ? std::make_pair(&l.p2, &l.p1) : std::make_pair(&l.p1, &l.p2);
                };
                auto [a1, a2] = ends(R[0]);
                auto [b1, b2] = ends(R[1]);
                sys.addConstraintL2LAngle(*a1, *a2, *b1, *b2, v, tag);
                return true;
            }
            return false;
        default:
            return false;
        }
    }

    // m34b: does the written-back geometry hold what the solver found? An arc's ends as written
    // back must be the solver's end points (writeBack once dropped a negative radius's sign, which
    // put the arc on the other side of its centre: the user's corrupted snowman, whose hat brim
    // and then the whole sketch were pulled after it); an ellipse / hyperbola with a negative
    // minor radius would swap its helper axis ends. Anything that doesn't come back exactly is
    // refused like a failed solve.
    bool roundTrips(const Sketch &s, bool dragging)
    {
        auto P = [](const GCS::Point &p) { return QPointF(*p.x, *p.y); };
        auto same = [](QPointF a, QPointF b) {
            const double scale = std::max({1.0, std::abs(a.x()), std::abs(a.y())});
            return QLineF(a, b).length() <= 1e-6 * scale;
        };
        for (const Geo &g : s.geometry) {
            auto it = geos.find(g.id);
            if (it == geos.end()) continue;
            GGeo &h = it->second;
            switch (g.type) {
            case Geo::Circle: if (*h.circle.rad == 0 || (dragging && *h.circle.rad < 0)) return false; break;
            case Geo::Arc:
                // while dragging, as FreeCAD (its arc can't take a negative radius, so the move
                // fails): the arc would turn inside out
                if (*h.arc.rad == 0 || (dragging && *h.arc.rad < 0)) return false;
                if (!same(g.point(Start), P(h.arc.start)) || !same(g.point(End), P(h.arc.end))) return false;
                break;
            case Geo::Ellipse: if (*h.ellipse.radmin <= 0) return false; break;
            case Geo::ArcOfEllipse:
                if (*h.aoe.radmin <= 0) return false;
                if (!same(g.point(Start), P(h.aoe.start)) || !same(g.point(End), P(h.aoe.end))) return false;
                break;
            case Geo::ArcOfHyperbola:
                if (*h.aoh.radmin <= 0) return false;
                if (!same(g.point(Start), P(h.aoh.start)) || !same(g.point(End), P(h.aoh.end))) return false;
                break;
            case Geo::ArcOfParabola:
                if (!same(g.point(Start), P(h.aop.start)) || !same(g.point(End), P(h.aop.end))) return false;
                break;
            default: break;
            }
        }
        return true;
    }

    void writeBack(Sketch &s)
    {
        for (Geo &g : s.geometry) {
            GGeo &h = geos[g.id];
            auto P = [](const GCS::Point &p) { return QPointF(*p.x, *p.y); };
            switch (g.type) {
            case Geo::Point: g.p1 = P(h.pt); break;
            case Geo::Line: g.p1 = P(h.line.p1); g.p2 = P(h.line.p2); break;
            case Geo::Circle: g.center = P(h.circle.center); g.r = std::abs(*h.circle.rad); break;
            case Geo::Text: g.p1 = P(h.pt); break;
            case Geo::BSpline:
                for (int i = 0; i < g.poles.size() && i < int(h.bsp.poles.size()); ++i) g.poles[i] = P(h.bsp.poles[i]);
                break;
            case Geo::Ellipse:
            case Geo::ArcOfEllipse: {
                GCS::Ellipse &e = g.type == Geo::Ellipse ? h.ellipse : static_cast<GCS::Ellipse &>(h.aoe);
                g.center = P(e.center);
                QPointF f = P(e.focus1) - g.center;
                const double c = std::hypot(f.x(), f.y());
                g.r2 = std::abs(*e.radmin);
                g.r = std::sqrt(c * c + g.r2 * g.r2);
                g.rot = c > 1e-12 ? std::atan2(f.y(), f.x()) : h.rot;
                if (g.type == Geo::ArcOfEllipse) {
                    double a0 = *h.aoe.startAngle, a1 = *h.aoe.endAngle;
                    double k = std::floor((a0 + M_PI) / (2 * M_PI));
                    a0 -= k * 2 * M_PI; a1 -= k * 2 * M_PI;
                    while (a1 <= a0) a1 += 2 * M_PI;
                    while (a1 > a0 + 2 * M_PI) a1 -= 2 * M_PI;
                    g.a0 = a0; g.a1 = a1;
                }
                break;
            }
            case Geo::ArcOfHyperbola: {
                g.center = P(h.aoh.center);
                const QPointF f = P(h.aoh.focus1) - g.center;
                const double c = std::hypot(f.x(), f.y());
                g.r2 = std::abs(*h.aoh.radmin);
                g.r = std::sqrt(std::max(0.0, c * c - g.r2 * g.r2));
                if (c > 1e-12) g.rot = std::atan2(f.y(), f.x());
                g.a0 = *h.aoh.startAngle; g.a1 = *h.aoh.endAngle;
                break;
            }
            case Geo::ArcOfParabola: {
                g.center = P(h.aop.vertex);
                const QPointF f = P(h.aop.focus1) - g.center;
                g.r = std::hypot(f.x(), f.y());
                if (g.r > 1e-12) g.rot = std::atan2(f.y(), f.x());
                g.a0 = *h.aop.startAngle; g.a1 = *h.aop.endAngle;
                break;
            }
            case Geo::Arc: {
                g.center = P(h.arc.center);
                g.r = std::abs(*h.arc.rad);
                double a0 = *h.arc.startAngle, a1 = *h.arc.endAngle;
                // m34b: a negative radius is the same arc with both angles turned half a turn
                // (planegcs: point = centre + rad (cos a, sin a)); before, only the sign was dropped
                // and the arc flipped to the other side of its centre
                if (*h.arc.rad < 0) { a0 += M_PI; a1 += M_PI; }
                // Normalise: a0 in [-pi, pi), a1 in (a0, a0 + 2pi]
                double k = std::floor((a0 + M_PI) / (2 * M_PI));
                a0 -= k * 2 * M_PI; a1 -= k * 2 * M_PI;
                while (a1 <= a0) a1 += 2 * M_PI;
                while (a1 > a0 + 2 * M_PI) a1 -= 2 * M_PI;
                g.a0 = a0; g.a1 = a1;
                break;
            }
            }
        }
    }
};

} // namespace

static SolveResult solveComponent(Sketch &sketch, const QVector<DragTarget> &drag, bool skipDiagnosis)
{
    SolveResult res;
    static const bool timing = qEnvironmentVariableIsSet("CV_SOLVE_TIMING");
    QElapsedTimer tm0; tm0.start();
    sketch.evaluateExpressions(&res.exprErrors, &res.paramErrors);   // formulas first: they set driving values
    for (int id : res.exprErrors.keys()) res.invalid.insert(id);
    if (timing) std::fprintf(stderr, "  formulas: %.1f ms\n", tm0.nsecsElapsed() / 1e6);
    Builder b;
    for (const Constraint &c : sketch.constraints)
        if (c.type == Constraint::Block && c.active) for (const Ref &r : c.refs) b.blocked.insert(r.geo);
    for (const Geo &g : sketch.geometry) if (g.type == Geo::Text && g.textHandle) b.blocked.insert(g.id);   // placed from its handle
    // FreeCAD 26.3 groups: the members are not solved (they follow the handle afterwards), and
    // constraints on them are left out (Sketch::setUpSketch: "unenforceable")
    QSet<int> grouped;
    for (const Constraint &c : sketch.constraints)
        if (c.type == Constraint::RigidGroup) for (int i = 1; i < c.refs.size(); ++i) grouped.insert(c.refs[i].geo);
    for (int id : std::as_const(grouped)) b.blocked.insert(id);
    auto onGrouped = [&](const Constraint &c) {
        return c.type != Constraint::RigidGroup && std::any_of(c.refs.begin(), c.refs.end(), [&](const Ref &r) { return grouped.contains(r.geo); });
    };
    // Groups with edit off: fixed, their constraints left out. In their own pass, the other way round.
    const bool pass = sketch.solvePass == 1;
    for (const Geo &g : sketch.geometry) if (sketch.isFrozen(g.id) != pass) b.blocked.insert(g.id);
    auto inPass = [&](const Constraint &c) {
        if (!pass) return !sketch.constraintFrozen(c);
        return sketch.constraintFrozen(c) && std::any_of(c.refs.begin(), c.refs.end(), [&](const Ref &r) { return sketch.isFrozen(r.geo); });
    };
    b.addAxes();
    for (const Geo &g : sketch.geometry) b.addGeo(g);
    for (const Constraint &c : sketch.constraints)   // switched-off constraints are left out
        if (c.active && inPass(c) && !onGrouped(c) && !b.addConstraint(c)) res.invalid.insert(c.id);

    // 1. Diagnose (hard constraints only). Skipped while dragging a shape known to be clean (the
    // diagnosis is the same every mouse move, and costs most of the time on big shapes).
    const bool quick = skipDiagnosis || (!drag.isEmpty() && Solver::dragTrustClean);
    if (timing) std::fprintf(stderr, "  built: %.1f ms\n", tm0.nsecsElapsed() / 1e6);
    QElapsedTimer tm; tm.start();
    if (quick) res.dof = -1;   // not known
    if (!quick) {
    b.sys.declareUnknowns(b.unknowns);
    b.sys.initSolution();   // runs the diagnosis (once)
    if (timing) std::fprintf(stderr, "  diagnosis: %d unknowns, %.1f ms\n", int(b.unknowns.size()), tm.nsecsElapsed() / 1e6);
    res.dof = b.sys.dofsNumber();
    GCS::VEC_I tags;
    b.sys.getConflicting(tags);
    for (int t : tags) if (t > 0) res.conflicting.insert(t);
    b.sys.getRedundant(tags);
    for (int t : tags) if (t > 0) res.redundant.insert(t);

    // Which elements can still move? (FreeCAD colours the rest light green.)
    GCS::VEC_pD dependent;
    b.sys.getDependentParams(dependent);
    if (dependent.empty() && res.dof > 0)   // no constraints at all: planegcs reports nothing, but all is free
        for (const auto &[p, owner] : b.owner) dependent.push_back(p);
    {   // planegcs lists a parameter once per group it is in: once each is enough
        std::sort(dependent.begin(), dependent.end());
        dependent.erase(std::unique(dependent.begin(), dependent.end()), dependent.end());
    }
    QHash<const double *, int> unknownIndex;
    unknownIndex.reserve(b.unknowns.size());
    for (int k = 0; k < int(b.unknowns.size()); ++k) unknownIndex.insert(b.unknowns[k], k);
    for (double *p : dependent) {
        if (auto u = unknownIndex.find(p); u != unknownIndex.end()) res.dependentParams << u.value();
        auto it = b.owner.find(p);
        if (it == b.owner.end()) continue;
        res.freeGeos.insert(it->second.geo);
        if (it->second.pos != Edge) res.freePoints.insert(SolveResult::pointKey(it->second));
    }

    }

    // 2. Add low-priority drag targets, then solve.
    int dragStatus = -1;
    if (!drag.isEmpty()) {
        // FreeCAD (Sketch::initMove): dragging an arc end point or a circle/arc edge also holds the
        // centre where it is, with a weak (0.01) weight, so the curve prefers to keep its centre.
        QSet<int> holdCentre;
        for (const DragTarget &d : drag) {
            const GGeo *g = b.geo(d.ref);
            if (!g) continue;
            const bool arcLike = g->type == Geo::Arc || g->type == Geo::ArcOfEllipse || g->type == Geo::ArcOfHyperbola || g->type == Geo::ArcOfParabola;
            const bool closed = g->type == Geo::Circle || g->type == Geo::Ellipse;
            if (arcLike ? (d.ref.pos == Start || d.ref.pos == End || d.ref.pos == Edge) : closed && !d.ref.isPoint())
                holdCentre.insert(d.ref.geo);
        }
        for (int id : std::as_const(holdCentre)) {
            GGeo *g = b.geo(Ref{id, Mid});
            GCS::Point &c = g->type == Geo::Arc ? g->arc.center : g->type == Geo::Circle ? g->circle.center
                          : g->type == Geo::Ellipse ? g->ellipse.center : g->type == Geo::ArcOfHyperbola ? g->aoh.center
                          : g->type == Geo::ArcOfParabola ? g->aop.vertex : g->aoe.center;
            QPointF at(*c.x, *c.y);   // where the centre is, or where an explicit centre target puts it
            for (const DragTarget &d : drag) if (d.ref.geo == id && d.ref.pos == Mid) at = d.pos;
            GCS::Point hold;
            hold.x = b.fixed(at.x());
            hold.y = b.fixed(at.y());
            int i = b.sys.addConstraintP2PCoincident(hold, c, kDragTag);
            b.sys.rescaleConstraint(i - 1, 0.01);
            b.sys.rescaleConstraint(i, 0.01);
        }
        auto addTargets = [&](int tag) {
            for (const DragTarget &d : drag) {
                if (d.ref.pos == Mid && holdCentre.contains(d.ref.geo)) continue;   // held weakly above
                GCS::Point target;
                target.x = b.fixed(d.pos.x());
                target.y = b.fixed(d.pos.y());
                if (!d.ref.isPoint()) {   // drag a circle/arc edge: the curve passes through the cursor (resize)
                    GGeo *g = b.geo(d.ref);
                    if (g && g->type == Geo::Circle) b.sys.addConstraintPointOnCircle(target, g->circle, tag);
                    else if (g && g->type == Geo::Arc) b.sys.addConstraintPointOnArc(target, g->arc, tag);
                    else if (g && g->type == Geo::Ellipse) b.sys.addConstraintPointOnEllipse(target, g->ellipse, tag);
                    else if (g && g->type == Geo::ArcOfEllipse) b.sys.addConstraintPointOnEllipse(target, g->aoe, tag);
                    continue;
                }
                GCS::Point *p = b.point(d.ref);
                if (p) b.sys.addConstraintP2PCoincident(*p, target, tag);
            }
            b.sys.declareUnknowns(b.unknowns);
            b.sys.initSolution();
        };
        // Fast path for big shapes: the cursor targets as ordinary constraints, one DogLeg solve
        // (least-norm steps: the shape moves as little as it can). FreeCAD's way (low-priority
        // targets, solved by SQP with dense full-pivot QR) takes seconds per mouse move on a few
        // hundred elements. If the cursor can't be reached exactly, fall back to FreeCAD's way.
        bool fastDone = false;
        if (Solver::fastDrag && holdCentre.isEmpty() && int(b.unknowns.size()) >= Solver::fastDragMinUnknowns) {
            b.sys.skipDiagnosis = quick;
            addTargets(kFastDragTag);
            b.sys.skipDiagnosis = false;
            const GCS::DogLegGaussStep was = b.sys.dogLegGaussStep;
            b.sys.dogLegGaussStep = GCS::LeastNormSparseLdlt;
            const int fs = int(b.sys.solve());
            if (timing) std::fprintf(stderr, "  fast path status %d: %.1f ms\n", fs, tm.nsecsElapsed() / 1e6);
            if (fs == int(GCS::SolveStatus::Success)) {
                // m34b: the sketch's own constraints must all hold. Over-constrained by the targets
                // (a fully constrained shape grabbed), the solver may leave some of them out and
                // still report success: the shape then followed the cursor and broke (the user's
                // snowman: the buttons' construction line), snapping back only on release.
                std::vector<double> before(b.unknowns.size());
                for (size_t k = 0; k < b.unknowns.size(); ++k) before[k] = *b.unknowns[k];
                b.sys.applySolution();
                if (b.sys.maxErrorExceptTag(kFastDragTag) <= 1e-6) fastDone = true;
                else for (size_t k = 0; k < b.unknowns.size(); ++k) *b.unknowns[k] = before[k];
            }
            if (!fastDone) {
                b.sys.clearByTag(kFastDragTag);
                if (timing) std::fprintf(stderr, "  fast path refused: back to FreeCAD's drag\n");
            }
            b.sys.dogLegGaussStep = was;
        }
        if (fastDone) { dragStatus = int(GCS::SolveStatus::Success); }
        else { b.sys.skipDiagnosis = quick; addTargets(kDragTag); b.sys.skipDiagnosis = false; }
    }
    // Big systems: least-norm steps with a sparse factorisation (FreeCAD's dense full-pivot LU
    // grows with the cube of the size; the result differs only where the shape is still free).
    const bool bigSystem = int(b.unknowns.size()) >= Solver::sparseSolveMinUnknowns;
    if (bigSystem) b.sys.dogLegGaussStep = GCS::LeastNormSparseLdlt;
    if (timing) std::fprintf(stderr, "  before solve: %.1f ms\n", tm.nsecsElapsed() / 1e6);
    int status = dragStatus >= 0 ? dragStatus : int(b.sys.solve());
    if (status != int(GCS::SolveStatus::Success) && drag.isEmpty()) {
        // FreeCAD (Sketch::internalSolve) falls back to the other algorithms when DogLeg fails,
        // and finally to SQP with every parameter softly held at its current value.
        status = int(b.sys.solve(GCS::LevenbergMarquardt));
        if (status != int(GCS::SolveStatus::Success)) status = int(b.sys.solve(GCS::BFGS));
        if (status != int(GCS::SolveStatus::Success)) {
            for (double *p : b.unknowns) b.sys.addConstraintEqual(p, b.fixed(*p), GCS::DefaultTemporaryConstraint);
            b.sys.declareUnknowns(b.unknowns);
            b.sys.initSolution();
            status = int(b.sys.solve());
            if (status == int(GCS::SolveStatus::Success)) b.sys.applySolution();
            b.sys.clearByTag(GCS::DefaultTemporaryConstraint);
            if (status == int(GCS::SolveStatus::Success)) {   // re-set the plain system so writeBack sees the solution
                b.sys.declareUnknowns(b.unknowns);
                b.sys.initSolution();
                status = int(b.sys.solve());
            }
        }
    }
    if (timing) std::fprintf(stderr, "  after solve: %.1f ms\n", tm.nsecsElapsed() / 1e6);
    if (timing) std::fprintf(stderr, "  solved (status %d, drag %d): %.1f ms total\n", status, int(!drag.isEmpty()), tm.nsecsElapsed() / 1e6);
    res.status = status;
    // Only a fully satisfied solution is applied (FreeCAD does the same). "Converged" means the
    // solver got stuck near a solution with constraints still violated: shapes would break.
    res.ok = status == int(GCS::SolveStatus::Success);
    if (res.ok) {
        b.sys.applySolution();
        if (drag.isEmpty()) {
            Sketch trial = sketch;
            b.writeBack(trial);
            if (saneGeometry(trial) && b.roundTrips(trial, false)) sketch = std::move(trial);
            else res.ok = false;   // numbers the canvas can't draw, or curves it can't hold: keep the last good shape
        } else {
            // While dragging, also refuse sudden flips: a line reversing direction or an arc
            // swinging by more than 90 degrees in one step. The shape then stays as it was.
            Sketch trial = sketch;
            b.writeBack(trial);
            bool flip = false;
            for (int i = 0; i < sketch.geometry.size() && !flip; ++i) {
                const Geo &o = sketch.geometry[i], &n = trial.geometry[i];
                constexpr double kMin = 1e-3;   // mm: don't let a drag collapse an element to nothing
                if (o.type == Geo::Line) {
                    QPointF d0 = o.p2 - o.p1, d1 = n.p2 - n.p1;
                    double l0 = std::hypot(d0.x(), d0.y()), l1 = std::hypot(d1.x(), d1.y());
                    if (l0 > 1e-6 && l1 > 1e-6 && (d0.x() * d1.x() + d0.y() * d1.y()) < 0) flip = true;
                    if (l0 >= kMin && l1 < kMin) flip = true;
                } else if (o.type == Geo::Arc || o.type == Geo::Circle) {
                    if (o.type == Geo::Arc) {
                        if (std::abs((n.a1 - n.a0) - (o.a1 - o.a0)) > M_PI / 2) flip = true;      // sweep jumps
                        double turn = std::remainder((n.a0 + n.a1) / 2 - (o.a0 + o.a1) / 2, 2 * M_PI);
                        if (std::abs(turn) > M_PI / 2) flip = true;                               // arc turns inside out
                    }
                    if (o.r >= kMin && n.r < kMin) flip = true;
                } else if (o.type == Geo::Ellipse || o.type == Geo::ArcOfEllipse) {
                    if (o.r2 >= kMin && n.r2 < kMin) flip = true;   // collapsing to a line
                    if (o.type == Geo::ArcOfEllipse && std::abs((n.a1 - n.a0) - (o.a1 - o.a0)) > M_PI / 2) flip = true;
                }
            }
            if (flip || !saneGeometry(trial) || !b.roundTrips(trial, true)) res.ok = false;
            else sketch = trial;
        }
    }
    if (timing) std::fprintf(stderr, "  written back: %.1f ms\n", tm0.nsecsElapsed() / 1e6);
    sketch.updateReferenceValues();
    if (timing) std::fprintf(stderr, "  done: %.1f ms\n", tm0.nsecsElapsed() / 1e6);
    return res;
}

// Elements that share no constraint are independent systems. Each is diagnosed and solved on its
// own: the solver's QR work grows much faster than linearly, so a sketch of 40 separate shapes is
// far cheaper this way than as one big system. While dragging, only the shapes being dragged are
// solved (the view does a full solve on release).
static SolveResult solveAll(Sketch &sketch, const QVector<DragTarget> &drag, bool skipDiagnosis);

// Groups with edit off work like other sketches. First the editable part is solved, with them
// held fixed and without their constraints; its result is the one reported. Then (not while
// dragging) they follow on their own, with the editable part held fixed, as FreeCAD recomputes
// the other sketch; problems there show when they are edited again.
static SolveResult solveTexts(Sketch &sketch, const QVector<DragTarget> &drag, bool skipDiagnosis);

SolveResult Solver::solve(Sketch &sketch, const QVector<DragTarget> &drag, bool skipDiagnosis)
{
    // texts follow their handle lines (FreeCAD 26.3): solve without them, then place them;
    // group members move as their handle line did
    const QHash<int, QLineF> handles = Tools::rigidHandles(sketch);
    SolveResult res = solveTexts(sketch, drag, skipDiagnosis);
    if (!handles.isEmpty()) Tools::followRigidHandles(sketch, handles);
    sketch.updateTexts();
    return res;
}

static SolveResult solveTexts(Sketch &sketch, const QVector<DragTarget> &drag, bool skipDiagnosis)
{
    if (!sketch.hasFrozen() || sketch.solvePass) return solveAll(sketch, drag, skipDiagnosis);
    auto follow = [&] {
        Sketch sub = sketch;
        sub.solvePass = 1;
        if (solveAll(sub, {}, skipDiagnosis).ok)
            for (int i = 0; i < sketch.geometry.size(); ++i)
                if (sketch.isFrozen(sketch.geometry[i].id)) sketch.geometry[i] = sub.geometry[i];
    };
    if (drag.isEmpty()) follow();   // their own constraints first (parameters may have changed)
    SolveResult res = solveAll(sketch, drag, skipDiagnosis);
    // Then again if they use editable elements that may just have moved.
    if (drag.isEmpty() && std::any_of(sketch.constraints.begin(), sketch.constraints.end(), [&](const Constraint &c) {
            return c.active && sketch.constraintFrozen(c) && std::any_of(c.refs.begin(), c.refs.end(), [&](const Ref &r) { return !isAxis(r.geo) && !sketch.isFrozen(r.geo); }); }))
        follow();
    return res;
}

static SolveResult solveAll(Sketch &sketch, const QVector<DragTarget> &drag, bool skipDiagnosis)
{
    // Union-find over geometry ids, joined by constraints.
    QHash<int, int> parent;
    std::function<int(int)> root = [&](int g) {
        int p = parent.value(g, g);
        if (p == g) return g;
        int r = root(p);
        parent[g] = r;
        return r;
    };
    for (const Geo &g : sketch.geometry) parent[g.id] = g.id;
    for (const Constraint &c : sketch.constraints) {
        if (!c.active) continue;
        int first = 0;
        for (const Ref &r : c.refs) {
            if (!parent.contains(r.geo)) continue;   // axes / missing
            if (!first) first = r.geo;
            else { int a = root(first), b = root(r.geo); if (a != b) parent[a] = b; }
        }
    }
    QHash<int, int> compOf;          // root -> component index
    QVector<QVector<int>> comps;     // geometry ids
    for (const Geo &g : sketch.geometry) {
        int r = root(g.id);
        if (!compOf.contains(r)) { compOf[r] = comps.size(); comps.push_back({}); }
        comps[compOf[r]] << g.id;
    }
    QSet<int> wanted;                // components to solve (not those entirely in groups with edit off)
    for (int i = 0; i < comps.size(); ++i)
        if (std::any_of(comps[i].begin(), comps[i].end(), [&](int id) { return sketch.isFrozen(id) == (sketch.solvePass == 1); })) wanted << i;
    if (!drag.isEmpty()) {
        wanted.clear();
        for (const DragTarget &d : drag) if (parent.contains(d.ref.geo)) wanted << compOf[root(d.ref.geo)];
    }
    if (!Solver::splitComponents || (comps.size() <= 1 && (drag.isEmpty() || wanted.size() == comps.size())))
        return solveComponent(sketch, drag, skipDiagnosis);   // one system: solve as is

    SolveResult res;
    sketch.evaluateExpressions(&res.exprErrors, &res.paramErrors);   // formulas may cross components
    for (int id : res.exprErrors.keys()) res.invalid.insert(id);
    res.ok = true;
    res.status = 0;
    // Each component as its own small sketch (built in one pass over the elements and constraints).
    const QVector<int> order(wanted.begin(), wanted.end());
    QHash<int, int> slot;            // component index -> position in order
    for (int k = 0; k < order.size(); ++k) slot[order[k]] = k;
    QVector<Sketch> solved(order.size());
    QVector<QVector<DragTarget>> drags(order.size());
    {
        Sketch shell = sketch;   // everything but the lists (groups, flags...)
        shell.geometry.clear(); shell.constraints.clear(); shell.parameters.clear();
        for (Sketch &sub : solved) sub = shell;
    }
    QHash<int, int> geoSlot;         // geometry id -> position in order (wanted components only)
    for (const Geo &g : sketch.geometry) {
        auto it = slot.find(compOf[root(g.id)]);
        if (it == slot.end()) continue;
        geoSlot[g.id] = it.value();
        solved[it.value()].geometry << g;
    }
    for (const Constraint &c : sketch.constraints) {
        int k = -1;
        for (const Ref &r : c.refs) if (auto it = geoSlot.find(r.geo); it != geoSlot.end()) { k = it.value(); break; }
        if (k < 0) continue;
        solved[k].constraints << c;
        solved[k].constraints.last().expression.clear();   // values were set above
    }
    for (const DragTarget &t : drag) if (auto it = geoSlot.find(t.ref.geo); it != geoSlot.end()) drags[it.value()] << t;
    // Independent systems: solved side by side on the machine's cores.
    QVector<SolveResult> results(order.size());
    {
        std::atomic<int> next{0};
        auto work = [&] { for (int k; (k = next++) < order.size();) results[k] = solveComponent(solved[k], drags[k], skipDiagnosis); };
        const int threads = std::min<int>(order.size(), std::max(1u, std::thread::hardware_concurrency()));
        std::vector<std::thread> pool;
        for (int t = 1; t < threads; ++t) pool.emplace_back(work);
        work();
        for (std::thread &t : pool) t.join();
    }
    for (const SolveResult &r : std::as_const(results)) {
        res.ok = res.ok && r.ok;
        if (r.status != 0 && res.status == 0) res.status = r.status;
        res.dof = res.dof < 0 || r.dof < 0 ? -1 : res.dof + r.dof;
        res.conflicting.unite(r.conflicting);
        res.redundant.unite(r.redundant);
        res.invalid.unite(r.invalid);
        res.freeGeos.unite(r.freeGeos);
        res.freePoints.unite(r.freePoints);
    }
    if (res.ok) {   // all or nothing, as with one system
        QHash<int, const Geo *> byId;
        for (const Sketch &sub : std::as_const(solved)) for (const Geo &g : sub.geometry) byId[g.id] = &g;
        for (Geo &g : sketch.geometry) if (const Geo *n = byId.value(g.id)) g = *n;
    }
    sketch.updateReferenceValues();
    return res;
}
