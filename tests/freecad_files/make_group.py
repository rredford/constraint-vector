# Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
# SPDX-FileCopyrightText: 2026 rredford
# FreeCAD 26.3's Group constraint (a rigid group following its handle line). Writes
# tests/group.FCStd (members grouped, handle free) and tests/group.json (every geometry after
# FreeCAD solved the handle's constraints) for test_fcparams.
#   freecadcmd tests/freecad_files/make_group.py
import FreeCAD as App, Part, Sketcher, os, json, math
V = App.Vector
here = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
doc = App.newDocument('group'); sk = doc.addObject('Sketcher::SketchObject', 'Sketch')
circle = sk.addGeometry(Part.Circle(V(5, 5, 0), V(0, 0, 1), 2))
line = sk.addGeometry(Part.LineSegment(V(2, 1, 0), V(8, 3, 0)))
arc = sk.addGeometry(Part.ArcOfCircle(Part.Circle(V(4, 9, 0), V(0, 0, 1), 1.5), 0.3, 2.5))
point = sk.addGeometry(Part.Point(V(7, 8, 0)))
handle = sk.addGeometry(Part.LineSegment(V(0, 0, 0), V(0, 11, 0)), True)   # as the GUI's frame: left side, up
sk.addConstraint(Sketcher.Constraint('Group', [handle, 0, circle, 0, line, 0, arc, 0, point, 0]))
sk.addConstraint(Sketcher.Constraint('Radius', circle, 4.0))   # on a member: left out by the solver
doc.recompute()
doc.saveAs(os.path.join(here, 'group.FCStd'))
# place the handle: start at (20, 10), 16.5 long, at 60 degrees
K = Sketcher.Constraint
sk.addConstraint(K('DistanceX', -1, 1, handle, 1, 20))
sk.addConstraint(K('DistanceY', -1, 1, handle, 1, 10))
sk.addConstraint(K('Distance', handle, 16.5))
sk.addConstraint(K('Angle', handle, math.radians(60)))
doc.recompute()
print('solve', sk.solve())
geo = []
for e in sk.Geometry:
    if e.TypeId == 'Part::GeomPoint': geo.append({'p': [e.X, e.Y]})
    elif e.TypeId == 'Part::GeomLineSegment': geo.append({'p1': [e.StartPoint.x, e.StartPoint.y], 'p2': [e.EndPoint.x, e.EndPoint.y]})
    else:
        d = {'c': [e.Center.x, e.Center.y], 'r': e.Radius}
        if e.TypeId == 'Part::GeomArcOfCircle': d['s'] = [e.StartPoint.x, e.StartPoint.y]; d['e'] = [e.EndPoint.x, e.EndPoint.y]
        geo.append(d)
json.dump({'geometry': geo}, open(os.path.join(here, 'group.json'), 'w'), indent=1)
for i, g in enumerate(geo): print(i, g)
