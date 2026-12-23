# Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
# SPDX-FileCopyrightText: 2026 rredford
# FreeCAD 26.3's circular distances (circle-circle outside and inside, circle-line outside and
# crossing, point-circle) and arc length. Writes tests/circdist.FCStd (solved with the first
# values) and tests/circdist.json (every geometry after changing the values, solved by FreeCAD)
# for test_fcparams.   freecadcmd tests/freecad_files/make_circdist.py
import FreeCAD as App, Part, Sketcher, os, json, math
V = App.Vector
here = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
doc = App.newDocument('circdist'); sk = doc.addObject('Sketcher::SketchObject', 'Sketch')
C = lambda x, y, r: Part.Circle(V(x, y, 0), V(0, 0, 1), r)
g = [sk.addGeometry(e) for e in [
    C(0, 0, 10),                                   # 0 A
    C(18, 1, 5),                                   # 1 B, outside A
    C(4, 0.5, 3),                                  # 2 C, inside A
    Part.LineSegment(V(20, -20, 0), V(60, -20, 0)),  # 3 line
    C(30, -9, 4),                                  # 4 D, above the line
    C(50, -16, 8),                                 # 5 E, crossing the line
    C(70, 0, 5),                                   # 6 F
    Part.Point(V(70, 6.5, 0)),                     # 7 P, outside F
    Part.ArcOfCircle(C(100, 0, 10), 0, 1.2),       # 8 arc
]]
K = Sketcher.Constraint
for c in [K('Coincident', 0, 3, -1, 1), K('Radius', 0, 10),
          K('Radius', 1, 5), K('DistanceY', -1, 1, 1, 3, 0.0),
          K('Radius', 2, 3), K('DistanceY', -1, 1, 2, 3, 0.0),
          K('DistanceX', -1, 1, 3, 1, 20), K('DistanceY', -1, 1, 3, 1, -20), K('Horizontal', 3), K('Distance', 3, 40),
          K('Radius', 4, 4), K('DistanceX', -1, 1, 4, 3, 30),
          K('Radius', 5, 8), K('DistanceX', -1, 1, 5, 3, 50),
          K('DistanceX', -1, 1, 6, 3, 70), K('DistanceY', -1, 1, 6, 3, 0), K('Radius', 6, 5),
          K('DistanceX', -1, 1, 7, 1, 70),
          K('DistanceX', -1, 1, 8, 3, 100), K('DistanceY', -1, 1, 8, 3, 0),
          K('DistanceX', -1, 1, 8, 1, 110), K('DistanceY', -1, 1, 8, 1, 0)]:
    sk.addConstraint(c)
dims = {}
dims['cc_out'] = sk.addConstraint(K('Distance', 0, 1, 3.0))     # circle to circle, outside
dims['cc_in'] = sk.addConstraint(K('Distance', 0, 2, 1.5))      # circle to circle, C inside A
dims['cl_out'] = sk.addConstraint(K('Distance', 4, 3, 7.0))     # circle to line, outside
dims['cl_in'] = sk.addConstraint(K('Distance', 5, 3, 4.0))      # circle to line, crossing
dims['pc'] = sk.addConstraint(K('Distance', 7, 1, 6, 1.0))      # point to circle
dims['arc'] = sk.addConstraint(K('Distance', 8, 12.0))          # arc length
doc.recompute()
print('first solve', sk.solve(), 'dof', sk.solve() == 0 and len(sk.Geometry))
for name, i in dims.items():
    print('ORIENT', name, sk.Constraints[i].Type)
doc.saveAs(os.path.join(here, 'circdist.FCStd'))

new = {'cc_out': 6.0, 'cc_in': 3.0, 'cl_out': 2.5, 'cl_in': 6.0, 'pc': 4.0, 'arc': 20.0}
for name, v in new.items():
    sk.setDatum(dims[name], App.Units.Quantity(v, App.Units.Length))
doc.recompute()
assert sk.solve() == 0
geo = []
for e in sk.Geometry:
    if e.TypeId == 'Part::GeomPoint': geo.append({'p': [e.X, e.Y]})
    elif e.TypeId == 'Part::GeomLineSegment': geo.append({'p1': [e.StartPoint.x, e.StartPoint.y], 'p2': [e.EndPoint.x, e.EndPoint.y]})
    else:
        d = {'c': [e.Center.x, e.Center.y], 'r': e.Radius}
        if e.TypeId == 'Part::GeomArcOfCircle': d['a'] = [e.FirstParameter, e.LastParameter]
        geo.append(d)
json.dump({'values': new, 'index': dims, 'geometry': geo}, open(os.path.join(here, 'circdist.json'), 'w'), indent=1)
print('wrote circdist')
