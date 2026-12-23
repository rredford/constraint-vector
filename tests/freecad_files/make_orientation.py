# Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
# SPDX-FileCopyrightText: 2026 rredford
# FreeCAD 26.3's constraint Orientation (which side a point / circle is kept on): writes
# tests/orientation.FCStd for test_fcparams.  freecadcmd tests/freecad_files/make_orientation.py
import FreeCAD as App, Part, Sketcher, os
V = App.Vector
out = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'orientation.FCStd')
doc = App.newDocument('orientation'); sk = doc.addObject('Sketcher::SketchObject', 'Sketch')
sk.addGeometry(Part.LineSegment(V(0, 0, 0), V(20, 0, 0)))                       # 0: line to the right
sk.addGeometry(Part.Circle(V(5, 3, 0), V(0, 0, 1), 2))                          # 1: above it
sk.addGeometry(Part.Circle(V(15, -4, 0), V(0, 0, 1), 3))                        # 2: below it
sk.addGeometry(Part.Point(V(8, 6, 0)))                                          # 3: above
sk.addGeometry(Part.Point(V(12, -5, 0)))                                        # 4: below
sk.addGeometry(Part.ArcOfCircle(Part.Circle(V(-6, 8, 0), V(0, 0, 1), 3), 0, 2))   # 5: arc, left of line 6
sk.addGeometry(Part.LineSegment(V(0, 20, 0), V(0, 5, 0)))                       # 6: line going down
sk.addConstraint(Sketcher.Constraint('Tangent', 0, 1))
sk.addConstraint(Sketcher.Constraint('Tangent', 2, 0))
sk.addConstraint(Sketcher.Constraint('Distance', 3, 1, 0, 6))
sk.addConstraint(Sketcher.Constraint('Distance', 4, 1, 0, 5))
sk.addConstraint(Sketcher.Constraint('Tangent', 6, 5))
doc.recompute()
for i, c in enumerate(sk.Constraints): print('ORIENT', i, c.Type, c.First, c.Second)
doc.saveAs(out)
