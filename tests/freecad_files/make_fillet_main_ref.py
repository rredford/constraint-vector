# Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
# SPDX-FileCopyrightText: 2026 rredford
# FreeCAD main's fillet after 63c1d79e2c (#34581): curves sharing a point through a chain of
# coincidences and endpoint-to-endpoint tangencies can be filleted. Recorded with a FreeCAD build that
# has that commit (26.3 refuses these): FreeCADCmd tests/freecad_files/make_fillet_main_ref.py > tests/fillet_main_ref.json
import os, sys
here = os.path.dirname(os.path.abspath(__file__)) if '__file__' in globals() else 'tests/freecad_files'
src = open(os.path.join(here, 'make_fillet_ref.py')).read()
exec(src[:src.index('for p in (True, False):')])   # helpers: suggest, dump, run, cases

def tangentchain(sk):   # FreeCAD's testFilletTangentCoincidence: 0 -(end tangent)- 1, 1 -(coincident)- 2
    sk.addGeometry(Part.LineSegment(V(0, 10, 0), V(10, 10, 0)))
    sk.addGeometry(Part.LineSegment(V(10, 10, 0), V(20, 10, 0)))
    sk.addGeometry(Part.LineSegment(V(10, 10, 0), V(10, 20, 0)))
    sk.addConstraint(Sketcher.Constraint('Tangent', 0, 2, 1, 1))
    sk.addConstraint(Sketcher.Constraint('Coincident', 1, 1, 2, 1))

def coincidentchain(sk):   # 0 and 2 only meet through the construction line 1
    sk.addGeometry(Part.LineSegment(V(0, 0, 0), V(20, 0, 0)))
    sk.addGeometry(Part.LineSegment(V(20, 0, 0), V(25, -5, 0)), True)
    sk.addGeometry(Part.LineSegment(V(20, 0, 0), V(20, 10, 0)))
    sk.addConstraint(Sketcher.Constraint('Coincident', 0, 2, 1, 1))
    sk.addConstraint(Sketcher.Constraint('Coincident', 1, 1, 2, 1))

def tangentarc(sk):   # a split arc (two arcs, end-to-end tangent) and a line from the joint: arc 0 + line 2
    c = Part.Circle(V(0, 0, 0), V(0, 0, 1), 10)
    sk.addGeometry(Part.ArcOfCircle(c, 0, math.pi / 4))
    sk.addGeometry(Part.ArcOfCircle(c, math.pi / 4, math.pi / 2))
    j = V(10 * math.cos(math.pi / 4), 10 * math.sin(math.pi / 4), 0)
    sk.addGeometry(Part.LineSegment(j, j + V(12, 3, 0)))
    sk.addConstraint(Sketcher.Constraint('Tangent', 0, 2, 1, 1))
    sk.addConstraint(Sketcher.Constraint('Coincident', 1, 1, 2, 1))

refs = {0: [5, 10], 1: [15, 10], 2: [10, 15]}
for a, b in ((0, 2), (2, 0), (1, 2), (2, 1)):
    for p in (False, True):
        run('tangent chain %d-%d' % (a, b), tangentchain, ('edges', a, b), p, False, [refs[a], refs[b]])
for p in (False, True):
    run('coincident chain', coincidentchain, ('edges', 0, 2), p, False, [[12, 0], [20, 7]])
    run('tangent chain chamfer', tangentchain, ('edges', 0, 2), p, True, [refs[0], refs[2]])
    run('split arc and a line', tangentarc, ('edges', 0, 2), p, False, [[9.23879533, 3.82683432], [13, 8]])
sys.stdout.write(json.dumps(cases, indent=1) + '\n'); sys.stdout.flush(); os._exit(0)
