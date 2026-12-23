# Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
# SPDX-FileCopyrightText: 2026 rredford
import FreeCAD as App, Part, Sketcher, json, os
V = App.Vector
out = os.environ.get("OUT", "/tmp/params.FCStd")
doc = App.newDocument("params")

# Spreadsheet: named cells, formulas between cells, units, if/else, a range sum, an unnamed cell
sh = doc.addObject("Spreadsheet::Sheet", "Params")
cells = [("A1", "width"), ("B1", "=60 mm"), ("A2", "height"), ("B2", "=25 mm"), ("A3", "hole"),
         ("B3", "=width / 8"), ("A4", "corner"), ("B4", "=width > 50 ? 6 : 4"), ("A5", "tilt"),
         ("B5", "=30 deg"), ("B6", "=height / 5"), ("B7", "=sum(B1:B2) / 17"), ("A8", "notes"), ("B8", "'just text"),
         ("B9", "=mod(height; 7)")]
for a, al in [("B1", "width"), ("B2", "height"), ("B3", "hole"), ("B4", "corner"), ("B5", "tilt"), ("B7", "spacing")]:
    sh.set(a, "0"); sh.setAlias(a, al)
for a, v in cells: sh.set(a, v)
# Variable set (FreeCAD 1.0+)
vs = doc.addObject("App::VarSet", "Dims")
vs.addProperty("App::PropertyLength", "Thickness", "Base"); vs.Thickness = 3
vs.addProperty("App::PropertyFloat", "Ratio", "Base"); vs.Ratio = 0.5
# An object outside the sketch world
box = doc.addObject("Part::Box", "Box"); box.Length = 42
doc.recompute()

sk = doc.addObject("Sketcher::SketchObject", "Plate")
sk.Label = "Plate"
def L(a, b): return sk.addGeometry(Part.LineSegment(V(*a, 0), V(*b, 0)), False)
w, h = 60, 25
l0 = L((0, 0), (w, 0)); l1 = L((w, 0), (w, h)); l2 = L((w, h), (0, h)); l3 = L((0, h), (0, 0))
C = lambda *a: sk.addConstraint(Sketcher.Constraint(*a))
C("Coincident", l0, 2, l1, 1); C("Coincident", l1, 2, l2, 1); C("Coincident", l2, 2, l3, 1); C("Coincident", l3, 2, l0, 1)
C("Horizontal", l0); C("Horizontal", l2); C("Vertical", l1); C("Vertical", l3)
C("Coincident", l0, 1, -1, 1)
cw = C("DistanceX", l0, 1, l0, 2, w); sk.renameConstraint(cw, "W")
ch = C("DistanceY", l1, 1, l1, 2, h); sk.renameConstraint(ch, "H")
sk.setExpression(f"Constraints[{cw}]", "Params.width")
sk.setExpression(f"Constraints[{ch}]", "<<Params>>.height")
# hole: centre placed by spacing and B6, radius from a named cell
c0 = sk.addGeometry(Part.Circle(V(15, 12.5, 0), V(0, 0, 1), 7.5), False)
cr = C("Radius", c0, 7.5); sk.setExpression(f"Constraints[{cr}]", "Params.hole")
cx = C("DistanceX", -1, 1, c0, 3, 15); sk.setExpression(f"Constraints[{cx}]", "Params.spacing * 3")
cy = C("DistanceY", -1, 1, c0, 3, 12.5); sk.setExpression(f"Constraints[{cy}]", "Params.B6 * 2.5")
# a tilted slot-ish line: angle from the sheet, length from the VarSet and the box
t0 = sk.addGeometry(Part.LineSegment(V(35, 5, 0), V(50, 12, 0)), False)
C("Coincident", t0, 1, -1, 1) if False else None
ct = C("Angle", t0, 0.5); sk.setExpression(f"Constraints[{ct}]", "Params.tilt")
cl = C("Distance", t0, 15); sk.setExpression(f"Constraints[{cl}]", "Dims.Thickness * 5 + Params.corner * 1 mm")
cpx = C("DistanceX", -1, 1, t0, 1, 35); sk.setExpression(f"Constraints[{cpx}]", "Box.Length - 7 mm")
cpy = C("DistanceY", -1, 1, t0, 1, 5); sk.setExpression(f"Constraints[{cpy}]", "Params.B9 * Dims.Ratio + 3 mm")
# a hidden constraint (virtual space) and a switched-off one
hv = C("DistanceX", c0, 3, t0, 1, 20)          # duplicates cx/cpx: switched off (would conflict)
sk.setActive(hv, False)
sk.setVirtualSpace(cr, True)                   # the hole radius: hidden
doc.recompute()
r = sk.solve()
print("solve", r, "dof", sk.solve())
doc.saveAs(out)

def dump(s):
    g = []
    for x in s.Geometry:
        n = type(x).__name__
        if n == "LineSegment": g.append({"t": "line", "p1": [x.StartPoint.x, x.StartPoint.y], "p2": [x.EndPoint.x, x.EndPoint.y]})
        elif n == "Circle": g.append({"t": "circle", "c": [x.Center.x, x.Center.y], "r": x.Radius})
    return g
res = {"before": dump(sk)}
# change the sheet, as a user would: FreeCAD's own recompute is the reference
sh.set("B1", "=80 mm"); sh.set("B2", "=30 mm"); vs.Thickness = 4
for i in range(3): doc.recompute(); sk.touch()
sk.solve(); doc.recompute()
res["after"] = dump(sk)
res["after_values"] = {c.Name: c.Value for c in sk.Constraints if c.Name}
json.dump(res, open(out.replace(".FCStd", "_ref.json"), "w"), indent=1)
print("saved", out)
