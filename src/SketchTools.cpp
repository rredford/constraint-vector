// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
// SPDX-FileCopyrightText: FreeCAD contributors (portions ported from FreeCAD's Sketcher)
#include <functional>
// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
#include "SketchTools.h"
#include "Curves.h"
#include <QLineF>
#include <QRectF>
#include <QSet>
#include <utility>
#include <QHash>
#include <algorithm>
#include <cmath>

namespace Tools {


// A text and its handle line always go together (FreeCAD 26.3): add the other half of each pair.
// So does a Group: its handle and all its members (FreeCAD copies a handle's members with it).
QVector<int> textsWithHandles(const Sketch &s, const QVector<int> &ids)
{
    QVector<int> out = ids;
    for (int id : ids) {
        const Geo *g = s.find(id);
        if (g && g->type == Geo::Text && g->textHandle && !out.contains(g->textHandle)) out << g->textHandle;
        if (const Geo *t = s.textOf(id); t && !out.contains(t->id)) out << t->id;
        const int h = s.rigidHandleOf(id);
        if (h != id && !out.contains(h)) out << h;
        for (int m : s.rigidMembers(h)) if (!out.contains(m)) out << m;
    }
    return out;
}
// Copies of texts follow the copies of their handles (original id -> copy id).
void rebindTexts(Sketch &s, const QHash<int, int> &map)
{
    for (auto it = map.begin(); it != map.end(); ++it)
        if (Geo *c = s.find(it.value()); c && c->type == Geo::Text && c->textHandle) c->textHandle = map.value(c->textHandle, 0);
    s.updateTexts();
}
namespace {

constexpr double kEps = 1e-9;
double dot(QPointF a, QPointF b) { return a.x() * b.x() + a.y() * b.y(); }
double cross(QPointF a, QPointF b) { return a.x() * b.y() - a.y() * b.x(); }
double len(QPointF a) { return std::hypot(a.x(), a.y()); }
QPointF unit(QPointF a) { double l = len(a); return l > kEps ? a / l : QPointF(1, 0); }
double norm2pi(double a) { a = std::fmod(a, 2 * M_PI); return a < 0 ? a + 2 * M_PI : a; }

Constraint make(Constraint::Type t, QVector<Ref> refs, double v = 0) { Constraint c; c.type = t; c.refs = refs; c.value = v; return c; }

// Parameter of a point on an element: line -> t in [0,1]; circle/arc -> angle (arc: in [a0, a1]).
// Ellipse parameter angle of a point (on the full ellipse), like an arc's angle.
double ellipseParam(const Geo &g, QPointF p)
{
    QPointF d = p - g.center;
    return std::atan2(dot(d, g.minorDir()) / std::max(g.r2, kEps), dot(d, g.majorDir()) / std::max(g.r, kEps));
}
bool angular(const Geo &g) { return g.type == Geo::Arc || g.type == Geo::Circle || g.isConic(); }

double param(const Geo &g, QPointF p)
{
    if (g.type == Geo::Line) { QPointF d = g.p2 - g.p1; return dot(p - g.p1, d) / std::max(dot(d, d), kEps); }
    if (g.isOpenConic()) return Curves::closestParam(g, p);
    if (g.isConic()) {
        double a = ellipseParam(g, p);
        if (g.type == Geo::ArcOfEllipse) a = g.a0 + norm2pi(a - g.a0 + 1e-9) - 1e-9;
        return a;
    }
    if (g.type == Geo::BSpline) return Curves::closestParam(g, p);
    double a = std::atan2(p.y() - g.center.y(), p.x() - g.center.x());
    // Arc: map into [a0, a0 + 2pi) with a little slack, so an end at exactly -180° vs +180°
    // (same point, different sign of zero) still counts as the arc's end.
    if (g.type == Geo::Arc) a = g.a0 + norm2pi(a - g.a0 + 1e-9) - 1e-9;
    return a;
}
bool within(const Geo &g, QPointF p)
{
    double t = param(g, p);
    if (g.type == Geo::Line) return t >= -1e-9 && t <= 1 + 1e-9;
    if (g.type == Geo::Arc || g.type == Geo::ArcOfEllipse) return t <= g.a1 + 1e-9;
    if (g.type == Geo::BSpline || g.isOpenConic()) return QLineF(Curves::value(g, t), p).length() < 1e-6;
    return true;
}
QPointF at(const Geo &g, double t)
{
    if (g.type == Geo::Line) return g.p1 + (g.p2 - g.p1) * t;
    if (g.isConic()) return g.ellipsePoint(t);
    if (g.type == Geo::BSpline || g.isOpenConic()) return Curves::value(g, t);
    return g.center + g.r * QPointF(std::cos(t), std::sin(t));
}

// Intersections of the full underlying curves (infinite line / full circle).
QVector<QPointF> rawIntersections(const Geo &a, const Geo &b)
{
    QVector<QPointF> out;
    const bool la = a.type == Geo::Line, lb = b.type == Geo::Line;
    if (la && lb) {
        QPointF d1 = a.p2 - a.p1, d2 = b.p2 - b.p1;
        double den = cross(d1, d2);
        if (std::abs(den) < kEps) return out;
        out << a.p1 + d1 * (cross(b.p1 - a.p1, d2) / den);
    } else if (la || lb) {
        const Geo &L = la ? a : b, &C = la ? b : a;
        QPointF d = L.p2 - L.p1, f = L.p1 - C.center;
        double A = dot(d, d), B = 2 * dot(f, d), Cc = dot(f, f) - C.r * C.r, disc = B * B - 4 * A * Cc;
        if (A < kEps || disc < -1e-12) return out;
        disc = std::sqrt(std::max(disc, 0.0));
        out << L.p1 + d * ((-B - disc) / (2 * A));
        if (disc > 1e-12) out << L.p1 + d * ((-B + disc) / (2 * A));
    } else {
        QPointF d = b.center - a.center;
        double D = len(d);
        if (D < kEps || D > a.r + b.r + 1e-12 || D < std::abs(a.r - b.r) - 1e-12) return out;
        double x = (D * D + a.r * a.r - b.r * b.r) / (2 * D), h = std::sqrt(std::max(a.r * a.r - x * x, 0.0));
        QPointF m = a.center + unit(d) * x, n(-d.y() / D, d.x() / D);
        out << m + n * h;
        if (h > 1e-12) out << m - n * h;
    }
    return out;
}

// Constraints that pin a point of `geo` (to be removed when that end moves).
void dropPointConstraints(Sketch &s, int geo, int pos)
{
    QVector<int> ids;
    for (const Constraint &c : s.constraints)
        for (const Ref &r : c.refs)
            if (r.geo == geo && r.pos == pos) { ids << c.id; break; }
    for (int id : ids) s.removeConstraint(id);
}

bool sameRefs(const Constraint &c, Constraint::Type t, const Ref &x, const Ref &y)
{
    return c.type == t && c.refs.size() == 2 && ((c.refs[0] == x && c.refs[1] == y) || (c.refs[0] == y && c.refs[1] == x));
}
bool hasConstraint(const Sketch &s, Constraint::Type t, const Ref &x, const Ref &y)
{
    for (const Constraint &c : s.constraints) if (sameRefs(c, t, x, y)) return true;
    return false;
}
void removePointOn(Sketch &s, const Ref &pt, int curve)
{
    QVector<int> ids;
    for (const Constraint &c : s.constraints)
        if (c.type == Constraint::PointOnObject && c.refs.size() == 2 && c.refs[0] == pt && c.refs[1] == Ref{curve, Edge}) ids << c.id;
    for (int id : ids) s.removeConstraint(id);
}

// Tie a freshly cut end to what cut it, the way FreeCAD does:
// an existing end point there -> coincident (and drop point-on-object that became redundant),
// otherwise -> point-on-object on the cutting curve.
void attachEnd(Sketch &s, const Ref &end, QPointF p, const QSet<int> &selfIn)
{
    QSet<int> self = selfIn;   // an element's own ellipse helpers are never cut targets
    for (const Constraint &c : s.constraints)
        if (c.type == Constraint::InternalAlignment && c.refs.size() == 2 && selfIn.contains(c.refs[1].geo)) self.insert(c.refs[0].geo);
    // As FreeCAD's trim: the new end is tied to the curve that cut it, by a coincidence when the
    // cut is at that curve's own end point, otherwise by point-on-object. (Centres and other
    // points that merely lie there are not used.)
    for (const Geo &g : s.geometry) {
        if (self.contains(g.id) || g.type == Geo::Point || g.distanceTo(p) > 1e-6) continue;
        for (int pos : {int(Start), int(End)}) {
            if ((g.type != Geo::Line && g.type != Geo::Arc) || QLineF(g.point(pos), p).length() > 1e-6) continue;
            Ref q{g.id, pos};
            if (!hasConstraint(s, Constraint::Coincident, end, q)) s.addConstraint(make(Constraint::Coincident, {end, q}));
            removePointOn(s, q, end.geo);     // q on our curve: implied by the coincidence now
            removePointOn(s, end, g.id);      // our end on q's curve: likewise
            return;
        }
    }
    for (const Geo &g : s.geometry) {
        if (self.contains(g.id) || g.type == Geo::Point || g.distanceTo(p) > 1e-6) continue;
        if (!hasConstraint(s, Constraint::PointOnObject, end, Ref{g.id, Edge}))
            s.addConstraint(make(Constraint::PointOnObject, {end, Ref{g.id, Edge}}));
        return;
    }
}

// Point-on-object constraints onto the trimmed curve: keep points on a kept piece (moving them
// to the second piece of a split), drop points that were on the removed part.
void cleanupPointsOn(Sketch &s, const Geo &orig, int /*keepId: the points stay on it*/, double k0, double k1, int splitId, double s0, double s1, bool clampToCurve = false)
{
    QVector<int> drop;
    for (Constraint &c : s.constraints) {
        if (c.type != Constraint::PointOnObject || c.refs.size() != 2 || c.refs[1] != Ref{orig.id, Edge}) continue;
        double t = param(orig, s.pointAt(c.refs[0]));
        // FreeCAD 26.3 split: a point on a line's extension goes to the nearest piece
        if (clampToCurve && orig.type == Geo::Line) t = std::clamp(t, Curves::paramStart(orig), Curves::paramEnd(orig));
        if (angular(orig)) {   // angles: compare modulo 2pi from the piece start
            auto inside = [&](double a, double b) { return norm2pi(t - a + 1e-9) - 1e-9 <= (b - a) + 1e-9; };   // angle t within [a, b]
            if (inside(k0, k1)) continue;
            if (splitId && inside(s0, s1)) { c.refs[1] = Ref{splitId, Edge}; continue; }
        } else {
            if (t >= k0 - 1e-9 && t <= k1 + 1e-9) continue;
            if (splitId && t >= s0 - 1e-9 && t <= s1 + 1e-9) { c.refs[1] = Ref{splitId, Edge}; continue; }
        }
        drop << c.id;
    }
    for (int id : drop) s.removeConstraint(id);
}

} // namespace

QVector<QPointF> intersections(const Geo &a, const Geo &b)
{
    QVector<QPointF> out;
    if (!a.isCurve() || !b.isCurve()) return out;
    const auto basic = [](const Geo &g) { return g.type == Geo::Line || g.type == Geo::Circle || g.type == Geo::Arc; };
    if (!basic(a) || !basic(b)) return Curves::intersections(a, b);
    for (QPointF p : rawIntersections(a, b))
        if (within(a, p) && within(b, p)) out << p;
    return out;
}

// ---------------- polygon ----------------
QVector<Geo> polygonPreview(QPointF c, QPointF corner, int n)
{
    QVector<Geo> out;
    n = std::max(3, n);
    double r = len(corner - c), a0 = std::atan2(corner.y() - c.y(), corner.x() - c.x());
    for (int i = 0; i < n; ++i) {
        Geo g; g.type = Geo::Line;
        g.p1 = c + r * QPointF(std::cos(a0 + 2 * M_PI * i / n), std::sin(a0 + 2 * M_PI * i / n));
        g.p2 = c + r * QPointF(std::cos(a0 + 2 * M_PI * (i + 1) / n), std::sin(a0 + 2 * M_PI * (i + 1) / n));
        out << g;
    }
    return out;
}

QVector<int> addPolygon(Sketch &s, QPointF c, QPointF corner, int n, bool construction)
{
    QVector<int> ids;
    if (len(corner - c) < kEps) return ids;
    for (Geo g : polygonPreview(c, corner, n)) { g.construction = construction; ids << s.add(g); }
    Geo circ; circ.type = Geo::Circle; circ.center = c; circ.r = len(corner - c); circ.construction = true;
    int cid = s.add(circ);
    for (int i = 0; i < ids.size(); ++i) {
        s.addConstraint(make(Constraint::Coincident, {Ref{ids[i], End}, Ref{ids[(i + 1) % ids.size()], Start}}));
        s.addConstraint(make(Constraint::PointOnObject, {Ref{ids[i], Start}, Ref{cid, Edge}}));
        if (i > 0) s.addConstraint(make(Constraint::Equal, {Ref{ids[0], Edge}, Ref{ids[i], Edge}}));
    }
    ids << cid;
    return ids;
}

// ---------------- slot ----------------
QVector<Geo> slotPreview(QPointF a, QPointF b, double r)
{
    QVector<Geo> out;
    QPointF d = b - a;
    double L = len(d);
    if (L < kEps) return out;
    if (r <= 0) r = L / 4;
    QPointF u = d / L, n(-u.y(), u.x());
    double ang = std::atan2(u.y(), u.x());
    Geo arcB; arcB.type = Geo::Arc; arcB.center = b; arcB.r = r; arcB.a0 = ang - M_PI / 2; arcB.a1 = ang + M_PI / 2;   // far end
    Geo arcA; arcA.type = Geo::Arc; arcA.center = a; arcA.r = r; arcA.a0 = ang + M_PI / 2; arcA.a1 = ang + 3 * M_PI / 2;
    Geo top; top.type = Geo::Line; top.p1 = b + n * r; top.p2 = a + n * r;
    Geo bot; bot.type = Geo::Line; bot.p1 = a - n * r; bot.p2 = b - n * r;
    out << arcA << arcB << top << bot;
    return out;
}

bool rectangleCorners(int method, const QVector<QPointF> &k, QPointF c[4])
{
    if (method == 0 && k.size() >= 2) { c[0] = k[0]; c[1] = {k[1].x(), k[0].y()}; c[2] = k[1]; c[3] = {k[0].x(), k[1].y()}; }
    else if (method == 1 && k.size() >= 2) {   // centre, corner
        const QPointF m = k[0], b = k[1], o = 2 * m - b;
        c[0] = b; c[1] = {o.x(), b.y()}; c[2] = o; c[3] = {b.x(), o.y()};
    } else if (method == 3 && k.size() >= 3) {   // centre, a corner, the next corner (FreeCAD CenterAnd3Points)
        const QPointF m = k[0];
        c[0] = k[1]; c[1] = k[2]; c[2] = 2 * m - k[1]; c[3] = 2 * m - k[2];
        const double cross = (c[1] - c[0]).x() * (c[3] - c[0]).y() - (c[1] - c[0]).y() * (c[3] - c[0]).x();
        if (std::abs(cross) < 1e-9) return false;
    } else if (method == 2 && k.size() >= 3) {   // corner, next corner, a point across
        const QPointF d = k[1] - k[0];
        const double l = std::hypot(d.x(), d.y());
        if (l < 1e-9) return false;
        const QPointF n(-d.y() / l, d.x() / l);
        const double w = dot(k[2] - k[0], n);
        c[0] = k[0]; c[1] = k[1]; c[2] = k[1] + w * n; c[3] = k[0] + w * n;
    } else return false;
    const double w = QLineF(c[0], c[1]).length(), h = QLineF(c[1], c[2]).length();
    return w > 1e-9 && h > 1e-9;
}

QVector<int> addRectangleShape(Sketch &s, const RectSpec &r, QString *error)
{
    QVector<int> out;
    const double area2 = (r.c[1].x() - r.c[0].x()) * (r.c[2].y() - r.c[0].y()) - (r.c[1].y() - r.c[0].y()) * (r.c[2].x() - r.c[0].x());
    const bool ccw = area2 > 0;
    const double minSide = std::min(QLineF(r.c[0], r.c[1]).length(), QLineF(r.c[1], r.c[2]).length());
    const double rad = std::clamp(r.radius, 0.0, minSide * 0.499);
    if (r.thickness < 0 && -r.thickness >= minSide / 2 - 1e-9) { if (error) *error = "The frame is thicker than half the rectangle."; return out; }
    // Rounded outline with an inner frame at least as thick as the radius: the inner rectangle has
    // sharp corners, on the arcs' centres (FreeCAD case 1) or tied to them by construction lines
    // (case 2). A thinner inner frame or an outer one is rounded too (case 3).
    const bool sharpInner = rad > 0 && r.thickness < 0 && rad + r.thickness <= 1e-9;
    auto add = [&](Constraint::Type t, QVector<Ref> refs) { s.addConstraint(make(t, refs)); };
    auto unitv = [](QPointF v) { const double l = std::hypot(v.x(), v.y()); return l > 0 ? v / l : v; };
    // Outward normal of side i (from corner i to i + 1).
    auto outward = [&](const QPointF *c, int i) { const QPointF d = unitv(c[(i + 1) % 4] - c[i]); return ccw ? QPointF(d.y(), -d.x()) : QPointF(-d.y(), d.x()); };
    // One closed outline: 4 lines (+ 4 arcs of radius rr at the corners). Returns line ids, arc ids.
    // Corner i's arc centre: rr inside both sides (any corner angle: centre and 2 corners can draw
    // a parallelogram); its tangent points are the centre moved back out along each side's normal.
    auto cornerCentre = [&](const QPointF *c, int i, double rr) {
        const QPointF n1 = outward(c, (i + 3) % 4), n2 = outward(c, i);
        return c[i] - (n1 + n2) * (rr / (1 + n1.x() * n2.x() + n1.y() * n2.y()));
    };
    auto outline = [&](const QPointF *c, double rr, QVector<int> *lines, QVector<int> *arcs) {
        for (int i = 0; i < 4; ++i) {   // side i, from corner i to corner i + 1
            const int j = (i + 1) % 4;
            Geo g; g.type = Geo::Line; g.construction = r.construction;
            g.p1 = rr > 0 ? cornerCentre(c, i, rr) + outward(c, i) * rr : c[i];
            g.p2 = rr > 0 ? cornerCentre(c, j, rr) + outward(c, i) * rr : c[j];
            *lines << s.add(g);
        }
        if (rr <= 0) {
            for (int i = 0; i < 4; ++i) add(Constraint::Coincident, {Ref{(*lines)[i], End}, Ref{(*lines)[(i + 1) % 4], Start}});
            return;
        }
        for (int i = 0; i < 4; ++i) {   // arc at corner i, between side i - 1 and side i
            const int prev = (i + 3) % 4;
            const QPointF ctr = cornerCentre(c, i, rr);
            const QPointF pPrev = ctr + outward(c, prev) * rr, pNext = ctr + outward(c, i) * rr;
            Geo g; g.type = Geo::Arc; g.construction = r.construction; g.center = ctr; g.r = rr;
            const double aPrev = std::atan2(pPrev.y() - ctr.y(), pPrev.x() - ctr.x()), aNext = std::atan2(pNext.y() - ctr.y(), pNext.x() - ctr.x());
            g.a0 = ccw ? aPrev : aNext;
            g.a1 = ccw ? aNext : aPrev;
            while (g.a1 <= g.a0) g.a1 += 2 * M_PI;
            const int id = s.add(g);
            *arcs << id;
            // CCW outline: the arc runs from the end of side i - 1 to the start of side i
            add(Constraint::Tangent, {Ref{(*lines)[prev], End}, Ref{id, ccw ? Start : End}});
            add(Constraint::Tangent, {Ref{id, ccw ? End : Start}, Ref{(*lines)[i], Start}});
        }
    };
    // addLast = false: the frame's last side is already fixed by the concentric corners (FreeCAD
    // addFrameAlignmentConstraints(geoId, false) for rounded frames).
    auto align = [&](const QVector<int> &l, const QVector<int> &ref, bool addLast = true) {
        if (r.aligned) {
            for (int i = 0; i < (addLast ? 4 : 3); ++i) {
                const Geo *g = s.find(l[i]);
                const bool horiz = std::abs(g->p2.y() - g->p1.y()) < std::abs(g->p2.x() - g->p1.x());
                add(horiz ? Constraint::Horizontal : Constraint::Vertical, {Ref{l[i], Edge}});
            }
        } else if (ref.isEmpty()) {
            add(Constraint::Parallel, {Ref{l[0], Edge}, Ref{l[2], Edge}});
            add(Constraint::Parallel, {Ref{l[1], Edge}, Ref{l[3], Edge}});
            // a right angle only when the corners make one (FreeCAD: centre and 2 corners can
            // draw a parallelogram)
            const QPointF u = unitv(r.c[1] - r.c[0]), w = unitv(r.c[2] - r.c[1]);
            if (std::abs(u.x() * w.x() + u.y() * w.y()) < 1e-9) add(Constraint::Perpendicular, {Ref{l[0], Edge}, Ref{l[1], Edge}});
        } else {   // frame: parallel to each other and to the outline (FreeCAD addFrameAlignmentConstraints)
            add(Constraint::Parallel, {Ref{l[0], Edge}, Ref{l[2], Edge}});
            add(Constraint::Parallel, {Ref{l[1], Edge}, Ref{l[3], Edge}});
            add(Constraint::Parallel, {Ref{ref[0], Edge}, Ref{l[0], Edge}});
            if (addLast) add(Constraint::Parallel, {Ref{ref[1], Edge}, Ref{l[1], Edge}});
        }
    };
    QVector<int> lines, arcs;
    outline(r.c, rad, &lines, &arcs);
    for (int i = 0; i + 1 < arcs.size(); ++i) add(Constraint::Equal, {Ref{arcs[i], Edge}, Ref{arcs[i + 1], Edge}});
    align(lines, {});
    out << lines << arcs;
    if (std::abs(r.thickness) > 1e-9) {
        QPointF f[4];
        for (int i = 0; i < 4; ++i) f[i] = cornerCentre(r.c, i, -r.thickness);   // the corner moved by the thickness off both sides
        QVector<int> fl, fa;
        const double rf = rad > 0 && !sharpInner ? rad + r.thickness : 0;
        outline(f, rf, &fl, &fa);
        out << fl << fa;
        if (sharpInner && std::abs(rad + r.thickness) < 1e-9) {   // case 1: corners on the arcs' centres
            for (int i = 0; i < 4; ++i) add(Constraint::Coincident, {Ref{fl[i], Start}, Ref{arcs[i], Mid}});
        } else if (sharpInner) {   // case 2: construction lines from the arcs' centres, each perpendicular to the next
            align(fl, lines);
            QVector<int> conn;
            for (int i = 0; i < 4; ++i) {
                Geo g; g.type = Geo::Line; g.construction = true; g.p1 = s.find(arcs[i])->center; g.p2 = f[i];
                conn << s.add(g);
                add(Constraint::Coincident, {Ref{conn[i], Start}, Ref{arcs[i], Mid}});
                add(Constraint::Coincident, {Ref{conn[i], End}, Ref{fl[i], Start}});
            }
            for (int i = 0; i < 3; ++i) add(Constraint::Perpendicular, {Ref{conn[i], Edge}, Ref{conn[i + 1], Edge}});
            out << conn;
        } else if (rad > 0) {   // concentric corners (FreeCAD case 3)
            align(fl, lines, false);
            for (int i = 0; i < 4; ++i) add(Constraint::Coincident, {Ref{arcs[i], Mid}, Ref{fa[i], Mid}});
        } else {         // corner to corner construction lines, each perpendicular to the next
            align(fl, lines, true);
            QVector<int> conn;
            for (int i = 0; i < 4; ++i) {
                Geo g; g.type = Geo::Line; g.construction = true; g.p1 = r.c[i]; g.p2 = f[i];
                conn << s.add(g);
                add(Constraint::Coincident, {Ref{conn[i], Start}, Ref{lines[i], Start}});
                add(Constraint::Coincident, {Ref{conn[i], End}, Ref{fl[i], Start}});
            }
            for (int i = 0; i < 3; ++i) add(Constraint::Perpendicular, {Ref{conn[i], Edge}, Ref{conn[i + 1], Edge}});
            out << conn;
        }
    }
    if (r.centerPoint) {
        Geo p; p.type = Geo::Point; p.construction = true; p.p1 = (r.c[0] + r.c[2]) / 2;
        const int pid = s.add(p);
        if (rad > 0) add(Constraint::Symmetric, {Ref{arcs[0], Mid}, Ref{arcs[2], Mid}, Ref{pid, Start}});
        else add(Constraint::Symmetric, {Ref{lines[0], Start}, Ref{lines[2], Start}, Ref{pid, Start}});
        out << pid;
    }
    return out;
}

QVector<int> addSlot(Sketch &s, QPointF a, QPointF b, bool construction, double r)
{
    QVector<int> ids;
    QVector<Geo> gs = slotPreview(a, b, r);
    if (gs.isEmpty()) return ids;
    for (Geo g : gs) { g.construction = construction; ids << s.add(g); }
    const int A = ids[0], B = ids[1], T = ids[2], Bo = ids[3];
    // arcA: start at top-left, end at bottom-left; arcB: start bottom-right, end top-right
    // Endpoint-to-endpoint tangency (implies the ends meet), as FreeCAD builds slots.
    s.addConstraint(make(Constraint::Tangent, {Ref{B, End}, Ref{T, Start}}));
    s.addConstraint(make(Constraint::Tangent, {Ref{T, End}, Ref{A, Start}}));
    s.addConstraint(make(Constraint::Tangent, {Ref{A, End}, Ref{Bo, Start}}));
    s.addConstraint(make(Constraint::Tangent, {Ref{Bo, End}, Ref{B, Start}}));
    s.addConstraint(make(Constraint::Equal, {Ref{A, Edge}, Ref{B, Edge}}));
    if (std::abs(a.y() - b.y()) < 1e-9) s.addConstraint(make(Constraint::Horizontal, {Ref{A, Mid}, Ref{B, Mid}}));
    else if (std::abs(a.x() - b.x()) < 1e-9) s.addConstraint(make(Constraint::Vertical, {Ref{A, Mid}, Ref{B, Mid}}));
    return ids;
}

// ---------------- fillet ----------------
static bool findCorner(const Sketch &s, const Ref &corner, Ref *e1, Ref *e2, QPointF *C)
{
    const Geo *g = s.find(corner.geo);
    if (!g || g->type != Geo::Line || !corner.isPoint()) return false;
    *C = g->point(corner.pos);
    *e1 = corner;
    for (const Geo &o : s.geometry) {
        if (o.id == g->id || o.type != Geo::Line) continue;
        for (int pos : {Start, End})
            if (QLineF(o.point(pos), *C).length() < 1e-6) { *e2 = Ref{o.id, pos}; return true; }
    }
    return false;
}

double chamferSizeForSetback(const Sketch &s, const Ref &corner, double setback)
{
    Ref e1, e2; QPointF C;
    if (!findCorner(s, corner, &e1, &e2, &C)) return setback;
    const Geo &g1 = *s.find(e1.geo), &g2 = *s.find(e2.geo);
    QPointF u1 = unit(g1.point(e1.pos == Start ? End : Start) - C), u2 = unit(g2.point(e2.pos == Start ? End : Start) - C);
    double theta = std::acos(std::clamp(dot(u1, u2), -1.0, 1.0));
    return setback * std::tan(theta / 2);   // fillet radius whose tangent points are `setback` from the corner
}

double suggestedFilletRadius(const Sketch &s, const Ref &corner)
{
    Ref e1, e2; QPointF C;
    if (!findCorner(s, corner, &e1, &e2, &C)) return 1;
    const Geo *g1 = s.find(e1.geo), *g2 = s.find(e2.geo);
    double m = std::min(len(g1->p2 - g1->p1), len(g2->p2 - g2->p1));
    double r = m * 0.2;
    double mag = std::pow(10.0, std::floor(std::log10(std::max(r, 1e-6))));
    return std::max(std::round(r / mag) * mag, 1e-3);   // a tidy number
}

// ---- FreeCAD 26.3's Fillet / Chamfer (SketchObject::fillet, Part::createFilletGeometry) ----
namespace {
// FreeCAD getDirectlyCoincidentPoints: the point and those tied to it by a Coincident.
QVector<Ref> directlyCoincident(const Sketch &s, const Ref &p)
{
    QVector<Ref> out{p};
    for (const Constraint &c : s.constraints) {
        if (c.type != Constraint::Coincident || c.refs.size() != 2) continue;
        if (c.refs[0] == p && !out.contains(c.refs[1])) out << c.refs[1];
        else if (c.refs[1] == p && !out.contains(c.refs[0])) out << c.refs[0];
    }
    return out;
}
// FreeCAD chooseFilletsEdges: two elements meeting there, else the two that aren't construction.
QVector<Ref> filletEdgesAt(const Sketch &s, const Ref &corner)
{
    QVector<Ref> all;
    for (const Ref &r : directlyCoincident(s, corner)) if (s.find(r.geo)) all << r;
    if (all.size() == 2) return all;
    QVector<Ref> out;
    for (const Ref &r : all) if (!s.find(r.geo)->construction) { out << r; if (out.size() > 2) return {}; }
    return out;
}
bool lineIntersection(QPointF o1, QPointF d1, QPointF o2, QPointF d2, QPointF *p)   // Part::find2DLinesIntersection
{
    const double det = d1.x() * d2.y() - d1.y() * d2.x();
    if (std::abs(det) < 1e-10) return false;
    const double c1 = d1.y() * o1.x() - d1.x() * o1.y(), c2 = d2.y() * o2.x() - d2.x() * o2.y();
    *p = QPointF((d1.x() * c2 - d2.x() * c1) / det, (d1.y() * c2 - d2.y() * c1) / det);
    return true;
}
QPointF toLine(QPointF p, QPointF d) { return d * (dot(p, d) / dot(d, d)) - p; }   // Base::Vector3d::ProjectToLine
QPointF normalized(QPointF v) { const double l = len(v); return l > 0 ? v / l : v; }

double suggestLinesRadius(const Geo &l1, const Geo &l2, QPointF r1, QPointF r2)   // Part::suggestFilletRadius
{
    QPointF corner;
    if (!lineIntersection(l1.p1, l1.p2 - l1.p1, l2.p1, l2.p2 - l2.p1, &corner)) return -1;
    QPointF d1 = l1.p2 - l1.p1, d2 = l2.p2 - l2.p1;
    if (dot(d1, r1 - corner) < 0) d1 = -d1;
    if (dot(d2, r2 - corner) < 0) d2 = -d2;
    const QPointF b = normalized(normalized(d1) + normalized(d2));
    const QPointF p1 = toLine(r1 - corner, d1) + r1, p2 = toLine(r2 - corner, d2) + r2;
    const QPointF n1(d1.y(), -d1.x()), n2(d2.y(), -d2.x());
    QPointF c1, c2;
    const double ra = lineIntersection(p1, n1, corner, b, &c1) ? len(p1 - c1) : -1;
    const double rb = lineIntersection(p2, n2, corner, b, &c2) ? len(p1 - c2) : -1;   // (sic: FreeCAD measures from p1)
    return std::min(ra, rb);
}

// The fillet arc as FreeCAD computes it; pos1/pos2: the end of each curve that is trimmed (Start /
// End); reverse: the arc's start lies on the first curve.
struct FilletArc { Geo arc; int pos1 = 0, pos2 = 0; bool reverse = false; };

void setArcBetween(Geo &arc, QPointF c, QPointF rad1, QPointF rad2)   // FreeCAD's start / range rules
{
    double start = std::atan2(rad1.y(), rad1.x());
    const double range = std::atan2(-rad1.y() * rad2.x() + rad1.x() * rad2.y(), rad1.x() * rad2.x() + rad1.y() * rad2.y());
    double end = start + range;
    if (end < start) std::swap(start, end);
    arc.type = Geo::Arc; arc.center = c; arc.a0 = start; arc.a1 = end;
}

bool linesFillet(const Geo &l1, const Geo &l2, QPointF ref1, QPointF ref2, double r, FilletArc *out)
{
    QPointF corner;
    if (!lineIntersection(l1.p1, l1.p2 - l1.p1, l2.p1, l2.p2 - l2.p1, &corner)) return false;
    // Part::findFilletCenter
    const QPointF dir1 = normalized(l1.p1 - l1.p2), dir2 = normalized(l2.p1 - l2.p2);
    QPointF norm1(dir1.y(), -dir1.x()), norm2(dir2.y(), -dir2.x());
    const QPointF np1 = toLine(ref1 - l1.p1, l1.p2 - l1.p1) + ref1, np2 = toLine(ref2 - l2.p1, l2.p2 - l2.p1) + ref2;
    const QPointF bis = normalized(normalized(np1 - corner) + normalized(np2 - corner));
    QPointF i1, i2;
    if (!lineIntersection(np1, norm1, corner, bis, &i1) || !lineIntersection(np2, norm2, corner, bis, &i2)) return false;
    norm1 = normalized(i1 - np1); norm2 = normalized(i2 - np2);
    QPointF center;
    if (!lineIntersection(l1.p1 + norm1 * r, dir1, l2.p1 + norm2 * r, dir2, &center)) return false;
    // Part::create2LinesFilletGeometry
    const QPointF d1 = l1.p2 - l1.p1, d2 = l2.p2 - l2.p1;
    const QPointF rad1 = toLine(center - corner, d1), rad2 = toLine(center - corner, d2);
    out->arc = Geo{}; out->arc.r = r;
    setArcBetween(out->arc, center, rad1, rad2);
    const QPointF p1 = out->arc.arcStart();
    out->pos1 = dot(center - corner, d1) > 0 ? Start : End;
    out->pos2 = dot(center - corner, d2) > 0 ? Start : End;
    out->reverse = len(toLine(p1 - corner, d1)) < len(toLine(p1 - corner, d2));
    return true;
}

Geo basisOf(const Geo &g)   // the whole curve a trimmed one lies on
{
    Geo b = g;
    if (g.type == Geo::Line) { const QPointF d = g.p2 - g.p1; b.p1 = g.p1 - d * 1e3; b.p2 = g.p2 + d * 1e3; }
    else if (g.type == Geo::Arc) b.type = Geo::Circle;
    else if (g.type == Geo::ArcOfEllipse) b.type = Geo::Ellipse;
    return b;
}

// The centre where the two curves offset by r (to the sides FreeCAD picks) cross, nearest the reference points.
bool offsetCrossing(const Geo &g1, const Geo &g2, double s1, double s2, double r, QPointF ref1, QPointF ref2, QPointF *centre)
{
    auto off = [r](const Geo &g, double side, double t) { const QPointF d = Curves::unitTangent(g, t); return Curves::value(g, t) + side * r * QPointF(d.y(), -d.x()); };
    const int N = 400;
    const double a0 = Curves::paramStart(g1), a1 = Curves::paramEnd(g1), b0 = Curves::paramStart(g2), b1 = Curves::paramEnd(g2);
    QVector<QPointF> P, Q;
    for (int i = 0; i <= N; ++i) { P << off(g1, s1, a0 + (a1 - a0) * i / N); Q << off(g2, s2, b0 + (b1 - b0) * i / N); }
    bool found = false; double best = 1e300;
    for (int i = 0; i < N; ++i)
        for (int j = 0; j < N; ++j) {
            const QPointF e = P[i + 1] - P[i], f = Q[j + 1] - Q[j];
            const double den = e.x() * f.y() - e.y() * f.x();
            if (std::abs(den) < 1e-14) continue;
            const QPointF w = Q[j] - P[i];
            const double u = (w.x() * f.y() - w.y() * f.x()) / den, v = (w.x() * e.y() - w.y() * e.x()) / den;
            if (u < -1e-9 || u > 1 + 1e-9 || v < -1e-9 || v > 1 + 1e-9) continue;
            // Newton on (t1, t2): off1(t1) = off2(t2)
            double t1 = a0 + (a1 - a0) * (i + u) / N, t2 = b0 + (b1 - b0) * (j + v) / N;
            for (int it = 0; it < 30; ++it) {
                const QPointF F = off(g1, s1, t1) - off(g2, s2, t2);
                if (len(F) < 1e-13) break;
                const double h1 = 1e-7 * std::max(1.0, std::abs(a1 - a0)), h2 = 1e-7 * std::max(1.0, std::abs(b1 - b0));
                const QPointF J1 = (off(g1, s1, t1 + h1) - off(g1, s1, t1 - h1)) / (2 * h1), J2 = -(off(g2, s2, t2 + h2) - off(g2, s2, t2 - h2)) / (2 * h2);
                const double dt = J1.x() * J2.y() - J1.y() * J2.x();
                if (std::abs(dt) < 1e-15) break;
                t1 -= (F.x() * J2.y() - F.y() * J2.x()) / dt;
                t2 -= (J1.x() * F.y() - J1.y() * F.x()) / dt;
            }
            const QPointF c = off(g1, s1, t1);
            if (len(c - off(g2, s2, t2)) > 1e-7) continue;
            const double d = len(c - ref1) + len(c - ref2);   // FreeCAD selectIntersection
            if (d < best) { best = d; *centre = c; found = true; }
        }
    return found;
}

bool curvesFillet(const Geo &c1, const Geo &c2, QPointF ref1, QPointF ref2, double radius, FilletArc *out, QString *why)
{
    const double rp1 = Curves::closestParam(c1, ref1), rp2 = Curves::closestParam(c2, ref2);
    auto close = [](QPointF a, QPointF b) { return len(a - b) < 1e-7; };   // Precision::Confusion
    QPointF i1, i2; bool have = false; int pos1 = 0, pos2 = 0;
    const QPointF s1 = c1.point(Start), e1 = c1.point(End), s2 = c2.point(Start), e2 = c2.point(End);
    if (close(s1, s2)) { i1 = s1; i2 = s2; pos1 = Start; pos2 = Start; have = true; }   // (FreeCAD's else-if order)
    else if (close(e1, s2)) { i1 = e1; i2 = s2; pos1 = End; pos2 = Start; have = true; }
    else if (close(s1, e2)) { i1 = s1; i2 = e2; pos1 = Start; pos2 = End; have = true; }
    else if (close(e1, e2)) { i1 = e1; i2 = e2; pos1 = End; pos2 = End; have = true; }
    if (!have) {   // trimmed curves: where their whole curves cross, nearest the reference points
        if (c1.type == Geo::BSpline || c2.type == Geo::BSpline) { *why = "These curves don't meet at an end point."; return false; }
        double best = 1e300;
        for (QPointF p : intersections(basisOf(c1), basisOf(c2))) {
            const double d = len(p - ref1) + len(p - ref2);
            if (d < best) { best = d; i1 = i2 = p; have = true; }
        }
        if (!have) { *why = "These curves don't cross."; return false; }
    }
    const double ip1 = Curves::closestParam(c1, i1), ip2 = Curves::closestParam(c2, i2);
    const double spc1 = Curves::paramStart(c1), spc2 = Curves::paramStart(c2);
    const QPointF r21 = ref2 - ref1;
    if (radius == 0) {   // FreeCAD's guess: where the normals at the reference points cross
        const QPointF t1 = Curves::unitTangent(c1, rp1), t2 = Curves::unitTangent(c2, rp2);
        const QPointF d1(t1.y(), -t1.x()), d2(t2.y(), -t2.x());
        const double det = -d1.x() * d2.y() + d2.x() * d1.y();
        const QPointF q1 = Curves::value(c1, rp1), q2 = Curves::value(c2, rp2);
        if (std::abs(det) < 1e-7) radius = len(r21);
        else {
            const QPointF ni((-d1.x() * d2.x() * q1.y() + d1.x() * d2.x() * q2.y() - d1.x() * d2.y() * q2.x() + d2.x() * d1.y() * q1.x()) / det,
                             (-d1.x() * d2.y() * q1.y() + d2.x() * d1.y() * q2.y() + d1.y() * d2.y() * q1.x() - d1.y() * d2.y() * q2.x()) / det);
            radius = (len(q1 - ni) + len(q2 - ni)) / 2;
        }
    }
    const QPointF td1 = Curves::derivative(c1, rp1), td2 = Curves::derivative(c2, rp2);
    const double sd1 = td1.x() * r21.y() - td1.y() * r21.x(), sd2 = td2.x() * -r21.y() - td2.y() * -r21.x();
    QPointF centre;
    if (!offsetCrossing(c1, c2, sd1 < 0 ? 1 : -1, sd2 < 0 ? 1 : -1, radius, ref1, ref2, &centre)) { *why = "No fillet of that size fits between these curves."; return false; }
    const double ro1 = Curves::closestParam(c1, centre), ro2 = Curves::closestParam(c2, centre);
    const QPointF q1 = Curves::value(c1, ro1), q2 = Curves::value(c2, ro2);
    const QPointF rad1 = q1 - centre, rad2 = q2 - centre;
    const double range = std::atan2(-rad1.y() * rad2.x() + rad1.x() * rad2.y(), rad1.x() * rad2.x() + rad1.y() * rad2.y());
    if (std::fmod(std::abs(range), 2 * M_PI) < 1e-6) { *why = "No fillet of that size fits between these curves."; return false; }
    out->arc = Geo{}; out->arc.r = len(rad1);
    setArcBetween(out->arc, centre, rad1, rad2);
    auto selectEnd = [](double ip, double rp, double sp) { return ((ip > rp && sp >= rp) || (ip < rp && sp <= rp)) ? int(Start) : int(End); };
    if (pos1 == 0) { pos1 = selectEnd(ip1, ro1, spc1); pos2 = selectEnd(ip2, ro2, spc2); }
    out->pos1 = pos1; out->pos2 = pos2;
    out->reverse = len(q1 - out->arc.arcStart()) < len(q1 - out->arc.arcEnd());
    return true;
}

// Move a curve's end to a point on it (the fillet's tangent point).
void trimEndTo(Sketch &s, int id, int pos, QPointF p)
{
    Geo *g = s.find(id);
    if (g->type == Geo::Line) { (pos == Start ? g->p1 : g->p2) = p; return; }
    const Geo before = *g;
    double t = Curves::closestParam(before, p);
    if (g->type == Geo::BSpline) {
        const Geo piece = pos == Start ? Curves::subBSpline(before, t, Curves::paramEnd(before)) : Curves::subBSpline(before, Curves::paramStart(before), t);
        g->poles = piece.poles; g->weights = piece.weights; g->knots = piece.knots; g->mults = piece.mults;
        return;
    }
    if (g->type == Geo::Arc) t = param(before, p);
    (pos == Start ? g->a0 : g->a1) = t;
}

// FreeCAD delConstraintOnPoint(geo, pos, onlyCoincident = false)
void delConstraintOnPoint(Sketch &s, const Ref &pt)
{
    Ref repl{0, Edge}; bool hasRepl = false;
    for (const Constraint &c : s.constraints)
        if (c.type == Constraint::Coincident && c.refs.size() == 2 && (c.refs[0] == pt || c.refs[1] == pt)) { repl = c.refs[0] == pt ? c.refs[1] : c.refs[0]; hasRepl = true; break; }
    QVector<int> drop;
    for (Constraint &c : s.constraints) {
        if (!c.refs.contains(pt)) {
            const bool distance = c.type == Constraint::Distance || c.type == Constraint::DistanceX || c.type == Constraint::DistanceY;
            if (distance && !c.refs.isEmpty() && c.refs[0] == Ref{pt.geo, Edge}) drop << c.id;   // a length of that curve
            continue;
        }
        bool keep = true;
        switch (c.type) {
        case Constraint::Coincident:
            if (!hasRepl || c.refs.contains(repl)) keep = false;
            else for (Ref &r : c.refs) if (r == pt) r = repl;
            break;
        case Constraint::Distance: case Constraint::DistanceX: case Constraint::DistanceY: case Constraint::Lock: {
            keep = false;
            if (hasRepl) for (Ref &r : c.refs) if (r == pt) { r = repl; keep = true; break; }
            break;
        }
        case Constraint::PointOnObject:
            keep = hasRepl && c.refs[0] == pt;
            if (keep) c.refs[0] = repl;
            break;
        case Constraint::Tangent: case Constraint::Perpendicular: case Constraint::Horizontal: case Constraint::Vertical: case Constraint::Symmetric:
            keep = false;
            break;
        default: break;
        }
        if (!keep) drop << c.id;
    }
    for (int id : drop) s.removeConstraint(id);
}

// Exchange two elements' ids (and the constraints' references to them).
void swapIds(Sketch &s, int a, int b)
{
    Geo *ga = s.find(a), *gb = s.find(b);
    ga->id = b; gb->id = a;
    for (Constraint &c : s.constraints) for (Ref &r : c.refs) { if (r.geo == a) r.geo = b; else if (r.geo == b) r.geo = a; }
}
bool blocked(const Sketch &s, int id)
{
    for (const Constraint &c : s.constraints) if (c.type == Constraint::Block && c.refs.size() == 1 && c.refs[0].geo == id) return true;
    return false;
}
} // namespace

bool filletCornerPickable(const Sketch &s, const Ref &corner)
{
    const QVector<Ref> e = filletEdgesAt(s, corner);
    if (e.size() != 2) return false;
    const Geo *a = s.find(e[0].geo), *b = s.find(e[1].geo);
    if (a->type == Geo::Line && b->type == Geo::Line) return cornerFilletRadius(s, corner) > 0;
    return true;
}

double cornerFilletRadius(const Sketch &s, const Ref &corner)
{
    const QVector<Ref> e = filletEdgesAt(s, corner);
    if (e.size() != 2) return -1;
    const Geo *a = s.find(e[0].geo), *b = s.find(e[1].geo);
    if (a->type != Geo::Line || b->type != Geo::Line) return -1;
    QPointF d1 = a->p2 - a->p1, d2 = b->p2 - b->p1;
    if (e[0].pos == End) d1 = -d1;
    if (e[1].pos == End) d2 = -d2;
    const double ang = std::acos(std::clamp(dot(d1, d2) / (len(d1) * len(d2)), -1.0, 1.0));
    return std::min(len(d1), len(d2)) * 0.2 * std::sin(ang / 2);
}

double edgesFilletRadius(const Sketch &s, int geo1, int geo2, QPointF ref1, QPointF ref2)
{
    const Geo *a = s.find(geo1), *b = s.find(geo2);
    if (!a || !b) return -1;
    if (a->type == Geo::Line && b->type == Geo::Line) return suggestLinesRadius(*a, *b, ref1, ref2);
    return 0;   // FreeCAD guesses it from the curves
}

int filletEdges(Sketch &s, int geo1, int geo2, QPointF ref1, QPointF ref2, double radius, const FilletOptions &o, QString *error)
{
    const Geo *a = s.find(geo1), *b = s.find(geo2);
    auto bounded = [](const Geo *g) { return g && (g->type == Geo::Line || g->type == Geo::Arc || g->type == Geo::ArcOfEllipse || g->isOpenConic() || (g->type == Geo::BSpline && !g->periodic)); };
    if (!bounded(a) || !bounded(b) || geo1 == geo2) { *error = "Pick two lines or open curves (not circles, ellipses or closed B-splines)."; return 0; }
    // FreeCAD: only curves sharing a point can be filleted; since FreeCAD main (#34581) through any
    // chain of coincidences and endpoint-to-endpoint tangencies (26.3: one direct Coincident)
    const bool tied = shareCoincidentPoint(s, geo1, geo2);
    if (!tied) { *error = "The two curves must meet (a coincident or end-to-end tangent point) to be filleted."; return 0; }
    if (radius < 0) { *error = "No fillet fits these lines."; return 0; }
    FilletArc f;
    QString why;
    const bool ok = (a->type == Geo::Line && b->type == Geo::Line) ? linesFillet(*a, *b, ref1, ref2, radius, &f) : curvesFillet(*a, *b, ref1, ref2, radius, &f, &why);
    if (!ok) { *error = why.isEmpty() ? "No fillet fits here." : why; return 0; }
    const bool construction = a->construction && b->construction;
    bool trim = !blocked(s, geo1) && !blocked(s, geo2);
    QPointF p1 = f.arc.arcStart(), p2 = f.arc.arcEnd();
    if (!f.reverse) std::swap(p1, p2);
    Geo arc = f.arc; arc.construction = construction;
    const int filletId = s.add(arc);
    const int fPos1 = f.reverse ? Start : End, fPos2 = f.reverse ? End : Start;
    int g1 = geo1, g2 = geo2;
    if (trim) {
        const Ref c1{geo1, f.pos1}, c2{geo2, f.pos2};
        if (o.preserveCorner) {
            // FreeCAD main (#34581) dropped the branch for curves whose picked ends are not directly
            // coincident (it freed the ends and could crash): the corner is always kept by splitting
            {
                // split each curve at the tangent point: the corner piece keeps the element's number
                // and becomes construction (with the corner's constraints); the rest is the new piece
                auto splitCorner = [&](int &id, int pos, QPointF at) {
                    const int before = s.nextId;
                    QString e;
                    if (!split(s, id, at, &e)) return false;
                    const int nid = before;   // the piece on the end side
                    if (pos == End) swapIds(s, id, nid);   // the corner piece keeps the old number
                    s.find(id)->construction = true;
                    id = nid;
                    return true;
                };
                if (!splitCorner(g1, f.pos1, p1) || !splitCorner(g2, f.pos2, p2)) { *error = "The fillet doesn't fit on these curves."; return 0; }
            }
        } else {
            delConstraintOnPoint(s, c1);
            delConstraintOnPoint(s, c2);
        }
        trimEndTo(s, g1, f.pos1, p1);
        trimEndTo(s, g2, f.pos2, p2);
        s.addConstraint(make(Constraint::Tangent, {Ref{g1, f.pos1}, Ref{filletId, fPos1}}));
        s.addConstraint(make(Constraint::Tangent, {Ref{g2, f.pos2}, Ref{filletId, fPos2}}));
    }
    if (o.chamfer) {
        Geo l; l.type = Geo::Line; l.p1 = p1; l.p2 = p2; l.construction = construction;
        const int lineId = s.add(l);
        s.addConstraint(make(Constraint::Coincident, {Ref{lineId, fPos1}, Ref{filletId, Start}}));
        s.addConstraint(make(Constraint::Coincident, {Ref{lineId, fPos2}, Ref{filletId, End}}));
        s.find(filletId)->construction = true;
        return lineId;
    }
    return filletId;
}

int filletCorner(Sketch &s, const Ref &corner, double radius, const FilletOptions &o, QString *error)
{
    const QVector<Ref> e = filletEdgesAt(s, corner);
    if (e.size() != 2) { *error = "Click a corner where two lines meet."; return 0; }
    const Geo *a = s.find(e[0].geo), *b = s.find(e[1].geo);
    if (a->type != Geo::Line || b->type != Geo::Line) {   // FreeCAD main 487bcfa1e0
        *error = "Fillet/chamfer not possible: on a point it only works between two lines. To fillet curves, select the two edges instead.";
        return 0;
    }
    if (radius < 0) radius = cornerFilletRadius(s, corner);
    if (!(radius > 0)) { *error = "No fillet fits this corner."; return 0; }
    return filletEdges(s, e[0].geo, e[1].geo, (a->p1 + a->p2) / 2, (b->p1 + b->p2) / 2, radius, o, error);
}

int fillet(Sketch &s, const Ref &corner, double r, QString *error)
{
    FilletOptions o; o.preserveCorner = false;
    return filletCorner(s, corner, r, o, error);
}

// ---------------- trim ----------------
static void derivePieces(Sketch &s, int geoId, int nid);

// After cutting a B-spline into [geoId ... | nid]: knot insertion moves the interior control
// points, so constraints on them can't hold any more and are removed. The end control points stay
// (they are the end points): the last one now belongs to the last piece.
static void remapCutSplinePoles(Sketch &s, const Geo &orig, int geoId, int lastPieceId)
{
    const int lastPole = kPoleBase + orig.poles.size() - 1;
    QVector<int> drop;
    for (Constraint &c : s.constraints)
        for (Ref &r : c.refs) {
            if (r.geo != geoId || !isPolePos(r.pos)) continue;
            if (r.pos == kPoleBase) r.pos = Start;
            else if (r.pos == lastPole) { r.geo = lastPieceId; r.pos = End; }
            else drop << c.id;
        }
    for (int id : drop) s.removeConstraint(id);
}

// A periodic B-spline being opened: all its control points move (knot insertion), so
// constraints on them are removed (as for interior control points of a cut open spline).
static void dropPolePoints(Sketch &s, int geoId)
{
    QVector<int> drop;
    for (const Constraint &c : s.constraints)
        for (const Ref &r : c.refs) if (r.geo == geoId && isPolePos(r.pos)) { drop << c.id; break; }
    for (int id : drop) s.removeConstraint(id);
}

// Knot points of a B-spline that was cut: each follows its knot to the piece that still has it
// (same parameter value); knot points cut away are deleted with their alignment.
static void remapKnotPoints(Sketch &s, const Geo &orig, int geoId, const QVector<int> &pieces)
{
    QVector<int> gone;
    for (Constraint &c : s.constraints) {
        if (c.type != Constraint::InternalAlignment || c.alignment != Constraint::BSplineKnotPoint || c.refs.size() != 2 || c.refs[1].geo != geoId) continue;
        const double k = orig.knots.value(c.alignIndex);
        const double period = orig.periodic ? orig.knots.back() - orig.knots.front() : 0;
        bool found = false;
        for (int pid : pieces) {
            const Geo *piece = s.find(pid);
            for (int j = 0; piece && !found && j < piece->knots.size(); ++j)
                for (double shift : {0.0, period, -period})   // an opened periodic curve runs past its period
                    if (!found && std::abs(piece->knots[j] - (k + shift)) < 1e-9) { c.refs[1].geo = pid; c.alignIndex = j; found = true; }
            if (found) break;
        }
        if (!found) gone << c.refs[0].geo;
    }
    for (int id : gone) s.remove(id);
}

bool trim(Sketch &s, int geoId, QPointF click, QString *error)
{
    const Geo *gp = s.find(geoId);
    if (!gp || !gp->isCurve()) { *error = "Click a line, circle, arc, ellipse or B-spline."; return false; }
    const Geo g = *gp;
    // All cut parameters along g (its own ellipse helpers don't cut it).
    const QVector<int> ownHelpers = ellipseHelpers(s, geoId);
    QVector<double> cuts;
    for (const Geo &o : s.geometry) {
        if (o.id == geoId || o.type == Geo::Point || ownHelpers.contains(o.id)) continue;
        for (QPointF p : intersections(g, o)) {
            double t = param(g, p);
            if (g.type == Geo::Line && (t < 1e-7 || t > 1 - 1e-7)) continue;   // touching at its own ends
            if ((g.type == Geo::Arc || g.type == Geo::ArcOfEllipse || g.isOpenConic()) && (t < g.a0 + 1e-7 || t > g.a1 - 1e-7)) continue;
            if (g.type == Geo::BSpline && !g.periodic && (t < Curves::paramStart(g) + 1e-7 || t > Curves::paramEnd(g) - 1e-7)) continue;
            cuts << t;
        }
    }
    std::sort(cuts.begin(), cuts.end());
    cuts.erase(std::unique(cuts.begin(), cuts.end(), [](double x, double y) { return std::abs(x - y) < 1e-9; }), cuts.end());
    const double tc = param(g, click);

    if (cuts.isEmpty()) { s.remove(geoId); return true; }   // nothing cuts it: delete

    if (g.type == Geo::BSpline && g.periodic) {   // as a circle: keep all but the gap around the click
        if (cuts.size() < 2) { s.remove(geoId); return true; }
        const double k0 = Curves::paramStart(g), period = Curves::paramEnd(g) - k0;
        auto wrap = [&](double t) { return k0 + std::fmod(std::fmod(t - k0, period) + period, period); };
        const double c = wrap(tc);
        QVector<double> cn; for (double t : cuts) cn << wrap(t);
        std::sort(cn.begin(), cn.end());
        cn.erase(std::unique(cn.begin(), cn.end(), [](double x, double y) { return std::abs(x - y) < 1e-9; }), cn.end());
        if (cn.size() > 1 && cn.last() - cn.first() > period - 1e-9) cn.removeLast();   // the seam, twice
        if (cn.size() < 2) { s.remove(geoId); return true; }
        double before = cn.last() - period, after = cn.first();
        for (double t : cn) if (t <= c) before = t;
        for (int i = cn.size() - 1; i >= 0; --i) if (cn[i] > c) after = cn[i];
        if (after <= before) after += period;
        // Open the curve at 'after' (the cut past the click); keep it up to 'before' one turn later.
        const Geo open = Curves::unwrapPeriodic(g, after);
        const double a = Curves::paramStart(open), end = a + std::fmod(std::fmod(before - a, period) + period, period);
        const Geo piece = Curves::subBSpline(open, a, end);
        dropPolePoints(s, geoId);
        Geo *m = s.find(geoId);
        m->periodic = false; m->poles = piece.poles; m->weights = piece.weights; m->knots = piece.knots; m->mults = piece.mults; m->degree = piece.degree;
        Geo openRef = open; openRef.id = geoId;
        cleanupPointsOn(s, openRef, geoId, a, end, 0, 0, 0);
        remapKnotPoints(s, g, geoId, {geoId});
        attachEnd(s, Ref{geoId, Start}, Curves::value(open, a), {geoId});
        attachEnd(s, Ref{geoId, End}, Curves::value(open, end), {geoId});
        return true;
    }
    if (g.type == Geo::Circle || g.type == Geo::Ellipse) {
        if (cuts.size() < 2) { s.remove(geoId); return true; }
        // Keep the circle except the gap between the two cuts around the click (cyclic).
        double c = norm2pi(tc);
        QVector<double> cn; for (double t : cuts) cn << norm2pi(t);
        std::sort(cn.begin(), cn.end());
        double before = cn.last() - 2 * M_PI, after = cn.first();
        for (double t : cn) { if (t <= c) before = t; }
        for (int i = cn.size() - 1; i >= 0; --i) if (cn[i] > c) after = cn[i];
        if (after <= before) after += 2 * M_PI;
        Geo *m = s.find(geoId);
        m->type = g.type == Geo::Circle ? Geo::Arc : Geo::ArcOfEllipse; m->a0 = after; m->a1 = before + 2 * M_PI;
        while (m->a1 - m->a0 > 2 * M_PI) m->a1 -= 2 * M_PI;
        while (m->a1 <= m->a0) m->a1 += 2 * M_PI;
        const Geo arc = *m;
        cleanupPointsOn(s, g, geoId, arc.a0, arc.a1, 0, 0, 0);
        attachEnd(s, Ref{geoId, Start}, arc.point(Start), {geoId});
        attachEnd(s, Ref{geoId, End}, arc.point(End), {geoId});
        return true;
    }

    // Line, arc or B-spline: interval [lo, hi] around the click.
    const double t0 = Curves::paramStart(g), t1 = Curves::paramEnd(g);
    double lo = t0, hi = t1;
    for (double t : cuts) { if (t < tc) lo = t; }
    for (int i = cuts.size() - 1; i >= 0; --i) if (cuts[i] > tc) hi = cuts[i];
    const bool cutLo = lo > t0, cutHi = hi < t1;

    auto setRange = [&](Geo *m, double a, double b) {
        if (m->type == Geo::Line) { QPointF A = at(g, a), B = at(g, b); m->p1 = A; m->p2 = B; }
        else if (m->type == Geo::BSpline) { Geo piece = Curves::subBSpline(g, a, b); m->poles = piece.poles; m->weights = piece.weights; m->knots = piece.knots; m->mults = piece.mults; }
        else { m->a0 = a; m->a1 = b; }
    };
    if (g.type == Geo::BSpline) remapCutSplinePoles(s, g, geoId, cutLo && cutHi ? 0 : geoId);
    if (cutLo && cutHi) {   // middle piece: split into two
        Geo copy = g; copy.name.clear();
        int nid = s.add(copy);
        if (g.type == Geo::BSpline)   // the end (last pole) belongs to the second piece
            for (Constraint &c : s.constraints) for (Ref &r : c.refs) if (r.geo == 0 && r.pos == End) r.geo = nid;
        // Constraints on the old End move to the new element's End.
        for (Constraint &c : s.constraints)
            for (Ref &r : c.refs) if (r.geo == geoId && r.pos == End) r.geo = nid;
        setRange(s.find(geoId), t0, lo);
        setRange(s.find(nid), hi, t1);
        cleanupPointsOn(s, g, geoId, t0, lo, nid, hi, t1);
        if (g.type == Geo::BSpline) remapKnotPoints(s, g, geoId, {geoId, nid});
        // As FreeCAD 1.1.2: a line's pieces get its horizontal/vertical, an arc's pieces share the
        // centre. Nothing else ties them (they may drift apart once the cut ends are freed).
        if (g.type == Geo::Line) {
            derivePieces(s, geoId, nid);
        } else if (g.type != Geo::BSpline) {
            s.addConstraint(make(Constraint::Coincident, {Ref{geoId, Mid}, Ref{nid, Mid}}));
            if (g.isConic() || g.isOpenConic()) s.addConstraint(make(Constraint::Equal, {Ref{geoId, Edge}, Ref{nid, Edge}}));   // FreeCAD: conics also equal
        }
        attachEnd(s, Ref{geoId, End}, at(g, lo), {geoId, nid});
        attachEnd(s, Ref{nid, Start}, at(g, hi), {geoId, nid});
        return true;
    }
    if (cutLo) {          // remove the end part
        dropPointConstraints(s, geoId, End);
        setRange(s.find(geoId), t0, lo);
        cleanupPointsOn(s, g, geoId, t0, lo, 0, 0, 0);
        if (g.type == Geo::BSpline) remapKnotPoints(s, g, geoId, {geoId});
        attachEnd(s, Ref{geoId, End}, at(g, lo), {geoId});
    } else {              // remove the start part
        dropPointConstraints(s, geoId, Start);
        setRange(s.find(geoId), hi, t1);
        cleanupPointsOn(s, g, geoId, hi, t1, 0, 0, 0);
        if (g.type == Geo::BSpline) remapKnotPoints(s, g, geoId, {geoId});
        attachEnd(s, Ref{geoId, Start}, at(g, hi), {geoId});
    }
    return true;
}

// ---------------- split ----------------
// FreeCAD's deriveConstraintsForPieces, for a line cut into [geoId | nid]: a length becomes the
// distance between the outer ends; direction constraints (horizontal, vertical, parallel, angle to
// the axis) apply to both pieces.
static void derivePieces(Sketch &s, int geoId, int nid)
{
    QVector<Constraint> add;
    for (Constraint &c : s.constraints) {
        const bool onEdge = c.refs.size() == 1 && c.refs[0] == Ref{geoId, Edge};
        if (onEdge && (c.type == Constraint::Distance || c.type == Constraint::DistanceX || c.type == Constraint::DistanceY)) {
            c.refs = {Ref{geoId, Start}, Ref{nid, End}};
            continue;
        }
        if (onEdge && (c.type == Constraint::Horizontal || c.type == Constraint::Vertical || c.type == Constraint::Angle)) {
            Constraint k = c; k.refs = {Ref{nid, Edge}}; k.name.clear(); k.expression.clear(); add << k;
        } else if (c.type == Constraint::Parallel && c.refs.size() == 2 && (c.refs[0] == Ref{geoId, Edge} || c.refs[1] == Ref{geoId, Edge})) {
            Constraint k = c;
            for (Ref &r : k.refs) if (r == Ref{geoId, Edge}) r.geo = nid;
            k.name.clear(); add << k;
        }
    }
    for (const Constraint &k : std::as_const(add)) s.addConstraint(k);
}

// FreeCAD 26.3's deriveConstraintsForPieces for split (assumeTangency): the pieces are held in line
// by a tangency, so a length becomes the distance between the outer ends, direction constraints stay
// on the first piece only, and a tangency / perpendicularity to another curve goes to the first
// piece that touches that curve.
static void deriveSplitPieces(Sketch &s, const Geo &orig, int geoId, int nid)
{
    QVector<int> drop;
    for (Constraint &c : s.constraints) {
        const bool onEdge = c.refs.size() == 1 && c.refs[0] == Ref{geoId, Edge};
        if (onEdge && orig.type == Geo::Line && (c.type == Constraint::Distance || c.type == Constraint::DistanceX || c.type == Constraint::DistanceY)) {
            c.refs = {Ref{geoId, Start}, Ref{nid, End}};
            continue;
        }
        if ((c.type == Constraint::Tangent || c.type == Constraint::Perpendicular) && c.refs.size() == 2) {
            const int k = c.refs[0] == Ref{geoId, Edge} ? 0 : c.refs[1] == Ref{geoId, Edge} ? 1 : -1;
            if (k < 0) continue;
            const Geo *other = std::as_const(s).find(c.refs[1 - k].geo);
            if (!other || !other->isCurve()) continue;
            auto touches = [&](int piece) {
                for (const Constraint &d : std::as_const(s.constraints)) {
                    if (d.type != Constraint::Coincident) continue;
                    bool a = false, b = false;
                    for (const Ref &r : d.refs) { a |= r.geo == piece; b |= r.geo == other->id; }
                    if (a && b) return true;
                }
                return !intersections(*std::as_const(s).find(piece), *other).isEmpty();
            };
            if (touches(geoId)) continue;
            if (touches(nid)) { c.refs[k].geo = nid; continue; }
            drop << c.id;
        }
    }
    for (int id : drop) s.removeConstraint(id);
}

bool split(Sketch &s, int geoId, QPointF click, QString *error)
{
    const Geo *gp = s.find(geoId);
    if (!gp) { *error = "Click a line or an arc."; return false; }
    const Geo g = *gp;
    if (!g.isCurve()) { *error = "Click a line, circle, arc, ellipse or B-spline."; return false; }
    if (g.type == Geo::BSpline && g.periodic) {   // as FreeCAD: one open curve from the click round to it
        const double t = Curves::closestParam(g, click);
        const Geo open = Curves::unwrapPeriodic(g, t);
        dropPolePoints(s, geoId);
        Geo *m = s.find(geoId);
        m->periodic = false; m->poles = open.poles; m->weights = open.weights; m->knots = open.knots; m->mults = open.mults;
        remapKnotPoints(s, g, geoId, {geoId});
        return true;
    }
    if (g.type == Geo::Circle || g.type == Geo::Ellipse) {   // FreeCAD: a split circle becomes a full arc starting and ending at the click
        double a = g.type == Geo::Circle ? std::atan2(click.y() - g.center.y(), click.x() - g.center.x()) : ellipseParam(g, click);
        Geo *m = s.find(geoId);
        m->type = g.type == Geo::Circle ? Geo::Arc : Geo::ArcOfEllipse;
        m->a0 = a; m->a1 = a + 2 * M_PI;
        return true;
    }
    const double t0 = Curves::paramStart(g), t1 = Curves::paramEnd(g);
    double t = param(g, click);
    if (g.type == Geo::Line) t = std::clamp(t, 0.0, 1.0);
    const double span = t1 - t0;
    if (t < t0 + span * 1e-4 || t > t1 - span * 1e-4) { *error = "Click away from the end points."; return false; }
    int nid = s.add(g);
    s.find(nid)->name.clear();
    for (Constraint &c : s.constraints)
        for (Ref &r : c.refs) if (r.geo == geoId && r.pos == End) r.geo = nid;
    if (g.type == Geo::BSpline) remapCutSplinePoles(s, g, geoId, nid);
    auto setRange = [&](Geo *m, double a, double b) {
        if (m->type == Geo::Line) { m->p1 = at(g, a); m->p2 = at(g, b); }
        else if (m->type == Geo::BSpline) { Geo piece = Curves::subBSpline(g, a, b); m->poles = piece.poles; m->weights = piece.weights; m->knots = piece.knots; m->mults = piece.mults; }
        else { m->a0 = a; m->a1 = b; }
    };
    setRange(s.find(geoId), t0, t);
    setRange(s.find(nid), t, t1);
    cleanupPointsOn(s, g, geoId, t0, t, nid, t, t1, true);
    if (g.type == Geo::BSpline) remapKnotPoints(s, g, geoId, {geoId, nid});
    deriveSplitPieces(s, g, geoId, nid);
    if (g.type == Geo::Line || g.type == Geo::BSpline) {
        // FreeCAD 26.3: a line's or B-spline's pieces are joined by a tangency (1.1.2: coincidence)
        s.addConstraint(make(Constraint::Tangent, {Ref{geoId, End}, Ref{nid, Start}}));
    } else {   // arcs and arcs of conics: ends coincident, same centre; conics also equal (26.3)
        s.addConstraint(make(Constraint::Coincident, {Ref{geoId, End}, Ref{nid, Start}}));
        s.addConstraint(make(Constraint::Coincident, {Ref{geoId, Mid}, Ref{nid, Mid}}));
        if (g.isConic() || g.isOpenConic()) s.addConstraint(make(Constraint::Equal, {Ref{geoId, Edge}, Ref{nid, Edge}}));
    }
    return true;
}

// ---------------- extend ----------------
bool extend(Sketch &s, int geoId, QPointF click, QString *error)
{
    const Geo *gp = s.find(geoId);
    if (!gp || (gp->type != Geo::Line && gp->type != Geo::Arc)) { *error = "Click near the end of a line or an arc."; return false; }
    const Geo g = *gp;
    const bool atEnd = QLineF(click, g.type == Geo::Line ? g.p2 : g.arcEnd()).length() < QLineF(click, g.type == Geo::Line ? g.p1 : g.arcStart()).length();
    double best = 1e300; QPointF hit;
    for (const Geo &o : s.geometry) {
        if (o.id == geoId || o.type == Geo::Point) continue;
        for (QPointF p : rawIntersections(g, o)) {
            if (!within(o, p)) continue;
            double d;
            if (g.type == Geo::Line) {
                double t = param(g, p);
                d = atEnd ? t - 1 : -t;                       // distance beyond the chosen end (in line lengths)
            } else {
                double a = std::atan2(p.y() - g.center.y(), p.x() - g.center.x());
                d = atEnd ? norm2pi(a - g.a1) : norm2pi(g.a0 - a);   // angle beyond the chosen end
                if (d > 2 * M_PI - (g.a1 - g.a0) - 1e-9) continue;   // would wrap over the arc itself
            }
            if (d > 1e-7 && d < best) { best = d; hit = p; }
        }
    }
    if (best == 1e300) { *error = "Nothing to extend to in that direction."; return false; }
    const int pos = atEnd ? End : Start;
    dropPointConstraints(s, geoId, pos);
    Geo *m = s.find(geoId);
    if (m->type == Geo::Line) (atEnd ? m->p2 : m->p1) = hit;
    else if (atEnd) m->a1 += best; else m->a0 -= best;
    attachEnd(s, Ref{geoId, pos}, hit, {geoId});
    return true;
}

Geo extendPreview(const Geo &g, bool fromStart, QPointF c, int *movedPos)
{
    Geo out = g;
    if (g.type == Geo::Line) {
        // FreeCAD DrawSketchHandlerExtend: project the cursor on the line. Inside the line the picked
        // end follows (shortening); outside, the nearest end follows (extending).
        QPointF d = g.p2 - g.p1;
        double L2 = std::max(dot(d, d), 1e-18), t = dot(c - g.p1, d) / L2;
        QPointF proj = g.p1 + d * t;
        bool start = (t >= 0 && t <= 1) ? fromStart : t < 0;
        if (start) out.p1 = proj; else out.p2 = proj;
        if (QLineF(out.p1, out.p2).length() < 1e-6) out = g;   // don't collapse
        *movedPos = start ? Start : End;
        return out;
    }
    if (g.type == Geo::Arc) {
        double a = std::atan2(c.y() - g.center.y(), c.x() - g.center.x());
        if (fromStart) { out.a0 = g.a1 - norm2pi(g.a1 - a); if (g.a1 - out.a0 < 1e-6) out.a0 = g.a0; }
        else { out.a1 = g.a0 + norm2pi(a - g.a0); if (out.a1 - g.a0 < 1e-6) out.a1 = g.a1; }
        *movedPos = fromStart ? Start : End;
        return out;
    }
    *movedPos = Edge;
    return out;
}

// ---------------- mirror ----------------
// The helper (axis line or focus point) aligned to a conic with one of the given alignments.
static int alignedHelper(const Sketch &s, int conic, std::initializer_list<int> alignments)
{
    for (const Constraint &c : s.constraints)
        if (c.type == Constraint::InternalAlignment && c.refs.size() == 2 && c.refs[1].geo == conic)
            for (int a : alignments) if (c.alignment == a) return c.refs[0].geo;
    return 0;
}

QVector<int> mirror(Sketch &s, const QVector<int> &geosIn, const Ref &axis, QString *error, bool symmetryConstraints)
{
    // Follows FreeCAD's SketchObject::addSymmetric (Sketcher "Symmetry" tool).
    QVector<int> out;
    const Geo *ag = std::as_const(s).find(axis.geo);   // const find: includes the origin and the axes
    const bool aboutLine = !axis.isPoint();
    if (!ag || (aboutLine && ag->type != Geo::Line)) { *error = "The last selected item must be a line or a point to mirror about."; return out; }
    const QPointF A = aboutLine ? ag->p1 : ag->point(axis.pos);
    const QPointF U = aboutLine ? unit(ag->p2 - ag->p1) : QPointF();
    auto R = [&](QPointF p) { QPointF d = p - A; return aboutLine ? A + 2 * dot(d, U) * U - d : 2 * A - p; };
    auto onReference = [&](QPointF p) {
        if (!aboutLine) return std::hypot(p.x() - A.x(), p.y() - A.y()) < 1e-7;
        QPointF d = p - A;
        return std::abs(d.x() * U.y() - d.y() * U.x()) < 1e-7;
    };
    // Can direction-bound constraints (horizontal/vertical) be kept on the copies?
    bool axisAligned = isAxis(axis.geo) || !aboutLine;
    for (const Constraint &c : s.constraints)
        if ((c.type == Constraint::Horizontal || c.type == Constraint::Vertical) && c.refs.size() == 1 && c.refs[0].geo == axis.geo)
            axisAligned = true;

    QVector<int> geos;
    QSet<int> helperIds;   // ellipse axis/focus helpers: recreated with the mirrored ellipse
    for (int id : geosIn) if (const Geo *g = s.find(id); g && (g->isConic() || g->isOpenConic())) for (int h : ellipseHelpers(s, id)) helperIds.insert(h);
    for (int id : textsWithHandles(s, geosIn)) if (id != axis.geo && !isAxis(id) && s.find(id) && !geos.contains(id) && !helperIds.contains(id)) geos << id;
    std::sort(geos.begin(), geos.end());
    QHash<int, int> map;          // original id -> copy id
    QSet<int> inverted;           // arcs mirrored about a line run the other way: start <-> end
    for (int id : geos) {
        const Geo *src = s.find(id);
        Geo m = *src;
        m.name.clear();
        switch (src->type) {
        case Geo::Point: m.p1 = R(src->p1); break;
        case Geo::Line: m.p1 = R(src->p1); m.p2 = R(src->p2); break;
        case Geo::Circle: m.center = R(src->center); break;
        case Geo::Arc: {
            m.center = R(src->center);
            QPointF a = aboutLine ? R(src->arcEnd()) : R(src->arcStart());
            m.a0 = std::atan2(a.y() - m.center.y(), a.x() - m.center.x());
            m.a1 = m.a0 + (src->a1 - src->a0);
            if (aboutLine) inverted.insert(id);
            break;
        }
        case Geo::Ellipse: case Geo::ArcOfEllipse: {
            // Reflection about a line at angle th: major axis at 2 th - rot, parameter u -> -u (the
            // arc runs the other way). About a point: rotated by 180 degrees, same parameters.
            m.center = R(src->center);
            if (aboutLine) {
                const double th = std::atan2(U.y(), U.x());
                m.rot = 2 * th - src->rot;
                if (src->type == Geo::ArcOfEllipse) { m.a0 = -src->a1; m.a1 = -src->a0; inverted.insert(id); }
            } else m.rot = src->rot + M_PI;
            break;
        }
        case Geo::ArcOfHyperbola: case Geo::ArcOfParabola:   // as arcs of ellipse: u -> -u about a line
            m.center = R(src->center);
            if (aboutLine) {
                const double th = std::atan2(U.y(), U.x());
                m.rot = 2 * th - src->rot;
                m.a0 = -src->a1; m.a1 = -src->a0; inverted.insert(id);
            } else m.rot = src->rot + M_PI;
            break;
        case Geo::BSpline:
            for (QPointF &q : m.poles) q = R(q);
            break;
        case Geo::Text:
            m.p1 = R(src->p1);
            break;
        }
        map[id] = (src->isConic() || src->isOpenConic()) && !ellipseHelpers(s, id).isEmpty() ? addEllipse(s, m) : s.add(m);
        out << map[id];
    }
    rebindTexts(s, map);
    auto mapRef = [&](Ref r) {
        if (inverted.contains(r.geo)) { if (r.pos == Start) r.pos = End; else if (r.pos == End) r.pos = Start; }
        r.geo = map.value(r.geo);
        return r;
    };

    // Copy the constraints among the mirrored elements.
    QVector<Constraint> add;
    QSet<int> tangentKept;   // arcs placed by one kept endpoint tangency instead of an Equal (see below)
    for (const Constraint &c : std::as_const(s.constraints)) {
        if (c.refs.isEmpty() || !map.contains(c.refs[0].geo)) continue;
        bool allIn = true;
        for (const Ref &r : c.refs) if (!map.contains(r.geo)) allIn = false;
        const bool endpoints = c.refs.size() == 2 && c.refs[0].isPoint() && c.refs[1].isPoint();
        if (c.type == Constraint::RigidGroup) {   // the copies form the same rigid group
            if (allIn) { Constraint k = c; for (Ref &r : k.refs) r = mapRef(r); add << k; }
            continue;
        }
        if (symmetryConstraints) {
            // Only the topology is copied (the symmetry fixes the rest); endpoint tangency or
            // perpendicularity becomes a plain coincidence, or the angle would be fixed twice.
            if (!allIn || !(c.type == Constraint::Coincident
                            || ((c.type == Constraint::Tangent || c.type == Constraint::Perpendicular) && endpoints))) continue;
        }
        if (!allIn) continue;
        Constraint k = c;
        k.name.clear();
        k.expression.clear();
        k.orientation = Constraint::OrientNone;   // a mirror swaps sides: read again from the copy (FreeCAD 26.3)
        if (c.refs.size() == 1) {
            if (c.type == Constraint::Lock || c.type == Constraint::DistanceX || c.type == Constraint::DistanceY) continue;
            if (!axisAligned && (c.type == Constraint::Horizontal || c.type == Constraint::Vertical)) continue;
            if (c.type == Constraint::Angle && aboutLine) continue;   // an angle to the axis changes in a mirror
        } else if (c.refs.size() == 2) {
            static const QSet<int> kept = {Constraint::Coincident, Constraint::Perpendicular, Constraint::Parallel,
                                           Constraint::Tangent, Constraint::Distance, Constraint::Equal,
                                           Constraint::Angle, Constraint::PointOnObject};
            if (!kept.contains(c.type)) continue;
        }
        if (symmetryConstraints && (c.type == Constraint::Tangent || c.type == Constraint::Perpendicular)) {
            // One endpoint tangency per arc is kept: with both ends fixed by the symmetry it places
            // the arc's centre. (FreeCAD uses an Equal, which is singular for a half circle, as the
            // ends of a slot, and nudges the copy to hide it.)
            int arc = 0;
            for (const Ref &r : c.refs) if (const Geo *g = s.find(r.geo); g && g->type == Geo::Arc && !tangentKept.contains(r.geo)) { arc = r.geo; break; }
            if (c.type == Constraint::Tangent && arc) tangentKept.insert(arc);
            else k.type = Constraint::Coincident;
        }
        for (Ref &r : k.refs) r = mapRef(r);
        if (c.type == Constraint::Angle && c.refs.size() >= 2 && aboutLine)   // a mirror reverses the turn
            std::swap(k.refs[0], k.refs[1]);
        add << k;
    }

    if (symmetryConstraints) {
        // Points already joined by coincidence share one symmetry (FreeCAD's coincidence groups).
        QHash<QPair<int, int>, QPair<int, int>> parent;
        std::function<QPair<int, int>(QPair<int, int>)> root = [&](QPair<int, int> p) {
            auto it = parent.find(p);
            if (it == parent.end() || it.value() == p) return p;
            QPair<int, int> r = root(it.value());
            parent[p] = r;
            return r;
        };
        for (const Constraint &c : std::as_const(s.constraints))   // endpoint tangency / perpendicularity joins too
            if (c.refs.size() == 2 && c.refs[0].isPoint() && c.refs[1].isPoint()
                && (c.type == Constraint::Coincident || c.type == Constraint::Tangent || c.type == Constraint::Perpendicular)) {
                auto a = root({c.refs[0].geo, c.refs[0].pos}), b = root({c.refs[1].geo, c.refs[1].pos});
                if (a != b) parent[a] = b;
            }
        QSet<QPair<int, int>> done;
        auto sym = [&](int id, int pos) {
            const QPair<int, int> key = root({id, pos});
            if (done.contains(key)) return;
            const Ref orig{id, pos}, copy = mapRef(orig);
            if (onReference(std::as_const(s).pointAt(orig))) add << make(Constraint::Coincident, {orig, copy});
            else add << make(Constraint::Symmetric, {orig, copy, axis});
            done.insert(key);
        };
        // Arcs first: their ends place their centres, so a circle or point joined to an arc's
        // centre needs no symmetry of its own.
        QVector<int> order = geos;
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return (s.find(a)->type == Geo::Arc) > (s.find(b)->type == Geo::Arc); });
        const QHash<int, int> rigidMember = s.rigidHandleMap();
        for (int id : order) {
            const Geo *src = s.find(id);
            if (rigidMember.contains(id)) continue;   // a rigid group's member follows its (mirrored) handle
            switch (src->type) {
            case Geo::Point: sym(id, Start); break;
            case Geo::Line: sym(id, Start); sym(id, End); break;
            case Geo::Circle:
                add << make(Constraint::Equal, {Ref{id, Edge}, Ref{map[id], Edge}});
                sym(id, Mid);
                break;
            case Geo::Arc:   // equal radius (or a kept tangency) + both ends: the centre follows
                if (!tangentKept.contains(id)) add << make(Constraint::Equal, {Ref{id, Edge}, Ref{map[id], Edge}});
                sym(id, Start); sym(id, End);
                done.insert(root({id, Mid}));
                break;
            case Geo::ArcOfEllipse: case Geo::ArcOfHyperbola: case Geo::ArcOfParabola:
            case Geo::Ellipse: {
                // FreeCAD: Equal + symmetric centre (ellipse) or ends (arcs), which leaves the copy's
                // rotation (or one more value) free. With the axis helpers there: symmetric centre,
                // focus (ellipse) or ends (arcs), and equal minor axes, which fixes the copy fully.
                const int mo = alignedHelper(s, id, {Constraint::EllipseMinorDiameter, Constraint::HyperbolaMinor});
                const int mc = alignedHelper(s, map[id], {Constraint::EllipseMinorDiameter, Constraint::HyperbolaMinor});
                const int fo = alignedHelper(s, id, {Constraint::EllipseFocus1}), fc = alignedHelper(s, map[id], {Constraint::EllipseFocus1});
                const bool parabola = src->type == Geo::ArcOfParabola && !ellipseHelpers(s, map[id]).isEmpty();
                if (parabola) { sym(id, Mid); sym(id, Start); sym(id, End); break; }
                if (mo && mc && (src->type != Geo::Ellipse || (fo && fc))) {
                    add << make(Constraint::Equal, {Ref{mo, Edge}, Ref{mc, Edge}});
                    sym(id, Mid);
                    if (src->type == Geo::Ellipse) add << make(Constraint::Symmetric, {Ref{fo, Start}, Ref{fc, Start}, axis});
                    else { sym(id, Start); sym(id, End); }
                    break;
                }
                add << make(Constraint::Equal, {Ref{id, Edge}, Ref{map[id], Edge}});
                if (src->type == Geo::Ellipse) sym(id, Mid);
                else { sym(id, Start); sym(id, End); }
                break;
            }
            case Geo::BSpline:   // every control point (FreeCAD adds none for B-splines)
                for (int k = 0; k < src->poles.size(); ++k) sym(id, kPoleBase + k);
                break;
            case Geo::Text:   // placed from its handle line, which has its own symmetry
                if (!src->textHandle) sym(id, Start);
                break;
            }
        }
    }
    for (const Constraint &c : std::as_const(add)) s.addConstraint(c);
    if (out.isEmpty()) *error = "Select the elements to mirror, then (last) the line or point to mirror about.";
    return out;
}

// ---------------- 3-point arc, arc slot ----------------
bool arc3Points(QPointF a, QPointF b, QPointF m, Geo *arc, bool *aIsStart)
{
    const double d = 2 * (a.x() * (b.y() - m.y()) + b.x() * (m.y() - a.y()) + m.x() * (a.y() - b.y()));
    if (std::abs(d) < 1e-12 * std::max(1.0, dot(b - a, b - a))) return false;
    const double A = dot(a, a), B = dot(b, b), M = dot(m, m);
    QPointF c((A * (b.y() - m.y()) + B * (m.y() - a.y()) + M * (a.y() - b.y())) / d,
              (A * (m.x() - b.x()) + B * (a.x() - m.x()) + M * (b.x() - a.x())) / d);
    auto ang = [&](QPointF p) { return std::atan2(p.y() - c.y(), p.x() - c.x()); };
    const double ta = ang(a), tb = ang(b), tm = ang(m);
    // counter-clockwise from a to b passes m?  then a is the start
    const bool ccw = norm2pi(tm - ta) < norm2pi(tb - ta);
    arc->type = Geo::Arc; arc->center = c; arc->r = len(a - c);
    arc->a0 = ccw ? ta : tb;
    arc->a1 = arc->a0 + norm2pi(ccw ? tb - ta : ta - tb);
    if (aIsStart) *aIsStart = ccw;
    return arc->a1 - arc->a0 > 1e-9;
}

QVector<Geo> arcSlotPreview(QPointF c, double R, double start, double sweep, double w)
{
    // As FreeCAD (DrawSketchHandlerArcSlot): outer arc, cap at its start, cap at its end, inner arc.
    // Arcs run counter-clockwise from a0 to a1 whichever way the slot was drawn.
    QVector<Geo> out;
    if (R <= 0 || std::abs(sweep) < 1e-9 || w <= 0) return out;
    const double a0 = sweep < 0 ? start + sweep : start, a1 = sweep < 0 ? start : start + sweep;
    auto arc = [](QPointF cc, double r, double x0, double x1) { Geo g; g.type = Geo::Arc; g.center = cc; g.r = r; g.a0 = x0; g.a1 = x1; return g; };
    const QPointF p0 = c + R * QPointF(std::cos(a0), std::sin(a0)), p1 = c + R * QPointF(std::cos(a1), std::sin(a1));
    out << arc(c, R + w, a0, a1);
    out << arc(p0, w, a0 + M_PI, a0 + 2 * M_PI);   // bulges backwards at the start
    out << arc(p1, w, a1, a1 + M_PI);               // and forwards at the end
    if (R - w > 1e-9) out << arc(c, R - w, a0, a1);
    return out;
}

QVector<int> addArcSlot(Sketch &s, QPointF c, double R, double start, double sweep, double w, bool construction)
{
    QVector<Geo> g = arcSlotPreview(c, R, start, sweep, w);
    QVector<int> ids;
    if (g.size() < 3) return ids;
    for (Geo &x : g) { x.construction = construction; ids << s.add(x); }
    // outer arc ends meet the caps; cap ends meet the inner arc (or the centre when it vanishes)
    auto tan = [&](Ref a, Ref b) { s.addConstraint(make(Constraint::Tangent, {a, b})); };
    auto at = [&](int id, int pos) { return Ref{id, pos}; };
    // cap at the outer arc's start: ids[1]; at its end: ids[2] (arcSlotPreview orders them so)
    auto join = [&](int capId, QPointF p) {   // tangent at whichever cap end touches p
        const Geo *cap = s.find(capId);
        return len(cap->arcStart() - p) < len(cap->arcEnd() - p) ? Start : End;
    };
    const Geo outer = *s.find(ids[0]);
    tan(at(ids[0], Start), at(ids[1], join(ids[1], outer.arcStart())));
    tan(at(ids[0], End), at(ids[2], join(ids[2], outer.arcEnd())));
    if (ids.size() == 4) {
        const Geo inner = *s.find(ids[3]);
        s.addConstraint(make(Constraint::Coincident, {at(ids[0], Mid), at(ids[3], Mid)}));
        tan(at(ids[3], Start), at(ids[1], join(ids[1], inner.arcStart())));
        tan(at(ids[3], End), at(ids[2], join(ids[2], inner.arcEnd())));
    } else {
        s.addConstraint(make(Constraint::Coincident, {at(ids[0], Mid), at(ids[1], join(ids[1], c))}));
        s.addConstraint(make(Constraint::Coincident, {at(ids[0], Mid), at(ids[2], join(ids[2], c))}));
    }
    return ids;
}

QVector<Geo> arcRectSlotPreview(QPointF c, double R, double start, double sweep, double r2)
{
    QVector<Geo> out;
    if (R <= 0 || std::abs(sweep) < 1e-9 || r2 < 0 || std::abs(R - r2) < 1e-9) return out;
    const double a0 = sweep < 0 ? start + sweep : start, a1 = sweep < 0 ? start : start + sweep;
    auto pt = [&](double r, double a) { return c + r * QPointF(std::cos(a), std::sin(a)); };
    Geo arc; arc.type = Geo::Arc; arc.center = c; arc.r = R; arc.a0 = a0; arc.a1 = a1;
    Geo l1; l1.type = Geo::Line; l1.p1 = pt(R, a0); l1.p2 = r2 > 1e-9 ? pt(r2, a0) : c;
    Geo l2; l2.type = Geo::Line; l2.p1 = pt(R, a1); l2.p2 = r2 > 1e-9 ? pt(r2, a1) : c;
    out << arc << l1 << l2;
    if (r2 > 1e-9) { Geo in = arc; in.r = r2; out << in; }
    return out;
}

QVector<int> addArcRectSlot(Sketch &s, QPointF c, double R, double start, double sweep, double r2, bool construction)
{
    // As FreeCAD: the ends perpendicular to the arc (along its radii), joined at the arc's ends and
    // at the second arc's ends (or at the centre).
    QVector<Geo> g = arcRectSlotPreview(c, R, start, sweep, r2);
    QVector<int> ids;
    if (g.size() < 3) return ids;
    for (Geo &x : g) { x.construction = construction; ids << s.add(x); }
    auto add = [&](Constraint::Type t, QVector<Ref> refs) { s.addConstraint(make(t, refs)); };
    if (ids.size() == 4) {   // (with no second arc the ends already meet at the centre: FreeCAD 1.1.2 adds
        // these anyway and reports them redundant)
        add(Constraint::Perpendicular, {Ref{ids[0], Edge}, Ref{ids[1], Edge}});
        add(Constraint::Perpendicular, {Ref{ids[0], Edge}, Ref{ids[2], Edge}});
    }
    add(Constraint::Coincident, {Ref{ids[0], Start}, Ref{ids[1], Start}});
    add(Constraint::Coincident, {Ref{ids[0], End}, Ref{ids[2], Start}});
    if (ids.size() == 4) {
        add(Constraint::Coincident, {Ref{ids[0], Mid}, Ref{ids[3], Mid}});
        add(Constraint::Coincident, {Ref{ids[3], Start}, Ref{ids[1], End}});
        add(Constraint::Coincident, {Ref{ids[3], End}, Ref{ids[2], End}});
    } else {
        add(Constraint::Coincident, {Ref{ids[0], Mid}, Ref{ids[1], End}});
        add(Constraint::Coincident, {Ref{ids[0], Mid}, Ref{ids[2], End}});
    }
    return ids;
}

// ---------------- chamfer ----------------
int chamfer(Sketch &s, const Ref &corner, double size, QString *error)
{
    FilletOptions o; o.preserveCorner = false; o.chamfer = true;
    return filletCorner(s, corner, size, o, error);
}

// ---------------- offset ----------------
namespace {
struct OSeg { int id; bool rev; };   // element walked start->end (or reversed)
QPointF segFrom(const Sketch &s, const OSeg &q) { return s.find(q.id)->point(q.rev ? End : Start); }
QPointF segTo(const Sketch &s, const OSeg &q) { return s.find(q.id)->point(q.rev ? Start : End); }
QPointF segDir(const Sketch &s, const OSeg &q, bool atEnd)   // travel direction at the start / end
{
    const Geo &g = *s.find(q.id);
    double t = (atEnd != q.rev) ? Curves::paramEnd(g) : Curves::paramStart(g);
    QPointF d = Curves::unitTangent(g, t);
    return q.rev ? -d : d;
}
// Connected chains of lines/arcs (circles: alone, closed).
QVector<QPair<QVector<OSeg>, bool>> offsetChains(const Sketch &s, const QVector<int> &ids)
{
    QVector<QPair<QVector<OSeg>, bool>> out;
    QVector<int> left;
    for (int id : ids) if (const Geo *g = s.find(id); g && (g->type == Geo::Line || g->type == Geo::Arc || g->type == Geo::Circle)) left << id;
    while (!left.isEmpty()) {
        int first = left.takeFirst();
        if (s.find(first)->type == Geo::Circle) { out.push_back({{OSeg{first, false}}, true}); continue; }
        QVector<OSeg> ch{OSeg{first, false}};
        for (int pass = 0; pass < 2; ++pass) {
            bool grew = true;
            while (grew) {
                grew = false;
                const QPointF end = segTo(s, ch.last());
                if (ch.size() > 1 && len(end - segFrom(s, ch.first())) < 1e-6) break;
                for (int i = 0; i < left.size(); ++i) {
                    const Geo *g = s.find(left[i]);
                    if (g->type == Geo::Circle) continue;
                    if (len(g->point(Start) - end) < 1e-6) { ch << OSeg{left.takeAt(i), false}; grew = true; break; }
                    if (len(g->point(End) - end) < 1e-6) { ch << OSeg{left.takeAt(i), true}; grew = true; break; }
                }
            }
            if (pass == 0) {   // grow the other way
                std::reverse(ch.begin(), ch.end());
                for (OSeg &q : ch) q.rev = !q.rev;
            }
        }
        const bool closed = ch.size() > 1 && len(segTo(s, ch.last()) - segFrom(s, ch.first())) < 1e-6;
        out.push_back({ch, closed});
    }
    return out;
}
// One element offset to the left of its travel direction by d (arcs: radius changes).
bool offsetOne(const Geo &g, bool rev, double d, Geo *o)
{
    *o = g; o->name.clear();
    if (g.type == Geo::Line) {
        QPointF u = unit(g.p2 - g.p1); if (rev) u = -u;
        QPointF n(-u.y(), u.x());
        o->p1 = g.p1 + n * d; o->p2 = g.p2 + n * d;
        return true;
    }
    // CCW travel: left is towards the centre
    const bool ccw = g.type == Geo::Circle ? true : !rev;
    o->r = g.r + (ccw ? -d : d);
    return o->r > 1e-9;
}
} // namespace

double offsetSide(const Sketch &s, const QVector<int> &ids, QPointF cursor)
{
    double best = 1e300, sd = 0;
    for (const auto &[ch, closed] : offsetChains(s, ids))
        for (const OSeg &q : ch) {
            const Geo &g = *s.find(q.id);
            const double t = Curves::closestParam(g, cursor);
            const QPointF p = Curves::value(g, t);
            QPointF tan = Curves::unitTangent(g, t);
            if (q.rev) tan = -tan;
            const double dist = len(cursor - p);
            if (dist < best) { best = dist; sd = (tan.x() * (cursor - p).y() - tan.y() * (cursor - p).x()) >= 0 ? dist : -dist; }
        }
    return sd;
}

QVector<Geo> offsetPreview(const Sketch &s, const QVector<int> &ids, double d)
{
    Sketch tmp = s;
    QString err;
    QVector<int> made = offset(tmp, ids, d, false, &err);
    QVector<Geo> out;
    for (int id : made) if (const Geo *g = tmp.find(id)) out << *g;
    return out;
}

QVector<int> offset(Sketch &s, const QVector<int> &ids, double d, bool constrain, QString *error, bool intersectionJoin)
{
    QVector<int> made;
    if (std::abs(d) < 1e-9) { *error = "Offset distance is zero."; return made; }
    const auto chains = offsetChains(s, ids);
    if (chains.isEmpty()) { *error = "Select lines, arcs or circles to offset."; return made; }
    for (const auto &[ch, closed] : chains) {
        // 1. offset every element
        QVector<Geo> off(ch.size());
        for (int i = 0; i < ch.size(); ++i)
            if (!offsetOne(*s.find(ch[i].id), ch[i].rev, d, &off[i])) { *error = "The offset is larger than an arc's radius."; return {}; }
        if (ch.size() == 1 && s.find(ch[0].id)->type == Geo::Circle) {
            int id = s.add(off[0]);
            made << id;
            if (constrain) s.addConstraint(make(Constraint::Coincident, {Ref{ch[0].id, Mid}, Ref{id, Mid}}));
            continue;
        }
        auto endRef = [&](int i, bool atEnd) { return (atEnd != ch[i].rev) ? End : Start; };   // our piece i's end at the walk end/start
        auto setEnd = [&](Geo &g, int i, bool atEnd, QPointF p) {   // move a piece's walk end/start onto p
            const int pos = endRef(i, atEnd);
            if (g.type == Geo::Line) (pos == Start ? g.p1 : g.p2) = p;
            else {
                double a = std::atan2(p.y() - g.center.y(), p.x() - g.center.x());
                if (pos == Start) { double span = g.a1 - g.a0; g.a0 = a; g.a1 = a + norm2pi(g.a0 + span - a + M_PI) - M_PI; while (g.a1 <= g.a0) g.a1 += 2 * M_PI; }
                else { g.a1 = g.a0 + norm2pi(a - g.a0); if (g.a1 <= g.a0) g.a1 += 2 * M_PI; }
            }
        };
        // 2. corners
        struct Join { int i; bool arc; Geo joinArc; bool smooth; };
        QVector<Join> joins;
        const int nCorners = closed ? ch.size() : ch.size() - 1;
        for (int k = 0; k < nCorners; ++k) {
            const int i = k, j = (k + 1) % ch.size();
            const QPointF V = segTo(s, ch[i]);
            const QPointF t1 = segDir(s, ch[i], true), t2 = segDir(s, ch[j], false);
            const double turn = t1.x() * t2.y() - t1.y() * t2.x();
            Join jn{k, false, Geo(), false};
            if (std::abs(turn) < 1e-9 && dot(t1, t2) > 0) { jn.smooth = true; joins << jn; continue; }   // tangent: ends meet
            const bool outside = (turn < 0) == (d > 0);   // offset on the outer side of the turn: gap
            QPointF X;
            if (outside && intersectionJoin) {   // extend both until they meet, nearest the corner
                Geo fa = off[i], fb = off[j];
                if (fa.type == Geo::Arc) fa.type = Geo::Circle;
                if (fb.type == Geo::Arc) fb.type = Geo::Circle;
                if (fa.type == Geo::Line) { QPointF u = fa.p2 - fa.p1; fa.p1 -= 1e4 * u; fa.p2 += 1e4 * u; }
                if (fb.type == Geo::Line) { QPointF u = fb.p2 - fb.p1; fb.p1 -= 1e4 * u; fb.p2 += 1e4 * u; }
                const QVector<QPointF> xs = rawIntersections(fa, fb);
                if (!xs.isEmpty()) {   // none (an arc and a line that miss): an arc join, as OpenCascade
                    X = xs[0];
                    for (QPointF x : xs) if (len(x - V) < len(X - V)) X = x;
                    setEnd(off[i], i, true, X);
                    setEnd(off[j], j, false, X);
                    joins << jn;
                    continue;
                }
            }
            if (outside) {
                Geo a; a.type = Geo::Arc; a.center = V; a.r = std::abs(d);
                QPointF e = Curves::value(off[i], (endRef(i, true) == End) ? Curves::paramEnd(off[i]) : Curves::paramStart(off[i]));
                QPointF f = Curves::value(off[j], (endRef(j, false) == End) ? Curves::paramEnd(off[j]) : Curves::paramStart(off[j]));
                double ae = std::atan2(e.y() - V.y(), e.x() - V.x()), af = std::atan2(f.y() - V.y(), f.x() - V.x());
                if (norm2pi(af - ae) <= M_PI) { a.a0 = ae; a.a1 = ae + norm2pi(af - ae); } else { a.a0 = af; a.a1 = af + norm2pi(ae - af); }
                jn.arc = true; jn.joinArc = a;
            } else {   // overlap: trim both to where their full curves meet, nearest the corner
                Geo fa = off[i], fb = off[j];
                if (fa.type == Geo::Arc) fa.type = Geo::Circle;
                if (fb.type == Geo::Arc) fb.type = Geo::Circle;
                if (fa.type == Geo::Line) { QPointF u = fa.p2 - fa.p1; fa.p1 -= 1e4 * u; fa.p2 += 1e4 * u; }
                if (fb.type == Geo::Line) { QPointF u = fb.p2 - fb.p1; fb.p1 -= 1e4 * u; fb.p2 += 1e4 * u; }
                QVector<QPointF> xs = rawIntersections(fa, fb);
                if (xs.isEmpty()) { *error = "The offset pieces don't meet at a corner (offset too large)."; return {}; }
                QPointF X = xs[0];
                for (QPointF x : xs) if (len(x - V) < len(X - V)) X = x;
                setEnd(off[i], i, true, X);
                setEnd(off[j], j, false, X);
            }
            joins << jn;
        }
        // 3. add, with joints
        QVector<int> pid(ch.size());
        for (int i = 0; i < ch.size(); ++i) { pid[i] = s.add(off[i]); made << pid[i]; }
        for (const Join &jn : joins) {
            const int i = jn.i, j = (jn.i + 1) % ch.size();
            const Ref ei{pid[i], endRef(i, true)}, sj{pid[j], endRef(j, false)};
            if (jn.arc) {
                const int a = s.add(jn.joinArc);
                made << a;
                const Geo &A = *s.find(a);
                auto near = [&](QPointF p) { return len(A.arcStart() - p) < len(A.arcEnd() - p) ? Start : End; };
                s.addConstraint(make(Constraint::Tangent, {ei, Ref{a, near(s.pointAt(ei))}}));
                s.addConstraint(make(Constraint::Tangent, {sj, Ref{a, near(s.pointAt(sj))}}));
            } else if (jn.smooth) {
                const bool lines = s.find(pid[i])->type == Geo::Line && s.find(pid[j])->type == Geo::Line;
                s.addConstraint(make(lines ? Constraint::Coincident : Constraint::Tangent, {ei, sj}));
            } else s.addConstraint(make(Constraint::Coincident, {ei, sj}));
        }
        if (constrain)
            for (int i = 0; i < ch.size(); ++i) {
                const Geo &o = *s.find(ch[i].id);
                if (o.type == Geo::Line) {
                    s.addConstraint(make(Constraint::Parallel, {Ref{ch[i].id, Edge}, Ref{pid[i], Edge}}));
                    s.addConstraint(make(Constraint::Distance, {Ref{ch[i].id, Start}, Ref{pid[i], Edge}}, std::abs(d)));
                } else s.addConstraint(make(Constraint::Coincident, {Ref{ch[i].id, Mid}, Ref{pid[i], Mid}}));
            }
    }
    return made;
}

// ---------------- ellipses ----------------
int addOpenConic(Sketch &s, Geo e, bool helpers)
{
    const int id = s.add(e);
    if (!helpers) return id;
    const Geo &E = *s.find(id);
    auto helper = [&](Geo h) { h.construction = true; h.group = E.group; return s.add(h); };
    auto align = [&](int hid, int pos, int kind) {
        Constraint c = make(Constraint::InternalAlignment, {Ref{hid, pos}, Ref{id, Edge}});
        c.alignment = kind;
        s.addConstraint(c);
    };
    if (E.type == Geo::ArcOfHyperbola) {   // FreeCAD (exposeInternalGeometry): major, minor, focus
        const QPointF M = E.majorDir() * E.r, vertex = E.center + M, N = E.minorDir() * E.r2;
        Geo maj; maj.type = Geo::Line; maj.p1 = E.center + M; maj.p2 = E.center - M;
        Geo mnr; mnr.type = Geo::Line; mnr.p1 = vertex + N; mnr.p2 = vertex - N;
        Geo f; f.type = Geo::Point; f.p1 = E.focus();
        const int a = helper(maj), b = helper(mnr), c = helper(f);
        align(a, Edge, Constraint::HyperbolaMajor);
        align(b, Edge, Constraint::HyperbolaMinor);
        align(c, Start, Constraint::HyperbolaFocus);
    } else if (E.type == Geo::ArcOfParabola) {   // focus, then the axis from the vertex to it
        Geo f; f.type = Geo::Point; f.p1 = E.focus();
        Geo ax; ax.type = Geo::Line; ax.p1 = E.center; ax.p2 = E.focus();
        const int a = helper(f), b = helper(ax);
        align(a, Start, Constraint::ParabolaFocus);
        align(b, Edge, Constraint::ParabolaFocalAxis);
    }
    return id;
}

int addEllipse(Sketch &s, Geo e, bool helpers)
{
    if (e.isOpenConic()) return addOpenConic(s, e, helpers);
    if (e.r2 > e.r) { std::swap(e.r, e.r2); e.rot += M_PI / 2; e.a0 -= M_PI / 2; e.a1 -= M_PI / 2; }
    const int id = s.add(e);
    if (!helpers) return id;
    const Geo &E = *s.find(id);
    const QPointF M = E.majorDir() * E.r, N = E.minorDir() * E.r2, F = E.majorDir() * E.focusDistance();
    auto helper = [&](Geo h) { h.construction = true; h.group = E.group; return s.add(h); };
    Geo maj; maj.type = Geo::Line; maj.p1 = E.center + M; maj.p2 = E.center - M;
    Geo mnr; mnr.type = Geo::Line; mnr.p1 = E.center + N; mnr.p2 = E.center - N;
    Geo f1; f1.type = Geo::Point; f1.p1 = E.center + F;
    Geo f2; f2.type = Geo::Point; f2.p1 = E.center - F;
    const int ids[4] = {helper(maj), helper(mnr), helper(f1), helper(f2)};
    const int kinds[4] = {Constraint::EllipseMajorDiameter, Constraint::EllipseMinorDiameter, Constraint::EllipseFocus1, Constraint::EllipseFocus2};
    for (int i = 0; i < 4; ++i) {
        Constraint c = make(Constraint::InternalAlignment, {Ref{ids[i], i < 2 ? int(Edge) : int(Start)}, Ref{id, Edge}});
        c.alignment = kinds[i];
        s.addConstraint(c);
    }
    return id;
}

int addBSplineThroughPoints(Sketch &s, const QVector<QPointF> &pts, bool periodic, bool construction, QVector<int> *pointIds)
{
    Geo g;
    QVector<int> knotOf;
    if (!Curves::interpolateBSpline(pts, periodic, &g, &knotOf)) return 0;
    g.construction = construction;
    const int id = s.add(g);
    const int group = s.find(id)->group;
    QVector<int> ids;
    for (int i = 0; i < pts.size(); ++i) {
        Geo p; p.type = Geo::Point; p.p1 = pts[i]; p.construction = true; p.group = group;
        ids << s.add(p);
    }
    for (int i = 0; i < pts.size(); ++i) {
        if (knotOf[i] < 0) { s.addConstraint(make(Constraint::PointOnObject, {Ref{ids[i], Start}, Ref{id, Edge}})); continue; }
        Constraint c = make(Constraint::InternalAlignment, {Ref{ids[i], Start}, Ref{id, Edge}});
        c.alignment = Constraint::BSplineKnotPoint;
        c.alignIndex = knotOf[i];
        s.addConstraint(c);
    }
    if (pointIds) *pointIds = ids;
    return id;
}

QVector<int> ellipseHelpers(const Sketch &s, int ellipseId)
{
    QVector<int> out;
    for (const Constraint &c : s.constraints)
        if (c.type == Constraint::InternalAlignment && c.refs.size() == 2 && c.refs[1].geo == ellipseId) out << c.refs[0].geo;
    return out;
}

// ---------------- copy / paste ----------------
QJsonObject copyFragment(const Sketch &s, const QVector<int> &geos)
{
    Sketch f;
    f.groups = {Group{}};
    const QVector<int> all = textsWithHandles(s, geos);
    QSet<int> set(all.begin(), all.end());
    for (const Geo &g : s.geometry) if (set.contains(g.id)) { Geo c = g; c.group = 1; f.geometry << c; f.nextId = std::max(f.nextId, g.id + 1); }
    for (const Constraint &c : s.constraints) {
        bool inside = !c.refs.isEmpty();
        for (const Ref &r : c.refs) if (!set.contains(r.geo)) inside = false;   // only constraints among the copied elements
        if (inside) f.constraints << c;
    }
    return f.toJson();
}

QVector<int> pasteFragment(Sketch &s, const QJsonObject &fragment, QPointF offset)
{
    QVector<int> out;
    Sketch f; QString err;
    if (!f.fromJson(fragment, &err)) return out;
    QHash<int, int> map;
    for (Geo g : f.geometry) {
        int old = g.id;
        g.group = 0;   // into the active group
        g.name.clear();
        g.p1 += offset; g.p2 += offset; g.center += offset;
        for (QPointF &q : g.poles) q += offset;
        map[old] = s.add(g);
        out << map[old];
    }
    rebindTexts(s, map);
    for (Constraint c : f.constraints) {
        for (Ref &r : c.refs) r.geo = map.value(r.geo);
        c.name.clear();                   // names must stay unique; formulas still refer to the originals' names
        if (c.type == Constraint::Lock) { c.value += offset.x(); c.value2 += offset.y(); }
        double v = c.value;
        int id = s.addConstraint(c);
        if (Constraint *k = s.findConstraint(id)) k->value = v;
    }
    return out;
}


// ---------------- transform tools ----------------
namespace {
// One copy's transformation: points map by `pt`; rotation adds `turn`; sizes scale by `scale`.
struct Xform {
    QPointF move;
    QPointF centre;
    double turn = 0, scale = 1;
    QPointF pt(QPointF p) const
    {
        const QPointF d = (p - centre) * scale;
        const double c = std::cos(turn), sn = std::sin(turn);
        return centre + QPointF(d.x() * c - d.y() * sn, d.x() * sn + d.y() * c) + move;
    }
};

Geo applyXform(const Geo &g, const Xform &x)
{
    Geo m = g;
    m.name.clear();
    m.p1 = x.pt(g.p1); m.p2 = x.pt(g.p2); m.center = x.pt(g.center);
    for (QPointF &q : m.poles) q = x.pt(q);
    switch (g.type) {
    case Geo::Circle: m.r = g.r * x.scale; break;
    case Geo::Arc: m.r = g.r * x.scale; m.a0 = g.a0 + x.turn; m.a1 = g.a1 + x.turn; break;
    case Geo::Ellipse: case Geo::ArcOfEllipse: case Geo::ArcOfHyperbola:
        m.r = g.r * x.scale; m.r2 = g.r2 * x.scale; m.rot = g.rot + x.turn; break;
    case Geo::ArcOfParabola:   // focal length and the parameters (lengths across the axis) scale
        m.r = g.r * x.scale; m.rot = g.rot + x.turn; m.a0 = g.a0 * x.scale; m.a1 = g.a1 * x.scale; break;
    case Geo::Text: m.r = g.r * x.scale; m.rot = g.rot + x.turn; break;
    default: break;
    }
    return m;
}

QVector<int> withHelpers(const Sketch &s, const QVector<int> &geos)
{
    QVector<int> out;
    for (int id : textsWithHandles(s, geos)) if (s.find(id) && !isAxis(id) && !out.contains(id)) out << id;
    for (int k = 0; k < out.size(); ++k)
        for (int h : ellipseHelpers(s, out[k])) if (!out.contains(h)) out << h;
    std::sort(out.begin(), out.end());
    return out;
}

QVector<Xform> xforms(const TransformSpec &t, bool *move)
{
    QVector<Xform> out;
    *move = false;
    if (t.kind == TransformSpec::Translate) {
        const int n = t.copies > 0 ? t.copies : 1;
        *move = t.copies <= 0;
        for (int k = 0; k < std::max(1, t.rows); ++k)
            for (int i = 0; i <= n; ++i) {
                if (i == 0 && k == 0) continue;
                Xform x; x.move = t.vector1 * i + t.vector2 * k; out << x;
            }
    } else if (t.kind == TransformSpec::Rotate) {
        const int n = t.copies > 0 ? t.copies : 1;
        *move = t.copies <= 0;
        for (int i = 1; i <= n; ++i) { Xform x; x.centre = t.centre; x.turn = t.angle / n * i; out << x; }
    } else {
        *move = !t.keepOriginal;
        Xform x; x.centre = t.centre; x.scale = t.factor; out << x;
    }
    return out;
}
} // namespace

QVector<Geo> transformPreview(const Sketch &s, const QVector<int> &geos, const TransformSpec &spec)
{
    QVector<Geo> out;
    bool move;
    for (const Xform &x : xforms(spec, &move))
        for (int id : withHelpers(s, geos)) if (const Geo *g = s.find(id); g && !g->construction) out << applyXform(*g, x);
    return out;
}

QVector<int> transformCopies(Sketch &s, const QVector<int> &geosIn, const TransformSpec &t, QString *error)
{
    const QVector<int> geos = withHelpers(s, geosIn);
    if (geos.isEmpty()) { *error = "Select the elements first."; return {}; }
    if (t.kind == TransformSpec::Scale && (!(t.factor > 1e-9) || !std::isfinite(t.factor))) { *error = "The scale factor must be positive."; return {}; }
    bool move = false;
    const QVector<Xform> xs = xforms(t, &move);
    if (xs.isEmpty()) { *error = "Nothing to make."; return {}; }
    const QSet<int> in(geos.begin(), geos.end());
    const QVector<Constraint> cons = s.constraints;
    QVector<int> made;
    QSet<int> hasEqual;   // FreeCAD: one Equal per copied line, even with both a DistanceX and a DistanceY
    for (const Xform &x : xs) {
        QHash<int, int> map;
        for (int id : geos) { const int n = s.add(applyXform(*s.find(id), x)); map[id] = n; made << n; }
        rebindTexts(s, map);
        for (const Constraint &c : cons) {
            bool all = !c.refs.isEmpty();
            for (const Ref &r : c.refs) all = all && in.contains(r.geo);
            if (!all) continue;   // to outside elements or the axes: not copied
            Constraint k = c;
            k.name.clear();
            for (Ref &r : k.refs) r.geo = map[r.geo];
            const bool sameElement = c.refs.size() == 1 || (c.refs.size() == 2 && c.refs[0].geo == c.refs[1].geo);
            switch (c.type) {
            case Constraint::Lock:
                continue;   // FreeCAD has none; its equivalent (distances to the origin) is not copied
            case Constraint::Horizontal: case Constraint::Vertical:
                if (t.kind == TransformSpec::Rotate) continue;
                break;
            case Constraint::Angle:
                if (c.refs.size() == 1 && t.kind != TransformSpec::Scale) continue;   // a line's or arc's own angle
                break;
            case Constraint::Radius: case Constraint::Diameter:
                if (t.kind == TransformSpec::Scale) { k.value = c.value * t.factor; k.expression.clear(); }
                else if (t.equal && !move) { k.type = Constraint::Equal; k.refs = {c.refs[0], Ref{map[c.refs[0].geo], Edge}}; k.refs[0].pos = Edge; k.expression.clear(); }
                break;
            case Constraint::Distance: case Constraint::DistanceX: case Constraint::DistanceY: {
                const bool toOrigin = c.refs.size() == 1 && c.refs[0].isPoint();
                if (toOrigin && t.kind != TransformSpec::Scale) continue;
                if (t.kind == TransformSpec::Rotate && c.type != Constraint::Distance && !(t.equal && !move && sameElement)) continue;
                if (t.kind == TransformSpec::Scale) {
                    k.expression.clear();
                    if (toOrigin) k.value = s.measure(k);   // from the scaled element (any centre)
                    else k.value = c.value * t.factor;
                } else if (t.equal && !move && sameElement && s.distanceKind(c) != Sketch::DistanceKind::ArcLength) {   // (an Equal of arcs ties radii)
                    const int copy = map[c.refs[0].geo];
                    if (hasEqual.contains(copy)) continue;
                    hasEqual.insert(copy);
                    k.type = Constraint::Equal; k.refs = {Ref{c.refs[0].geo, Edge}, Ref{copy, Edge}}; k.expression.clear(); k.value = 0;
                }
                break;
            }
            default: break;
            }
            s.addConstraint(k);
        }
    }
    if (move) for (int id : geos) s.remove(id);
    return made;
}


// ---------------- B-spline tools ----------------
namespace {
// After `id`'s B-spline changed from `before` to its current shape: keep constraints on control
// points that didn't move and knot points whose knot is still there.
void remapBSpline(Sketch &s, int id, const Geo &before, bool keepEnds = true)
{
    const Geo &now = *std::as_const(s).find(id);
    QHash<int, int> pole;   // old pole index -> new, for poles that stayed
    for (int i = 0; i < before.poles.size(); ++i)
        for (int j = 0; j < now.poles.size(); ++j)
            if (QLineF(before.poles[i], now.poles[j]).length() < 1e-9 && std::abs(before.weights.value(i, 1) - now.weights.value(j, 1)) < 1e-9) { pole[i] = j; break; }
    QVector<int> dropC, dropG;
    for (Constraint &c : s.constraints) {
        bool drop = false;
        for (Ref &r : c.refs) {
            if (r.geo != id) continue;
            if (isPolePos(r.pos)) {
                const int i = r.pos - kPoleBase;
                if (pole.contains(i)) r.pos = kPoleBase + pole[i]; else drop = true;
            } else if (!keepEnds && r.pos != Edge) drop = true;
        }
        if (c.type == Constraint::InternalAlignment && c.alignment == Constraint::BSplineKnotPoint && c.refs.size() == 2 && c.refs[1].geo == id) {
            const double k = before.knots.value(c.alignIndex, NAN);
            int found = -1;
            for (int j = 0; j < now.knots.size(); ++j) if (std::abs(now.knots[j] - k) < 1e-9) found = j;
            if (found < 0) { dropG << c.refs[0].geo; drop = true; } else c.alignIndex = found;
        }
        if (drop) dropC << c.id;
    }
    for (int c : dropC) s.removeConstraint(c);
    for (int g : dropG) s.remove(g);
}

Geo reversedBSpline(const Geo &g)
{
    Geo r = g;
    std::reverse(r.poles.begin(), r.poles.end());
    std::reverse(r.weights.begin(), r.weights.end());
    const double a = g.knots.front(), b = g.knots.back();
    r.knots.clear(); r.mults.clear();
    for (int i = g.knots.size() - 1; i >= 0; --i) { r.knots << a + b - g.knots[i]; r.mults << g.mults[i]; }
    return r;
}
} // namespace

bool bsplineDegree(Sketch &s, int id, int delta, QString *error)
{
    const Geo *g = std::as_const(s).find(id);
    if (!g || g->type != Geo::BSpline) { *error = "Select a B-spline."; return false; }
    if (delta < 0 && g->degree <= 1) { *error = "The degree is 1 already."; return false; }
    const Geo before = *g;
    double err = 0;
    const Geo t = delta > 0 ? Curves::increaseDegree(before) : Curves::decreaseDegree(before, 1e-7, &err);
    Geo &dst = *s.find(id);
    dst.degree = t.degree; dst.poles = t.poles; dst.weights = t.weights; dst.knots = t.knots; dst.mults = t.mults;
    remapBSpline(s, id, before);
    if (delta < 0 && err > 1e-7) *error = QString("Degree %1: an approximation, within %2 mm.").arg(t.degree).arg(err, 0, 'g', 2);
    return true;
}

bool bsplineMultiplicity(Sketch &s, int id, int knotIndex, int delta, QString *error)
{
    const Geo *g = std::as_const(s).find(id);
    if (!g || g->type != Geo::BSpline) { *error = "Not a B-spline."; return false; }
    const Geo before = *g;
    Geo t; double err = 0;
    if (!Curves::changeMultiplicity(before, knotIndex, delta, &t, &err, error)) return false;
    Geo &dst = *s.find(id);
    dst.poles = t.poles; dst.weights = t.weights; dst.knots = t.knots; dst.mults = t.mults;
    remapBSpline(s, id, before);
    if (err > 1e-7) *error = QString("The curve changed by up to %1 mm (it wasn't that smooth there).").arg(err, 0, 'g', 2);
    return true;
}

bool bsplineInsertKnot(Sketch &s, int id, double u, QString *error)
{
    const Geo *g = std::as_const(s).find(id);
    if (!g || g->type != Geo::BSpline) { *error = "Not a B-spline."; return false; }
    const Geo before = *g;
    Geo t;
    if (!Curves::insertKnot(before, u, 1, &t, error)) return false;
    Geo &dst = *s.find(id);
    dst.poles = t.poles; dst.weights = t.weights; dst.knots = t.knots; dst.mults = t.mults;
    remapBSpline(s, id, before);
    return true;
}

int nearestKnot(const Sketch &s, int id, QPointF p, bool interiorOnly)
{
    const Geo *g = s.find(id);
    if (!g || g->type != Geo::BSpline) return -1;
    int best = -1; double bd = 1e300;
    for (int i = 0; i < g->knots.size(); ++i) {
        if (interiorOnly && !g->periodic && (i == 0 || i == g->knots.size() - 1)) continue;
        if (g->periodic && i == g->knots.size() - 1) continue;   // the same as the first
        const double d = QLineF(Curves::value(*g, g->knots[i]), p).length();
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}

bool convertToBSpline(Sketch &s, int id, QString *error)
{
    const Geo *g = std::as_const(s).find(id);
    if (!g) { *error = "Select lines, arcs, circles or conics."; return false; }
    Geo b;
    if (!Curves::toBSpline(*g, &b)) { *error = "Only lines, arcs, circles and conics can be converted."; return false; }
    // FreeCAD: coincidences stay (not on the centre), every other constraint on it goes
    QVector<int> drop;
    for (const Constraint &c : s.constraints) {
        bool on = false, mid = false;
        for (const Ref &r : c.refs) if (r.geo == id) { on = true; mid = mid || r.pos == Mid; }
        if (on && (c.type != Constraint::Coincident || mid)) drop << c.id;
    }
    const QVector<int> helpers = ellipseHelpers(s, id);
    for (int c : drop) s.removeConstraint(c);
    for (int h : helpers) s.remove(h);
    Geo &dst = *s.find(id);
    b.id = dst.id; b.name = dst.name; b.group = dst.group; b.construction = dst.construction;
    dst = b;
    return true;
}

int joinCurves(Sketch &s, Ref ra, Ref rb, QString *error)
{
    auto endOk = [](const Ref &r) { return r.pos == Start || r.pos == End; };
    if (!endOk(ra) || !endOk(rb)) { *error = "Select two end points (or one point where two curves end)."; return 0; }
    if (ra.geo == rb.geo) { *error = "Connecting the end points of the same curve is not supported (FreeCAD)."; return 0; }
    const Geo *ga = std::as_const(s).find(ra.geo), *gb = std::as_const(s).find(rb.geo);
    if (!ga || !gb) { *error = "No such elements."; return 0; }
    if (ga->construction != gb->construction) { *error = "Cannot join construction and non-construction geometries."; return 0; }
    Geo a, b;
    if (ga->type == Geo::BSpline) a = *ga; else if (!Curves::toBSpline(*ga, &a)) { *error = "These can't be joined."; return 0; }
    if (gb->type == Geo::BSpline) b = *gb; else if (!Curves::toBSpline(*gb, &b)) { *error = "These can't be joined."; return 0; }
    if (a.periodic || b.periodic || (ga->type == Geo::Circle || ga->type == Geo::Ellipse || gb->type == Geo::Circle || gb->type == Geo::Ellipse)) {
        *error = "It is only possible to join open curves."; return 0;
    }
    Curves::normaliseBSpline(a); Curves::normaliseBSpline(b);
    if (ra.pos == Start) a = reversedBSpline(a);
    if (rb.pos == End) b = reversedBSpline(b);
    while (a.degree < b.degree) a = Curves::increaseDegree(a);
    while (b.degree < a.degree) b = Curves::increaseDegree(b);
    bool c1 = false;   // FreeCAD: C1 when a tangency constraint joins these two end points
    for (const Constraint &c : s.constraints)
        if (c.type == Constraint::Tangent && c.refs.size() == 2
            && ((c.refs[0] == ra && c.refs[1] == rb) || (c.refs[0] == rb && c.refs[1] == ra))) c1 = true;
    if (c1) {   // scale b's knots so the two derivatives match at the join
        const double s1 = std::hypot(Curves::derivative(a, a.knots.back()).x(), Curves::derivative(a, a.knots.back()).y());
        const double s2 = std::hypot(Curves::derivative(b, b.knots.front()).x(), Curves::derivative(b, b.knots.front()).y());
        const double k0 = b.knots.front(), scale = s1 > 0 ? s2 / s1 : 1;
        for (double &k : b.knots) k = (k - k0) * scale;
    }
    Geo j = a;
    j.poles.clear(); j.weights.clear(); j.knots = a.knots; j.mults = a.mults;
    j.poles = a.poles; j.weights = a.weights;
    if (c1) { j.poles.removeLast(); j.weights.removeLast(); }
    for (int i = 1; i < b.poles.size(); ++i) { j.poles << b.poles[i]; j.weights << b.weights.value(i, 1); }
    const double offset = j.knots.back() - b.knots.front();
    if (a.degree < j.mults.back()) { j.mults.last() = a.degree; if (c1) j.mults.last() -= 1; }
    for (int i = 1; i < b.knots.size(); ++i) { j.knots << b.knots[i] + offset; j.mults << b.mults[i]; }
    j.id = 0; j.name.clear(); j.periodic = false; j.type = Geo::BSpline;
    const int nid = s.add(j);
    // the far ends' constraints move to the new curve's ends (FreeCAD transferConstraints)
    const Ref farA{ra.geo, ra.pos == Start ? End : Start}, farB{rb.geo, rb.pos == Start ? End : Start};
    for (Constraint &c : s.constraints)
        for (Ref &r : c.refs) {
            if (r == farA) r = Ref{nid, Start};
            else if (r == farB) r = Ref{nid, End};
        }
    for (int h : ellipseHelpers(s, ra.geo)) s.remove(h);
    for (int h : ellipseHelpers(s, rb.geo)) s.remove(h);
    int slot = 0;
    while (slot < s.geometry.size() && s.geometry[slot].id != ra.geo) ++slot;
    s.remove(ra.geo);
    s.remove(rb.geo);
    // FreeCAD 26.3: the joined curve takes the first curve's place and number
    for (Constraint &c : s.constraints) for (Ref &r : c.refs) if (r.geo == nid) r.geo = ra.geo;
    for (int i = 0; i < s.geometry.size(); ++i)
        if (s.geometry[i].id == nid) { Geo g = s.geometry.takeAt(i); g.id = ra.geo; s.geometry.insert(std::min(slot, int(s.geometry.size())), g); break; }
    return ra.geo;
}

// ---------------- groups ----------------
QPointF groupCenter(const Sketch &s, int gid)
{
    QRectF box; bool any = false;
    auto ext = [&](QPointF p) { if (!any) { box = QRectF(p, QSizeF()); any = true; } else box |= QRectF(p, QSizeF(1e-9, 1e-9)); };
    for (const Geo &g : s.geometry) {
        if (g.group != gid) continue;
        if (g.type == Geo::Line) { ext(g.p1); ext(g.p2); }
        else if (g.type == Geo::Point) ext(g.p1);
        else { ext(g.center - QPointF(g.r, g.r)); ext(g.center + QPointF(g.r, g.r)); }
    }
    return any ? box.center() : QPointF();
}

static bool inGroup(const Sketch &s, const Ref &r, int gid)
{
    if (isAxis(r.geo)) return false;
    const Geo *g = s.find(r.geo);
    return g && g->group == gid;
}

QVector<int> groupLinks(const Sketch &s, int gid)
{
    QVector<int> out;
    for (const Constraint &c : s.constraints) {
        bool in = false, other = false;
        for (const Ref &r : c.refs) { if (inGroup(s, r, gid)) in = true; else if (!isAxis(r.geo)) other = true; }
        if (in && other) out << c.id;
    }
    return out;
}

void transformGroup(Sketch &s, int gid, QPointF offset, double angle, QPointF pivot, QStringList *notes)
{
    const double ca = std::cos(angle), sa = std::sin(angle);
    auto T = [&](QPointF p) { QPointF d = p - pivot; return pivot + QPointF(ca * d.x() - sa * d.y(), sa * d.x() + ca * d.y()) + offset; };
    auto note = [&](const QString &n) { if (notes) *notes << n; };
    auto label = [&](const Constraint &c) {
        return QString("%1 #%2%3").arg(Constraint::typeName(c.type)).arg(c.id).arg(c.name.isEmpty() ? "" : " '" + c.name + "'");
    };

    // 1. Links to geometry outside the group would pull it back: remove them.
    for (int id : groupLinks(s, gid)) {
        if (const Constraint *c = s.findConstraint(id)) note("removed " + label(*c) + " (it tied the group to other geometry)");
        s.removeConstraint(id);
    }
    // 2. Move the geometry.
    for (Geo &g : s.geometry) {
        if (g.group != gid) continue;
        g.p1 = T(g.p1); g.p2 = T(g.p2); g.center = T(g.center);
        for (QPointF &q : g.poles) q = T(q);
        if (g.type == Geo::Arc) { g.a0 += angle; g.a1 += angle; }
        if (g.isConic() || g.isOpenConic() || g.type == Geo::Text) g.rot += angle;
    }
    // 3. Fix constraints that depend on absolute position or orientation.
    const double turn = std::remainder(angle, 2 * M_PI);
    const bool noTurn = std::abs(turn) < 1e-9, halfTurn = std::abs(std::abs(turn) - M_PI) < 1e-9;
    const bool quarter = std::abs(std::abs(turn) - M_PI / 2) < 1e-9;
    QVector<int> drop;
    QVector<Constraint> add;
    for (Constraint &c : s.constraints) {
        bool in = false, axis = false;
        for (const Ref &r : c.refs) { if (inGroup(s, r, gid)) in = true; else if (isAxis(r.geo)) axis = true; }
        if (!in) continue;
        if ((c.type == Constraint::Radius || c.type == Constraint::Diameter) && (c.labelDistance != 0 || c.labelPosition != 0))
            c.labelPosition += angle;
        switch (c.type) {
        case Constraint::Coincident:
            if (axis) {   // pinned to the origin: keep it at its new place with horizontal + vertical distances (lock)
                const Ref &p = isAxis(c.refs[0].geo) ? c.refs[1] : c.refs[0];
                QPointF at = s.pointAt(p);
                if (QLineF(at, QPointF(0, 0)).length() > 1e-9) {
                    drop << c.id;
                    Constraint x; x.type = Constraint::DistanceX; x.refs = {p}; x.value = at.x(); add << x;
                    Constraint y; y.type = Constraint::DistanceY; y.refs = {p}; y.value = at.y(); add << y;
                    note("coincident with the origin became a lock at the new position");
                }
            }
            break;
        case Constraint::PointOnObject:
        case Constraint::Symmetric:
            if (axis) {
                Sketch probe = s;   // still satisfied after the move? otherwise it would pull the group back
                Constraint k = c;
                bool ok = false;
                if (c.type == Constraint::PointOnObject) {
                    QPointF p = s.pointAt(c.refs[0]);
                    ok = c.refs[1].geo == kHAxis ? std::abs(p.y()) < 1e-9 : c.refs[1].geo == kVAxis ? std::abs(p.x()) < 1e-9 : true;
                }
                if (!ok) { drop << c.id; note("removed " + label(c) + " (no longer on the axis after the move)"); }
            }
            break;
        case Constraint::Horizontal:
        case Constraint::Vertical:
            if (noTurn || halfTurn) break;
            if (quarter) { c.type = c.type == Constraint::Horizontal ? Constraint::Vertical : Constraint::Horizontal; break; }
            if (c.refs.size() == 1) {   // a line: becomes an angle to the X axis
                c.type = Constraint::Angle;
                c.value = s.measure(c);
                note(QString("horizontal/vertical #%1 became an angle of %2°").arg(c.id).arg(c.value * 180 / M_PI, 0, 'f', 3));
            } else { drop << c.id; note("removed " + label(c) + " (two points can't stay horizontal/vertical when rotated)"); }
            break;
        case Constraint::DistanceX:
        case Constraint::DistanceY: {
            bool absolute = c.refs.size() == 1 && c.refs[0].isPoint();   // lock form: from the origin
            for (const Ref &r : c.refs) if (isAxis(r.geo)) absolute = true;
            if (absolute) {
                c.value = s.measure(c);
                if (c.refs.size() == 2 && c.value < 0) { std::swap(c.refs[0], c.refs[1]); c.value = -c.value; }
                c.expression.clear();
                break;
            }
            if (noTurn) break;
            if (halfTurn || quarter) {
                if (quarter) c.type = c.type == Constraint::DistanceX ? Constraint::DistanceY : Constraint::DistanceX;
                double v = s.measure(c);
                if (v < 0 && c.refs.size() == 2) { std::swap(c.refs[0], c.refs[1]); v = -v; }
                if (c.expression.isEmpty()) c.value = v;
                break;
            }
            c.driving = false;   // a horizontal/vertical distance can't follow an arbitrary rotation
            c.expression.clear();
            c.value = s.measure(c);
            note(label(c) + " became a reference dimension (rotation changes it)");
            break;
        }
        case Constraint::Angle:
            if (c.refs.size() == 1 || axis) { c.value = s.measure(c); c.expression.clear(); }
            break;
        case Constraint::Lock: {
            QPointF at = s.pointAt(c.refs[0]);
            c.value = at.x(); c.value2 = at.y();
            break;
        }
        default:
            break;   // distances, radii, tangency, equal, parallel...: unaffected by a rigid move
        }
    }
    for (int id : drop) s.removeConstraint(id);
    for (const Constraint &c : add) s.addConstraint(c);
    s.updateTexts();   // texts follow their (moved) handle lines
}

} // namespace Tools

namespace Tools {

static bool isEll(const Geo *g) { return g && g->type == Geo::Ellipse; }
static bool isAoe(const Geo *g) { return g && g->type == Geo::ArcOfEllipse; }
static bool isRound(const Geo *g) { return g && (g->type == Geo::Circle || g->type == Geo::Arc); }

static bool isHyp(const Geo *g) { return g && g->type == Geo::ArcOfHyperbola; }
static bool isPar(const Geo *g) { return g && g->type == Geo::ArcOfParabola; }

// ---- coincidence groups (FreeCAD getCoincidenceGroups, main 63c1d79e2c) ----
namespace {
struct PointGroups {
    QHash<quint64, quint64> parent;
    QSet<quint64> members;   // every point named by a joining constraint
    static quint64 key(Ref r) { return (quint64(quint32(r.geo)) << 16) | quint16(r.pos); }
    quint64 root(quint64 k) const { while (parent.contains(k) && parent[k] != k) k = parent[k]; return k; }
    explicit PointGroups(const Sketch &s)
    {
        auto isEnd = [](const Ref &r) { return r.pos == Start || r.pos == End; };
        for (const Constraint &c : s.constraints) {
            if (!c.active || c.refs.size() != 2) continue;
            const bool joins = c.type == Constraint::Coincident
                || (c.type == Constraint::Tangent && isEnd(c.refs[0]) && isEnd(c.refs[1]));
            if (!joins) continue;
            members << key(c.refs[0]) << key(c.refs[1]);
            const quint64 x = root(key(c.refs[0])), y = root(key(c.refs[1]));
            if (x != y) parent[x] = y;
        }
    }
};
}

bool pointsCoincident(const Sketch &s, Ref a, Ref b)
{
    if (a == b) return true;
    const PointGroups g(s);
    return g.root(PointGroups::key(a)) == g.root(PointGroups::key(b));
}

bool shareCoincidentPoint(const Sketch &s, int geo1, int geo2)
{
    const PointGroups g(s);
    QSet<quint64> roots1;
    for (int pos : {Start, End, Mid}) {
        const quint64 k = PointGroups::key(Ref{geo1, pos});
        if (g.members.contains(k)) roots1.insert(g.root(k));
    }
    for (int pos : {Start, End, Mid}) {
        const quint64 k = PointGroups::key(Ref{geo2, pos});
        if (g.members.contains(k) && roots1.contains(g.root(k))) return true;
    }
    return false;
}

// FreeCAD main SketchObject::getDirectlyCoincidentPoints(GeoId1, GeoId2, ..., includePointOnObject,
// verticesOnly, ignoreMidPoint): the shared points of two curves from Coincident (geo1's point) and
// PointOnObject (the point) constraints between them.
static QVector<Ref> directlySharedPoints(const Sketch &s, int geo1, int geo2, bool ignoreMid)
{
    QVector<Ref> out;
    for (const Constraint &c : s.constraints) {
        if (c.refs.size() != 2) continue;
        const bool involves1 = c.refs[0].geo == geo1 || c.refs[1].geo == geo1;
        const bool involves2 = c.refs[0].geo == geo2 || c.refs[1].geo == geo2;
        if (!involves1 || !involves2) continue;
        if (ignoreMid && (c.refs[0].pos == Mid || c.refs[1].pos == Mid)) continue;
        if (c.type == Constraint::Coincident) out << (c.refs[0].geo == geo1 ? c.refs[0] : c.refs[1]);
        else if (c.type == Constraint::PointOnObject) out << c.refs[0];   // vertices only: the point
    }
    return out;
}

int perpendicularAtSharedPoint(Sketch &s, int geo1, int geo2, QString *error)
{
    const QVector<Ref> found = directlySharedPoints(s, geo1, geo2, true);
    if (found.size() > 1) { *error = "Too many intersection points found."; return 0; }
    if (found.isEmpty()) {
        *error = directlySharedPoints(s, geo1, geo2, false).isEmpty() ? "No intersection points found."
                                                                     : "Edges are joined by midpoint.";
        return 0;
    }
    const Ref p = found[0];
    const int id = s.addConstraint(make(Constraint::Perpendicular, {Ref{geo1, Edge}, Ref{geo2, Edge}, p}));
    // FreeCAD removeRedundantPointOnObject: a point-on-object of that point on a B-spline is implied
    QVector<int> drop;
    for (const Constraint &c : s.constraints)
        if (c.type == Constraint::PointOnObject && c.refs.size() == 2 && c.refs[0].geo == p.geo
            && (c.refs[1].geo == geo1 || c.refs[1].geo == geo2))
            if (const Geo *g = s.find(c.refs[1].geo); g && g->type == Geo::BSpline) drop << c.id;
    for (int d : drop) s.removeConstraint(d);
    return id;
}

bool needsViaPoint(const Sketch &s, int geo1, int geo2, bool perpendicular)
{
    const Geo *a = s.find(geo1), *b = s.find(geo2);
    if (!a || !b || geo1 == geo2) return false;
    if (perpendicular)   // FreeCAD: a line and an ellipse / arc of ellipse
        return (a->type == Geo::Line && (isEll(b) || isAoe(b) || isHyp(b) || isPar(b)))
            || (b->type == Geo::Line && (isEll(a) || isAoe(a) || isHyp(a) || isPar(a)));
    // FreeCAD CmdSketcherConstrainTangent, two edges: which pairs get a point and a tangent-via-point
    auto other = [&](bool (*is)(const Geo *)) { return is(a) ? b : a; };
    if (isEll(a) || isEll(b)) { const Geo *o = other(isEll); return isEll(o) || isAoe(o) || isRound(o) || isHyp(o) || isPar(o); }
    if (isAoe(a) || isAoe(b)) { const Geo *o = other(isAoe); return isAoe(o) || isRound(o) || o->type == Geo::Line || isHyp(o) || isPar(o); }
    if (isHyp(a) || isHyp(b)) { const Geo *o = other(isHyp); return isHyp(o) || isRound(o) || o->type == Geo::Line || isPar(o); }
    if (isPar(a) || isPar(b)) { const Geo *o = other(isPar); return isPar(o) || isRound(o) || o->type == Geo::Line; }
    return false;
}

int constrainViaNewPoint(Sketch &s, int geo1, int geo2, bool perpendicular)
{
    if (!needsViaPoint(s, geo1, geo2, perpendicular)) return 0;
    const Geo *a = s.find(geo1), *b = s.find(geo2);
    int conic = geo1, other = geo2;
    // Which curve FreeCAD places the point by (makeTangentTo{Ellipse,ArcOfEllipse,ArcOfHyperbola,
    // ArcOfParabola}viaNewPoint): a parabola if there is one, unless an ellipse / arc of ellipse
    // with a circle-like partner decides; a hyperbola over a full ellipse.
    enum Method { Ellipse, Hyperbola, Parabola } method = Ellipse;
    if (perpendicular) {
        if (a->type == Geo::Line) std::swap(conic, other);
        if (isHyp(s.find(conic))) method = Hyperbola;
        else if (isPar(s.find(conic))) method = Parabola;
    }
    else {
        auto pick = [&](bool (*is)(const Geo *)) { if (!is(s.find(conic))) std::swap(conic, other); };
        if (isEll(a) || isEll(b)) {
            pick(isEll);
            const Geo *o = s.find(other);
            if (isHyp(o)) { std::swap(conic, other); method = Hyperbola; }
            else if (isPar(o)) { std::swap(conic, other); method = Parabola; }
        } else if (isAoe(a) || isAoe(b)) {
            pick(isAoe);
            if (isPar(s.find(other))) { std::swap(conic, other); method = Parabola; }
        } else if (isHyp(a) || isHyp(b)) {
            pick(isHyp);
            if (isPar(s.find(other))) { std::swap(conic, other); method = Parabola; } else method = Hyperbola;
        } else { pick(isPar); method = Parabola; }
    }
    const Geo E = *s.find(conic), O = *s.find(other);
    Geo pt; pt.type = Geo::Point; pt.construction = true; pt.group = E.group;
    if (method == Ellipse) {
        // FreeCAD's starting point: on the conic, towards the other curve's centre (the start point of
        // a line when perpendicular; for an arc of ellipse tangent to a line FreeCAD uses the origin).
        QPointF towards;
        if (perpendicular) towards = O.p1;
        else if (O.type == Geo::Line) towards = QPointF(0, 0);
        else towards = O.center;
        const QPointF d = towards - E.center;
        const double phi = std::atan2(E.majorDir().y(), E.majorDir().x());
        const double t = std::atan2(d.y(), d.x()) - phi;   // eccentric anomaly approximated by the polar angle
        pt.p1 = E.center + E.majorDir() * (E.r * std::cos(t)) + E.minorDir() * (E.r2 * std::sin(t));
    } else if (perpendicular) {
        // FreeCAD's perpendicular line + arc of hyperbola / parabola: from the line's start point
        if (method == Hyperbola) {   // polar angle from the focus towards the line's start
            const QPointF d = O.p1 - E.focus();
            const double phi = std::atan2(E.majorDir().y(), E.majorDir().x());
            const double t = std::atan2(d.y(), d.x()) - phi;
            pt.p1 = E.center + E.majorDir() * (E.r * std::cosh(t)) + E.minorDir() * (E.r2 * std::sinh(t));
        } else pt.p1 = O.p1 + (O.p1 - E.focus()) / 2;   // as FreeCAD writes it (the solver puts it on)
    } else {
        // the other curve's "centre": a hyperbola's (positive) focus, a parabola's focus, a line's middle
        const QPointF c2 = isHyp(&O) || isPar(&O) ? O.focus() : O.type == Geo::Line ? (O.p1 + O.p2) / 2 : O.center;
        if (method == Hyperbola) {   // on the hyperbola, at the polar angle from its focus towards it
            const QPointF d = c2 - E.focus();
            const double phi = std::atan2(E.majorDir().y(), E.majorDir().x());
            const double t = std::atan2(d.y(), d.x()) - phi;
            pt.p1 = E.center + E.majorDir() * (E.r * std::cosh(t)) + E.minorDir() * (E.r2 * std::sinh(t));
        } else pt.p1 = E.focus() + (c2 - E.focus()) / 2;   // halfway from the parabola's focus (the solver puts it on)
    }
    const int pid = s.add(pt);
    s.addConstraint(make(Constraint::PointOnObject, {Ref{pid, Start}, Ref{conic, Edge}}));
    s.addConstraint(make(Constraint::PointOnObject, {Ref{pid, Start}, Ref{other, Edge}}));
    return s.addConstraint(make(perpendicular ? Constraint::Perpendicular : Constraint::Tangent,
                                {Ref{conic, Edge}, Ref{other, Edge}, Ref{pid, Start}}));
}

QVector<DragTarget> edgeDragTargets(const Sketch &s, int id, QPointF grab, QPointF delta)
{
    QVector<DragTarget> out;
    // FreeCAD 26.3 (ViewProviderSketch: getGroupHandleIfInGroup): a group member drags its handle's edge
    if (const int h = s.rigidHandleOf(id); h != id) id = h;
    const Geo *g = s.find(id);
    if (!g) return out;
    switch (g->type) {
    case Geo::Text:   // moves its handle line
        if (const Geo *h = s.find(g->textHandle)) { out.push_back({{h->id, Start}, h->p1 + delta}); out.push_back({{h->id, End}, h->p2 + delta}); }
        else out.push_back({{id, Start}, g->p1 + delta});
        break;
    case Geo::Point: out.push_back({{id, Start}, g->p1 + delta}); break;
    case Geo::Line: out.push_back({{id, Start}, g->p1 + delta}); out.push_back({{id, End}, g->p2 + delta}); break;
    case Geo::Circle: case Geo::Arc:   // resize; the solver holds the centre weakly
        out.push_back({{id, Mid}, g->center});
        out.push_back({{id, Edge}, grab + delta});
        break;
    case Geo::Ellipse: case Geo::ArcOfEllipse: case Geo::ArcOfHyperbola: case Geo::ArcOfParabola:   // FreeCAD moves the centre only (relative drag)
        out.push_back({{id, Mid}, g->center + delta});
        break;
    case Geo::BSpline: {
        // FreeCAD's B-spline piece move (Sketch::initBSplinePieceMove): the degree + 1 control
        // points of the knot span under the cursor follow it.
        const int n = g->poles.size(), deg = g->degree;
        QVector<int> moved;
        if (n <= deg + 1 || g->knots.size() < 2 || g->mults.size() != g->knots.size()) {
            for (int i = 0; i < n; ++i) moved << i;
        } else {
            const double u = Curves::closestParam(*g, grab);
            int upper = std::upper_bound(g->knots.begin(), g->knots.end(), u) - g->knots.begin();
            if (upper >= g->knots.size()) upper = g->knots.size() - 1;   // past the end: FreeCAD's last span
            int idx = 0;
            for (int i = 1; i < g->mults.size() && i != upper; ++i) idx += g->mults[i];
            for (int k = 0, i = idx % n; k <= deg; ++k, i = (i + 1) % n) moved << i;
        }
        for (int i : moved) out.push_back({{id, kPoleBase + i}, g->poles[i] + delta});
        break;
    }
    }
    return out;
}

QHash<int, QLineF> rigidHandles(const Sketch &s)
{
    QHash<int, QLineF> out;
    for (const Constraint &c : s.constraints)
        if (c.type == Constraint::RigidGroup && c.refs.size() >= 2)
            if (const Geo *h = s.find(c.refs[0].geo); h && h->type == Geo::Line) out.insert(h->id, QLineF(h->p1, h->p2));
    return out;
}

// FreeCAD 26.3 Sketch::applyGroupTransformations: translate to the old handle start, scale by the
// length ratio, rotate by the angle between, translate to the new handle start.
void followRigidHandles(Sketch &s, const QHash<int, QLineF> &before)
{
    for (const Constraint &c : s.constraints) {
        if (c.type != Constraint::RigidGroup || c.refs.size() < 2) continue;
        const Geo *h = s.find(c.refs[0].geo);
        if (!h || h->type != Geo::Line || !before.contains(h->id)) continue;
        const QLineF pre = before.value(h->id), post(h->p1, h->p2);
        if (pre == post) continue;
        Xform x;
        x.centre = pre.p1();
        x.move = post.p1() - pre.p1();
        x.scale = pre.length() > 1e-7 ? post.length() / pre.length() : 1.0;
        if (pre.length() > 1e-7 && post.length() > 1e-7)
            x.turn = std::atan2(post.dy(), post.dx()) - std::atan2(pre.dy(), pre.dx());
        for (int i = 1; i < c.refs.size(); ++i)
            if (Geo *m = s.find(c.refs[i].geo)) { const QString name = m->name; *m = applyXform(*m, x); m->name = name; }
    }
}

int makeRigidGroup(Sketch &s, const QVector<int> &ids, QString *error)
{
    // FreeCAD 26.3 CmdSketcherConstrainGroup / addListConstraint: whole elements, no internal
    // helpers, at least two; a construction handle line up the left side of their bounding box.
    QVector<int> members;
    for (int id : ids) {
        const Geo *g = s.find(id);
        if (!g || isAxis(id) || members.contains(id)) continue;
        if (std::any_of(s.constraints.begin(), s.constraints.end(), [&](const Constraint &c) {
                return c.type == Constraint::InternalAlignment && !c.refs.isEmpty() && c.refs[0].geo == id; })) continue;
        if (g->type == Geo::Text || s.textOf(id) || s.rigidGroupOf(id, true)) {   // has its own handle, or is grouped already
            if (error) *error = "Texts, text handles and elements already in a group can't be grouped.";
            return 0;
        }
        members << id;
    }
    if (members.size() < 2) { if (error) *error = "Select at least two elements to group."; return 0; }
    QRectF box;
    for (int id : members) {
        const QRectF b = Curves::bounds(*s.find(id));
        box = box.isNull() ? b : box.united(b);
    }
    if (box.height() < 1e-7 && box.width() < 1e-7) { if (error) *error = "The elements have no size."; return 0; }
    const int group = s.find(members.first())->group;
    // the members' helpers (ellipse axes and foci) that nothing else uses are deleted, as FreeCAD does
    for (int id : members)
        for (int hid : ellipseHelpers(s, id)) {
            const bool used = std::any_of(s.constraints.begin(), s.constraints.end(), [&](const Constraint &c) {
                return c.type != Constraint::InternalAlignment && std::any_of(c.refs.begin(), c.refs.end(), [&](const Ref &r) { return r.geo == hid; }); });
            if (!used) s.remove(hid);
        }
    Geo h;
    h.type = Geo::Line;
    h.construction = true;
    h.group = group;
    h.p1 = QPointF(box.left(), box.top());      // QRectF: top = smallest y (sketch Y is up)
    h.p2 = QPointF(box.left(), box.bottom());
    if (box.height() < 1e-7) h.p2 = QPointF(box.right(), box.top());   // a flat set: along its bottom instead
    const int hid = s.add(h);
    Constraint c = make(Constraint::RigidGroup, {Ref{hid, Edge}});
    for (int id : members) c.refs << Ref{id, Edge};
    c.group = group;
    return s.addConstraint(c);
}

} // namespace Tools
