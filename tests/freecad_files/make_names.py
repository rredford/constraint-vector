# Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
# SPDX-FileCopyrightText: 2026 rredford
import FreeCAD as App, Part, Sketcher
V = App.Vector
doc = App.newDocument("names")
sk = doc.addObject("Sketcher::SketchObject", "Sketch")
for i in range(3):
    sk.addGeometry(Part.LineSegment(V(0, i * 10, 0), V(10, i * 10, 0)), False)
sk.addConstraint(Sketcher.Constraint("DistanceX", 0, 1, 0, 2, 10)); sk.renameConstraint(0, "e")
sk.addConstraint(Sketcher.Constraint("DistanceX", 1, 1, 1, 2, 10)); sk.renameConstraint(1, "m")
sk.addConstraint(Sketcher.Constraint("DistanceX", 2, 1, 2, 2, 10))
sk.setExpression("Constraints[1]", "Constraints[0] * 2")
sk.setExpression("Constraints[2]", "e * 3 + Constraints[1]")
doc.recompute()
doc.saveAs("/tmp/names.FCStd")
print("vals", [c.Value for c in sk.Constraints])
