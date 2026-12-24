# Constraint Vector

A small, standalone 2D constraint sketcher in the spirit of FreeCAD's Sketcher, with its own `.cov` file format and SVG/DXF/PDF export. Licensed LGPL-2.1-or-later (it reuses FreeCAD's planegcs solver).

![Constraint Vector with the snowman example open, its Middle group being edited](docs/screenshot.png)

Elements: points, lines, circles, arcs, ellipses, arcs of ellipse, B-splines and text, all driven by FreeCAD's planegcs constraint solver with live drag-solving and DOF / fully-constrained / conflict display. Export to SVG, DXF and PDF (File → Export…, Ctrl+E; points become filled dots exactly as wide as the line width; DXF gets POINT entities); import SVG, DXF and FreeCAD sketches. Behaviour is checked against FreeCAD 26.3 on 399 test cases (`tests/freecad_compare`; 1.1.2 before m29).
`./build/cv-info file.cov` solves a sketch and reports its degrees of freedom, any conflicting/redundant constraints and formula errors, and what can still move (exit code 0 = fully constrained).

Examples: `examples/face/face.cov` (a man, turned slightly: tangent arc chains, 753 constraints) and `examples/face2/face2.cov` (a woman facing the camera: B-splines, ellipses and arcs of ellipse, symmetry about the vertical axis, parameters with formulas, a text, hidden Lock constraints). Both are fully constrained; their generators and colouring scripts (`colorize.py`, `colorize2.py`, one colour per group) are next to them, with the coloured SVG/PNG. `examples/robot/robot.cov` (a 1960s toy robot on a stand, 8 groups, 272 elements, 618 constraints; also saved as `robot.FCStd`) is built entirely by the test `tests/test_robot.cpp`: it draws through the canvas with simulated clicks, uses every drawing, editing, transform and B-spline tool, every construction method and every constraint type, saves itself for FreeCAD and reads that back, and checks after each part that the sketch and every group alone are fully constrained with nothing redundant. `tests/test_drag.cpp` then grabs every element of the robot and the snowman with the mouse and drags it (as drawn, and with half or all of the dimensions removed): the drawing must stay solved, and fully constrained parts may not move at all. `examples/snowman/snowman.cov` (the user's, drawn by hand in cov: a snowman in a top hat on a curved B-spline hill, 60 elements, 168 constraints, fully constrained, 6 groups ordered back to front so each ball, the hat and the ground fill whole; also as `snowman.FCStd`) with its plain export `snowman.svg` and the version coloured in Inkscape, `snowman-coloured.svg` and `snowman.png`. `examples/xmasroom/` (the user's: a Christmas room with lights, 10 groups ordered back to front, fully constrained, with its plain export and the version coloured in Inkscape) comes with a guide, `examples/xmasroom/README.md`, on drawing for colouring: how the export makes shapes, and how groups and joins decide them. `examples/vblock/vblock.cov` and `examples/glassessmile/glassessmile.cov` (the user's) are small multi-group sketches for trying groups with Edit off.

**Colouring in Inkscape:** the SVG export also writes every enclosed area as its own closed shape (Export dialog: "Enclosed areas as shapes to colour", on by default; `--no-areas` turns it off). They are white, sit inside their group under its lines, and are found from each group's own lines: click one in Inkscape and pick a colour. Areas are cut where lines *join* (corners, an end touching another line), never where they just cross, so overlapping outlines stay whole: two overlapping circles give two round shapes, not three pieces. To cut at a crossing, split the line there. Where a line joins at one end but crosses at the other, the parts not inside a whole outline are cut at every line. Open strokes (a line that leads nowhere) bound nothing. Separate drawings inside an area are holes in it, so each stays its own shape. Importing such an SVG back skips the areas. See `examples/xmasroom/README.md` for how to design drawings that colour well.

Command line: `./build/cv-export [--margin MM] [--stroke MM] [--color #RRGGBB] [--construction] [--no-merge] [--no-points] [--no-areas] in.(cov|FCStd|svg|dxf) out.(svg|dxf|pdf|FCStd)`.

## Install (Linux)
**AppImage:** download `Constraint_Vector-x86_64.AppImage` from the [latest release](https://github.com/rredford/constraint-vector/releases/latest), make it executable and run it:

    chmod +x Constraint_Vector-x86_64.AppImage
    ./Constraint_Vector-x86_64.AppImage

It needs nothing else installed, but it is built on Ubuntu 24.04, so it needs a Linux from 2024 or later (glibc 2.39: Ubuntu 24.04, Debian 13, Fedora 40, a current Arch, or newer). If it won't start because FUSE is missing (some containers), run it with `--appimage-extract-and-run`. **Desktop integration:** on its first start the AppImage offers to add Constraint Vector to your applications menu with its icon, give `.cov` files cov's icon and open them with it (for your user only, in `~/.local/share`; no root). It asks once; **Help → Desktop integration…** adds it later, shows which copy the menu starts, and removes it again. If you move the AppImage, the menu entry follows it the next time you start it from its new place. The `.cov` icon is also put into each installed icon theme (under `~/.local/share/icons`), since GTK file managers (Nemo, Thunar, Nautilus) otherwise show the theme's generic icon; after installing a new icon theme, Add again. (Tools like AppImageLauncher or Gear Lever can add it to the menu too.)

**Updates:** Help → Check for updates… asks GitHub for the latest release; run as an AppImage, cov can download the new one and put it in place of the old file (it asks first, and asks to save before restarting). Help → "Check for updates on start" does the same quietly at most once a day (on by default; it says nothing unless there is a newer version). The AppImage also carries update information, so AppImageUpdate / `appimageupdatetool` update it by downloading only the changed parts. The check uses your system's OpenSSL 3 (every distro new enough for the AppImage has it); if it reports a TLS problem, `./Constraint_Vector-x86_64.AppImage --check-tls` shows whether secure connections work and which OpenSSL was loaded.

**Releases** are made by GitHub when a version tag appears: pushed (`git tag -a v0.40.0 -m "What changed"`, then `git push origin v0.40.0`) or made on the website (Releases → Draft a new release → a new tag such as `v0.40.0` on `main` → Publish). The tag must match the version in `CMakeLists.txt`. GitHub then builds, runs every test, builds the AppImage and attaches it and its `.zsync` file to the release. `tools/make-appimage.sh` builds the same AppImage locally.

## Build (Linux)
    ./build.sh --deps     # first time: installs dependencies (apt/dnf/pacman), builds, runs the self-test
    ./build.sh            # later builds  (--clean, --debug, --run also available)
    ./build/constraint-vector examples/bracket.cov

### The .cov file type
Other programs use `.cov` too: code coverage data (Julia, PHPUnit and others) and old Windows fax
cover pages. None of them registers it on Linux, and Constraint Vector files are told apart by their
content: JSON that starts with `"format": "constraint-vector"`. Opening someone else's `.cov` file
says it isn't a Constraint Vector file. To make `.cov` files open with the app and show as
"Constraint Vector sketch" in file managers:

    sudo cmake --install build          # the program, its file type and menu entry (/usr/local)
    sudo update-mime-database /usr/local/share/mime
    sudo update-desktop-database /usr/local/share/applications

## Controls
| Action | Input |
|---|---|
| Point | `G` `Y`, click |
| Polyline (chained lines) | `G` `M`, click, click… |
| Line (single segment) | `G` `L`, click, click |
| Rectangle (4 lines + H/V + coincident) | `G` `R`, click two corners |
| Regular polygon (set "sides" in the toolbar) | `G` `P`, click centre, click a corner |
| Slot | `G` `S`, click both arc centres, then a third time to set the thickness |
| Fillet / chamfer (one tool, as FreeCAD 26.3) | `G` `F` `F` (fillet) or `G` `F` `C` (chamfer); `M` switches between them. Click the corner point of two lines, or click one curve and then the other (lines, arcs, arcs of conics, open B-splines that meet). The radius is FreeCAD's guess; set it afterwards with a Radius constraint (a chamfer is sized by its construction arc). "Preserve corner" (`U`, on by default) keeps the corner: the lines are split where the fillet starts and the corner pieces stay as construction with their constraints. Without it the corner's constraints and the lines' lengths go, as in FreeCAD. The tool stays on; `Esc` drops a picked curve, then ends the tool |
| Trim | `G` `T`, click the piece to remove (stays active; Esc to stop). Works on lines, arcs, circles, ellipses and B-splines. A closed B-spline is treated like a circle: the gap between the two cuts around the click is removed, leaving one open curve |
| Extend | `G` `Q`: click a line/arc near the end to change, move to set the new end (longer or shorter), click. Clicking on a point or curve attaches the end to it |
| Split | `G` `Z`: click a line, arc, circle, ellipse or B-spline where it should be split. Pieces are joined at the cut (FreeCAD 26.3: lines and B-splines by an endpoint tangency, arcs and conic arcs by the cut point and their centre, conic arcs also equal); a line's length becomes the distance between the outer ends; a circle or ellipse becomes a full arc; B-splines are cut exactly; a closed B-spline becomes one open curve that starts and ends at the click (as FreeCAD) |
| Mirror | select elements, press Mirror, then click the line, point, origin or axis to mirror about. Options in the Geometry menu: symmetric constraints (on), delete originals (off) |
| Cut / Copy / Paste | `Ctrl` `X` / `C` / `V`. Paste is in place with the constraints between the copied elements, and the copy stays selected so you can drag it |
| Circle | `G` `C`, click centre, click radius |
| Arc | `G` `A`, click centre, start, then end. It goes the way you move the cursor (clockwise or counter-clockwise) |
| Arc by 3 points | `G` `3` `A`: click both ends, then a point the arc passes through |
| Ellipse | `G` `E` `E`: click the centre, the end of the major axis, then a point on the ellipse. FreeCAD's construction helpers come with it (major/minor axis lines, both foci): dimension those lines to size it |
| Arc of ellipse | `G` `E` `A`: centre, end of the major axis, start point (on the ellipse), then the end (follows the cursor either way) |
| Arc of hyperbola | `G` `H` (as FreeCAD): click the centre, the vertex (major radius and direction), a point on the curve (sets the minor radius; the arc starts there), then the end. Comes with its major and minor axis lines and focus, as FreeCAD |
| Arc of parabola | `G` `J`: click the focus, the vertex, then the start and end (measured across the axis). Comes with its focus point and axis line |
| B-spline | `G` `B` `B`: click the control points; double-click, `Enter` or right-click to finish (cubic, or lower with fewer points; `U` / `J` raise / lower the degree while drawing). Drag control points to shape it; they can be locked or constrained like any point |
| Periodic B-spline | `G` `B` `P`: the same, closed (at least 3 control points) |
| B-spline through points | `G` `B` `I` (FreeCAD "B-spline from knots"): click points the curve passes through; finish as above. The same cubic as FreeCAD 1.1.2. Each point stays as a construction point tied to its knot: drag it to reshape the curve, or constrain it like any point. With three points the middle one is held on the curve instead (it isn't a knot, as in FreeCAD) |
| Periodic B-spline through points | `G` `B` `O`: the same, closed (at least 3 points) |
| Text (as FreeCAD 26.3) | toolbar **A**: click where its line starts (the text's bottom-left corner), click its end, then type the text and choose the font, bold/italic. The line (construction) is the text's handle: `M` switches whether its length is the text's height (the line goes up) or width (along the bottom). Constrain the line (lock, length, angle, coincident…) to place, size and turn the text; drag the text to move it. Double-click a text to edit it. Deleting a text deletes its line. It exports as outlines |
| Arc slot | toolbar: centre, start point (radius), end (follows the cursor), then the width |
| Translate (move / copies / array) | select, `W` (FreeCAD `Sketcher_Translate`): click a reference point, then where it goes. Copies in the tool panel or `U` / `J` (0 = move the selection); rows `R` / `F`: with more than one row a third click sets the row spacing. Constraints between the selected elements are copied; "Apply equal constraints" ties the copies' sizes to the originals by Equal instead of copying the dimensions |
| Rotate (polar copies) | select, `Z` `P`: click the centre, a start direction, then the end of the turn (follows the cursor either way, like an arc). The copies share the turn evenly; 0 copies rotates the selection. Horizontal / vertical and an element's own angle are not copied |
| Scale | select, toolbar: click the centre, a reference point, then where it goes (the factor is the ratio of the two distances). Dimensions scale with it; `U` keeps the originals |
| B-spline degree +1 / −1 | select B-splines, B-spline menu (or toolbar). +1 keeps the curve exactly; −1 is an approximation (within 0.001 mm or 64 spans) |
| Insert knot / knot multiplicity +1 / −1 | toolbar: click a B-spline where the knot goes / next to the knot. Inserting and raising keep the curve exactly; lowering is refused when the curve would change |
| Convert to B-spline | select lines, arcs, circles, conics: B-spline menu. The same curve (FreeCAD's NURBS form); the element keeps its number and its end constraints, its helpers go |
| Join curves | select two end points (or the one point where two curves end): B-spline menu. One B-spline; smooth (C1) where a Tangent joined the ends, else a corner |
| Offset | select lines/arcs/circles, `Z` `T`, move the mouse to the side and distance you want, click, confirm the distance (options: keep it constrained; outside corners by arcs, FreeCAD's Arc join, or extended until they meet, its Intersection join). Inside corners are trimmed |
| Auto-constraints while dragging (FreeCAD 26.3) | drag a point and hold it still: the constraints it would get (coincident with a point or the origin, on a curve or an axis, symmetric at a line's middle, horizontal / vertical for a line within 2°) show beside the cursor; releasing adds them (any that would be redundant are left out). Moving again clears them. Preferences → Sketcher sets the time or turns it off |
| Cancel step / tool / selection | `Esc` or right-click |
| Select (each click adds; click again to remove) | click |
| Box select: left→right = fully inside, right→left = touching | drag on empty space |
| Select a constraint (then `Del` deletes it) | click its icon or dimension text |
| Reposition a dimension | drag its text |
| Edit a dimension (value or formula, name, reference) | double-click its text |
| Resize a circle/arc | drag its edge (drag the centre to move it) |
| Delete selection | `Del` |
| Toggle construction (selection, or mode if nothing selected) | `G` `N` |
| Drag geometry (solver keeps constraints) | left-drag a point or curve |
| Move several elements together | select them, then drag one that is selected |
| Pan / zoom | middle-drag / wheel |
| Fit all | `V` `F` |

### Typing values while drawing (on-view parameters)
As in FreeCAD 1.1, boxes next to the shape being drawn show its sizes; type to set them instead of clicking.
- Typing a number sets the focused box; the shape follows it at once. Units can follow the number (`1in`, `4 cm`, `30deg`, `0.5rad`; lengths in `mm cm m in ft`, angles in `deg rad`; plain numbers are mm and degrees), and so can arithmetic (`25.4/2`).
- `=` starts a formula, which can use parameters and named dimensions (`=width/2`). The constraint made from that box keeps the formula, so the shape follows when the parameter changes.
- Once you start typing, every key goes to the box (so letters don't start tools) until `Enter`, `Tab` or `Esc`. `Esc` while typing clears the box; a second `Esc` cancels as usual. A value that isn't valid yet (unknown name, a length unit in an angle box) shows why under the box.
- `Enter` locks the value (padlock) and moves to the next box; when every box of the step is locked, the step is done, as if clicked. `Tab` moves without locking (it locks too if you typed). `Ctrl` `Enter` accepts all boxes as they are. `Backspace` edits; clearing a box frees it. Click a box to focus it.
- You can also type just some values and click for the rest (for example, type an angle, then click where the line should end).
- Typed values become constraints, as in FreeCAD: length → distance, angle → horizontal/vertical/angle, radius → radius, width/height → distances, arc sweep → angle on the arc, X/Y → horizontal/vertical distance from the origin (0 → on the axis; 0, 0 → on the origin). Any that would be redundant (for example, with an auto-constraint) is left out.
- Boxes per tool: line/polyline (length, angle), circle (radius), arc (radius, start angle; sweep), rectangle (width, height), polygon (radius, angle), slot (length, angle; end radius), arc slot (radius, start angle; sweep; end radius), ellipse (major radius, angle; minor radius). Every tool also has X and Y for its points.
- View → On-view parameters: Off / Dimensional only (default, as FreeCAD) / Positional and dimensional (adds the X and Y boxes).

### Snapping
View → Snap, or the **Snap** button and its menu, as FreeCAD 1.1's Sketcher snap menu:
- **Snap** turns all snapping on or off.
- **Snap to objects** (on): to the point or curve under the cursor, the middle of lines (within 5 % of their length) and arcs (within 10 % of their sweep), and the axes (which fix one coordinate; the grid can set the other).
- **Snap to grid** (off, as FreeCAD): each coordinate snaps to the grid when within a fifth of the grid step.
- **Snap angle** (5°): hold `Ctrl` to snap the direction from the previous point to steps of this angle.

**Tool panel** (right side, View → Tool): the active tool, its construction **method** (as FreeCAD 1.1; **M** switches while drawing) and what the next click does:
- Line / polyline: point + length + angle (typed boxes), point + width + height, or 2 points.
- Circle: centre and rim point, or 3 points on the circle.
- Arc: centre/start/end, or 3 points (same as the 3-point arc tool).
- Rectangle: diagonal corners, centre and corner (adds a centre point, symmetric), 3 corners (any angle: parallel/perpendicular instead of horizontal/vertical), or centre and 2 corners (a parallelogram around a centre point). **Rounded corners**: one more click sets the radius (4 arcs, tangent, equal). **Frame**: one more click sets the thickness, outside or inside (a second rectangle tied by construction lines, or by concentric corners when rounded; a rounded one with an inner frame at least as thick as the radius gets sharp inner corners).
- Ellipse: centre, axis end, rim point; or the two ends of an axis and a rim point.
- Arc slot: round ends, or straight ends along the radii (the 4th click sets the second arc's radius; at the centre: a pie slice).
- Offset (in its dialog, or M): Arc join or Intersection join (corners extended until they meet).

**Grid** (View → Grid): show or hide it, automatic spacing (follows the zoom) or a fixed size in mm, and a major line every n lines. Snap to grid uses the same spacing.

**Tangent while drawing:** a line drawn so it just touches a circle, arc, ellipse or arc of ellipse gets a tangent constraint (FreeCAD's auto-constraint), like horizontal/vertical within 2°. While drawing, the icons of the constraints the next click would add (coincident, point on object, symmetric, horizontal/vertical, tangent) are shown beside the cursor, as in FreeCAD.

**Theme** (Edit → Preferences → Interface): System (follows the desktop), Light or Dark. The sketch canvas keeps its own colours (same dialog). **Help → About** shows the version (also `constraint-vector --version`).

**Toolbars:** Shapes (Select, Toggle construction, Snap and the drawing tools), Edit tools (fillet, chamfer, trim, extend, split, offset, mirror), Transform tools (translate, rotate, scale), B-spline tools, and Constraints. Drag them by their handle to arrange them (or right-click the toolbar area to hide one); the layout and the panels are remembered between sessions.

**Toolbar buttons** (View → Toolbar buttons…): untick the buttons you don't use. A group with hidden buttons (lines, arcs, conics, B-splines, shapes, edit tools, dimensions, geometric constraints) gets one drop-down button holding them, showing the one you used last. Shortcuts and menus keep working.

## Constraints (select first, then apply)
**Dimension tool** (`D`, first button of the Constraints toolbar; FreeCAD's): click points and edges one after another and it shows the constraint that fits, live: a line's length, two points' distance, a point's distance from the origin, radius or diameter, an angle, the distance of parallel lines, and so on. For a line or two points, where you hold the mouse picks the kind: above or below gives the horizontal distance, beside it the vertical one, diagonally off it the length. `M` switches to the other kinds the picks allow (a line: length, horizontal, vertical, block; a circle: diameter, radius; an arc: radius, diameter, sweep angle, arc length; two circles: distance, concentric distance, equal; a point: distance, lock; 3 points: horizontal, vertical, symmetric...). Clicking a picked element again drops it. Clicking empty space finishes: the label stays where you clicked and the value is asked; then the next dimension can start. `Esc` drops the dimension being made; a second `Esc` leaves the tool. Elements selected before choosing the tool are picked at once. Preferences → Sketcher → Dimension tool chooses what a circle or arc gets (auto: a circle its diameter, an arc its radius; or always diameter / radius). Dimensions on blocked geometry are made as references.

| Constraint | Key | Selection |
|---|---|---|
| Coincident | `C` | 2+ points (point + curve → point on object) |
| Point on object | `O` | point(s) + one curve |
| Horizontal / Vertical | `H` / `V` | line(s), or 2 points |
| Parallel / Perpendicular | `P` / `N` | 2+ lines / 2 lines, or a line and a circle or arc (the line goes through its centre) |
| Tangent | `T` | 2 curves, at least one circle/arc (with an ellipse, a hyperbola or a parabola a point on both is added, as FreeCAD does) |
| Equal | `E` | 2+ lines, or 2+ circles/arcs |
| Symmetric | `S` | 2 points + line or centre point |
| Lock | `K` `L` | point(s) |
| Block (fix geometry in place) | `K` `B` | any geometry |
| Dimension (one tool, see above) | `D` | points and edges, one by one |
| Toggle driving/reference | `K` `X` | a selected dimension; with nothing selected, switches reference mode (FreeCAD's): new dimensions are made as references (measured, nothing asked) and the dimension buttons turn blue until you switch it back |
| Distance | `K` `D` | line, 2 points, point + line, point + circle/arc, 2 circles/arcs (the gap between them, or inside one another), circle/arc + line, or one arc (its length along the curve) |
| Horizontal / Vertical distance | `K` `H` / `K` `V` | line, 2 points, or 1 point (from origin) |
| Radius / Diameter | `K` `R` / `K` `O` | circle(s)/arc(s) |
| Angle | `K` `A` | 1 line (to X axis), 2 lines, or 1 arc (its sweep, as FreeCAD) |
| Rigid group (FreeCAD 26.3's Group) | `K` `G` | 2+ elements: they become one rigid piece on a dashed handle line added at their left. Constrain the handle to place, turn and size the group; the elements follow it (turned and scaled with it). Clicking or dragging an element picks the handle; constraints on the elements are left out (greyed). Deleting the handle ends the group. |

The sketch origin dot can be selected and used in constraints. The axes are drawn like the grid and are not selectable, as in FreeCAD 1.x. Imported constraints that use an axis still work.
Drawing adds constraints for what you snapped to, as FreeCAD does: coincident on a point, point-on-object on a curve or an axis, symmetric at the middle of a line, and horizontal/vertical for lines within 2° of it.
In the Constraints panel: double-click edits a value; right-click lets you toggle driving/reference, rename (named dimensions), deactivate, hide, or delete. Several rows can be selected at once.

**Hiding constraints** (FreeCAD's "virtual space"): untick a constraint in the panel, or select constraints and press `Z` `Z`, to stop drawing it on the sketch. It still works. `Z` `Z` with nothing selected shows the hidden constraints instead (and only them); press it again to go back.
**Hide all** (above the Constraints list) draws no constraints on the sketch at all, whatever their own ticks say, and leaves those ticks alone; the constraint you select in the list is still drawn.
**Filter** (FreeCAD's): tick it, then pick in **Types** what to list: constraint types (in Geometric and Datums groups), Named, Reference, "Selected constraints" (only the constraints selected now) and "Associated with selected elements" (only constraints on the elements selected on the sketch). The ⚙ button: **Display only filtered constraints** makes the sketch draw only what the filter lists (FreeCAD sets the constraints' visibility; off again = all visible), **Hide internal alignment** keeps ellipse/hyperbola/B-spline helper alignments out of the list, and **Extended information** adds the elements and points each constraint uses (`[(3,2),(4,1)]`: element 3's end, element 4's start; 0 edge, 1 start, 2 end, 3 centre). The Elements list has an **Extended information** tick too (FreeCAD's naming: `Line(Edge3#ID2)-Construction`).
**Shown groups only** (above the Constraints, Elements and Parameters lists) lists only what belongs to the groups being shown: elements of those groups, constraints on them, and the parameters their dimensions use (directly or through other parameters). In the Groups list, right-click → "Show only this group" / "Show all groups".
**Switching constraints off** (FreeCAD's "Deactivate"): right-click → Deactivate, or Constrain → Activate / deactivate constraint. The constraint stays in the sketch, greyed out and marked "off", but the solver ignores it until you activate it again, so you can try something without losing its value, name or formula.
**Dimension labels** can be dragged anywhere, as in FreeCAD: to either side of the measured points or between them. (Files from before 0.34 are converted when opened; their labels stay where they were.)
**Toggle construction** (`G` `N`) with nothing selected switches construction mode: its button and every drawing tool turn blue (FreeCAD's construction icons) while new geometry is construction.
Colours: white = under-constrained, green = fully constrained, red = conflicting/redundant, blue dashed = construction.

Icons in `resources/icons` are from FreeCAD (LGPL-2.1-or-later). Building needs `qt6-svg-dev` as well.

## Parameters and formulas
Any dimension value can be a formula: `width / 2 + 3`, `25.4in / 10`, `t * 2`, `atan2(3, 4)`.
- Names: parameters (Parameters panel → Add) and named dimensions (Name field of the dimension dialog, or right-click → Rename in the panel). Names must be unique; renaming updates every formula that uses the name.
- In the value field, typing a name shows matching names (Tab completes), and the **ƒx** button lists all named values.
- Units: `mm cm m in ft` (and `um dm km yd mil thou`) for lengths (result in mm); `deg rad` for angles (result in degrees); a power belongs to its unit (`16 mm^2`). A bare number on an angle is degrees.
- Units are checked as in FreeCAD: you can't add or subtract different units (`width + 3` is an error when `width` is a dimension: write `width + 3 mm`); `* /` are free. A parameter has its formula's unit (`80 mm` is a length, `3` a plain number).
- Functions: `sin cos tan` (degrees), `asin acos atan atan2` (return degrees), `sqrt abs min max pow hypot round floor ceil`, and as in FreeCAD `mod trunc exp log log10 sinh cosh tanh cath sum average count`; constants `pi e`. Arguments can be separated by `,` or `;`.
- Comparisons `== != < > <= >=` give 1 or 0, and `a ? b : c` picks `b` when `a` isn't 0: `width > 50 ? 6 : 4`.
- Formula-driven dimensions show **ƒ** on the canvas and `= formula` in the panel. Type a plain number to remove the formula.
- Changing a parameter re-solves the sketch. Circular references and invalid results (for example, a negative length) are shown in red and the old value is kept.
See `examples/parametric.cov`.

**Loops:** a formula that comes back to itself, directly or through other dimensions and parameters (a = b, b = a; or a -> b -> c -> a), is reported on every dimension and parameter in the loop ("circular reference"); dimensions that only use a loop show "has an error". The geometry keeps the last good values until the loop is broken. Names that mean something in formulas (`e`, `pi`, units such as `m`, `mm`, `in`, `deg`) can't be used for dimensions or parameters; FreeCAD files with dimensions named like that come in renamed (`e` -> `e_`).

## Import from FreeCAD
File → Import FreeCAD sketches… (Ctrl+I) opens a `.FCStd` file (FreeCAD doesn't need to be installed), lists its sketches with a picture of each, and adds the ones you tick to the current sketch. Each becomes its own group, with its own origin at (0, 0). The sketch you point at is shown larger with its origin, its counts and whether it is fully constrained (green, as in FreeCAD), plus anything that can't be converted. Opening a `.FCStd` file from the command line (`constraint-vector file.FCStd`) shows the same dialog.
Converted: lines, circles, arcs, points, construction flags, and all common constraints, including names, driving/reference, and formulas that refer to the sketch's own dimensions.
Ellipses and arcs of ellipse come with their axis/focus helpers. B-splines keep their control points; FreeCAD's control-point circles are folded into them (constraints on a circle's centre move to the control point; weight constraints are dropped, with a note). Knot points stay tied to their knots.
Formulas that use a spreadsheet, a variable set (VarSet) or another object's value come along too:
- Each cell a sketch formula uses becomes a parameter, named as FreeCAD refers to it: `Params.width` (a named cell), `Params.B6` (an unnamed one), `Dims.Thickness` (a VarSet value). The dimension's formula keeps FreeCAD's wording, so `Params.width / 2` stays `Params.width / 2`; references by label (`<<My sheet>>.width`) use the object's name.
- A cell's own formula comes with it, and so do the cells it uses (`=width / 8`, `=sum(B1:B2) / 17`, `=width > 50 ? 6 : 4`), so changing `Params.width` in the Parameters panel updates everything that depends on it, as editing the cell does in FreeCAD. Cells nothing uses are left out.
- A value of another object (for example `Box.Length`) becomes a parameter holding its value; the import notes say so, since it isn't linked to that object here.
- Constraints hidden in FreeCAD (virtual space) stay hidden, and switched-off ones stay switched off.
- Importing several sketches that use the same cells gives one parameter per cell.
Not converted yet (reported after import, keeping the current value): external geometry, text cells, parts of properties (`Body.Placement.Base.x`) and references to other files.
`tests/params.FCStd` (made with FreeCAD 1.1.2 by `tests/freecad_files/make_params.py`) shows all of this.
`cv-export file.FCStd out.svg` converts every sketch in a FreeCAD file in one go.

## Save for FreeCAD
File → Save as FreeCAD file… (or `cv-export in.cov out.FCStd`) writes a `.FCStd` with the whole drawing as one sketch that FreeCAD 26.3 opens, solves and shows as it is here (fully constrained where it is here; FreeCAD 1.1.2 opens it too, but has no texts: their letters come in as loose curves). Geometry, construction flags, all constraints with their names, driving/reference state and formulas are kept; parameters go into a variable set named `Parameters` (formulas then read `Parameters.width`). Lock constraints become a horizontal and a vertical distance from the origin; B-splines get FreeCAD's control-point circles (and a closed one its knot points). Texts are written as FreeCAD 26.3 texts (the handle line, the letters, a Text constraint with the words and font), and FreeCAD 26.3's texts come in as ours (the letters are drawn again from the font, so the font should be installed). Tangent and point/circle-to-line distance constraints carry the side they keep, and circle-to-circle distances whether one is inside the other (26.3's Orientation). Rigid groups are written as FreeCAD 26.3 Group constraints, and FreeCAD's come in as rigid groups. `tests/freecad_files/check_fcstd_export.py` checks such files in FreeCAD.

## B-spline information
View → B-spline information turns FreeCAD's overlays on and off (all on by default, as FreeCAD): degree, control polygon, curvature comb, knot multiplicity and control point weights.

## Import SVG and DXF
File → Import SVG / DXF… (Ctrl+Shift+I) adds a drawing to the current sketch; `cv-export in.dxf out.svg` converts between formats.
- **SVG:** paths (all commands), lines, polylines, polygons, rectangles (also rounded), circles, ellipses, simple text, groups, `<use>`, every transform, units and viewBox. Bezier curves become B-splines (exactly the same curves); arcs become arcs or arcs of ellipse (skewed circles become ellipses). Inkscape layers / top-level groups become groups. The page's bottom-left corner is the origin, so a file exported by Constraint Vector comes back where it was.
- **DXF (ASCII):** LINE, ARC, CIRCLE, ELLIPSE, SPLINE, LWPOLYLINE/POLYLINE (bulges become arcs), POINT, TEXT/MTEXT and block INSERTs. Layers become groups; `$INSUNITS` sets the scale (inches etc. → mm).
- Ends that touch are joined with coincident constraints (option). Anything skipped or approximated is listed after the import.

## Appearance
Edit → Preferences… (Ctrl+,), **Appearance** tab: every canvas colour and the sizes of constraint icons, dimension text, constraint numbers, lines and vertices. Changes preview live; Cancel restores them. "FreeCAD defaults" resets to FreeCAD's Sketcher colours (dark theme). **Sketcher** tab: auto-constraints on/off (also Constrain → Auto-constraints), auto-constraints when a dragged point is dropped and how long it must rest first (FreeCAD 26.3: 400 ms), and which B-spline information is shown (degree, control polygon, curvature comb, knot multiplicity, weights; also in View → B-spline information). Settings are per user (`~/.config/ConstraintVector/ConstraintVector.conf`), not per sketch.

## Groups
The Groups panel lists the sketch's groups (each imported FreeCAD sketch is one):
- **Show:** hidden groups aren't drawn or selectable, and are left out of exports unless "Include hidden groups" is ticked.
- **Edit:** a group with edit off works like another FreeCAD sketch seen from the one being edited. It is drawn in plain colours (not green), its constraints aren't drawn (the list shows them greyed), and nothing can move, delete or change it: dragging, deleting, tools and new constraints only on it are refused. It is still a reference: snap to it while drawing and constrain editable geometry to it (a point on its line, coincident with its end, tangent...); it stays where it is and the editable side does the moving. Its own constraints are still solved on their own, so parameters still drive it. Like a separate sketch, it doesn't take part in the edited part's checks: the degrees of freedom, "Fully constrained" and conflicting/redundant warnings cover only the editable part, and it is never drawn as an error (problems inside it show when you edit it again). Older files' "locked" groups open with edit off.
- **Which group a constraint belongs to:** like FreeCAD, where a constraint lives in the sketch it was made in, a constraint belongs to the group you were drawing in (the active group) when you made it; in older files, to the group of its newest element. A constraint of a group with edit off doesn't act on the groups being edited and isn't drawn, even if it uses their elements. That group follows them afterwards, as FreeCAD recomputes the other sketch.
- **Edit active group only** (switch above the list): only the active group is editable; click another group to switch. Turning it off makes every group editable again.
- **Green name:** that group is fully constrained on its own (nothing in it can move, no conflicting or redundant constraint). With some groups hidden, the status bar says when everything shown is fully constrained, even if a hidden group still has degrees of freedom.
- **Active group (bold):** click a group to make it active; new geometry goes into it (not while its edit is off).
- **Order:** the list order is the SVG export's stacking order: groups lower in the list are drawn on top (the top row is at the back). Drag a group up or down, use the ▲ / ▼ buttons under the list (or Ctrl+Up / Ctrl+Down), or right-click → Move up / Move down / Move to top (back) / Move to bottom (front). One undo step each; the order is saved in the file.
- **Right-click:** rename, show only this group / all, edit only this group / all, select all in the group, move the selected geometry into the group, move/rotate, remove.
- **Move/Rotate…:** shift and/or rotate the whole group about its centre or the origin. Constraints inside the group are kept. Constraints to the origin are updated to the new position. Horizontal/vertical constraints become angles when rotated. Constraints linking the group to geometry outside it are removed, after a warning.

## Recent files and folders
**File > Open Recent** lists the last 5 sketches opened or saved (newest first; hover for the full path). Files that are no longer where they were are taken off the list. File dialogs (open, save, import, export) start in the open sketch's folder, or else in the folder last used.

## Crash recovery
A second after each change, unsaved work is written to a recovery file (`~/.local/share/ConstraintVector/recovery/`); saving or closing normally removes it. If Constraint Vector ends without that (a crash, a power cut), the next start offers it back: **Restore** opens it (Save then writes to the file it belongs to), **Keep for later** asks again next time, **Discard** deletes it. A crash also appends where it happened to `crash.log` in the same folder; please send that file with a crash report.

## Elements panel
Lists every element (number, name, type, group, fixed/free); the total is shown above the list. Numbers are never reused: after deletions they have gaps, so the last number is not the count (the Constraints panel's status line gives the constraint total the same way). Selecting rows selects on the canvas, and the other way round. Double-click a name to rename it: names must be unique across elements, dimensions and parameters. Right-click to toggle construction or delete. Hovering an element on the canvas shows its type, number, name and group in the status bar.

## Licence and copyright
LGPL-2.1-or-later; see `LICENSE`. The parts specific to Constraint Vector are Copyright (C) 2026 rredford. Parts taken or ported from FreeCAD stay under the copyright of their FreeCAD authors: the planegcs solver (`third_party/planegcs`), the icons (`resources/icons`), code ported from FreeCAD's Sketcher (marked in each file's header) and the results recorded with FreeCAD that the tests compare against.
