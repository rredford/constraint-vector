// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
// Curve math shared by drawing, picking, tools and export: one parametrisation per type.
//   Line: t in [0, 1]          Circle / Ellipse: [0, 2pi]     Arc / ArcOfEllipse: [a0, a1]
//   BSpline: [first knot, last knot]
#pragma once
#include "Sketch.h"
#include <QRectF>
#include <QVector>

namespace Curves {

double paramStart(const Geo &g);
double paramEnd(const Geo &g);
QPointF value(const Geo &g, double t);
QPointF derivative(const Geo &g, double t);       // d value / dt
QPointF unitTangent(const Geo &g, double t);
// Parameter of the curve point closest to p (global search + Newton refinement).
double closestParam(const Geo &g, QPointF p);
double distance(const Geo &g, QPointF p);          // to the curve (Point/Text: see Geo::distanceTo)
// Polyline through the curve, chord error <= tol (mm). Closed curves repeat the first point.
QVector<QPointF> polyline(const Geo &g, double tol = 0.01);
// Cubic Bezier segments approximating the curve, as [p0, c1, c2, p1] quadruples (p1 of one =
// p0 of the next). Exact for lines and for B-splines of degree <= 3 without weights; conics and
// rational splines are split finely enough for an error well below tol.
QVector<QPointF> cubics(const Geo &g, double tol = 0.001);

// B-spline helpers
// Knots/multiplicities of a clamped uniform B-spline with n poles of the given degree.
void clampedUniformKnots(int n, int degree, QVector<double> *knots, QVector<int> *mults);
// Fills missing weights/knots (uniform clamped, or uniform periodic) and clamps the degree.
void normaliseBSpline(Geo &g);
bool isRational(const Geo &g);
// A periodic B-spline opened at parameter t: the same closed curve as an open (clamped) B-spline
// over [t', t' + period], t' = t moved into the first period. Exact (knot insertion).
Geo unwrapPeriodic(const Geo &g, double t);
// Cubic B-spline through the points, as OpenCascade's GeomAPI_Interpolate (FreeCAD "B-spline from
// knots") then raised to degree 3: chord-length knots; end tangents from the cubic through the
// first / last four points. Periodic: the start knot has multiplicity 2 (C1 there), as OCCT.
// Two points give a straight cubic, three (not periodic) a raised quadratic whose middle point is
// not a knot. Returns false for too few or repeated points. knotOf (optional): for each point, its
// knot index, or -1 if it is not a knot.
bool interpolateBSpline(const QVector<QPointF> &pts, bool periodic, Geo *out, QVector<int> *knotOf = nullptr);
// Distinct knot values inside the curve (span boundaries), including both ends.
QVector<double> spanBreaks(const Geo &g);

// Bounding box of any element (text: its outline box).
QRectF bounds(const Geo &g);

// Exact pieces of a clamped (not periodic) B-spline, by knot insertion: [start, u] and [u, end].
// Returns false if u is not strictly inside.
bool splitBSpline(const Geo &g, double u, Geo *left, Geo *right);
// Exact piece between parameters a < b.
Geo subBSpline(const Geo &g, double a, double b);

// ---- B-spline editing (FreeCAD's B-spline tools) ----
// Number of poles a B-spline's degree, knots and multiplicities call for.
int bsplinePoleCount(const Geo &g);
// The curve `src` written in the space of `target` (its degree, knots, multiplicities, periodic
// flag; its poles are replaced), by least squares in homogeneous coordinates; clamped curves keep
// their end points exactly. Exact (to rounding) when that space holds the curve: raising the
// degree, adding knots or multiplicity. Returns the largest distance from src found.
double refitBSpline(const Geo &src, Geo *target);
// Raise the degree by one (every knot's multiplicity + 1, as OpenCascade): the same curve.
Geo increaseDegree(const Geo &g);
// One degree less: an approximation (as FreeCAD, which uses OpenCascade's approximation); spans
// are halved until it is within tol (at most 64 spans). err: its largest distance.
Geo decreaseDegree(const Geo &g, double tol, double *err);
// Knot at u with the multiplicity (raised to it if u is a knot already): the same curve.
bool insertKnot(const Geo &g, double u, int mult, Geo *out, QString *why);
// Knot `index` (0 = first distinct knot) multiplicity + delta (to 0 removes it). Raising keeps the
// curve; lowering approximates when the curve isn't that smooth there (err: largest distance).
bool changeMultiplicity(const Geo &g, int index, int delta, Geo *out, double *err, QString *why);
// FreeCAD's toNurbs: lines (degree 1), arcs of circle / ellipse (rational quadratic, spans under
// 150 degrees), full circles / ellipses (OpenCascade's rational cubic), arcs of hyperbola
// (rational quadratic) and parabola (quadratic). False for points, texts, B-splines.
bool toBSpline(const Geo &g, Geo *out);

// Intersections of two curves (any types except Point/Text), as points on both.
QVector<QPointF> intersections(const Geo &a, const Geo &b);

} // namespace Curves
