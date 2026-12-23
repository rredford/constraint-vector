# FreeCAD side-by-side matrix

399 cases run in both FreeCAD 26.3 (headless `freecadcmd`; 1.1.2 until m29, kept in `reference/*_1.1.2.*`) and Constraint Vector: every
constraint type on every applicable element pair of a 7-element sketch (lines, circles, arcs,
point), point and edge drags, split, trim, extend, mirror (symmetry), fillet and chamfer; ellipses, arcs of
ellipse and B-splines (constraints, drags, trim, split); offset (compared with OpenCascade's
makeOffset2D, which FreeCAD's Offset tool uses).

`build.sh` replays the cases and compares with the recorded FreeCAD results in `reference/`.
A case passes when the geometry is identical (1e-4 mm) and, after an operation, the resulting
constraints are the same (type and references). Exceptions listed in `reference/equivalent.json`:
- under-constrained sketches where both programs give a correct but different shape (FreeCAD,
  given our result and the constraints it ends up with, moves nothing);
- two trims where FreeCAD (1.1.2 and 26.3) creates a malformed constraint (coincident with a circle's
  "start point"); we create the valid point-on-circle;
- line end tangent to a B-spline end with the line listed first, which FreeCAD 1.1.2 joins but
  leaves at an angle (its GUI always lists the B-spline first).

GUI-only behaviour is replayed the way FreeCAD's GUI code does it: `viaPoint` follows
`makeTangentToEllipseviaNewPoint` (construction point + two point-on-object + TangentViaPoint),
`drag` follows ViewProviderSketch's edge drag (relative moves for lines and conics, B-spline
piece move through the control circles), `pole` constrains or drags a control circle's centre.

## Import

`fc_import_dump.py` imports SVG files with FreeCAD's `importSVG.insert` and DXF files with
`Import.readDXF`, and samples every edge; `cv-import-dump` does the same with our importer;
`import_compare.py` aligns the two (FreeCAD puts SVG y = -y, we put the page's bottom-left at the
origin) and reports the largest distance between them both ways. Files: all icons, the face, and
`import_files/` (Béziers, arcs, ellipses, rounded rects, transforms, `<use>`, DXF ELLIPSE/SPLINE,
bulges, blocks, inch units). The recorded FreeCAD 26.3 result is `reference/fc_import.json.gz` (1.1.2: `fc_import_1.1.2.json.gz`);
files that differ for a known reason are in `reference/import_expected.json`, each checked by hand.

    FILES=$(ls -d ../../resources/icons/*.svg ../../examples/face/face.svg import_files/* | tr '\n' ':') \
      OUT=/tmp/fc_import.json freecadcmd fc_import_dump.py

To regenerate with FreeCAD:

    python3 gen_cases.py reference/cases.json
    CASES=reference/cases.json OUT=reference/fc_results.json freecadcmd fc_runner.py
    ../../build/cv-optest reference/cases.json /tmp/cv.json
    CASES=reference/cases.json CV=/tmp/cv.json OUT=/tmp/verify.json freecadcmd fc_verify.py

Version notes: FreeCAD 1.1 renamed `movePoint` to `moveGeometry`; its Python `addSymmetric`
makes free copies (no symmetric constraints), so the matrix tests that mode. Later FreeCAD
(26.3) joins a split line's pieces by tangency (1.1.2 used a coincidence); we follow 26.3 since m29.
`reference/equivalent.json` also lists `known` differences, each with its reason, still to be done.
FreeCAD 26.3's Fillet / Chamfer tool is checked separately: `tests/fillet_ref.json` (made by
`tests/freecad_files/make_fillet_ref.py`) in test_curves.
