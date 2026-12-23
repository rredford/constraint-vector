# Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
# SPDX-FileCopyrightText: 2026 rredford
# FreeCAD 1.1.2's B-spline operations (the ones its Sketcher B-spline tools call), recorded for
# test_curves:  freecadcmd make_bspline_ops_ref.py  ->  /tmp/bspline_ops_ref.json
import FreeCAD as App, Part, Sketcher, json, math
V = App.Vector

def bs(poles, mults, knots, degree, periodic=False, weights=None):
    b = Part.BSplineCurve()
    b.buildFromPolesMultsKnots([V(x, y, 0) for x, y in poles], mults, knots, periodic, degree, weights)
    return b

def dump(b):
    return {"degree": b.Degree, "periodic": b.isPeriodic(), "poles": [[p.x, p.y] for p in b.getPoles()],
            "weights": list(b.getWeights()), "knots": list(b.getKnots()), "mults": list(b.getMultiplicities())}

def src(b): return dump(b)

out = []
open1 = lambda: bs([(0, 0), (10, 12), (20, -4), (32, 9), (40, 0), (47, 6), (55, 2)], [4, 1, 2, 4], [0, 1.3, 2, 3.5], 3)
per1 = lambda: bs([(0, 0), (10, 10), (20, 0), (15, -8), (4, -9)], [1] * 6, [0, 1, 2.5, 3, 4, 5], 3, True)
arc = Part.ArcOfCircle(Part.Circle(V(0, 0, 0), V(0, 0, 1), 10), 0.2, 3.9)
rat1 = lambda: arc.toNurbs(arc.FirstParameter, arc.LastParameter)

for name, mk in (("open", open1), ("periodic", per1), ("rational", rat1)):
    b = mk(); s = dump(b); b.increaseDegree(b.Degree + 1)
    out.append({"op": "increaseDegree", "name": name, "src": s, "res": dump(b)})
    b = mk(); s = dump(b); u = b.FirstParameter + 0.37 * (b.LastParameter - b.FirstParameter); b.insertKnot(u, 1)
    out.append({"op": "insertKnot", "name": name, "u": u, "src": s, "res": dump(b)})
    b = mk(); s = dump(b); i = 2; b.increaseMultiplicity(i, b.getMultiplicity(i) + 1)   # OCC: 1-based
    out.append({"op": "increaseMultiplicity", "name": name, "index": i - 1, "src": s, "res": dump(b)})

# lowering a multiplicity that was raised: exact
b = open1(); b.increaseMultiplicity(2, 2); s = dump(b); b.removeKnot(2, 1, 1e6)
out.append({"op": "decreaseMultiplicity", "name": "removable", "index": 1, "src": s, "res": dump(b)})
# lowering the degree: an approximation (compare the distance only)
docd = App.newDocument("d"); skd = docd.addObject("Sketcher::SketchObject", "S")
b = open1(); s = dump(b); skd.addGeometry(b); skd.decreaseBSplineDegree(0, 1)
out.append({"op": "decreaseDegree", "name": "open", "src": s, "res": dump([g for g in skd.Geometry if g.TypeId == "Part::GeomBSplineCurve"][-1])})

# join (SketchObject::join): a line and an arc, C0; two cubics with a tangency, C1
doc = App.newDocument("j")
sk = doc.addObject("Sketcher::SketchObject", "S")
sk.addGeometry(Part.LineSegment(V(0, 0, 0), V(10, 0, 0)))
sk.addGeometry(Part.ArcOfCircle(Part.Circle(V(10, 5, 0), V(0, 0, 1), 5), -math.pi / 2, 0.8))
sk.join(0, 2, 1, 1, 0)
out.append({"op": "join", "name": "line+arc", "res": dump([g for g in sk.Geometry if g.TypeId == "Part::GeomBSplineCurve"][-1])})
sk2 = doc.addObject("Sketcher::SketchObject", "S2")
c1 = bs([(0, 0), (5, 6), (10, 6), (15, 0)], [4, 4], [0, 1], 3)
c2 = bs([(15, 0), (20, -6), (26, -2), (30, 3)], [4, 4], [0, 2], 3)
sk2.addGeometry(c1); sk2.addGeometry(c2)
sk2.join(0, 2, 1, 1, 1)
out.append({"op": "join", "name": "cubics C1", "a": dump(c1), "b": dump(c2), "res": dump([g for g in sk2.Geometry if g.TypeId == "Part::GeomBSplineCurve"][-1])})
json.dump(out, open("/tmp/bspline_ops_ref.json", "w"), indent=0)
print("done", len(out))
