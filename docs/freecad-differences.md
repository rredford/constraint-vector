# Intentional differences from FreeCAD

Where Constraint Vector deliberately behaves differently from FreeCAD. The reference is FreeCAD
26.3 from m29 (the user's version; 1.1.2 before). Sections naming 1.1.2 were checked against it.
These are kept on purpose; don't "fix" them to match FreeCAD.

## Dragging cannot fold a split line over itself
Steps: a horizontal line, split it several times, then drag a point of one of the middle pieces
past the next joint (out of its original span).

- FreeCAD lets the drag happen. The piece turns inside out, the sketch reports an error, and the
  geometry is left in the bad state.
- Constraint Vector refuses that drag. A piece may not reverse its direction or shrink to zero
  length during a drag, and a result that is not a full solution is not accepted. The line stays
  valid.

Reported by the user on 2026-12-06, who prefers our behaviour.

## Trim at a full circle's rightmost point
FreeCAD 1.1.2 ties the cut end to the circle's "start point", which a full circle does not have,
and the sketch reports a malformed constraint. This happens when the cut is exactly at angle 0, for
example a horizontal line through the centre, trimming its right end. Constraint Vector puts the
end on the circle instead (point-on-object). Covered by test_solver and the FreeCAD matrix.

## Fillet and chamfer (m29: as FreeCAD 26.3)
Until m28 the tools asked for a radius / cut-back distance and worked only at a corner point. Since
m29 they are FreeCAD 26.3's tool: no dialog (FreeCAD's radius guess), a corner click or two picked
curves, M switches fillet / chamfer, U preserve corner. Differences that remain:
- Without "preserve corner", FreeCAD trims curves other than two lines by dragging their ends with
  the solver, which bends the rest a little (a line meant to stay horizontal tilts, an arc's far
  end moves up to 0.3 mm). Ours trims them exactly. Same elements and constraints.
- Two curves that don't meet at an end point: FreeCAD intersects their underlying curves (also for
  B-splines through OpenCascade); we do it for lines, arcs and conics, not B-splines.

## Mirrored arcs and conics are fully constrained
FreeCAD's Symmetry tool ties a mirrored arc by Equal + symmetric ends. For a half circle (the ends
of a slot) that is singular, and FreeCAD nudges the copy slightly to hide it. Constraint Vector keeps
one of the arc's endpoint tangencies instead of the Equal when there is one, which places the centre
without the singularity. For ellipses, arcs of ellipse and hyperbola FreeCAD's Equal + centre (or
ends) leaves the copy's rotation free; with the axis helpers present Constraint Vector uses the
symmetric centre, the focus (ellipse) or ends (arcs) and equal minor axes, and a parabola arc uses
its vertex and ends, so a mirrored copy is fully constrained. Arcs are handled first, so a circle or
point on an arc's centre gets no second, redundant symmetry.

## Mirrored B-splines are tied to the originals
FreeCAD's Symmetry tool adds no symmetric constraints for B-splines. Constraint Vector ties every
control point of the copy to the original, as it does for line ends.

## Cutting a B-spline
Trim and split cut B-splines exactly (knot insertion). The control points inside the curve move when
that happens, so constraints on them are removed; constraints on the end points are kept.

## B-spline end tangency picked in either order
FreeCAD's Python `Tangent` between a line end and a B-spline end works only with the B-spline listed
first (its GUI swaps the pair to make sure). In the other order FreeCAD 1.1.2 joins the ends but
leaves them at an angle (or reports the constraint as conflicting), because its B-spline end normal
is only found when the point already sits exactly on the spline's end. Constraint Vector accepts
both orders. In the FreeCAD
matrix as a "FreeCAD malformed" case.

## Typing values while drawing (on-view parameters)
Follows FreeCAD 1.1.2's on-view parameters (keys, locking, which constraints are added), with
these differences:
- The polyline and the arc of ellipse have boxes too (FreeCAD 1.1.2's polyline and arc-of-ellipse
  tools have none). The polyline's are the line tool's; the arc of ellipse has the ellipse's.
- FreeCAD skips a typed value's constraint when its own check finds no degree of freedom left for
  it; Constraint Vector adds it and removes it again if the solver calls it redundant or
  conflicting. The result is the same in the cases tested.
- Values are typed into boxes drawn on the canvas, not into real spin boxes. As in FreeCAD, only
  digits and the like start typing, so shortcuts keep working; then every key goes to the box
  until Enter, Tab or Esc (FreeCAD uses a short timeout instead). `=` starts a formula (in FreeCAD
  it opens the formula editor); names are parameters and named dimensions, and the constraint
  keeps the formula (FreeCAD stores the number). A typed angle formula always gives an Angle
  constraint, even when it comes out at 0° or 90° (a number there gives Horizontal/Vertical, as
  in FreeCAD).
- No tool panel with the same fields, and no choice of construction method (FreeCAD's "Point,
  width, height" line, centre/3-point variants): each tool keeps its one way of drawing.

## Snapping and auto-constraints while drawing
As FreeCAD 1.1.2 (snap to objects, line/arc middles, axes, grid within a fifth of a step, Ctrl for
angle steps; coincident, point-on-object, symmetric, horizontal/vertical within 2°), except:
- FreeCAD also suggests tangency when a line starts at the end of an arc or along a curve; not
  done here.
- The grid spacing is always automatic (FreeCAD can also use a fixed spacing).
- Snapping also catches the tool's own earlier clicks (to close a polyline or a B-spline).

## Constraint visibility and the list filter
Both of FreeCAD's flags are kept: virtual space ("hidden", the list's tick box, Z, Z) and "visible"
(set by the filter when "Display only filtered constraints" is on), and both come in from FCStd.
The filter has FreeCAD's types, groups, Named, Reference and the two special filters, "Selected
constraints" and "Associated with selected elements" (each switches the other off); the settings
have "Extended information" (`[(element, point)…]` after each type, FreeCAD's point numbers), and
the Elements list has FreeCAD's extended naming (`Line(Edge3#ID2)-Construction`). Differences:
selecting on the sketch picks one constraint at a time, so "Selected constraints" then lists that
one; element numbers in the extended information are our element ids, not FreeCAD's indices; the
filter's own tick is off by default (FreeCAD: on, with everything ticked, which lists the same).
Changing visibility through the filter is saved but is not an undo step.

## Spreadsheets, variable sets and other objects in formulas
- There is no spreadsheet: the cells a sketch uses become parameters, named `Sheet.alias` or
  `Sheet.B6` as FreeCAD writes the reference. Edits don't go back to a FreeCAD file.
- A value of another object (e.g. `Box.Length`) becomes a parameter with a fixed value.
- Units are checked as in FreeCAD (m27): `+ -` and `min max sum average hypot cath atan2` need
  the same unit on every side (`2 mm + 3` and `length_dimension + 3` are errors, as FreeCAD's
  "unit mismatch"); `* /` combine units; comparisons don't check. A parameter's unit is its
  formula's; a named dimension is a length (mm) or an angle (deg); FreeCAD Length/Distance/Angle
  properties import with their unit (`3 mm`). As in FreeCAD, a formula's final unit is not
  compared with the dimension's kind (`10 deg` on a length gives 10 mm). Formulas written before
  m27 that add a plain number to a length now show the error: add the unit (`+ 3 mm`).
- Not read: text cells, references into properties (`Placement.Base.x`), other documents.

## SVG import
Compared with FreeCAD 1.1.2's own importer on 54 files (tests/freecad_compare, "Import"). Where
they differ, Constraint Vector follows the SVG rules:
- elements styled `display:none` are skipped (FreeCAD imports them);
- a rounded rect's corner radius is clamped to half its height/width (FreeCAD's corners differ);
- cubic Béziers are converted exactly (FreeCAD's are up to 0.03 mm off when a control point sits
  on or next to an end point);
- zero-radius circles are skipped (FreeCAD makes a stray point).
In DXF files, block definitions are only drawn where an INSERT places them (FreeCAD also adds them,
hidden, at the origin).

## Text (as FreeCAD 26.3 since m30)
Like FreeCAD 26.3, a text follows its handle line (height or width mode, the letters' bounding box on
the line). Differences:
- The letters are drawn from the font (Qt) every time instead of being stored as curves; FreeCAD's
  letters, imported, are replaced by ours (the same font gives the same box within 0.01 mm). The
  font has to be installed here; otherwise the default font is used, in the same box.
- Bold and italic are options (FreeCAD picks a font file, e.g. DejaVuSans-Bold).
- Texts from before m30 (an anchor point, a fixed size and angle) get a handle where they are, with
  the old size and angle as constraints; a Lock or Block on the anchor goes to the line; other
  constraints on the anchor are dropped.
- Written for FreeCAD, texts need FreeCAD 26.3; 1.1.2 opens the file but shows the letters as loose
  curves.

## B-spline through points (from knots)
The curve is the same as FreeCAD 1.1.2's (OpenCascade interpolation raised to degree 3; checked
against FreeCAD in `tests/interp_ref.json`), and the clicked points become construction points tied
to the knots in the same way. Differences:
- FreeCAD also adds its control-point circles (exposed internal geometry). Here the control points
  are part of the B-spline, as for every B-spline (see "Import from FreeCAD").
- When a curve with knot points is trimmed or split, each knot point follows its knot to the piece
  that has it; knot points on the part cut away are deleted.

## B-spline degree
As FreeCAD (m27): the control-point tool draws cubics; `U` raises and `J` lowers the degree while
drawing; a curve gets at most one less than its control points, or as many when periodic (3
periodic control points make a cubic, the same curve as OpenCascade's).

## Groups with edit off ("separate sketches")
FreeCAD keeps separate sketches in separate objects and brings others in as external geometry.
Constraint Vector keeps everything in one sketch and uses groups. A group with edit off acts like
another sketch seen from the one being edited: drawn plainly, its constraints hidden, nothing in it
can be changed, but it can be snapped to and constrained to (and stays fixed). Unlike external
geometry, the constraint links stay real: turn edit back on and the two groups solve together.

## Dragging big shapes
For a shape with 150 or more unknowns, a drag first puts the grabbed point exactly on the cursor as
an ordinary constraint and takes least-norm (smallest change) steps, solved with sparse matrices.
The diagnosis is also skipped during the drag when the sketch was clean when it started. FreeCAD
always uses low-priority targets solved by SQP with dense matrices, which takes seconds per mouse
move at a few hundred elements (a 400-line chain: 7.6 s per move in FreeCAD's way, 17 ms here).
The shape moves much the same way; if the cursor can't be reached exactly, FreeCAD's way is used.
Smaller shapes drag exactly as in FreeCAD. `cv-bench file.cov` times drags.

## Arcs of hyperbola and parabola
Same curves, parameters, helpers (axes, focus) and constraints as FreeCAD 1.1.2 (point on, equal,
coincident ends, internal alignment, tangency or perpendicularity at an end point). Since m31,
Tangent on one of them and another curve adds a point on both and a tangent-via-point constraint,
with FreeCAD's choice of curve and starting point (FreeCAD's solver has no edge-to-edge tangency for
them). The hyperbola tool's vertex click on a point puts the point on the curve, as FreeCAD; on a
circle, arc, ellipse or other conic FreeCAD 26.3 adds a plain edge-to-edge Tangent, which its own
solver rejects as malformed: here that tangency goes through a point on both, as above.

## Construction methods and the tool panel
- The tool panel holds the method choice and rectangle options; FreeCAD's tool widget also shows
  the typed values (here they stay on the canvas as on-view parameters).
- Rectangle: all four of FreeCAD's methods; "centre and 2 corners" draws a parallelogram (a right
  angle is constrained only when the corners make one). A rounded rectangle with an inner frame as
  thick as the radius puts the inner corners on the arcs' centres, a thicker one ties them with
  construction lines (FreeCAD's cases 1 and 2). The corner radius follows the distance from the
  cursor to the nearest corner, the frame thickness the distance to the outline; an inner frame
  within 2 % of the radius snaps to it (FreeCAD: only a typed value hits case 1).
- Rectangle methods other than diagonal (and rounded/frame) offer only X/Y boxes while drawing.
- Line by width and height: a negative typed value goes left / down.
- Ellipse: both methods; "axis ends and a rim point" has no typed-value boxes (FreeCAD: X/Y).
- Arc slot: both methods. The rectangle slot with no second radius (a pie slice) leaves out the two
  Perpendicular constraints FreeCAD 1.1.2 adds there (its ends already meet at the centre, and
  FreeCAD reports them redundant).
- Offset: both joins (Arc, Intersection); the Intersection join matches OpenCascade's
  `makeOffset2D(join=2)` on the compared cases. Where an arc and a line can't meet, an arc closes
  the corner.
- Tangent auto-constraint: lines (and polyline segments) only, as FreeCAD's line tool; on when
  snapping to objects is on.
- Grid: FreeCAD 1.1 also hides it automatically when too dense; here a fixed spacing that would be
  under 4 pixels is simply not drawn.

## Big sketches are solved and checked differently (m26)
The results are the same; how they are reached is not:
- Systems with 150 or more unknowns are solved with DogLeg steps of least norm computed from a
  sparse Jacobian (sparse LDLT of J J^T). FreeCAD uses dense full-pivot LU steps; where the
  shape is still free, ours moves it less. Fully constrained shapes end the same.
- The check (degrees of freedom, redundant/conflicting constraints, free elements) evaluates
  only the derivatives that can be non-zero. From 300 unknowns on it decomposes J first and
  decomposes J^T (needed only to name redundant or conflicting constraints) only when the rank
  shows there are some; up to 1000 unknowns J uses column pivoting instead of full pivoting.
  Free elements of big, partly free shapes are found with two random combinations of the free
  directions instead of all of them. Below 300 unknowns the check is exactly FreeCAD's.
- Independent shapes are solved in parallel.
- After a drag of a sketch whose last solve took 30 ms or more, the shape is solved at once and
  the check runs in the background; the previous check is shown until it arrives. FreeCAD
  checks before showing the result.

## Transform and B-spline tools (m28)
- Translate / Rotate / Scale: Lock constraints are never copied (FreeCAD has none; its
  equivalent, distances to the origin, isn't copied either). Scale has no keyboard shortcut
  ("Z, P, S" would clash with Rotate's "Z, P"). Scaling a single point's horizontal / vertical
  distance (to the origin) takes the value from the scaled geometry.
- Decrease degree: FreeCAD 1.1.2 approximates with OpenCascade and can move the curve by about a
  millimetre on a simple cubic; ours splits it into pieces and halves them until it is within
  0.001 mm (at most 64 spans), so it keeps more control points but stays on the curve. Constraints
  on the ends are kept (FreeCAD drops them).
- Knot multiplicity and insert knot act on a click next to the knot / where the knot goes, as
  tools; FreeCAD asks you to select the knot first (multiplicity) or click (insert).
- Convert to B-spline deletes the element's helpers (ellipse axes, foci) and keeps its number and
  end constraints; FreeCAD makes a new element.
- Join keeps the constraints on the far ends, as FreeCAD; the joined ends' own constraints go.
- Increase degree, insert knot and raise multiplicity give FreeCAD's control points exactly
  (`tests/bspline_ops_ref.json`).

## Saving FreeCAD files (m28)
- Every group goes into one sketch; texts are left out (FreeCAD sketches have none).
- Lock becomes DistanceX + DistanceY to the origin; parameters a variable set "Parameters".
- Formulas keep their meaning, written FreeCAD's way (`;` between function arguments).
- FreeCAD's expression engine binds a unit to the number before it: `1/16 in` is 1 / (16 in),
  not 1.5875 mm (write `1 in / 16`). We do the same, so formulas mean the same in both.

## FreeCAD 26.3 (m29)
- Join: the joined curve keeps the first curve's number, as 26.3. 26.3 leaves moving the far ends'
  constraints as a TODO (and reads the second curve's number after deleting it, so it can hit the
  wrong element); ours keeps both far ends' constraints, as before.
- Constraint orientation (26.3, saved as `Orientation`): done in m30 (the solver is 26.3's planegcs;
  `.cov` and FCStd keep the side); circle-to-circle and circle-to-line distances since m31.

## Auto-constraints when dropping a dragged point (m30, FreeCAD 26.3)
Same rules and the same 400 ms rest. The snap distance is the pick radius (8 pixels) rather than
FreeCAD's view-scale factor. Off together with auto-constraints (Constrain → Auto-constraints).

## Circular distances and arc length (m31, FreeCAD 26.3)
Point to circle, circle to circle (apart or one inside the other) and circle to line distances, and
the length of an arc, are FreeCAD's constraints with its values and drawing; results match FreeCAD
26.3 to 1e-6 mm (`tests/circdist.FCStd`). Differences:
- Arc length is set with Distance on one arc (Angle on one arc sets its sweep, as before). FreeCAD
  offers it only in its Dimension tool, which isn't here (see below).
- Values: FreeCAD only refuses radius, diameter and weight values of 0 or less. Here point/circle
  to circle and circle to line distances may be 0 (touching) but not negative; circle to circle may
  be negative (overlapping), as FreeCAD measures it. Other distances must be above 0, as before.
- Translate/Rotate copies with "equal" don't turn an arc length into an Equal (that would tie radii).

## Rigid groups (m31, FreeCAD 26.3 "Group")
FreeCAD's Group constraint is called "rigid group" here, because "group" already means cov's groups
(the Groups panel). It works as FreeCAD's: `K` `G` on 2+ elements adds a construction handle line up
the left side of their bounding box and the constraint; the elements are not solved and follow the
handle (moved, turned and scaled as it was; Sketch::applyGroupTransformations, matched to 1e-6 mm
in `tests/group.FCStd`); constraints on them are left out of the solve, and the elements show no
points and the handle's colours. Clicking or dragging an element picks its handle; copy/paste,
mirror and the transform tools take the handle and all elements together. Differences:
- Constraints on the elements are drawn and listed greyed with "left out" (FreeCAD shows them as
  usual and only its solver skips them).
- Mirror makes no symmetry constraints for the elements of a rigid group (they follow the
  mirrored handle; FreeCAD's would be left out anyway).
- Texts and elements already in a group can't be grouped (they follow their own handle).

## Dimension tool (m32, FreeCAD 26.3 DrawSketchHandlerDimension)
The same table of what fits each selection and what `M` cycles through (`Dimension::propose`), the
cursor zones for a line or two points, label at the cursor, the value asked for each new driving
dimension on finishing (last first), continuous mode, Esc dropping the dimension first, the
selection picked when the tool starts, references on blocked geometry, an arc whose radius is
already fixed offering its angle and length first. Differences:
- "Concentric distance" of two circles: the distance starts at the difference of the radii (the
  circles keep their size when made concentric); FreeCAD measures it before they are concentric,
  so the first solve may change a radius until the value is typed.
- Cancelling the value dialog drops the whole dimension (and anything it made with it).
- No external geometry to pick (there is none here); the axes can't be picked (the origin can).
- FreeCAD's "Dimensioning constraints: single tool / separate tools / both" preference isn't here:
  both are always there (toolbar buttons can be hidden, View > Toolbar buttons). Its "show the
  dialog" and "continuous mode" preferences aren't either: the value is always asked, and the tool
  stays on after each dimension (FreeCAD's defaults).
- Dimension on two lines uses the Angle command's choice of ends (the nearest pair, so a corner
  gives its inside angle); FreeCAD's tool takes the ends nearest the lines' crossing point. They
  agree for corners and crossings near the ends.

## m34: labels, creation modes, group colours, recovery
- **Linear dimension labels** now follow FreeCAD exactly (`LabelDistance` from the second point along the normal of p1 → p2, `LabelPosition` along it from the middle), so a label can sit between its points and FreeCAD files place them as FreeCAD does. Older `.cov` files (without `"labels": "freecad"`) are converted on load; nothing moves.
- **Construction mode and reference mode** as FreeCAD's creation modes, icons included (FreeCAD's own `_Constr` / `_Driven` icons). Differences: Fillet / Chamfer keep their icons (cov's fillet does not make construction geometry in construction mode); the Toggle construction button is also shown pressed while the mode is on.
- **Groups list: green names** for groups that are fully constrained on their own, and a status-bar note when every shown group is done while a hidden one is not. Not in FreeCAD (one sketch is edited at a time there).
- **Recovery file and crash log** (not in FreeCAD's Sketcher; FreeCAD has document recovery): a copy of unsaved work a second after each change, offered back after a crash; `crash.log` gets a backtrace.
- **Solver results the canvas can't draw** (not finite, or beyond 100 km) are not applied: the shape stays as it was, as a drag that would flip a shape does. FreeCAD has no such check.
- (m34b) A drag step that would give a circle or arc a negative radius, or an ellipse / hyperbola a negative minor radius, is refused, as FreeCAD's updateGeometry does (its arc can't be built). In a full solve a negative arc radius is taken as the same arc turned half a turn (FreeCAD would report the solve as failed; its own solver rarely gets there). Every arc's ends must come back exactly where the solver put them.
- (m34c) Fast drags of big shapes (m18) are used only when every constraint of the sketch still holds afterwards; otherwise FreeCAD's drag runs, so fully constrained parts never follow the cursor, as in FreeCAD.

## m35: enclosed areas in the SVG export
Not in FreeCAD (its SVG export writes lines only). Per group, every enclosed area is written as a closed white shape under the group's lines, for colouring in Inkscape (`src/Regions.cpp`). Rule (user): cut where lines join, not where they cross; overlapping outlines stay whole.

## m36: FreeCAD main's Sketcher changes after 26.3
cov follows FreeCAD's main branch (after 26.3) in these points, so here it differs from FreeCAD 26.3:
- **Fillet** (#34581, 63c1d79e2c; also going into 26.3.x): two curves can be filleted when they share a point through any chain of coincidences and endpoint-to-endpoint tangencies (a split line's piece with a line from the split point). With preserve corner the corner is always kept by splitting. Recorded against a FreeCAD build with that commit: `tests/fillet_main_ref.json`.
- **Perpendicular between two curves that are not lines** (#31824, 64c74e404e): at the point they share (coincident ends, or one's point on the other), as FreeCAD's PerpendicularViaPoint; "too many intersection points", "joined by midpoint" and "no intersection points" are refused with FreeCAD's words. 26.3 refuses any pair without a line.
- **Fillet tool, corner of two curves** (487bcfa1e0): it can be picked and the click explains that a corner point only fillets two lines.
- **Text dialog** (828b41a719): "Text", "Font" and "Size by: Height / Width". Difference: the text box stays multi-line (cov's texts may have several lines), so it has no clear button.
- Points dropped after a small drag stay where they are let go (4223af9208, #32596): cov always worked so.
Also in m36, a 26.3 behaviour cov lacked: Perpendicular of a line and an arc of hyperbola or parabola goes through a new point on both, as for ellipses.

## m40b: B-spline curvature combs
FreeCAD scales every comb by one factor, the largest over all B-splines (half a spline's largest distance from its control points' centre over its largest curvature), and draws 64 teeth per span. With many splines this gave some combs teeth thousands of pixels long, which covered the drawing and made each repaint take ~0.4 s (face2: 34 splines). cov differs:
- **Each spline's comb has its own scale**, so its longest tooth is half that spline's size. On a single spline the comb looks as in FreeCAD; between splines, tooth lengths are no longer comparable.
- **16 teeth per control point** (64 for 4 or fewer), FreeCAD's sampling for the scale, instead of 64 per span.
Not visible: combs are kept per spline until the spline changes, and teeth are cut to the window before drawing. face2 with combs repaints in ~20 ms instead of ~410 ms. The same change for FreeCAD is on the user's fork, branch `sketcher-comb-scale`.
