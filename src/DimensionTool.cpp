// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
// SPDX-FileCopyrightText: FreeCAD contributors (portions ported from FreeCAD's Sketcher)
#include "DimensionTool.h"
#include "Solver.h"
#include "SketchTools.h"

#include <QHash>
#include <QLineF>
#include <cmath>
#include <functional>
#include <limits>

namespace Dimension {

namespace {

struct Option {
    QString name;
    std::function<bool(Proposal &)> make;   // false: not possible now (skipped when cycling)
};

Constraint make(Constraint::Type t, QVector<Ref> refs)
{
    Constraint c;
    c.type = t;
    c.refs = std::move(refs);
    return c;
}

bool isCirc(const Geo *g) { return g && (g->type == Geo::Circle || g->type == Geo::Arc); }
bool isEllipseLike(const Geo *g)
{
    return g && (g->type == Geo::Ellipse || g->type == Geo::ArcOfEllipse || g->type == Geo::ArcOfHyperbola || g->type == Geo::ArcOfParabola);
}

// FreeCAD isPointOrSegmentFixed: the origin / axes, or geometry with a Block constraint.
bool fixedGeo(const Sketch &s, int geo)
{
    if (isAxis(geo)) return true;
    for (const Constraint &c : s.constraints)
        if (c.type == Constraint::Block && c.active && !c.refs.isEmpty() && c.refs[0].geo == geo) return true;
    return false;
}

bool allFixed(const Sketch &s, const QVector<Ref> &refs)
{
    for (const Ref &r : refs) if (!fixedGeo(s, r.geo)) return false;
    return true;
}

// Are two points tied together by coincidences (FreeCAD arePointsCoincident; since FreeCAD main
// also through endpoint-to-endpoint tangencies)?
bool coincident(const Sketch &s, Ref a, Ref b) { return Tools::pointsCoincident(s, a, b); }

// FreeCAD isRadiusDoF (inverted): is an arc's radius already fixed by the other constraints?
bool radiusDetermined(const Sketch &s, int arc)
{
    Sketch t = s;
    Constraint r = make(Constraint::Radius, {Ref{arc, Edge}});
    r.value = t.find(arc)->r;
    const int id = t.addConstraint(r);
    const SolveResult res = Solver::solve(t);
    return res.redundant.contains(id) || res.conflicting.contains(id);
}

// FreeCAD finishDimensionCreation: on fixed geometry a dimension is a reference.
Constraint dimension(const Sketch &s, Constraint c)
{
    orient(s, c);
    c.value = s.measure(c);
    if (allFixed(s, c.refs)) c.driving = false;
    return c;
}

}   // namespace

Constraint::Type distanceTypeAt(QPointF a, QPointF b, QPointF p)
{
    constexpr double eps = 1e-7;   // FreeCAD Precision::Confusion
    const bool same = QLineF(a, b).length() < eps;
    const bool horizontal = !same && std::abs(a.y() - b.y()) < eps;
    const bool vertical = !same && std::abs(a.x() - b.x()) < eps;
    const double minX = std::min(a.x(), b.x()), maxX = std::max(a.x(), b.x());
    const double minY = std::min(a.y(), b.y()), maxY = std::max(a.y(), b.y());
    const bool xZone = p.x() > minX && p.x() < maxX && (p.y() < minY || p.y() > maxY);
    const bool yZone = p.y() > minY && p.y() < maxY && (p.x() < minX || p.x() > maxX);
    if (horizontal || xZone) return Constraint::DistanceX;
    if (vertical || yZone) return Constraint::DistanceY;
    return Constraint::Distance;
}

void orient(const Sketch &s, Constraint &c)
{
    if (c.type == Constraint::DistanceX || c.type == Constraint::DistanceY) {
        // Always two points, ordered so the value is positive (as FreeCAD does).
        if (c.refs.size() == 1) {
            const Geo *g = s.find(c.refs[0].geo);
            if (g && g->type == Geo::Line && !c.refs[0].isPoint()) c.refs = {Ref{g->id, Start}, Ref{g->id, End}};
            else c.refs = {Ref{kHAxis, Start}, c.refs[0]};
        }
        if (s.measure(c) < 0) std::swap(c.refs[0], c.refs[1]);
    } else if (c.type == Constraint::Angle && c.refs.size() == 2) {
        // Measure from the closest pair of ends, so a corner gives its inside angle (45°, not 135°).
        const Geo *g0 = s.find(c.refs[0].geo), *g1 = s.find(c.refs[1].geo);
        if (!g0 || !g1) return;
        double best = 1e300;
        for (int i : {Start, End})
            for (int j : {Start, End}) {
                double d = QLineF(g0->point(i), g1->point(j)).length();
                if (d < best - 1e-9) { best = d; c.refs[0].pos = i; c.refs[1].pos = j; }
            }
        if (s.measure(c) < 0) std::swap(c.refs[0], c.refs[1]);
    }
}

Proposal propose(const Sketch &s, const QVector<Ref> &picks, int mode, QPointF cursor, RadiusMode radiusMode)
{
    Proposal p;
    QVector<Ref> pts, lines, circs, ells, spls;
    for (const Ref &r : picks) {
        if (r.isPoint()) { pts << r; continue; }
        const Geo *g = s.find(r.geo);
        if (!g) continue;
        if (g->type == Geo::Line) lines << r;
        else if (isCirc(g)) circs << r;
        else if (isEllipseLike(g)) ells << r;
        else if (g->type == Geo::BSpline) spls << r;
    }
    const int P = pts.size(), L = lines.size(), C = circs.size(), E = ells.size(), S = spls.size();
    auto only = [&](int np, int nl, int nc, int ne) { return P == np && L == nl && C == nc && E == ne && S == 0; };
    const QPointF origin(0, 0);

    QVector<Option> opts;
    bool allowedWithoutConstraint = false;   // FreeCAD: a single ellipse-like curve, or the origin alone
    auto add = [&](QString name, std::function<bool(Proposal &)> f) { opts << Option{std::move(name), std::move(f)}; };
    auto dim = [&](Proposal &q, Constraint c) { q.constraints << dimension(s, std::move(c)); return true; };
    // The distance of a line or of two points: Distance, or DistanceX / Y by where the cursor is.
    auto zoned = [&](Proposal &q, Ref a, Ref b, QVector<Ref> asDistance) {
        q.distanceZones = true;
        const Constraint::Type t = distanceTypeAt(s.pointAt(a), s.pointAt(b), cursor);
        return dim(q, make(t, t == Constraint::Distance ? asDistance : QVector<Ref>{a, b}));
    };
    auto plain = [&](Proposal &q, Constraint c) { if (allFixed(s, c.refs)) return false; q.constraints << c; return true; };
    auto chain = [&](Proposal &q, Constraint::Type t, const QVector<Ref> &v) {
        for (int i = 0; i + 1 < v.size(); ++i) plain(q, make(t, {v[i], v[i + 1]}));
        return !q.constraints.isEmpty();
    };
    auto distances = [&](Proposal &q) {   // each point to the line
        for (const Ref &pt : pts) dim(q, make(Constraint::Distance, {pt, lines[0]}));
        return true;
    };

    if (only(1, 0, 0, 0)) {
        if (pts[0].geo == kHAxis) allowedWithoutConstraint = true;   // FreeCAD: no distance from the origin to itself
        else {
            const Ref o{kHAxis, Start};
            add("distance", [&](Proposal &q) { return zoned(q, o, pts[0], {pts[0], o}); });
            add("lock", [&](Proposal &q) {   // FreeCAD: horizontal and vertical distance from the origin
                q.lockLabels = true;
                dim(q, make(Constraint::DistanceX, {o, pts[0]}));
                return dim(q, make(Constraint::DistanceY, {o, pts[0]}));
            });
        }
    } else if (only(2, 0, 0, 0)) {
        add("distance", [&](Proposal &q) { return zoned(q, pts[0], pts[1], pts); });
        add("horizontal", [&](Proposal &q) { return plain(q, make(Constraint::Horizontal, pts)); });
        add("vertical", [&](Proposal &q) { return plain(q, make(Constraint::Vertical, pts)); });
    } else if (only(1, 1, 0, 0)) {
        add("distance", [&](Proposal &q) { return dim(q, make(Constraint::Distance, {pts[0], lines[0]})); });
        add("symmetry", [&](Proposal &q) {   // the line's ends about the point
            if (pts[0].geo == lines[0].geo) return false;   // FreeCAD: not between a line and its own end
            return plain(q, make(Constraint::Symmetric, {Ref{lines[0].geo, Start}, Ref{lines[0].geo, End}, pts[0]}));
        });
    } else if (only(3, 0, 0, 0)) {
        add("horizontal", [&](Proposal &q) { return chain(q, Constraint::Horizontal, pts); });
        add("vertical", [&](Proposal &q) { return chain(q, Constraint::Vertical, pts); });
        add("symmetry", [&](Proposal &q) { return plain(q, make(Constraint::Symmetric, pts)); });
    } else if (P >= 4 && only(P, 0, 0, 0)) {
        add("horizontal", [&](Proposal &q) { return chain(q, Constraint::Horizontal, pts); });
        add("vertical", [&](Proposal &q) { return chain(q, Constraint::Vertical, pts); });
    } else if (only(2, 1, 0, 0)) {
        add("symmetry", [&](Proposal &q) {
            if (pts[0].geo == lines[0].geo && pts[1].geo == lines[0].geo) return false;   // its own two ends
            return plain(q, make(Constraint::Symmetric, {pts[0], pts[1], lines[0]}));
        });
        add("distance", distances);
    } else if (P >= 3 && only(P, 1, 0, 0)) {
        add("distance", distances);
    } else if (only(1, 0, 1, 0)) {
        if (pts[0].geo != circs[0].geo || pts[0].pos != Mid)
            add("distance", [&](Proposal &q) { return dim(q, make(Constraint::Distance, {pts[0], circs[0]})); });
    } else if (only(1, 0, 0, 1) || (P > 1 && only(P, 0, 0, 1))) {
        // FreeCAD: point to ellipse distance not supported (yet); not allowed
    } else if (only(0, 1, 0, 0)) {
        const int id = lines[0].geo;
        add("length", [&](Proposal &q) { return zoned(q, Ref{id, Start}, Ref{id, End}, {lines[0]}); });
        bool hvb = false;   // FreeCAD: a line that is horizontal, vertical or blocked only gets its length
        for (const Constraint &c : s.constraints)
            if ((c.type == Constraint::Horizontal || c.type == Constraint::Vertical || c.type == Constraint::Block)
                && c.refs.size() == 1 && c.refs[0].geo == id) hvb = true;
        if (!hvb) {
            auto hv = [&](Proposal &q, bool horizontal) {
                Geo g = *s.find(id);
                const QPointF d = g.p2 - g.p1;
                if (horizontal ? std::abs(d.x()) < 1e-7 : std::abs(d.y()) < 1e-7) {   // FreeCAD: turn it first, or it would collapse
                    const double len = std::hypot(d.x(), d.y());
                    g.p2 = g.p1 + (horizontal ? QPointF(len, 0) : QPointF(0, len));
                    q.moved << g;
                }
                q.constraints << make(horizontal ? Constraint::Horizontal : Constraint::Vertical, {lines[0]});
                return true;
            };
            add("horizontal", [hv](Proposal &q) { return hv(q, true); });
            add("vertical", [hv](Proposal &q) { return hv(q, false); });
            add("block", [&](Proposal &q) { q.constraints << make(Constraint::Block, {lines[0]}); return true; });
        }
    } else if (only(0, 2, 0, 0)) {
        const Geo *a = s.find(lines[0].geo), *b = s.find(lines[1].geo);
        const QPointF d1 = a->p2 - a->p1, d2 = b->p2 - b->p1;
        const double cross = d1.x() * d2.y() - d1.y() * d2.x();
        const QPointF w = a->p1 - b->p1;
        const bool parallel = std::abs(cross) < 1e-9 * std::max(1.0, std::hypot(d1.x(), d1.y()) * std::hypot(d2.x(), d2.y()))
                              && std::abs(w.x() * d1.y() - w.y() * d1.x()) > 1e-9;
        if (parallel)   // FreeCAD: parallel lines get the distance of the second's start from the first
            add("distance", [&](Proposal &q) { return dim(q, make(Constraint::Distance, {Ref{lines[1].geo, Start}, lines[0]})); });
        else
            add("angle", [&](Proposal &q) { return dim(q, make(Constraint::Angle, lines)); });
        add("equal length", [&](Proposal &q) { return plain(q, make(Constraint::Equal, lines)); });
    } else if (L >= 3 && only(0, L, 0, 0)) {
        add("equal length", [&](Proposal &q) { return chain(q, Constraint::Equal, lines); });
    } else if (only(0, 1, 1, 0)) {
        add("distance", [&](Proposal &q) { return dim(q, make(Constraint::Distance, {circs[0], lines[0]})); });
    } else if (only(0, 1, 2, 0)) {
        add("symmetry", [&](Proposal &q) {
            return plain(q, make(Constraint::Symmetric, {Ref{circs[0].geo, Mid}, Ref{circs[1].geo, Mid}, lines[0]}));
        });
    } else if (only(0, 0, 1, 0)) {
        const Geo *g = s.find(circs[0].geo);
        const bool arc = g->type == Geo::Arc;
        // FreeCAD radiusDiameterHint: Auto = a circle's diameter, an arc's radius first.
        const bool radiusFirst = radiusMode == RadiusMode::Radius || (radiusMode == RadiusMode::Auto && arc);
        auto rd = [&](Proposal &q, bool radius) { return dim(q, make(radius ? Constraint::Radius : Constraint::Diameter, {circs[0]})); };
        const auto radiusOpt = [&](bool first) {
            const bool radius = first ? radiusFirst : !radiusFirst;
            add(radius ? "radius" : "diameter", [rd, radius](Proposal &q) { return rd(q, radius); });
        };
        const auto arcOpts = [&] {
            add("arc angle", [&](Proposal &q) { return dim(q, make(Constraint::Angle, {circs[0]})); });
            add("arc length", [&](Proposal &q) { return dim(q, make(Constraint::Distance, {circs[0]})); });
        };
        if (arc && radiusDetermined(s, g->id)) { arcOpts(); radiusOpt(true); radiusOpt(false); }   // FreeCAD singleCircleReverseOrder
        else {
            radiusOpt(true);
            if (radiusMode == RadiusMode::Auto || arc) radiusOpt(false);
            if (arc) arcOpts();
        }
        if (radiusMode != RadiusMode::Auto && !arc) opts.resize(1);   // FreeCAD: only the chosen one for a circle
        if (radiusMode != RadiusMode::Auto) {   // and for an arc: the chosen one, then its angle and length
            QVector<Option> keep;
            for (const Option &o : opts)
                if (o.name != (radiusMode == RadiusMode::Radius ? "diameter" : "radius")) keep << o;
            opts = keep;
        }
    } else if (only(0, 0, 2, 0)) {
        const Ref c0 = circs[0], c1 = circs[1];
        add("distance", [&](Proposal &q) { return dim(q, make(Constraint::Distance, {c0, c1})); });
        if (!allFixed(s, circs) && c0.geo != c1.geo && !coincident(s, Ref{c0.geo, Mid}, Ref{c1.geo, Mid}))
            add("concentric distance", [&](Proposal &q) {   // FreeCAD: centres made coincident, then the distance
                q.constraints << make(Constraint::Coincident, {Ref{c0.geo, Mid}, Ref{c1.geo, Mid}});
                Constraint d = make(Constraint::Distance, {c0, c1});
                // measured as if concentric already: the difference of the radii
                d.value = std::abs(s.find(c0.geo)->r - s.find(c1.geo)->r);
                if (allFixed(s, d.refs)) d.driving = false;
                q.constraints << d;
                return true;
            });
        add("equal radius", [&](Proposal &q) { return plain(q, make(Constraint::Equal, circs)); });
    } else if (C >= 3 && only(0, 0, C, 0)) {
        add("equal radius", [&](Proposal &q) { return chain(q, Constraint::Equal, circs); });
    } else if (only(0, 0, 0, 1)) {
        allowedWithoutConstraint = true;   // FreeCAD: one ellipse-like curve, nothing to constrain yet
    } else if (E >= 2 && only(0, 0, 0, E)) {
        bool same = true;
        for (const Ref &r : ells) same = same && s.find(r.geo)->type == s.find(ells[0].geo)->type;
        if (same)
            add("equal", [&](Proposal &q) {
                for (int i = 1; i < ells.size(); ++i) plain(q, make(Constraint::Equal, {ells[0], ells[i]}));
                return !q.constraints.isEmpty();
            });
    }

    p.modes = opts.size();
    if (opts.isEmpty()) { p.allowed = allowedWithoutConstraint; return p; }
    // The first mode decides whether the selection is allowed (FreeCAD selAllowed); a mode that
    // makes nothing is skipped.
    {
        Proposal first;
        p.allowed = opts[0].make(first);
        if (!p.allowed && opts.size() == 1) return p;
        p.allowed = true;
    }
    const int n = opts.size();
    int m = ((mode % n) + n) % n;
    for (int tries = 0; tries < n; ++tries, m = (m + 1) % n) {
        Proposal q;
        if (!opts[m].make(q)) continue;
        p.constraints = q.constraints;
        p.moved = q.moved;
        p.distanceZones = q.distanceZones;
        p.lockLabels = q.lockLabels;
        p.mode = opts[m].name;
        p.next = n > 1 ? opts[(m + 1) % n].name : QString();
        return p;
    }
    return p;
}

QString hint(const Proposal &p, bool anyPicked)
{
    QString h = anyPicked ? "Dimension: pick the next point or edge, or click empty space to finish" : "Dimension: pick a point or edge";
    if (!p.mode.isEmpty()) h += QString("  (%1)").arg(p.mode);
    if (!p.next.isEmpty() && p.next != p.mode) h += QString("; M: switch to %1").arg(p.next);
    return h + ".";
}


namespace {
QPointF unitv(QPointF v) { const double l = std::hypot(v.x(), v.y()); return l > 0 ? v / l : QPointF(); }
double dotv(QPointF a, QPointF b) { return a.x() * b.x() + a.y() * b.y(); }
}

bool linearDim(const Sketch &SK, const Constraint &c, QPointF *a, QPointF *b, QPointF *u)
{
    const int n = c.refs.size();
    if (n == 0) return false;
    const Geo *g0 = SK.find(c.refs[0].geo);
    if (!g0) return false;
    const bool line0 = g0->type == Geo::Line && !c.refs[0].isPoint();
    if (n == 1 && line0) { *a = g0->p1; *b = g0->p2; }
    else if (n == 1 && !c.refs[0].isPoint()) return false;   // arc length: drawn along the arc
    else if (n == 1) { *a = QPointF(0, 0); *b = SK.pointAt(c.refs[0]); }
    else if (c.type == Constraint::Distance && SK.distanceKind(c) >= Sketch::DistanceKind::PointCircle) {
        // FreeCAD EditModeConstraintCoinManager / GetCirclesMinimalDistance
        const Geo *g1 = SK.find(c.refs[1].geo);
        switch (SK.distanceKind(c)) {
        case Sketch::DistanceKind::PointCircle: {            // point to the nearest point of the circle
            *a = SK.pointAt(c.refs[0]);
            const QPointF v = *a - g1->center;
            *b = g1->center + (std::hypot(v.x(), v.y()) > 1e-12 ? unitv(v) : QPointF(1, 0)) * g1->r;
            break;
        }
        case Sketch::DistanceKind::CircleLine: {             // foot on the line, the circle towards it
            const QPointF d = unitv(g1->p2 - g1->p1);
            *a = g1->p1 + d * dotv(g0->center - g1->p1, d);
            const QPointF v = *a - g0->center;
            *b = g0->center + (std::hypot(v.x(), v.y()) > 1e-12 ? unitv(v) : QPointF(-d.y(), d.x())) * g0->r;
            break;
        }
        default: {                                           // circle to circle
            const QPointF c1 = g0->center, c2 = g1->center, v = c2 - c1;
            const double len = std::hypot(v.x(), v.y()), r1 = g0->r, r2 = g1->r;
            if (len == 0) { *a = c1 + QPointF(r1, 0); *b = c2 + QPointF(r2, 0); }
            else if (len <= std::max(r1, r2)) {               // one inside the other
                const QPointF w = unitv(v) * (r1 > r2 ? 1.0 : -1.0);
                *a = c1 + w * r1; *b = c2 + w * r2;
            } else { *a = c1 + unitv(v) * r1; *b = c2 - unitv(v) * r2; }
            break;
        }
        }
        if (QLineF(*a, *b).length() < 1e-9) {               // touching: any direction across
            *u = c.refs[1].isPoint() || g1->type != Geo::Line ? unitv(g1->center - g0->center) : unitv(g1->p2 - g1->p1);
            if (std::hypot(u->x(), u->y()) < 0.5) *u = QPointF(1, 0);
            return true;
        }
    }
    else {
        *a = SK.pointAt(c.refs[0]);
        const Geo *g1 = SK.find(c.refs[1].geo);
        if (!g1) return false;
        if (!c.refs[1].isPoint() && g1->type == Geo::Line) {   // point to line: foot of perpendicular
            QPointF d = unitv(g1->p2 - g1->p1);
            *b = g1->p1 + d * dotv(*a - g1->p1, d);
        } else *b = SK.pointAt(c.refs[1]);
    }
    // FreeCAD SoDatumLabel: the direction p1 -> p2; for DistanceX / Y the axis, its sign from p2 - p1
    constexpr double eps = std::numeric_limits<float>::epsilon();
    if (c.type == Constraint::DistanceX) *u = QPointF(b->x() - a->x() >= eps ? 1 : -1, 0);
    else if (c.type == Constraint::DistanceY) *u = QPointF(0, b->y() - a->y() >= eps ? 1 : -1);
    else *u = unitv(*b - *a);
    return true;
}


LinearPlacement placeLinear(const Sketch &s, const Constraint &c, double autoOffset)
{
    LinearPlacement L;
    QPointF a, b, dir;
    if (!linearDim(s, c, &a, &b, &dir)) return L;
    const QPointF n(-dir.y(), dir.x());
    double off = c.labelDistance;
    if (off == 0) {   // never placed: autoOffset above / left of the higher point (as before m34)
        const QPointF u = c.type == Constraint::DistanceX ? QPointF(1, 0) : c.type == Constraint::DistanceY ? QPointF(0, 1) : dir;
        const QPointF nOld(-u.y(), u.x());
        const double line = std::max(dotv(a, nOld), dotv(b, nOld)) + autoOffset;
        off = (dotv(u, dir) < 0 ? -line : line) - dotv(b, n);
    }
    // SoDatumLabel: p2 is the reference; p1 is moved along the normal onto p2's level
    const QPointF a1 = a + n * dotv(b - a, n);
    L.ok = true;
    L.a = a; L.b = b; L.dir = dir; L.normal = n;
    L.lineA = a1 + n * off; L.lineB = b + n * off;
    L.text = (a1 + b) / 2 + n * off + dir * c.labelPosition;
    L.offset = off;
    return L;
}

void labelAt(const Sketch &s, Constraint &c, QPointF w)
{
    QPointF a, b, dir;
    if (!linearDim(s, c, &a, &b, &dir)) return;
    const QPointF n(-dir.y(), dir.x());
    double off = dotv(w - b, n);   // ViewProviderSketch::moveConstraint
    c.labelDistance = std::abs(off) < 1e-6 ? (off < 0 ? -1e-6 : 1e-6) : off;
    const QPointF a1 = a + n * dotv(b - a, n);
    c.labelPosition = dotv(w - (a1 + b) / 2, dir);
}

void migrateLabel(const Sketch &s, Constraint &c)
{
    if (c.type != Constraint::Distance && c.type != Constraint::DistanceX && c.type != Constraint::DistanceY) return;
    if (c.labelDistance == 0 && c.labelPosition == 0) return;
    QPointF a, b, dir;
    if (!linearDim(s, c, &a, &b, &dir)) return;   // arc length: unchanged
    // before m34: the line lay labelDistance beyond the higher side (>= 0) or below the lower side
    // (< 0), measured along u's normal; u = +x / +y for DistanceX / Y, labelPosition along u.
    const QPointF u = c.type == Constraint::DistanceX ? QPointF(1, 0) : c.type == Constraint::DistanceY ? QPointF(0, 1) : dir;
    const QPointF nOld(-u.y(), u.x()), n(-dir.y(), dir.x());
    const double sgn = dotv(u, dir) < 0 ? -1 : 1;
    if (c.labelDistance != 0) {
        const double base = c.labelDistance >= 0 ? std::max(dotv(a, nOld), dotv(b, nOld)) : std::min(dotv(a, nOld), dotv(b, nOld));
        const double line = base + c.labelDistance;   // along nOld
        double off = sgn * line - dotv(b, n);
        c.labelDistance = std::abs(off) < 1e-6 ? (off < 0 ? -1e-6 : 1e-6) : off;
    }
    c.labelPosition *= sgn;
}

}   // namespace Dimension
