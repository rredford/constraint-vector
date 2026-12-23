// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
// SPDX-FileCopyrightText: FreeCAD contributors (portions ported from FreeCAD's Sketcher)
#pragma once
#include <QLineF>
#include <QHash>
#include "Sketch.h"
#include "Solver.h"
#include <QJsonObject>

// Geometry-creating and editing tools (FreeCAD Sketcher equivalents). All add the matching constraints.
namespace Tools {

// Regular polygon: centre + one corner, n sides. Lines chained with coincident, all equal,
// corners on a construction circle (as FreeCAD does). Returns the new geometry ids.
QVector<Geo> polygonPreview(QPointF center, QPointF corner, int sides);
QVector<int> addPolygon(Sketch &s, QPointF center, QPointF corner, int sides, bool construction);

// Slot: two semicircles (centres a and b) joined by two tangent lines. Radius = |b-a|/4 by default.
QVector<Geo> slotPreview(QPointF a, QPointF b, double radius = -1);
QVector<int> addSlot(Sketch &s, QPointF a, QPointF b, bool construction, double radius = -1);
// Rectangle as FreeCAD 1.1's tool (DrawSketchHandlerRectangle): corners c[0..3] in order; with a
// radius, rounded corners (4 arcs, tangent, equal); with a thickness, a frame (positive: outside)
// tied by construction lines from corner to corner (or concentric arcs when rounded). aligned:
// horizontal/vertical sides, else parallel/perpendicular. center: a construction point there,
// symmetric between opposite corners. Returns the ids: lines, arcs, frame, connectors, centre.
struct RectSpec { QPointF c[4]; double radius = 0, thickness = 0; bool aligned = true, construction = false, centerPoint = false; };
QVector<int> addRectangleShape(Sketch &s, const RectSpec &r, QString *error = nullptr);
// The corners FreeCAD's methods give: diagonal (a, b), centre and corner (a = centre), three points.
bool rectangleCorners(int method, const QVector<QPointF> &clicks, QPointF c[4]);

// Arc through three points: from `a` to `b`, passing `through`. *aIsStart tells which end `a` is
// (arcs run counter-clockwise). Returns false if the points are (nearly) on one line.
bool arc3Points(QPointF a, QPointF b, QPointF through, Geo *arc, bool *aIsStart);

// FreeCAD's Arc slot: centre-line arc (centre, radius, start angle, signed sweep) widened by
// `halfWidth` on both sides; outer and inner arcs joined by tangent end caps.
QVector<Geo> arcSlotPreview(QPointF center, double radius, double startAngle, double sweep, double halfWidth);
QVector<int> addArcSlot(Sketch &s, QPointF center, double radius, double startAngle, double sweep, double halfWidth, bool construction);
// FreeCAD's "rectangle slot" (arc slot tool, 2nd method): the arc, a concentric arc of radius
// `radius2` (none when 0: the ends go to the centre) and two straight ends along the radii.
// Ids: [arc, end at its start, end at its end, (second arc)].
QVector<Geo> arcRectSlotPreview(QPointF center, double radius, double startAngle, double sweep, double radius2);
QVector<int> addArcRectSlot(Sketch &s, QPointF center, double radius, double startAngle, double sweep, double radius2, bool construction);

// FreeCAD's coincidence groups (SketchObject::getCoincidenceGroups; since FreeCAD main 63c1d79e2c,
// #34581, end points joined by an endpoint-to-endpoint Tangent count as coincident too).
bool pointsCoincident(const Sketch &s, Ref a, Ref b);       // FreeCAD arePointsCoincident
bool shareCoincidentPoint(const Sketch &s, int geo1, int geo2);   // some point of each in one group

// FreeCAD main 64c74e404e (#31824): Perpendicular between two curves that are not lines, at the point
// they share (getDirectlyCoincidentPoints with point-on-object, vertices only, centres ignored).
// Adds Perpendicular {geo1, geo2, point} and drops point-on-object on a B-spline it implies
// (removeRedundantPointOnObject). Returns the constraint id, 0 with *error set.
int perpendicularAtSharedPoint(Sketch &s, int geo1, int geo2, QString *error);

// Fillet the corner where two lines meet at `corner` (a line end point). Returns the arc id or 0.
int fillet(Sketch &s, const Ref &corner, double radius, QString *error);   // two lines, corner not kept
// FreeCAD 26.3's Fillet / Chamfer tool. Chamfer: the fillet arc becomes construction and a line
// joins its ends. Preserve corner: each curve is split at the tangent point; the corner pieces keep
// their numbers and constraints and become construction (the drawn pieces are new elements).
struct FilletOptions { bool chamfer = false; bool preserveCorner = true; };
// At a corner point of two lines (radius < 0: FreeCAD's guess, cornerFilletRadius). Returns the arc
// (or the chamfer line) id, 0 on failure.
int filletCorner(Sketch &s, const Ref &corner, double radius, const FilletOptions &o, QString *error);
// Two picked curves that meet (lines, arcs, arcs of conics, open B-splines); ref1 / ref2 where they
// were picked (the fillet goes on that side). radius 0: FreeCAD's guess from the curves.
int filletEdges(Sketch &s, int geo1, int geo2, QPointF ref1, QPointF ref2, double radius, const FilletOptions &o, QString *error);
double cornerFilletRadius(const Sketch &s, const Ref &corner);   // FreeCAD: shorter line x 0.2 x sin(angle / 2); -1 none
// Can the fillet tool pick this corner point? FreeCAD main (487bcfa1e0): any point joining exactly two
// curves, so a click on two curves' corner can explain that only two lines fillet at a point.
bool filletCornerPickable(const Sketch &s, const Ref &corner);
double edgesFilletRadius(const Sketch &s, int geo1, int geo2, QPointF ref1, QPointF ref2);   // lines: Part::suggestFilletRadius; curves 0
double suggestedFilletRadius(const Sketch &s, const Ref &corner);
// FreeCAD's chamfer: a fillet whose arc becomes construction, with a line across its ends.
// `size` is the fillet radius that defines it (as in FreeCAD). Returns the chamfer line id or 0.
int chamfer(Sketch &s, const Ref &corner, double size, QString *error);
// Chamfer size giving cut length `setback` along both lines (distance from the corner).
double chamferSizeForSetback(const Sketch &s, const Ref &corner, double setback);

// Offset of lines, arcs and circles by `distance` (> 0 towards the left of each chain's direction;
// use offsetSide() to pick the sign from a cursor position). Connected elements are offset as a
// chain: outside corners are joined by arcs around the corner, inside corners are trimmed to where
// the pieces meet (FreeCAD's "Arc" join). New pieces are tied tangent/coincident to each other.
// `constrain`: also keep them at the offset from the originals (parallel + distance for lines,
// concentric for arcs and circles). Returns the new ids.
QVector<Geo> offsetPreview(const Sketch &s, const QVector<int> &geos, double distance);
// intersectionJoin: outside corners are closed by extending the pieces until they meet (FreeCAD's
// "Intersection" method) instead of by arcs around the corner ("Arc").
QVector<int> offset(Sketch &s, const QVector<int> &geos, double distance, bool constrain, QString *error, bool intersectionJoin = false);
// Signed distance to use so the offset passes through `cursor` (sign per the nearest chain).
double offsetSide(const Sketch &s, const QVector<int> &geos, QPointF cursor);

// Trim the piece of geometry `geo` under `click` between its nearest intersections with other geometry.
// No intersections: the whole element is deleted. Returns false with a message if nothing could be done.
bool trim(Sketch &s, int geo, QPointF click, QString *error);

// Split a line or arc into two at the clicked point (ends coincident; pieces stay collinear/concentric).
bool split(Sketch &s, int geo, QPointF click, QString *error);
// Lengthen a line or arc at the end nearest the click, up to the next element it would meet.
bool extend(Sketch &s, int geo, QPointF click, QString *error);
// FreeCAD's Extend tool, step 2: the chosen end follows the cursor along the line / around the arc
// (it can also shorten). `fromStart` is the end picked at step 1; returns the new element and
// sets *movedPos to the end that actually moves (FreeCAD may switch ends when the cursor passes the other end).
Geo extendPreview(const Geo &g, bool fromStart, QPointF cursor, int *movedPos);
// Mirrored copies of `geos` about a line (Edge ref) or a point (incl. the origin), tied with
// symmetric constraints (FreeCAD's Symmetry tool). Returns the new ids.
// Mirror copies (FreeCAD Symmetry tool). With symmetryConstraints the copies are tied to the
// originals; otherwise they are free copies keeping the constraints among them.
// Adds an ellipse or arc of ellipse with FreeCAD's internal helpers (construction): major and
// minor axis lines and both foci, tied by InternalAlignment. Returns the ellipse id.
int addEllipse(Sketch &s, Geo e, bool helpers = true);   // also arcs of hyperbola / parabola (their helpers)
// Ids of the helper elements internally aligned to an ellipse.
QVector<int> ellipseHelpers(const Sketch &s, int ellipseId);
// FreeCAD "B-spline from knots": a cubic B-spline through the points, each point kept as a
// construction point tied to its knot (internal alignment), or on the curve when it is not a knot.
// Returns the spline's id (0 if the points can't be interpolated); pointIds: one per point.
int addBSplineThroughPoints(Sketch &s, const QVector<QPointF> &pts, bool periodic, bool construction, QVector<int> *pointIds = nullptr);

// FreeCAD's GUI makes tangency between an ellipse and an ellipse / arc of ellipse / circle / arc,
// and between an arc of ellipse and an arc of ellipse / circle / arc / line, and perpendicularity
// between a line and an ellipse / arc of ellipse, through a new construction point: the point lies
// on both curves and a tangent (perpendicular) "via point" constraint holds the angle there.
bool needsViaPoint(const Sketch &s, int geo1, int geo2, bool perpendicular);
// Adds the point, both point-on-object constraints and the via-point constraint, placed where
// FreeCAD places them. Returns the via-point constraint id, or 0 if the pair doesn't qualify.
int constrainViaNewPoint(Sketch &s, int geo1, int geo2, bool perpendicular);

// Targets for dragging element `id` by its edge, grabbed at `grab` and moved by `delta`, as
// FreeCAD's GUI does: lines translate, circles and arcs resize about a (weakly) held centre,
// ellipses and arcs of ellipse move by their centre, B-splines move the control points of the
// piece under the cursor (all of them if the curve has degree + 1 or fewer), text by its anchor.
QVector<DragTarget> edgeDragTargets(const Sketch &s, int id, QPointF grab, QPointF delta);

// FreeCAD 26.3 Group constraint: makeGroup adds a construction handle line (left side of the
// elements' bounding box) and the constraint; returns its id, 0 (and an error) if it can't.
// groupHandles / followGroupHandles: the handles before solving, then the members moved, turned
// and scaled as their handle was (Sketch::applyGroupTransformations).
int makeRigidGroup(Sketch &s, const QVector<int> &ids, QString *error);
QHash<int, QLineF> rigidHandles(const Sketch &s);
void followRigidHandles(Sketch &s, const QHash<int, QLineF> &before);

QVector<int> mirror(Sketch &s, const QVector<int> &geos, const Ref &axis, QString *error, bool symmetryConstraints = true);
// Copy/paste: a fragment holds elements plus the constraints between them only.
QJsonObject copyFragment(const Sketch &s, const QVector<int> &geos);
QVector<int> pasteFragment(Sketch &s, const QJsonObject &fragment, QPointF offset);

// ---- transform tools (FreeCAD 1.1.2's Translate, Rotate, Scale) ----
// Copies of the elements (their construction helpers come along), with the constraints among them
// copied by FreeCAD's rules for each tool. Constraints to anything outside the selection, Locks and
// constraints to the axes are not copied.
struct TransformSpec {
    enum Kind { Translate, Rotate, Scale } kind = Translate;
    QPointF vector1, vector2;   // Translate: copy i, row k at i * vector1 + k * vector2
    int copies = 0;             // Translate/Rotate: 0 = move (the originals go)
    int rows = 1;               // Translate: rows along vector2
    QPointF centre;             // Rotate/Scale: centre / reference point
    double angle = 0;           // Rotate: total angle (rad), shared out between the copies
    double factor = 1;          // Scale
    bool equal = false;         // Translate/Rotate: Equal to the originals instead of copied sizes
    bool keepOriginal = false;  // Scale: keep the originals (FreeCAD's checkbox, U)
};
QVector<int> transformCopies(Sketch &s, const QVector<int> &geos, const TransformSpec &spec, QString *error);
QVector<Geo> transformPreview(const Sketch &s, const QVector<int> &geos, const TransformSpec &spec);

// ---- B-spline tools (FreeCAD 1.1.2's) ----
// Each changes the curve in place (same id). Constraints on control points that stay where they
// were and knot points whose knot is still there are kept; others go (FreeCAD deletes the internal
// geometry that no longer exists). End point and edge constraints stay.
bool bsplineDegree(Sketch &s, int id, int delta, QString *error);                 // +1 exact, -1 approximation
bool bsplineMultiplicity(Sketch &s, int id, int knotIndex, int delta, QString *error);
bool bsplineInsertKnot(Sketch &s, int id, double u, QString *error);              // multiplicity 1
int nearestKnot(const Sketch &s, int id, QPointF p, bool interiorOnly = true);   // index into the knots, -1 none
// Lines, arcs, circles and conics become B-splines (FreeCAD's convert): coincidences at end points
// stay, the rest of the element's constraints go (its helpers too). Same id.
bool convertToBSpline(Sketch &s, int id, QString *error);
// Two curves meeting at end points become one B-spline (FreeCAD's join; C1 when a tangency joins
// them there). The far ends keep their constraints. Returns the new id (0 on failure).
int joinCurves(Sketch &s, Ref a, Ref b, QString *error);

// ---- groups ----
QPointF groupCenter(const Sketch &s, int group);                 // centre of the group's bounding box
QVector<int> groupLinks(const Sketch &s, int group);             // constraints tying it to geometry outside
// Rigid move of a whole group: rotate by `angle` (radians) about `pivot`, then shift by `offset`.
// Constraints inside the group are kept. Constraints to the origin/axes are updated to the new
// position; horizontal/vertical become angles when rotated; links to outside geometry are removed.
// `notes` lists what changed.
void transformGroup(Sketch &s, int group, QPointF offset, double angle, QPointF pivot, QStringList *notes);

// Intersection points of two elements (both within their extents).
QVector<QPointF> intersections(const Geo &a, const Geo &b);

}
