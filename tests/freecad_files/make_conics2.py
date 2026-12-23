# Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
# SPDX-FileCopyrightText: 2026 rredford
import FreeCAD as App, Part, Sketcher, math
V = App.Vector
doc = App.newDocument("conics2")
sk = doc.addObject("Sketcher::SketchObject", "Sketch")
# arc of hyperbola: centre (10,5), major point (25,5) -> a=15 along x, minor point gives b=8
h = Part.ArcOfHyperbola(Part.Hyperbola(V(25, 5, 0), V(10, 13, 0), V(10, 5, 0)), -0.8, 1.1)
ih = sk.addGeometry(h, False)
sk.exposeInternalGeometry(ih)
# arc of parabola: focus (0,-20), vertex (0,-30)
p = Part.ArcOfParabola(Part.Parabola(V(0, -20, 0), V(0, -30, 0), V(0, 0, 1)), -15, 12)
ip = sk.addGeometry(p, False)
sk.exposeInternalGeometry(ip)
# a line ending on each curve, a point on each
l = sk.addGeometry(Part.LineSegment(V(-30, 30, 0), V(-10, 20, 0)), False)
sk.addConstraint(Sketcher.Constraint("PointOnObject", l, 2, ih))
sk.addConstraint(Sketcher.Constraint("PointOnObject", l, 1, ip))
sk.addConstraint(Sketcher.Constraint("Coincident", ih, 3, -1, 1))   # hyperbola centre at origin
doc.recompute()
sk.solve()
doc.recompute()
doc.saveAs("/tmp/conics2.FCStd")
out = []
for i, g in enumerate(sk.Geometry):
    t = type(g).__name__
    if t == "ArcOfHyperbola":
        out.append((i, t, g.Center.x, g.Center.y, g.MajorRadius, g.MinorRadius, g.AngleXU, g.FirstParameter, g.LastParameter, g.StartPoint.x, g.StartPoint.y))
    elif t == "ArcOfParabola":
        out.append((i, t, g.Center.x, g.Center.y, g.Focal, g.AngleXU, g.FirstParameter, g.LastParameter, g.StartPoint.x, g.StartPoint.y))
    elif t == "LineSegment":
        out.append((i, t, g.StartPoint.x, g.StartPoint.y, g.EndPoint.x, g.EndPoint.y))
    elif t == "Point":
        out.append((i, t, g.X, g.Y))
for o in out: print(o)
print("dof", sk.solve(), len(sk.Constraints))
