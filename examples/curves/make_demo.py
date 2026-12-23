#!/usr/bin/env python3
# Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
# SPDX-FileCopyrightText: 2026 rredford
"""Writes curves_demo.cov: an ellipse (with FreeCAD-style axis/foci helpers), an arc of ellipse
joined tangentially to a line, a cubic B-spline and a text, partly constrained."""
import json, math, sys
geo, cons = [], []
def add(g, **kw):
    g.update(id=len(geo) + 1, group=1, construction=kw.get("construction", False)); geo.append(g); return g["id"]
def con(t, refs, **kw):
    c = {"id": len(cons) + 1, "type": t, "refs": [{"geo": g, "pos": p} for g, p in refs]}; c.update(kw); cons.append(c)
def ellipse(cx, cy, a, b, rot, arc=None):
    g = {"type": "ellipse" if arc is None else "arcOfEllipse", "center": [cx, cy], "majorRadius": a, "minorRadius": b, "angle": rot}
    if arc: g["startAngle"], g["endAngle"] = arc
    e = add(g)
    M = (a * math.cos(rot), a * math.sin(rot)); N = (-b * math.sin(rot), b * math.cos(rot))
    c = math.sqrt(a * a - b * b); F = (c * math.cos(rot), c * math.sin(rot))
    mj = add({"type": "line", "p1": [cx + M[0], cy + M[1]], "p2": [cx - M[0], cy - M[1]]}, construction=True)
    mn = add({"type": "line", "p1": [cx + N[0], cy + N[1]], "p2": [cx - N[0], cy - N[1]]}, construction=True)
    f1 = add({"type": "point", "p": [cx + F[0], cy + F[1]]}, construction=True)
    f2 = add({"type": "point", "p": [cx - F[0], cy - F[1]]}, construction=True)
    for h, pos, k in [(mj, "edge", "ellipseMajor"), (mn, "edge", "ellipseMinor"), (f1, "start", "ellipseFocus1"), (f2, "start", "ellipseFocus2")]:
        con("internalAlignment", [(h, pos), (e, "edge")], alignment=k)
    return e, mj, mn
e, mj, mn = ellipse(0, 0, 30, 15, 0.35)
con("lock", [(e, "center")], value=0, value2=0)
con("distance", [(mj, "edge")], value=60, driving=True, name="major")
con("distance", [(mn, "edge")], value=30, driving=True, name="minor")
a, _, _ = ellipse(80, 10, 20, 10, 0.0, (0.3, 2.6))
ln = add({"type": "line", "p1": [120, -20], "p2": [80 + 20 * math.cos(0.3), 10 + 10 * math.sin(0.3)]})
con("tangent", [(ln, "end"), (a, "start")])
bs = add({"type": "bspline", "degree": 3, "periodic": False,
          "poles": [[-40, -50], [-25, -20], [0, -60], [25, -25], [45, -55], [70, -30]]})
con("coincident", [(bs, "start"), (e, "center")]) if False else None
txt = add({"type": "text", "p": [-40, 45], "text": "Constraint Vector", "height": 8, "angle": 0.0, "font": "DejaVu Sans", "bold": True})
con("lock", [(txt, "start")], value=-40, value2=45)
json.dump({"format": "constraint-vector", "version": 1, "units": "mm", "parameters": [], "groups": [{"id": 1, "name": "curves"}],
           "activeGroup": 1, "geometry": geo, "constraints": cons, "exportSettings": {}, "view": {"center": [15, -5], "zoom": 5}},
          open(sys.argv[1], "w"), indent=1)
print(len(geo), "elements,", len(cons), "constraints")
