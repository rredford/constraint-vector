# Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
# SPDX-FileCopyrightText: 2026 rredford
import FreeCAD as App, Part, json
V = App.Vector
cases = [("open2", [(0,0),(10,8)], False), ("open3", [(0,0),(10,8),(22,5)], False), ("open4", [(0,0),(10,8),(22,5),(30,14)], False),
         ("open5", [(0,0),(10,8),(22,5),(30,14),(42,2)], False), ("uneven", [(0,0),(1,1),(20,3),(21,9),(40,0)], False),
         ("open8", [(0,0),(5,9),(12,11),(20,4),(28,-3),(36,0),(41,8),(50,10)], False),
         ("per3", [(0,0),(10,8),(22,5)], True), ("per4", [(0,0),(10,8),(22,5),(30,14)], True),
         ("per5", [(0,0),(10,8),(22,5),(30,14),(12,20)], True), ("per7", [(0,0),(10,8),(22,5),(30,14),(25,25),(12,20),(-5,9)], True)]
out = []
for name, pts, per in cases:
    c = Part.BSplineCurve(); c.interpolate([V(x,y,0) for x,y in pts], PeriodicFlag=per); c.increaseDegree(3)
    out.append({"name": name, "points": pts, "periodic": per, "degree": c.Degree, "poles": [[p.x,p.y] for p in c.getPoles()],
                "knots": c.getKnots(), "mults": c.getMultiplicities(), "isPeriodic": c.isPeriodic()})
json.dump(out, open("/tmp/interp_ref.json","w"), indent=1)
print("ok")
