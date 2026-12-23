// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
// Enclosed areas (m35, the user: "a completely connected shape should be fillable in Inkscape").
// The curves are cut wherever they meet (crossings, an end on another curve, overlapping lines),
// the pieces form a planar graph, and every bounded face becomes one area: an outer loop of exact
// pieces (lines, arcs, arcs of ellipse, B-spline pieces ...) plus the outer loops of separate
// drawings inside it as holes. Ends that lead nowhere (a line sticking out) bound nothing and are
// left out. Exported to SVG as closed paths under the outlines, ready to be coloured.
#pragma once
#include "Export.h"
#include <QRectF>
#include <QVector>

namespace Regions {

struct Area {
    QVector<QVector<ExportSeg>> loops;   // [0] the outer boundary (counter-clockwise), then holes
    double area = 0;                     // mm^2, holes taken off
    QRectF box;
};

// Areas enclosed by the given curves (Points and Texts are ignored), largest first.
QVector<Area> find(const QVector<const Geo *> &curves);

}   // namespace Regions
