// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
// SPDX-FileCopyrightText: FreeCAD contributors (portions ported from FreeCAD's Sketcher)
// FreeCAD's Dimension tool (DrawSketchHandlerDimension, Sketcher 1.0+ / 26.3): one tool that makes
// the constraint fitting what has been picked; M cycles through the alternatives. This is the
// decision part, without the canvas: given the picks, the mode and the cursor, what to add.
#pragma once

#include "Sketch.h"

#include <QPointF>
#include <QString>
#include <QVector>

namespace Dimension {

// FreeCAD Preferences > Sketcher > Dimensioning: which of radius / diameter a circle or arc gets
// first. Auto: a circle a diameter, an arc a radius.
enum class RadiusMode { Auto, Diameter, Radius };

struct Proposal {
    bool allowed = false;              // the picks make a valid selection (else the last pick is refused)
    QVector<Constraint> constraints;   // to add; dimensions at their current (measured) value
    QVector<Geo> moved;                // geometry to replace first (a line turned before H / V, as FreeCAD)
    bool distanceZones = false;        // FreeCAD LineOr2PointsDistance: where the cursor is picks Distance / X / Y
    bool lockLabels = false;           // FreeCAD "Block" special: the X / Y labels of a locked point
    QString mode;                      // what the current mode makes ("length", "horizontal", ...)
    QString next;                      // what M switches to (empty: nothing else)
    int modes = 0;                     // how many modes this selection has
};

// picks: points (Ref with a point position, the origin is Ref{kHAxis, Start}) and edges, in pick
// order. mode: 0 = first; it wraps around the modes the selection has.
Proposal propose(const Sketch &s, const QVector<Ref> &picks, int mode, QPointF cursor, RadiusMode radius = RadiusMode::Auto);

// Which constraint the cursor picks for a line or two points (FreeCAD updateDistanceType):
// Distance, DistanceX or DistanceY.
Constraint::Type distanceTypeAt(QPointF a, QPointF b, QPointF cursor);

// Make a dimension FreeCAD-like: DistanceX / DistanceY between two points, ordered so the value is
// positive; an Angle between two lines from their nearest ends. Shared with the Distance commands.
void orient(const Sketch &s, Constraint &c);

// The two points a linear dimension (Distance, DistanceX / Y) is measured between, FreeCAD's p1 and
// p2 (point-line: the foot; circles: their nearest points), and its direction: p1 -> p2, for
// DistanceX / Y the axis with the sign of p2 - p1 (SoDatumLabel). False for arc length.
bool linearDim(const Sketch &s, const Constraint &c, QPointF *a, QPointF *b, QPointF *dir);

// Where a linear dimension is drawn, FreeCAD's convention (m34): labelDistance = the dimension
// line's offset from p2 along normal = dir turned 90 degrees left, so it can be on either side or
// between the points; labelPosition = the text along dir from the middle. labelDistance 0 = never
// placed: autoOffset beyond the outer point.
struct LinearPlacement {
    bool ok = false;
    QPointF a, b, dir, normal;     // measured points, direction, normal
    QPointF lineA, lineB;          // the dimension line's ends (on the extension lines)
    QPointF text;                  // the label's centre
    double offset = 0;             // the line's offset from b along normal
};
LinearPlacement placeLinear(const Sketch &s, const Constraint &c, double autoOffset);
// Put the label at w (ViewProviderSketch::moveConstraint).
void labelAt(const Sketch &s, Constraint &c, QPointF w);
// .cov files before m34 measured labelDistance from the outer point: convert.
void migrateLabel(const Sketch &s, Constraint &c);

// Hint for the status bar, FreeCAD's wording.
QString hint(const Proposal &p, bool anyPicked);

}   // namespace Dimension
