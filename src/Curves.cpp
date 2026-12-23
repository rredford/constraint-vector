// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#include "Curves.h"
#include "TextPath.h"
#include "Geo.h"      // planegcs: BSpline::splineValue (same basis as the solver)
#include <QLineF>
#include <functional>
#include <algorithm>
#include <cmath>

namespace Curves {

namespace {

double dot(QPointF a, QPointF b) { return a.x() * b.x() + a.y() * b.y(); }
double len(QPointF a) { return std::hypot(a.x(), a.y()); }

// ---- B-spline evaluation (mirrors planegcs BSpline::valueHomogenous) ----
struct Flat {
    std::vector<double> knots;   // flattened
};

Flat flatten(const Geo &g)
{
    Flat f;
    for (int i = 0; i < g.knots.size(); ++i) f.knots.insert(f.knots.end(), g.mults.value(i, 1), g.knots[i]);
    if (g.periodic && !g.knots.isEmpty()) {
        const double period = g.knots.back() - g.knots.front();
        const int c = g.degree + 1 - g.mults.front();
        std::vector<double> frontNew(f.knots.end() - g.mults.back() - c, f.knots.end() - g.mults.back());
        std::vector<double> backNew(f.knots.begin() + g.mults.front(), f.knots.begin() + g.mults.front() + c);
        f.knots.insert(f.knots.end(), backNew.begin(), backNew.end());
        f.knots.insert(f.knots.begin(), frontNew.begin(), frontNew.end());
        for (int i = 0; i < c; ++i) {
            f.knots[i] -= period;
            f.knots[f.knots.size() - 1 - i] += period;
        }
    }
    return f;
}

void bsplineEval(const Geo &g, const Flat &f, double u, QPointF *val, QPointF *der)
{
    const int p = g.degree, n = g.poles.size();
    size_t start = 0;
    for (int j = 1; j < g.mults.size() && g.knots[j] <= u; ++j) start += g.mults[j];
    if (!g.periodic && start >= size_t(n)) start = n - p - 1;
    auto P = [&](size_t i) { return g.poles[(start + i) % n]; };
    auto W = [&](size_t i) { return g.weights.value((start + i) % n, 1.0); };
    GCS::VEC_D d(p + 1);
    auto comb = [&](auto fn) {
        for (int i = 0; i <= p; ++i) d[i] = fn(i);
        return GCS::BSpline::splineValue(u, start + p, p, d, f.knots);
    };
    const double xw = comb([&](int i) { return P(i).x() * W(i); });
    const double yw = comb([&](int i) { return P(i).y() * W(i); });
    const double w = comb([&](int i) { return W(i); });
    if (val) *val = QPointF(xw / w, yw / w);
    if (der) {
        if (p == 0) { *der = {}; return; }
        GCS::VEC_D e(p);
        auto dcomb = [&](auto fn) {
            for (int i = 1; i <= p; ++i)
                e[i - 1] = (fn(i) - fn(i - 1)) / (f.knots[start + i + p] - f.knots[start + i]);
            return p * GCS::BSpline::splineValue(u, start + p, p - 1, e, f.knots);
        };
        const double dxw = dcomb([&](int i) { return P(i).x() * W(i); });
        const double dyw = dcomb([&](int i) { return P(i).y() * W(i); });
        const double dw = dcomb([&](int i) { return W(i); });
        *der = QPointF((dxw * w - xw * dw) / (w * w), (dyw * w - yw * dw) / (w * w));
    }
}

double wrapIntoArc(double a, double a0)
{
    while (a < a0 - 1e-12) a += 2 * M_PI;
    while (a > a0 + 2 * M_PI - 1e-12) a -= 2 * M_PI;
    return a;
}

} // namespace

double paramStart(const Geo &g)
{
    switch (g.type) {
    case Geo::Arc: case Geo::ArcOfEllipse: case Geo::ArcOfHyperbola: case Geo::ArcOfParabola: return g.a0;
    case Geo::BSpline: return g.knots.isEmpty() ? 0 : g.knots.front();
    default: return 0;
    }
}

double paramEnd(const Geo &g)
{
    switch (g.type) {
    case Geo::Line: return 1;
    case Geo::Circle: case Geo::Ellipse: return 2 * M_PI;
    case Geo::Arc: case Geo::ArcOfEllipse: case Geo::ArcOfHyperbola: case Geo::ArcOfParabola: return g.a1;
    case Geo::BSpline: return g.knots.isEmpty() ? 1 : g.knots.back();
    default: return 0;
    }
}

QPointF value(const Geo &g, double t)
{
    switch (g.type) {
    case Geo::Line: return g.p1 + t * (g.p2 - g.p1);
    case Geo::Circle: case Geo::Arc: return g.center + g.r * QPointF(std::cos(t), std::sin(t));
    case Geo::Ellipse: case Geo::ArcOfEllipse: return g.ellipsePoint(t);
    case Geo::ArcOfHyperbola: return g.hyperbolaPoint(t);
    case Geo::ArcOfParabola: return g.parabolaPoint(t);
    case Geo::BSpline: {
        if (g.poles.size() < 2 || g.knots.size() < 2) return g.poles.value(0);
        QPointF v; bsplineEval(g, flatten(g), std::clamp(t, paramStart(g), paramEnd(g)), &v, nullptr);
        return v;
    }
    default: return g.p1;
    }
}

QPointF derivative(const Geo &g, double t)
{
    switch (g.type) {
    case Geo::Line: return g.p2 - g.p1;
    case Geo::Circle: case Geo::Arc: return g.r * QPointF(-std::sin(t), std::cos(t));
    case Geo::Ellipse: case Geo::ArcOfEllipse:
        return -g.r * std::sin(t) * g.majorDir() + g.r2 * std::cos(t) * g.minorDir();
    case Geo::ArcOfHyperbola: return g.r * std::sinh(t) * g.majorDir() + g.r2 * std::cosh(t) * g.minorDir();
    case Geo::ArcOfParabola: return (t / (2 * g.r)) * g.majorDir() + g.minorDir();
    case Geo::BSpline: {
        if (g.poles.size() < 2 || g.knots.size() < 2) return {};
        QPointF d; bsplineEval(g, flatten(g), std::clamp(t, paramStart(g), paramEnd(g)), nullptr, &d);
        return d;
    }
    default: return {};
    }
}

QPointF unitTangent(const Geo &g, double t)
{
    QPointF d = derivative(g, t);
    double l = len(d);
    if (l < 1e-15) {   // cusp or degenerate: look a little further along
        const double h = (paramEnd(g) - paramStart(g)) * 1e-6;
        d = value(g, std::min(t + h, paramEnd(g))) - value(g, std::max(t - h, paramStart(g)));
        l = len(d);
    }
    return l > 0 ? d / l : QPointF(1, 0);
}

double closestParam(const Geo &g, QPointF p)
{
    const double t0 = paramStart(g), t1 = paramEnd(g);
    if (g.type == Geo::Line) {
        QPointF d = g.p2 - g.p1;
        double l2 = dot(d, d);
        return l2 > 0 ? std::clamp(dot(p - g.p1, d) / l2, 0.0, 1.0) : 0;
    }
    if (g.type == Geo::Circle || g.type == Geo::Arc) {
        double a = std::atan2(p.y() - g.center.y(), p.x() - g.center.x());
        if (g.type == Geo::Circle) return a < 0 ? a + 2 * M_PI : a;
        a = wrapIntoArc(a, g.a0);
        if (a <= g.a1) return a;
        return QLineF(p, g.arcStart()).length() < QLineF(p, g.arcEnd()).length() ? g.a0 : g.a1;
    }
    // general: coarse search then Newton on (C(t) - p) . C'(t) = 0. Closed curves wrap around
    // their seam (no clamping there), open ones stay inside their range.
    const bool closed = g.isClosed();
    const double period = t1 - t0;
    auto wrap = [&](double t) { return closed ? t0 + std::fmod(std::fmod(t - t0, period) + period, period) : std::clamp(t, t0, t1); };
    auto V = [&](double t) { return value(g, wrap(t)); };
    auto D = [&](double t) { return derivative(g, wrap(t)); };
    const int N = g.type == Geo::BSpline ? std::max(64, int(g.poles.size()) * 16) : 96;
    double best = t0, bd = 1e300;
    for (int i = 0; i <= N; ++i) {
        double t = t0 + (t1 - t0) * i / N;
        double d = QLineF(value(g, t), p).length();
        if (d < bd) { bd = d; best = t; }
    }
    double t = best;
    const double h = (t1 - t0) / N, eps = h * 1e-4;
    for (int it = 0; it < 40; ++it) {
        QPointF c = V(t), d1 = D(t);
        QPointF d2 = (D(t + eps) - D(t - eps)) / (2 * eps);
        double f = dot(c - p, d1), fp = dot(d1, d1) + dot(c - p, d2);
        if (std::abs(fp) < 1e-300) break;
        double nt = std::clamp(t - f / fp, best - h, best + h);
        if (!closed) nt = std::clamp(nt, t0, t1);
        if (std::abs(nt - t) < 1e-15 * std::max(1.0, std::abs(t))) { t = nt; break; }
        t = nt;
    }
    return wrap(t);
}

double distance(const Geo &g, QPointF p)
{
    if (!g.isCurve()) return QLineF(p, g.p1).length();
    return QLineF(p, value(g, closestParam(g, p))).length();
}

QVector<double> spanBreaks(const Geo &g)
{
    QVector<double> b;
    if (g.type == Geo::BSpline) b = g.knots;
    else b = {paramStart(g), paramEnd(g)};
    return b;
}

QVector<QPointF> polyline(const Geo &g, double tol)
{
    QVector<QPointF> out;
    if (g.type == Geo::Line) return {g.p1, g.p2};
    const QVector<double> br = spanBreaks(g);
    for (int s = 0; s + 1 < br.size(); ++s) {
        const double a = br[s], b = br[s + 1];
        if (b <= a) continue;
        // segments from curvature bound: sample, then refine where chord error is large
        std::function<void(double, double, QPointF, QPointF, int)> rec = [&](double ta, double tb, QPointF pa, QPointF pb, int depth) {
            double tm = (ta + tb) / 2;
            QPointF pm = value(g, tm);
            QPointF mid = (pa + pb) / 2;
            double q1 = (3 * ta + tb) / 4, q3 = (ta + 3 * tb) / 4;
            double err = std::max({QLineF(pm, mid).length(),
                                   QLineF(value(g, q1), (3 * pa + pb) / 4).length(),
                                   QLineF(value(g, q3), (pa + 3 * pb) / 4).length()});
            if (depth < 16 && (err > tol || depth < 2)) {
                rec(ta, tm, pa, pm, depth + 1);
                rec(tm, tb, pm, pb, depth + 1);
            } else out << pb;
        };
        QPointF pa = value(g, a);
        if (out.isEmpty()) out << pa;
        rec(a, b, pa, value(g, b), 0);
    }
    if (g.isClosed() && !out.isEmpty()) out.last() = out.first();
    return out;
}

QVector<QPointF> cubics(const Geo &g, double tol)
{
    QVector<QPointF> out;
    auto seg = [&](double a, double b) {
        const double h = b - a;
        QPointF p0 = value(g, a), p1 = value(g, b);
        QPointF d0 = derivative(g, a), d1 = derivative(g, b);
        out << p0 << p0 + d0 * h / 3 << p1 - d1 * h / 3 << p1;
    };
    if (g.type == Geo::Line) { out << g.p1 << g.p1 + (g.p2 - g.p1) / 3 << g.p1 + 2 * (g.p2 - g.p1) / 3 << g.p2; return out; }
    const QVector<double> br = spanBreaks(g);
    const bool exact = g.type == Geo::BSpline && g.degree <= 3 && !isRational(g);
    for (int s = 0; s + 1 < br.size(); ++s) {
        const double a = br[s], b = br[s + 1];
        if (b <= a) continue;
        if (exact) { seg(a, b); continue; }   // a polynomial piece of degree <= 3: Hermite is exact
        // conic / rational: subdivide until the midpoint of each Hermite piece is within tol
        std::function<void(double, double, int)> rec = [&](double ta, double tb, int depth) {
            const double hh = tb - ta, tm = (ta + tb) / 2;
            QPointF p0 = value(g, ta), p1 = value(g, tb), d0 = derivative(g, ta), d1 = derivative(g, tb);
            QPointF c1 = p0 + d0 * hh / 3, c2 = p1 - d1 * hh / 3;
            auto bez = [&](double u) { double v = 1 - u; return v * v * v * p0 + 3 * v * v * u * c1 + 3 * v * u * u * c2 + u * u * u * p1; };
            double err = 0;   // distance from the curve at a few places along the piece
            for (double u : {0.25, 0.5, 0.75}) err = std::max(err, QLineF(bez(u), value(g, ta + u * hh)).length());
            (void)tm;
            if (depth < 12 && (err > tol || hh > M_PI / 2 + 1e-9)) { rec(ta, tm, depth + 1); rec(tm, tb, depth + 1); }
            else out << p0 << c1 << c2 << p1;
        };
        rec(a, b, 0);
    }
    return out;
}

void clampedUniformKnots(int n, int degree, QVector<double> *knots, QVector<int> *mults)
{
    knots->clear(); mults->clear();
    const int spans = std::max(1, n - degree);
    for (int i = 0; i <= spans; ++i) {
        knots->push_back(double(i) / spans);
        mults->push_back(i == 0 || i == spans ? degree + 1 : 1);
    }
}

void normaliseBSpline(Geo &g)
{
    const int n = g.poles.size();
    if (n < 2) return;
    if (g.periodic) g.degree = std::clamp(g.degree, 1, n);   // FreeCAD: up to the number of poles (3 poles: cubic)
    else g.degree = std::clamp(g.degree, 1, n - 1);
    if (g.weights.size() != n) g.weights = QVector<double>(n, 1.0);
    int sum = 0;
    for (int m : g.mults) sum += m;
    const bool ok = g.knots.size() >= 2 && g.knots.size() == g.mults.size()
                 && (g.periodic ? sum - g.mults.back() == n : sum == n + g.degree + 1);
    if (!ok) {
        if (g.periodic) {   // uniform periodic: n + 1 knots, multiplicity 1
            g.knots.clear(); g.mults.clear();
            for (int i = 0; i <= n; ++i) { g.knots << double(i) / n; g.mults << 1; }
        } else clampedUniformKnots(n, g.degree, &g.knots, &g.mults);
    }
}


namespace {
// Solves A x = b (n x n, row-major) with partial pivoting; b holds two columns (x and y).
bool solveLinear(QVector<double> A, QVector<QPointF> &b)
{
    const int n = b.size();
    for (int c = 0; c < n; ++c) {
        int piv = c;
        for (int r = c + 1; r < n; ++r) if (std::abs(A[r * n + c]) > std::abs(A[piv * n + c])) piv = r;
        if (std::abs(A[piv * n + c]) < 1e-14) return false;
        if (piv != c) { for (int k = 0; k < n; ++k) std::swap(A[c * n + k], A[piv * n + k]); std::swap(b[c], b[piv]); }
        for (int r = c + 1; r < n; ++r) {
            const double f = A[r * n + c] / A[c * n + c];
            if (f == 0) continue;
            for (int k = c; k < n; ++k) A[r * n + k] -= f * A[c * n + k];
            b[r] -= f * b[c];
        }
    }
    for (int r = n - 1; r >= 0; --r) {
        QPointF v = b[r];
        for (int k = r + 1; k < n; ++k) v -= A[r * n + k] * b[k];
        b[r] = v / A[r * n + r];
    }
    return true;
}

// Derivative at u of the polynomial through (us[i], qs[i]) (Lagrange form).
QPointF lagrangeDerivative(const QVector<double> &us, const QVector<QPointF> &qs, double u)
{
    QPointF d;
    for (int j = 0; j < us.size(); ++j) {
        double s = 0;
        for (int k = 0; k < us.size(); ++k) {
            if (k == j) continue;
            double prod = 1.0 / (us[j] - us[k]);
            for (int l = 0; l < us.size(); ++l)
                if (l != j && l != k) prod *= (u - us[l]) / (us[j] - us[l]);
            s += prod;
        }
        d += s * qs[j];
    }
    return d;
}
} // namespace

bool interpolateBSpline(const QVector<QPointF> &pts, bool periodic, Geo *out, QVector<int> *knotOf)
{
    const int n = pts.size();
    if (n < 2 || (periodic && n < 3)) return false;
    QVector<double> u{0};
    for (int i = 1; i < n; ++i) {
        const double d = QLineF(pts[i - 1], pts[i]).length();
        if (d < 1e-9) return false;
        u << u.last() + d;
    }
    Geo g; g.type = Geo::BSpline; g.degree = 3; g.periodic = periodic;
    QVector<int> kOf(n);
    for (int i = 0; i < n; ++i) kOf[i] = i;
    if (!periodic && n <= 3) {
        QPointF c1, c2;
        if (n == 2) { c1 = pts[0] + (pts[1] - pts[0]) / 3; c2 = pts[0] + (pts[1] - pts[0]) * 2 / 3; }
        else {   // quadratic Bezier through the middle point at its chord parameter, raised to cubic
            const double t = u[1] / u[2];
            const QPointF c = (pts[1] - (1 - t) * (1 - t) * pts[0] - t * t * pts[2]) / (2 * t * (1 - t));
            c1 = pts[0] / 3 + c * 2 / 3; c2 = c * 2 / 3 + pts[2] / 3;
            kOf = {0, -1, 1};
        }
        g.poles = {pts.first(), c1, c2, pts.last()};
        g.knots = {0, u.last()}; g.mults = {4, 4};
    } else {
        if (periodic) {
            const double d = QLineF(pts.last(), pts.first()).length();
            if (d < 1e-9) return false;
            g.knots = u; g.knots << u.last() + d;
            g.mults = QVector<int>(n + 1, 1); g.mults.first() = 2; g.mults.last() = 2;
        } else {
            g.knots = u;
            g.mults = QVector<int>(n, 1); g.mults.first() = 4; g.mults.last() = 4;
        }
        int m = 0;
        for (int i = 0; i < g.mults.size() - (periodic ? 1 : 0); ++i) m += g.mults[i];
        if (!periodic) m -= 4;   // clamped: sum = poles + degree + 1
        // The curve is linear in its poles: build the system column by column with unit poles.
        QVector<double> A(m * m, 0.0);
        QVector<QPointF> b(m);
        const int k = std::min(4, n);
        QVector<double> rowU; QVector<int> rowD;   // parameter and derivative order of each equation
        for (int i = 0; i < n; ++i) { rowU << u[i]; rowD << 0; b[i] = pts[i]; }
        rowU << u[0]; rowD << 1; b[n] = lagrangeDerivative(u.mid(0, k), pts.mid(0, k), u[0]);
        if (!periodic) { rowU << u[n - 1]; rowD << 1; b[n + 1] = lagrangeDerivative(u.mid(n - k, k), pts.mid(n - k, k), u[n - 1]); }
        Geo unit = g;
        unit.weights = QVector<double>(m, 1.0);
        for (int j = 0; j < m; ++j) {
            unit.poles = QVector<QPointF>(m, QPointF());
            unit.poles[j] = QPointF(1, 0);
            for (int r = 0; r < m; ++r)
                A[r * m + j] = (rowD[r] ? derivative(unit, rowU[r]) : value(unit, rowU[r])).x();
        }
        if (!solveLinear(A, b)) return false;
        g.poles = b;
    }
    g.weights = QVector<double>(g.poles.size(), 1.0);
    *out = g;
    if (knotOf) *knotOf = kOf;
    return true;
}

bool isRational(const Geo &g)
{
    for (double w : g.weights) if (std::abs(w - 1.0) > 1e-12) return true;
    return false;
}

bool splitBSpline(const Geo &g, double u, Geo *left, Geo *right)
{
    if (g.type != Geo::BSpline || g.periodic || g.poles.size() < 2) return false;
    const int p = g.degree;
    if (u <= paramStart(g) + 1e-12 || u >= paramEnd(g) - 1e-12) return false;
    std::vector<double> U = flatten(g).knots;
    struct H { double x, y, w; };
    std::vector<H> P;
    for (int i = 0; i < g.poles.size(); ++i) { double w = g.weights.value(i, 1.0); P.push_back({g.poles[i].x() * w, g.poles[i].y() * w, w}); }
    auto mult = [&] { int m = 0; for (double k : U) if (std::abs(k - u) < 1e-12) ++m; return m; };
    while (mult() < p) {   // Boehm: insert u once
        int k = p;
        while (k + 1 < int(U.size()) - p - 1 && U[k + 1] <= u) ++k;
        const int sm = mult();
        std::vector<H> Q(P.size() + 1);
        for (int i = 0; i < int(Q.size()); ++i) {
            if (i <= k - p) Q[i] = P[i];
            else if (i >= k - sm + 1) Q[i] = P[i - 1];
            else {
                const double a = (u - U[i]) / (U[i + p] - U[i]);
                Q[i] = {(1 - a) * P[i - 1].x + a * P[i].x, (1 - a) * P[i - 1].y + a * P[i].y, (1 - a) * P[i - 1].w + a * P[i].w};
            }
        }
        U.insert(U.begin() + k + 1, u);
        P = Q;
    }
    // U now holds u p times; split there.
    int last = 0;
    while (last < int(U.size()) && U[last] <= u + 1e-12) ++last;   // U[0, last) <= u
    std::vector<double> UL(U.begin(), U.begin() + last), UR(U.begin() + last - p, U.end());
    UL.push_back(u);
    UR.insert(UR.begin(), u);
    const int nl = int(UL.size()) - p - 1;
    auto make = [&](const std::vector<double> &K, int from, int count) {
        Geo r = g;
        r.poles.clear(); r.weights.clear(); r.knots.clear(); r.mults.clear();
        for (int i = from; i < from + count; ++i) { r.poles << QPointF(P[i].x / P[i].w, P[i].y / P[i].w); r.weights << P[i].w; }
        for (double k : K) {
            if (!r.knots.isEmpty() && std::abs(r.knots.last() - k) < 1e-12) ++r.mults.last();
            else { r.knots << k; r.mults << 1; }
        }
        return r;
    };
    if (left) *left = make(UL, 0, nl);
    if (right) *right = make(UR, nl - 1, int(P.size()) - nl + 1);
    return true;
}

Geo unwrapPeriodic(const Geo &g, double t)
{
    if (g.type != Geo::BSpline || !g.periodic || g.knots.size() < 2) return g;
    const int p = g.degree, n = g.poles.size();
    const double k0 = g.knots.front(), period = g.knots.back() - k0;
    t = k0 + std::fmod(std::fmod(t - k0, period) + period, period);
    // Unroll over three periods: pole i is pole i mod n, and the knot vector satisfies
    // U[i + n] = U[i] + period. Domain [U[p], U[3n]] starts at k0 and covers [t, t + period].
    const std::vector<double> f = flatten(g).knots;
    std::vector<double> U(f.begin(), f.end());
    while (int(U.size()) < 3 * n + p + 1) U.push_back(U[U.size() - n] + period);
    U.resize(3 * n + p + 1);
    struct H { double x, y, w; };
    std::vector<H> P;
    for (int i = 0; i < 3 * n; ++i) { const double w = g.weights.value(i % n, 1.0); P.push_back({g.poles[i % n].x() * w, g.poles[i % n].y() * w, w}); }
    auto multOf = [&](double u) { int m = 0; for (double k : U) if (std::abs(k - u) < 1e-10) ++m; return m; };
    auto insert = [&](double u) {   // Boehm, until u has multiplicity p
        while (multOf(u) < p) {
            int k = p;
            while (k + 1 < int(U.size()) - p - 1 && U[k + 1] <= u + 1e-12) ++k;
            const int sm = multOf(u);
            std::vector<H> Q(P.size() + 1);
            for (int i = 0; i < int(Q.size()); ++i) {
                if (i <= k - p) Q[i] = P[i];
                else if (i >= k - sm + 1) Q[i] = P[i - 1];
                else {
                    const double a = (u - U[i]) / (U[i + p] - U[i]);
                    Q[i] = {(1 - a) * P[i - 1].x + a * P[i].x, (1 - a) * P[i - 1].y + a * P[i].y, (1 - a) * P[i - 1].w + a * P[i].w};
                }
            }
            U.insert(U.begin() + k + 1, u);
            P = Q;
        }
    };
    const double a = t, b = t + period;
    insert(a);
    insert(b);
    // With u at multiplicity p from index i (U[i..i+p-1] = u), the curve passes through pole i - 1.
    auto firstIndex = [&](double u) {
        int last = -1;
        for (int i = 0; i < int(U.size()); ++i) if (std::abs(U[i] - u) < 1e-10) last = i;
        return last - p + 1;   // the last p occurrences
    };
    const int ia = firstIndex(a), ib = firstIndex(b);
    Geo r = g;
    r.periodic = false;
    r.poles.clear(); r.weights.clear(); r.knots.clear(); r.mults.clear();
    for (int i = ia - 1; i <= ib - 1; ++i) { r.poles << QPointF(P[i].x / P[i].w, P[i].y / P[i].w); r.weights << P[i].w; }
    r.knots << a; r.mults << p + 1;
    for (int i = ia + p; i < ib; ++i) {
        if (std::abs(U[i] - r.knots.last()) < 1e-10) ++r.mults.last();
        else { r.knots << U[i]; r.mults << 1; }
    }
    if (std::abs(r.knots.last() - b) < 1e-10) r.mults.last() = p + 1;
    else { r.knots << b; r.mults << p + 1; }
    return r;
}

Geo subBSpline(const Geo &g, double a, double b)
{
    Geo l, r, m = g;
    if (splitBSpline(m, a, nullptr, &r)) m = r;
    if (splitBSpline(m, b, &l, nullptr)) m = l;
    return m;
}

QRectF bounds(const Geo &g)
{
    QVector<QPointF> pts;
    switch (g.type) {
    case Geo::Point: return QRectF(g.p1, g.p1);
    case Geo::Line: return QRectF(g.p1, g.p2).normalized();
    case Geo::Circle: return QRectF(g.center.x() - g.r, g.center.y() - g.r, 2 * g.r, 2 * g.r);
    case Geo::Text: pts = TextPath::frame(g); break;
    default: pts = polyline(g, 0.01); break;
    }
    if (pts.isEmpty()) return QRectF(g.p1, g.p1);
    double x0 = pts[0].x(), x1 = x0, y0 = pts[0].y(), y1 = y0;
    for (QPointF p : pts) { x0 = std::min(x0, p.x()); x1 = std::max(x1, p.x()); y0 = std::min(y0, p.y()); y1 = std::max(y1, p.y()); }
    return QRectF(QPointF(x0, y0), QPointF(x1, y1));
}

QVector<QPointF> intersections(const Geo &a, const Geo &b)
{
    // Polylines find candidates; Newton on both parameters makes them exact.
    QVector<QPointF> out;
    if (!a.isCurve() || !b.isCurve()) return out;
    const QVector<QPointF> pa = polyline(a, 0.05), pb = polyline(b, 0.05);
    auto segX = [](QPointF p1, QPointF p2, QPointF q1, QPointF q2, double *s, double *t) {
        QPointF r = p2 - p1, d = q2 - q1;
        double den = r.x() * d.y() - r.y() * d.x();
        if (std::abs(den) < 1e-18) return false;
        QPointF w = q1 - p1;
        *s = (w.x() * d.y() - w.y() * d.x()) / den;
        *t = (w.x() * r.y() - w.y() * r.x()) / den;
        return *s >= -1e-9 && *s <= 1 + 1e-9 && *t >= -1e-9 && *t <= 1 + 1e-9;
    };
    for (int i = 0; i + 1 < pa.size(); ++i)
        for (int j = 0; j + 1 < pb.size(); ++j) {
            double s, t;
            if (!segX(pa[i], pa[i + 1], pb[j], pb[j + 1], &s, &t)) continue;
            QPointF guess = pa[i] + s * (pa[i + 1] - pa[i]);
            // refine: u on a, v on b with A(u) = B(v)
            double u = closestParam(a, guess), v = closestParam(b, guess);
            for (int it = 0; it < 40; ++it) {
                QPointF F = value(a, u) - value(b, v);
                if (len(F) < 1e-13) break;
                QPointF du = derivative(a, u), dv = -derivative(b, v);
                double det = du.x() * dv.y() - du.y() * dv.x();
                if (std::abs(det) < 1e-18) break;
                double su = (F.x() * dv.y() - F.y() * dv.x()) / det;
                double sv = (du.x() * F.y() - du.y() * F.x()) / det;
                u = std::clamp(u - su, paramStart(a), paramEnd(a));
                v = std::clamp(v - sv, paramStart(b), paramEnd(b));
            }
            QPointF x = value(a, u);
            if (QLineF(x, value(b, v)).length() > 1e-7) x = guess;   // tangential touch: keep the estimate
            bool dup = false;
            for (QPointF q : out) if (QLineF(q, x).length() < 1e-6) dup = true;
            if (!dup) out << x;
        }
    return out;
}


// ---------------- B-spline editing ----------------
int bsplinePoleCount(const Geo &g)
{
    int sum = 0;
    for (int m : g.mults) sum += m;
    return g.periodic ? sum - g.mults.value(g.mults.size() - 1, 0) : sum - g.degree - 1;
}

namespace {
// Basis function values of every pole of g at t (g's own evaluator with unit poles).
QVector<double> basisRow(const Geo &g, double t)
{
    const int n = g.poles.size();
    Geo u = g;
    u.weights = QVector<double>(n, 1.0);
    QVector<double> row(n);
    for (int j = 0; j < n; ++j) {
        for (int i = 0; i < n; ++i) u.poles[i] = QPointF(i == j ? 1 : 0, 0);
        row[j] = value(u, t).x();
    }
    return row;
}
// Homogeneous point (x w, y w, w) of g at t.
struct HP { double x = 0, y = 0, w = 0; };
HP homogeneous(const Geo &g, double t)
{
    if (g.type != Geo::BSpline || !isRational(g)) { const QPointF p = value(g, t); return {p.x(), p.y(), 1}; }
    const QVector<double> row = basisRow(g, t);
    HP h;
    for (int j = 0; j < row.size(); ++j) {
        const double w = g.weights.value(j, 1.0);
        h.x += row[j] * g.poles[j].x() * w; h.y += row[j] * g.poles[j].y() * w; h.w += row[j] * w;
    }
    return h;
}
// Solves the symmetric positive system A x = b for several right-hand sides (Cholesky with a tiny
// regularisation; n is small).
bool solveSpd(QVector<double> A, int n, QVector<QVector<double>> &B)
{
    double scale = 0;
    for (int i = 0; i < n; ++i) scale = std::max(scale, A[i * n + i]);
    for (int i = 0; i < n; ++i) A[i * n + i] += 1e-14 * (scale > 0 ? scale : 1);
    for (int j = 0; j < n; ++j) {
        double d = A[j * n + j];
        for (int k = 0; k < j; ++k) d -= A[j * n + k] * A[j * n + k];
        if (d <= 0) return false;
        A[j * n + j] = std::sqrt(d);
        for (int i = j + 1; i < n; ++i) {
            double v = A[i * n + j];
            for (int k = 0; k < j; ++k) v -= A[i * n + k] * A[j * n + k];
            A[i * n + j] = v / A[j * n + j];
        }
    }
    for (QVector<double> &b : B) {
        for (int i = 0; i < n; ++i) { double v = b[i]; for (int k = 0; k < i; ++k) v -= A[i * n + k] * b[k]; b[i] = v / A[i * n + i]; }
        for (int i = n - 1; i >= 0; --i) { double v = b[i]; for (int k = i + 1; k < n; ++k) v -= A[k * n + i] * b[k]; b[i] = v / A[i * n + i]; }
    }
    return true;
}
} // namespace

double refitBSpline(const Geo &src, Geo *t)
{
    const int n = bsplinePoleCount(*t);
    if (n < 2 || t->degree < 1) return 1e300;
    t->type = Geo::BSpline;
    t->poles = QVector<QPointF>(n);
    t->weights = QVector<double>(n, 1.0);
    const bool rational = src.type == Geo::BSpline ? isRational(src) : (src.type != Geo::Line && src.type != Geo::ArcOfParabola);
    const double a = paramStart(*t), b = paramEnd(*t);
    const double sa = paramStart(src), sb = paramEnd(src);
    auto srcParam = [&](double u) { return sa + (u - a) / (b - a) * (sb - sa); };   // the same parametrisation, rescaled
    // samples: 8 per span of the target and of the source
    QVector<double> us;
    QVector<double> br = t->knots;
    for (double k : spanBreaks(src)) br << a + (k - sa) / (sb - sa) * (b - a);
    std::sort(br.begin(), br.end());
    br.erase(std::unique(br.begin(), br.end(), [](double x, double y) { return std::abs(x - y) < 1e-12; }), br.end());
    for (int i = 0; i + 1 < br.size(); ++i)
        for (int k = 0; k < 8; ++k) us << br[i] + (br[i + 1] - br[i]) * (k + 0.5) / 8;
    us << a << b;
    // clamped: the end poles are the end points
    const bool clamped = !t->periodic;
    const HP h0 = homogeneous(src, sa), h1 = homogeneous(src, sb);
    QVector<int> freeIdx;
    for (int j = 0; j < n; ++j) if (!clamped || (j != 0 && j != n - 1)) freeIdx << j;
    const int m = freeIdx.size();
    QVector<double> A(m * m, 0.0);
    QVector<QVector<double>> B(3, QVector<double>(m, 0.0));
    for (double u : us) {
        const QVector<double> row = basisRow(*t, u);
        HP h = homogeneous(src, srcParam(u));
        if (!rational) h = HP{h.x / h.w, h.y / h.w, 1};
        if (clamped) {   // move the known end poles to the right-hand side
            const HP e0 = rational ? h0 : HP{h0.x / h0.w, h0.y / h0.w, 1}, e1 = rational ? h1 : HP{h1.x / h1.w, h1.y / h1.w, 1};
            h.x -= row[0] * e0.x + row[n - 1] * e1.x; h.y -= row[0] * e0.y + row[n - 1] * e1.y; h.w -= row[0] * e0.w + row[n - 1] * e1.w;
        }
        for (int i = 0; i < m; ++i) {
            const double ri = row[freeIdx[i]];
            if (ri == 0) continue;
            for (int k = 0; k < m; ++k) A[i * m + k] += ri * row[freeIdx[k]];
            B[0][i] += ri * h.x; B[1][i] += ri * h.y; B[2][i] += ri * h.w;
        }
    }
    if (m > 0 && !solveSpd(A, m, B)) return 1e300;
    auto setPole = [&](int j, HP h) {
        t->weights[j] = rational ? h.w : 1.0;
        t->poles[j] = rational ? QPointF(h.x / h.w, h.y / h.w) : QPointF(h.x / (h.w ? h.w : 1), h.y / (h.w ? h.w : 1));
    };
    for (int i = 0; i < m; ++i) setPole(freeIdx[i], HP{B[0][i], B[1][i], rational ? B[2][i] : 1});
    if (clamped) { setPole(0, h0); setPole(n - 1, h1); }
    double err = 0;
    for (int k = 0; k <= 200; ++k) {
        const double u = a + (b - a) * k / 200;
        err = std::max(err, QLineF(value(*t, u), value(src, srcParam(u))).length());
    }
    return err;
}

Geo increaseDegree(const Geo &g)
{
    Geo t = g;
    t.degree = g.degree + 1;
    for (int &m : t.mults) ++m;
    refitBSpline(g, &t);
    return t;
}

Geo decreaseDegree(const Geo &g, double tol, double *err)
{
    Geo t = g;
    t.degree = std::max(1, g.degree - 1);
    const int p = t.degree;
    t.mults.clear();
    for (int i = 0; i < g.knots.size(); ++i) {
        const bool end = !g.periodic && (i == 0 || i == g.knots.size() - 1);
        t.mults << (end ? p + 1 : p);   // C0 pieces, as OpenCascade's approximation (GeomAbs_C0)
    }
    double e = refitBSpline(g, &t);
    for (int round = 0; e > tol && t.knots.size() < 65 && round < 8; ++round) {   // halve every span
        Geo u = t;
        u.knots.clear(); u.mults.clear();
        for (int i = 0; i < t.knots.size(); ++i) {
            if (i) { u.knots << (t.knots[i - 1] + t.knots[i]) / 2; u.mults << p; }
            u.knots << t.knots[i]; u.mults << t.mults[i];
        }
        e = refitBSpline(g, &u);
        t = u;
    }
    if (err) *err = e;
    return t;
}

bool insertKnot(const Geo &g, double u, int mult, Geo *out, QString *why)
{
    if (g.type != Geo::BSpline) { *why = "Not a B-spline."; return false; }
    if (mult < 1 || mult > g.degree) { *why = "A knot's multiplicity is 1 to the degree."; return false; }
    if (u <= paramStart(g) + 1e-9 || u >= paramEnd(g) - 1e-9) {
        if (!g.periodic) { *why = "The knot must be inside the curve."; return false; }
    }
    Geo t = g;
    bool found = false;
    for (int i = 0; i < t.knots.size(); ++i)
        if (std::abs(t.knots[i] - u) < 1e-9) { t.mults[i] = std::max(t.mults[i], mult); found = true; }
    if (!found) {
        int i = 0;
        while (i < t.knots.size() && t.knots[i] < u) ++i;
        t.knots.insert(i, u); t.mults.insert(i, mult);
    }
    refitBSpline(g, &t);
    *out = t;
    return true;
}

bool changeMultiplicity(const Geo &g, int index, int delta, Geo *out, double *err, QString *why)
{
    if (g.type != Geo::BSpline || index < 0 || index >= g.knots.size()) { *why = "No such knot."; return false; }
    const bool end = !g.periodic && (index == 0 || index == g.knots.size() - 1);
    if (end) { *why = "The end knots of an open B-spline keep their multiplicity."; return false; }
    const int m = g.mults[index] + delta;
    if (m > g.degree) { *why = "The multiplicity cannot be raised beyond the degree of the B-spline."; return false; }
    if (m < 0) { *why = "The multiplicity cannot be lowered below zero."; return false; }
    Geo t = g;
    if (m == 0) {
        if (g.periodic && (index == 0 || index == g.knots.size() - 1)) { *why = "The periodic curve's first knot can't be removed."; return false; }
        t.knots.remove(index); t.mults.remove(index);
    } else t.mults[index] = m;
    const double e = refitBSpline(g, &t);
    if (err) *err = e;
    *out = t;
    return true;
}

bool toBSpline(const Geo &g, Geo *out)
{
    Geo b; b.type = Geo::BSpline; b.construction = g.construction; b.group = g.group;
    auto rationalQuad = [&](const QVector<QPointF> &pts, const QVector<double> &w, const QVector<double> &knots) {
        b.degree = 2; b.poles = pts; b.weights = w; b.knots = knots;
        b.mults = QVector<int>(knots.size(), 2); b.mults.front() = 3; b.mults.back() = 3;
    };
    switch (g.type) {
    case Geo::Line:
        b.degree = 1; b.poles = {g.p1, g.p2}; b.weights = {1, 1}; b.knots = {0, QLineF(g.p1, g.p2).length()}; b.mults = {2, 2};
        break;
    case Geo::Arc: case Geo::ArcOfEllipse: {   // OpenCascade: spans of at most 135 degrees (3 pi / 4)
        const bool circ = g.type == Geo::Arc;
        auto P = [&](double u) { return circ ? g.center + g.r * QPointF(std::cos(u), std::sin(u)) : g.ellipsePoint(u); };
        const double sweep = g.a1 - g.a0;
        const int spans = int(sweep / (5 * M_PI / 6)) + 1;   // OpenCascade: under 150 degrees each
        const double h = sweep / spans / 2;
        QVector<QPointF> pts; QVector<double> w, knots;
        for (int k = 0; k <= spans; ++k) {
            const double u = g.a0 + 2 * h * k;
            knots << u;
            if (k) {   // the middle pole: where the tangents at the span's ends meet
                const double um = u - h;
                const QPointF mid = circ ? g.center + (g.r / std::cos(h)) * QPointF(std::cos(um), std::sin(um))
                                         : g.center + (g.r / std::cos(h)) * std::cos(um) * g.majorDir() + (g.r2 / std::cos(h)) * std::sin(um) * g.minorDir();
                pts << mid; w << std::cos(h);
            }
            pts << P(u); w << 1;
        }
        rationalQuad(pts, w, knots);
        break;
    }
    case Geo::Circle: case Geo::Ellipse: {   // OpenCascade's full circle: rational cubic, 7 poles
        const double a = g.type == Geo::Circle ? g.r : g.r, c = g.type == Geo::Circle ? g.r : g.r2;
        const QPointF M = g.type == Geo::Circle ? QPointF(1, 0) : g.majorDir(), N = g.type == Geo::Circle ? QPointF(0, 1) : g.minorDir();
        const double loc[7][2] = {{1, 0}, {1, 2}, {-1, 2}, {-1, 0}, {-1, -2}, {1, -2}, {1, 0}};
        for (const auto &q : loc) b.poles << g.center + q[0] * a * M + q[1] * c * N;
        b.weights = {3, 1, 1, 3, 1, 1, 3};
        b.degree = 3;
        b.knots = g.type == Geo::Circle ? QVector<double>{0, M_PI, 2 * M_PI} : QVector<double>{0, 1, 2};
        b.mults = {4, 3, 4};
        break;
    }
    case Geo::ArcOfHyperbola: {   // one rational quadratic span, middle weight cosh(sweep / 2)
        const double h = (g.a1 - g.a0) / 2, um = g.a0 + h;
        const QPointF mid = g.center + (g.r * std::cosh(um) / std::cosh(h)) * g.majorDir() + (g.r2 * std::sinh(um) / std::cosh(h)) * g.minorDir();
        rationalQuad({g.hyperbolaPoint(g.a0), mid, g.hyperbolaPoint(g.a1)}, {1, std::cosh(h), 1}, {g.a0, g.a1});
        break;
    }
    case Geo::ArcOfParabola: {   // one quadratic span
        const double um = (g.a0 + g.a1) / 2;
        const QPointF mid = g.center + (g.a0 * g.a1 / (4 * g.r)) * g.majorDir() + um * g.minorDir();
        rationalQuad({g.parabolaPoint(g.a0), mid, g.parabolaPoint(g.a1)}, {1, 1, 1}, {g.a0, g.a1});
        break;
    }
    default:
        return false;
    }
    *out = b;
    return true;
}

} // namespace Curves
