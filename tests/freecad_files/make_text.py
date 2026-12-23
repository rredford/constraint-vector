# Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
# SPDX-FileCopyrightText: 2026 rredford
# FreeCAD 26.3 sketch text (a handle line + a Text constraint + glyph geometry), for test_fcparams:
#   freecadcmd tests/freecad_files/make_text.py   -> tests/text.FCStd
import FreeCAD as App, Part, Sketcher, os
V = App.Vector
out = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'text.FCStd')
font = '/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf'
doc = App.newDocument('text'); sk = doc.addObject('Sketcher::SketchObject', 'Sketch')
def text(p1, p2, words, height):
    h = sk.addGeometry(Part.LineSegment(V(*p1, 0), V(*p2, 0)), True)
    sk.addConstraint(Sketcher.Constraint('Text', [h, 0], words, font, height))
    sk.setTextAndFont(len(sk.Constraints) - 1, words, font, height, False)
    return h
h1 = text((10, 5), (10, 15), 'Hi', True)        # height mode: the handle goes up, 10 mm tall
h2 = text((0, -20), (40, -20), 'Ag', False)     # width mode: along the bottom, 40 mm wide
h3 = text((30, 30), (25, 38.660254), 'R2', True)   # height, turned 30 degrees
doc.recompute()
for i, c in enumerate(sk.Constraints):
    print('TEXT', i, c.Type, c.Text if hasattr(c, 'Text') else '', len(sk.Geometry))
gs = sk.Geometry
print('TEXTGEO', len(gs), [g.TypeId.split('::')[1] for g in gs][:12])
for h in (h1, h2, h3):
    print('HANDLE', h, gs[h].StartPoint, gs[h].EndPoint, sk.getConstruction(h))
doc.saveAs(out)
