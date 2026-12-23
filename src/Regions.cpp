// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#include "Regions.h"
#include "Curves.h"

#include <QLineF>
#include <QPolygonF>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <numeric>

namespace Regions {
namespace {

double period(const Geo &g)
{
    if (g.type == Geo::BSpline) return g.knots.isEmpty() ? 1 : g.knots.back() - g.knots.front();
    return 2 * M_PI;
}

// The piece of g between parameters a < b, as an element the SVG writer can draw exactly.
bool piece(const Geo &g, double a, double b, Geo *out)
{
    Geo p;
    p.id = g.id;
    p.group = g.group;
    switch (g.type) {
    case Geo::Line:
        p.type = Geo::Line;
        p.p1 = Curves::value(g, a);
        p.p2 = Curves::value(g, b);
        break;
    case Geo::Circle: case Geo::Arc:
        p.type = Geo::Arc;
        p.center = g.center; p.r = g.r; p.a0 = a; p.a1 = b;
        break;
    case Geo::Ellipse: case Geo::ArcOfEllipse:
        p = g;
        p.type = Geo::ArcOfEllipse;
        p.a0 = a; p.a1 = b;
        break;
    case Geo::ArcOfHyperbola: case Geo::ArcOfParabola:
        p = g;
        p.a0 = a; p.a1 = b;
        break;
    case Geo::BSpline: {
        if (g.periodic) {
            // open it at a; the copy runs over [a, a + period] (Curves::unwrapPeriodic)
            const Geo u = Curves::unwrapPeriodic(g, a);
            const double u0 = Curves::paramStart(u);
            p = Curves::subBSpline(u, u0, u0 + (b - a));
        } else p = Curves::subBSpline(g, a, b);
        p.id = g.id;
        p.group = g.group;
        break;
    }
    default: return false;
    }
    *out = p;
    return true;
}

struct Edge {
    Geo geo;              // the piece, start -> end
    int curve = -1;       // which input curve it is a piece of
    int from = -1, to = -1;
    QVector<QPointF> poly;   // start -> end
    double length = 0;
    bool alive = true;
};

}   // namespace

QVector<Area> find(const QVector<const Geo *> &input)
{
    QVector<const Geo *> curves;
    QRectF all;
    for (const Geo *g : input)
        if (g->isCurve()) { curves << g; all |= Curves::bounds(*g); }
    QVector<Area> result;
    if (curves.isEmpty()) return result;
    const double extent = std::max({1.0, all.width(), all.height()});
    const double eps = 1e-6 * extent;   // points closer than this are the same point

    // 1. where each curve is cut: its own ends, other curves' ends on it, crossings
    const int n = curves.size();
    QVector<QRectF> boxes(n);
    for (int i = 0; i < n; ++i) boxes[i] = Curves::bounds(*curves[i]).adjusted(-eps, -eps, eps, eps);
    QVector<QVector<QPointF>> cuts(n);
    for (int i = 0; i < n; ++i)
        if (!curves[i]->isClosed()) cuts[i] << curves[i]->point(Start) << curves[i]->point(End);
    for (int i = 0; i < n; ++i)
        for (int j = 0; j < n; ++j) {
            if (i == j || !boxes[i].intersects(boxes[j])) continue;
            if (!curves[j]->isClosed())   // j's ends lying on i (T-joints, overlapping lines)
                for (QPointF e : {curves[j]->point(Start), curves[j]->point(End)})
                    if (boxes[i].contains(e) && Curves::distance(*curves[i], e) < eps) cuts[i] << e;
            if (j > i)
                for (QPointF x : Curves::intersections(*curves[i], *curves[j])) { cuts[i] << x; cuts[j] << x; }
        }

    // 2. pieces between the cuts
    QVector<QPointF> nodes;
    auto nodeOf = [&](QPointF p) {
        for (int k = 0; k < nodes.size(); ++k)
            if (QLineF(nodes[k], p).length() < eps * 10) return k;
        nodes << p;
        return int(nodes.size() - 1);
    };
    QVector<Edge> edges;
    for (int i = 0; i < n; ++i) {
        const Geo &g = *curves[i];
        const bool closed = g.isClosed();
        const double t0 = Curves::paramStart(g), t1 = closed ? t0 + period(g) : Curves::paramEnd(g);
        std::vector<double> ts;
        for (QPointF c : cuts[i]) {
            double t = Curves::closestParam(g, c);
            if (closed) { while (t < t0) t += period(g); while (t >= t1) t -= period(g); }
            ts.push_back(std::clamp(t, t0, t1));
        }
        std::sort(ts.begin(), ts.end());
        // the same point twice
        std::vector<double> uniq;
        for (double t : ts)
            if (uniq.empty() || QLineF(Curves::value(g, t), Curves::value(g, uniq.back())).length() > eps * 10) uniq.push_back(t);
        if (closed) {
            if (uniq.size() > 1 && QLineF(Curves::value(g, uniq.front()), Curves::value(g, uniq.back())).length() <= eps * 10) uniq.pop_back();
            // a closed curve is cut at least twice, so no piece starts and ends at one point
            if (uniq.empty()) uniq.push_back(t0);
            if (uniq.size() == 1) uniq.push_back(uniq[0] + period(g) / 2 < t1 ? uniq[0] + period(g) / 2 : uniq[0] - period(g) / 2);
            std::sort(uniq.begin(), uniq.end());
            uniq.push_back(uniq.front() + period(g));   // the piece across the seam
        }
        for (size_t k = 0; k + 1 < uniq.size(); ++k) {
            Edge e;
            if (!piece(g, uniq[k], uniq[k + 1], &e.geo)) continue;
            e.poly = Curves::polyline(e.geo, 0.01 * std::max(1.0, extent / 1000));
            if (e.poly.size() < 2) continue;
            e.poly.front() = e.geo.point(Start);
            e.poly.back() = e.geo.point(End);
            for (int q = 0; q + 1 < e.poly.size(); ++q) e.length += QLineF(e.poly[q], e.poly[q + 1]).length();
            if (e.length < eps * 10) continue;
            e.curve = i;
            e.from = nodeOf(e.geo.point(Start));
            e.to = nodeOf(e.geo.point(End));
            if (e.from == e.to && e.length < eps * 100) continue;
            edges << e;
        }
    }

    // joints: where some curve ends (corners, T-joints). Elsewhere curves only cross.
    QVector<bool> joint(nodes.size(), false);
    for (const Geo *g : curves)
        if (!g->isClosed())
            for (QPointF e : {g->point(Start), g->point(End)})
                for (int k = 0; k < nodes.size(); ++k)
                    if (QLineF(nodes[k], e).length() < eps * 10) joint[k] = true;

    // 3. one edge per place: overlapping lines give the same piece twice
    for (int a = 0; a < edges.size(); ++a)
        for (int b = a + 1; b < edges.size(); ++b) {
            if (!edges[b].alive) continue;
            const Edge &A = edges[a], &B = edges[b];
            const bool sameEnds = (A.from == B.from && A.to == B.to) || (A.from == B.to && A.to == B.from);
            if (!sameEnds) continue;
            const QPointF ma = A.poly[A.poly.size() / 2];
            if (std::abs(A.length - B.length) < eps * 100 && Curves::distance(B.geo, ma) < eps * 100) edges[b].alive = false;
        }

    // 4. ends that lead nowhere bound nothing
    QVector<int> degree(nodes.size(), 0);
    for (const Edge &e : edges) if (e.alive) { ++degree[e.from]; ++degree[e.to]; }
    for (bool changed = true; changed;) {
        changed = false;
        for (Edge &e : edges)
            if (e.alive && (degree[e.from] < 2 || degree[e.to] < 2)) {
                e.alive = false;
                --degree[e.from]; --degree[e.to];
                changed = true;
            }
    }

    // 5. half-edges (2k = edge k forwards, 2k + 1 backwards), sorted around each node by the
    // direction they leave in: a point a little way along (pieces never cross between nodes, so a
    // short step tells tangent curves apart by their bend)
    QVector<double> step(nodes.size(), 1e300);
    for (const Edge &e : edges) if (e.alive) { step[e.from] = std::min(step[e.from], e.length); step[e.to] = std::min(step[e.to], e.length); }
    auto origin = [&](int h) { const Edge &e = edges[h / 2]; return h % 2 ? e.to : e.from; };
    auto dest = [&](int h) { const Edge &e = edges[h / 2]; return h % 2 ? e.from : e.to; };
    auto leaving = [&](int h) {
        const Edge &e = edges[h / 2];
        const int node = origin(h);
        const double s = std::max(step[node] * 1e-3, eps * 10);   // how far along
        // walk the polyline from this end until s, then refine on the curve near there
        const double a = Curves::paramStart(e.geo), b = Curves::paramEnd(e.geo);
        double lo = 0, hi = 1;   // fraction of the parameter range from this end
        for (int it = 0; it < 60; ++it) {
            const double mid = (lo + hi) / 2;
            const double t = h % 2 ? b - (b - a) * mid : a + (b - a) * mid;
            if (QLineF(nodes[node], Curves::value(e.geo, t)).length() < s) lo = mid; else hi = mid;
        }
        const double t = h % 2 ? b - (b - a) * hi : a + (b - a) * hi;
        const QPointF d = Curves::value(e.geo, t) - nodes[node];
        return std::atan2(d.y(), d.x());
    };
    QVector<QVector<int>> around(nodes.size());
    QVector<double> angle(edges.size() * 2, 0);
    for (int k = 0; k < edges.size(); ++k) {
        if (!edges[k].alive) continue;
        for (int h : {2 * k, 2 * k + 1}) { angle[h] = leaving(h); around[origin(h)] << h; }
    }
    for (QVector<int> &l : around) std::sort(l.begin(), l.end(), [&](int x, int y) { return angle[x] < angle[y]; });
    // The face on the left: at the far node, the edge just clockwise of the way back (a planar
    // map: every face once). `whole` (the areas, user: "round shapes rather than 3 separate
    // shapes"): only at a joint may the walk turn; where curves just cross, it carries straight on
    // along the same curve, so overlapping outlines stay whole and overlap.
    auto next = [&](int h, bool whole) {
        const int v = dest(h);
        const QVector<int> &l = around[v];
        const int back = h ^ 1;
        if (whole && !joint[v]) {
            for (int c : l)
                if (c != back && edges[c / 2].curve == edges[h / 2].curve) return c;
        }
        const int i = l.indexOf(back);
        return l[(i - 1 + l.size()) % l.size()];
    };

    // 6. trace the walks
    struct Face { QVector<int> halves; double area = 0; QPolygonF poly; int component = -1; };
    auto trace = [&](bool whole) {
        QVector<Face> faces;
        QVector<bool> used(edges.size() * 2, false);
        for (int h0 = 0; h0 < edges.size() * 2; ++h0) {
            if (used[h0] || !edges[h0 / 2].alive) continue;
            Face f;
            int h = h0;
            for (int guard = 0; guard < 4 * edges.size() + 4 && !used[h]; ++guard) {
                used[h] = true;
                f.halves << h;
                const QVector<QPointF> &p = edges[h / 2].poly;
                if (h % 2) for (int q = p.size() - 1; q > 0; --q) f.poly << p[q];
                else for (int q = 0; q + 1 < p.size(); ++q) f.poly << p[q];
                h = next(h, whole);
            }
            if (h != h0) continue;   // not a closed walk (should not happen: next is one-to-one)
            double A = 0;
            for (int q = 0; q < f.poly.size(); ++q) {
                const QPointF a = f.poly[q], b = f.poly[(q + 1) % f.poly.size()];
                A += a.x() * b.y() - b.x() * a.y();
            }
            f.area = A / 2;
            f.component = -1;
            faces << f;
        }
        return faces;
    };
    const QVector<Face> faces = trace(true);    // the areas (positive walks)
    QVector<Face> planar = trace(false);        // the planar map: each drawing's outer outline

    // 7. connected drawings; each has one outer outline (the planar map's negative face). A drawing
    // inside an area of another makes a hole in the smallest area around it.
    QVector<int> comp(nodes.size());
    std::iota(comp.begin(), comp.end(), 0);
    std::function<int(int)> root = [&](int x) { return comp[x] == x ? x : comp[x] = root(comp[x]); };
    for (const Edge &e : edges) if (e.alive) comp[root(e.from)] = root(e.to);
    const double minArea = eps * eps * 1e4;
    std::map<int, int> outerOf;   // component -> its outer outline in the planar map
    for (int i = 0; i < planar.size(); ++i) {
        planar[i].component = root(origin(planar[i].halves[0]));
        if (planar[i].area >= 0) continue;
        auto it = outerOf.find(planar[i].component);
        if (it == outerOf.end() || planar[i].area < planar[it->second].area) outerOf[planar[i].component] = i;
    }

    // 8. which walks become areas. A whole walk (straight on at crossings) that never comes back
    // to a point it passed is a clean outline: kept, overlaps and all. Where walks wander (a curve
    // that joins at one end but crosses at the other: the user's window column ends on the frame
    // and crosses the pane edges), there is no single right answer: the planar faces (cut at every
    // line) fill the parts no kept outline covers.
    auto simple = [&](const Face &f) {
        QVector<int> seen;
        for (int h : f.halves) { const int v = origin(h); if (seen.contains(v)) return false; seen << v; }
        return true;
    };
    auto inside = [&](const QPolygonF &poly) {   // a point inside a face's polygon
        QPointF c(0, 0);
        for (QPointF p : poly) c += p;
        c /= std::max<qsizetype>(1, poly.size());
        if (poly.containsPoint(c, Qt::OddEvenFill)) return c;
        for (int q = 0; q < poly.size(); ++q) {
            const QPointF a = poly[q], b = poly[(q + 1) % poly.size()], m = (a + b) / 2;
            const double L = QLineF(a, b).length();
            if (L <= 0) continue;
            const QPointF nrm(-(b - a).y() / L, (b - a).x() / L);   // left of the walk: inside
            for (double d = L / 4; d > eps; d /= 4)
                if (poly.containsPoint(m + nrm * d, Qt::OddEvenFill)) return m + nrm * d;
        }
        return c;
    };
    struct Pick { const Face *face; bool fromPlanar; };
    QVector<Pick> picks;
    for (const Face &f : faces) if (f.area > minArea && simple(f)) picks << Pick{&f, false};
    const int kept = picks.size();
    for (const Face &f : planar) {
        if (f.area <= minArea) continue;
        const QPointF p = inside(f.poly);
        bool covered = false;
        for (int i = 0; i < kept && !covered; ++i) {
            const QPolygonF &o = picks[i].face->poly;
            covered = o.boundingRect().contains(p) && o.containsPoint(p, Qt::OddEvenFill);
        }
        if (!covered) picks << Pick{&f, true};
    }

    // 9. holes: a separate drawing inside an area makes a hole in the smallest area around it
    QVector<int> pickComp(picks.size());
    for (int i = 0; i < picks.size(); ++i) pickComp[i] = root(origin(picks[i].face->halves[0]));
    QVector<QVector<int>> holes(picks.size());
    for (auto [c, outer] : outerOf) {
        const QPointF probe = planar[outer].poly.value(0);
        int best = -1;
        for (int i = 0; i < picks.size(); ++i) {
            const Face &f = *picks[i].face;
            if (pickComp[i] == c) continue;
            if (!f.poly.boundingRect().contains(probe) || !f.poly.containsPoint(probe, Qt::OddEvenFill)) continue;
            if (best < 0 || f.area < picks[best].face->area) best = i;
        }
        if (best >= 0) holes[best] << outer;
    }

    // 10. the areas, as loops of exact pieces
    auto loop = [&](const Face &f) {
        QVector<ExportSeg> l;
        for (int h : f.halves) l << ExportSeg{edges[h / 2].geo, bool(h % 2)};
        return l;
    };
    for (int i = 0; i < picks.size(); ++i) {
        const Face &f = *picks[i].face;
        Area a;
        a.loops << loop(f);
        a.area = f.area;
        a.box = f.poly.boundingRect();
        for (int h : holes[i]) { a.loops << loop(planar[h]); a.area += planar[h].area; }
        result << a;
    }
    std::sort(result.begin(), result.end(), [](const Area &x, const Area &y) { return x.area > y.area; });
    return result;
}

}   // namespace Regions
