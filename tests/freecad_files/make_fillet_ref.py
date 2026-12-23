# Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
# SPDX-FileCopyrightText: 2026 rredford
# FreeCAD 26.3's Fillet / Chamfer tool (Sketcher DrawSketchHandlerFillet + SketchObject::fillet),
# recorded for tests/test_curves: freecadcmd tests/freecad_files/make_fillet_ref.py > tests/fillet_ref.json
# The radius is the one FreeCAD's tool passes: at a corner point min(length) * 0.2 * sin(angle / 2);
# two lines picked as edges Part::suggestFilletRadius (ported below); other curves 0 (guessed inside).
import FreeCAD as App, Part, Sketcher, json, math, sys
V = App.Vector

def suggest(l1, l2, r1, r2):   # Part::suggestFilletRadius
    def inter(o1, d1, o2, d2):
        det = d1.x * d2.y - d1.y * d2.x
        if abs(det) < 1e-10: return None
        c1 = d1.y * o1.x - d1.x * o1.y; c2 = d2.y * o2.x - d2.x * o2.y
        return V((d1.x * c2 - d2.x * c1) / det, (d1.y * c2 - d2.y * c1) / det, 0)
    def proj(p, d):   # Base::Vector3d::ProjectToLine
        return d * (p.dot(d) / d.dot(d)) - p
    corner = inter(l1.StartPoint, l1.EndPoint - l1.StartPoint, l2.StartPoint, l2.EndPoint - l2.StartPoint)
    d1 = l1.EndPoint - l1.StartPoint; d2 = l2.EndPoint - l2.StartPoint
    if d1.dot(r1 - corner) < 0: d1 = -d1
    if d2.dot(r2 - corner) < 0: d2 = -d2
    b = (V(d1).normalize() + V(d2).normalize()).normalize()
    p1 = proj(r1 - corner, d1) + r1; p2 = proj(r2 - corner, d2) + r2
    n1 = V(d1.y, -d1.x, 0); n2 = V(d2.y, -d2.x, 0)
    c1 = inter(p1, n1, corner, b); c2 = inter(p2, n2, corner, b)
    ra = (p1 - c1).Length if c1 else -1; rb = (p1 - c2).Length if c2 else -1
    return min(ra, rb)

def vertexRadius(sk, g, pos):
    l = sk.Geometry[g]
    # the other line at that corner
    for i, o in enumerate(sk.Geometry):
        if i == g or o.TypeId != 'Part::GeomLineSegment': continue
        for opos, op in ((1, o.StartPoint), (2, o.EndPoint)):
            if (op - (l.StartPoint if pos == 1 else l.EndPoint)).Length < 1e-9:
                d1 = l.EndPoint - l.StartPoint; d2 = o.EndPoint - o.StartPoint
                if pos == 2: d1 = -d1
                if opos == 2: d2 = -d2
                return min(d1.Length, d2.Length) * 0.2 * math.sin(d1.getAngle(d2) / 2)
    return -1

def dump(sk):
    geo = []
    for g in sk.Geometry:
        e = {'t': g.TypeId.split('::')[1], 'c': bool(sk.getConstruction(len(geo)))}
        if hasattr(g, 'StartPoint') and g.TypeId != 'Part::GeomPoint':
            e['s'] = [g.StartPoint.x, g.StartPoint.y]; e['e'] = [g.EndPoint.x, g.EndPoint.y]
        if hasattr(g, 'Center'): e['m'] = [g.Center.x, g.Center.y]
        if hasattr(g, 'Radius'): e['r'] = g.Radius
        geo.append(e)
    cons = [[c.Type, c.First, c.FirstPos, c.Second, c.SecondPos] for c in sk.Constraints]
    return {'geo': geo, 'cons': cons}

def lcorner(sk):   # an L: bottom line to the right, then up; joined, H, V, lengths
    sk.addGeometry(Part.LineSegment(V(0, 0, 0), V(20, 0, 0)))
    sk.addGeometry(Part.LineSegment(V(20, 0, 0), V(20, 10, 0)))
    sk.addConstraint(Sketcher.Constraint('Coincident', 0, 2, 1, 1))
    sk.addConstraint(Sketcher.Constraint('Horizontal', 0))
    sk.addConstraint(Sketcher.Constraint('Vertical', 1))
    sk.addConstraint(Sketcher.Constraint('Distance', 0, 20))
    sk.addConstraint(Sketcher.Constraint('Distance', 1, 10))
    sk.addConstraint(Sketcher.Constraint('DistanceX', 0, 2, 20))   # on the corner

def slanted(sk):   # an open V at 60 degrees, joined at (5, 5)
    sk.addGeometry(Part.LineSegment(V(-10, 5, 0), V(5, 5, 0)))
    sk.addGeometry(Part.LineSegment(V(5 + 12 * math.cos(math.radians(120)), 5 + 12 * math.sin(math.radians(120)), 0), V(5, 5, 0)))
    sk.addConstraint(Sketcher.Constraint('Coincident', 0, 2, 1, 2))

def linearc(sk):   # a line ending on an arc's end, at a right angle
    sk.addGeometry(Part.LineSegment(V(-15, 0, 0), V(0, 0, 0)))
    sk.addGeometry(Part.ArcOfCircle(Part.Circle(V(10, 0, 0), V(0, 0, 1), 10), math.pi / 2, math.pi))
    sk.addConstraint(Sketcher.Constraint('Coincident', 0, 2, 1, 2))

def arcarc(sk):   # two arcs meeting at (0, 0)
    sk.addGeometry(Part.ArcOfCircle(Part.Circle(V(-10, 0, 0), V(0, 0, 1), 10), -math.pi / 2, 0))
    sk.addGeometry(Part.ArcOfCircle(Part.Circle(V(0, 8, 0), V(0, 0, 1), 8), math.pi, 1.5 * math.pi))
    sk.addConstraint(Sketcher.Constraint('Coincident', 0, 2, 1, 2))

def linespline(sk):   # a line ending where a cubic B-spline starts
    sk.addGeometry(Part.LineSegment(V(-15, 0, 0), V(0, 0, 0)))
    b = Part.BSplineCurve(); b.buildFromPolesMultsKnots([V(0, 0, 0), V(4, 8, 0), V(10, 10, 0), V(16, 6, 0)], [4, 4], [0, 1], False, 3)
    sk.addGeometry(b)
    sk.addConstraint(Sketcher.Constraint('Coincident', 0, 2, 1, 1))

def crossing(sk):   # two lines that cross but don't touch at an end (26.3 refuses)
    sk.addGeometry(Part.LineSegment(V(0, 0, 0), V(20, 0, 0)))
    sk.addGeometry(Part.LineSegment(V(10, -5, 0), V(10, 10, 0)))

cases = []
def run(name, build, how, preserve, chamfer, refs=None):
    doc = App.newDocument('f'); sk = doc.addObject('Sketcher::SketchObject', 'S'); build(sk); doc.recompute()
    try:
        if how[0] == 'vertex':
            r = vertexRadius(sk, how[1], how[2])
            res = sk.fillet(how[1], how[2], r, True, preserve, chamfer) if r >= 0 else -1
        else:
            g1, g2 = how[1], how[2]; a, b = V(*refs[0], 0), V(*refs[1], 0)
            G1, G2 = sk.Geometry[g1], sk.Geometry[g2]
            r = suggest(G1, G2, a, b) if G1.TypeId == G2.TypeId == 'Part::GeomLineSegment' else 0
            res = sk.fillet(g1, g2, a, b, r, True, preserve, chamfer)
    except Exception as e:
        res = 'error: %s' % e; r = None
    doc.recompute(); sk.solve()
    out = {'name': name, 'how': how, 'refs': refs, 'preserve': preserve, 'chamfer': chamfer, 'radius': r, 'result': res if not isinstance(res, int) else (0 if res is None else res)}
    out.update(dump(sk)); out['dof'] = sk.solve() == 0 and len(sk.getGeometryWithDependentParameters()) or 0
    cases.append(out); App.closeDocument(doc.Name)

for p in (True, False):
    for ch in (False, True):
        run('L vertex', lcorner, ('vertex', 0, 2), p, ch)
        run('L edges', lcorner, ('edges', 0, 1), p, ch, [[12, 0], [20, 7]])
        run('V vertex', slanted, ('vertex', 0, 2), p, ch)
        run('line-arc edges', linearc, ('edges', 0, 1), p, ch, [[-6, 0], [2.92893219, 7.07106781]])
for p in (True, False):
    run('arc-arc edges', arcarc, ('edges', 0, 1), p, False, [[-3, -7.14142843], [-5.65685425, 2.34314575]])
    run('line-spline edges', linespline, ('edges', 0, 1), p, False, [[-6, 0], [2.784, 3.936]])
run('crossing edges', crossing, ('edges', 0, 1), True, False, [[15, 0], [10, 6]])
run('line-arc vertex', linearc, ('vertex', 0, 2), True, False)
print(json.dumps(cases, indent=1))
