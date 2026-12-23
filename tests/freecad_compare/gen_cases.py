#!/usr/bin/env python3
# Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
# SPDX-FileCopyrightText: 2026 rredford
"""Generates the side-by-side test matrix (FreeCAD numbering throughout).
geo: line/circle/arc/point; cons: FreeCAD constraint fields; op: one operation after the constraints."""
import json, math, itertools, sys

BASE = [  # index: element
    {"t": "line", "p1": [2, 1], "p2": [12, 4]},                       # 0 L
    {"t": "circle", "c": [20, 15], "r": 4},                           # 1 C
    {"t": "arc", "c": [-10, 12], "r": 5, "a0": 0.3, "a1": 2.0},       # 2 A
    {"t": "point", "p": [5, -8]},                                     # 3 P
    {"t": "line", "p1": [-6, -3], "p2": [1, 7]},                      # 4 L2
    {"t": "circle", "c": [30, -5], "r": 3},                           # 5 C2
    {"t": "arc", "c": [15, -12], "r": 6, "a0": -0.5, "a1": 1.4},      # 6 A2
]
POINTS = [(0, 1), (0, 2), (1, 3), (2, 1), (2, 2), (2, 3), (3, 1), (4, 1), (4, 2), (5, 3), (6, 1), (6, 2), (6, 3)]
EDGES = [0, 1, 2, 4, 5, 6]
LINES, CURVES = [0, 4], [1, 2, 5, 6]
U = -2000
cases = []

def con(type, f=(U, 0), s=(U, 0), t=(U, 0), v=None):
    return {"type": type, "f": list(f), "s": list(s), "t": list(t), "v": v}

def add(name, cons=(), op=None, geo=None):
    cases.append({"name": name, "geo": geo or BASE, "cons": list(cons), "op": op or {"kind": "none"}})

# ---------- constraints on every applicable element combination ----------
for a, b in itertools.combinations(POINTS + [(-1, 1)], 2):
    if a[0] != b[0]:
        add(f"Coincident {a} {b}", [con("Coincident", a, b)])
for p in POINTS:
    for e in EDGES + [-1, -2]:
        if p[0] != e:
            add(f"PointOnObject {p} on {e}", [con("PointOnObject", p, (e, 0))])
for typ in ("Horizontal", "Vertical"):
    for l in LINES:
        add(f"{typ} line {l}", [con(typ, (l, 0))])
    for a, b in [((0, 1), (1, 3)), ((2, 1), (6, 2)), ((3, 1), (4, 2)), ((5, 3), (2, 3)), ((0, 2), (6, 3))]:
        add(f"{typ} points {a} {b}", [con(typ, a, b)])
add("Parallel 0 4", [con("Parallel", (0, 0), (4, 0))])
add("Perpendicular 0 4", [con("Perpendicular", (0, 0), (4, 0))])
for pa in (1, 2):
    for pb in (1, 2):
        add(f"Perpendicular endpoints 0.{pa} 4.{pb}", [con("Perpendicular", (0, pa), (4, pb))])
for a, b in [(0, 1), (0, 2), (4, 5), (4, 6), (1, 5), (1, 2), (2, 6), (5, 6), (1, 6)]:
    add(f"Tangent edges {a} {b}", [con("Tangent", (a, 0), (b, 0))])
for a, b in [((0, 2), (2, 1)), ((0, 1), (2, 2)), ((2, 2), (6, 1)), ((2, 1), (6, 2)), ((4, 2), (6, 1)), ((0, 2), (4, 1))]:
    add(f"Tangent endpoints {a} {b}", [con("Tangent", a, b)])
for a, e in [((0, 2), 1), ((2, 2), 0), ((6, 1), 5), ((4, 1), 2)]:
    add(f"Tangent endpoint {a} to edge {e}", [con("Tangent", a, (e, 0))])
for a, b in [(0, 4), (1, 5), (1, 2), (2, 6), (5, 6), (6, 1)]:
    add(f"Equal {a} {b}", [con("Equal", (a, 0), (b, 0))])
for a, b, axis in [((0, 1), (6, 3), (4, 0)), ((1, 3), (2, 3), (0, 0)), ((3, 1), (5, 3), (4, 0)), ((0, 2), (2, 1), (3, 1)),
                   ((1, 3), (5, 3), (-1, 0)), ((2, 3), (6, 3), (-2, 0)), ((0, 1), (4, 2), (-1, 1))]:
    add(f"Symmetric {a} {b} about {axis}", [con("Symmetric", a, b, axis)])
for g in range(7):
    add(f"Block {g}", [con("Block", (g, 0))])
add("Distance line 0 =15", [con("Distance", (0, 0), v=15)])
add("Distance line 4 =8", [con("Distance", (4, 0), v=8)])
for a, b in [((0, 1), (1, 3)), ((2, 3), (3, 1)), ((6, 2), (4, 1)), ((5, 3), (2, 1))]:
    add(f"Distance points {a} {b} =10", [con("Distance", a, b, v=10)])
for p, l in [((3, 1), 0), ((1, 3), 4), ((2, 2), 0)]:
    add(f"Distance point {p} to line {l} =6", [con("Distance", p, (l, 0), v=6)])
for typ, v in (("DistanceX", 7), ("DistanceY", -5)):
    add(f"{typ} line 0 ={v}", [con(typ, (0, 0), v=v)])
    add(f"{typ} line 4 ={v}", [con(typ, (4, 0), v=v)])
    for p in [(3, 1), (1, 3), (2, 3), (6, 2)]:
        add(f"{typ} lock {p} ={v}", [con(typ, p, v=v)])
    for a, b in [((0, 1), (4, 2)), ((-1, 1), (3, 1)), ((2, 3), (6, 3))]:
        add(f"{typ} points {a} {b} ={abs(v)}", [con(typ, a, b, v=abs(v))])
for g in CURVES:
    add(f"Radius {g} =7", [con("Radius", (g, 0), v=7)])
    add(f"Diameter {g} =9", [con("Diameter", (g, 0), v=9)])
add("Angle line 0 =0.5", [con("Angle", (0, 0), v=0.5)])
add("Angle line 4 =1.2", [con("Angle", (4, 0), v=1.2)])
add("Angle lines 0 4 =0.7", [con("Angle", (0, 0), (4, 0), v=0.7)])
for pa in (1, 2):
    for pb in (1, 2):
        add(f"Angle lines 0.{pa} 4.{pb} =1.0", [con("Angle", (0, pa), (4, pb), v=1.0)])
add("Angle H-axis.start line 0.start =0.785", [con("Angle", (-1, 1), (0, 1), v=0.785)])
add("Angle arc 2 (sweep) =1.2", [con("Angle", (2, 0), v=1.2)])
add("Angle arc 6 (sweep) =4.0", [con("Angle", (6, 0), v=4.0)])
add("Angle arc 2 (sweep) =1.2 + radius 4", [con("Angle", (2, 0), v=1.2), con("Radius", (2, 0), v=4.0)])

# a fully constrained combination (rectangle-ish) to compare DOF-free results
add("Combo: L0 H + len, L4 V + coincident + len", [con("Horizontal", (0, 0)), con("Distance", (0, 0), v=12),
    con("Vertical", (4, 0)), con("Coincident", (4, 1), (0, 1)), con("Distance", (4, 0), v=9),
    con("Coincident", (0, 1), (-1, 1))])

# ---------- operations ----------
# drag (movePoint) every point, and circle/arc edges
for p in POINTS:
    add(f"Drag point {p}", op={"kind": "move", "geo": p[0], "pos": p[1], "to": None, "delta": [3, 2]})
add("Drag point 0.2 with line horizontal", [con("Horizontal", (0, 0))], op={"kind": "move", "geo": 0, "pos": 2, "delta": [3, 2]})
add("Drag circle edge (resize)", op={"kind": "move", "geo": 1, "pos": 0, "to": [27, 15]})
# split
add("Split line 0 at middle", op={"kind": "split", "geo": 0, "at": [7, 2.5]})
add("Split horizontal line", [con("Horizontal", (0, 0))], op={"kind": "split", "geo": 0, "at": [7, 2.5]})
add("Split circle 1", op={"kind": "split", "geo": 1, "at": [20 + 4 * math.cos(1), 15 + 4 * math.sin(1)]})
add("Split arc 2", op={"kind": "split", "geo": 2, "at": [-10 + 5 * math.cos(1.1), 12 + 5 * math.sin(1.1)]})
add("Split arc 6", op={"kind": "split", "geo": 6, "at": [15 + 6 * math.cos(0.2), -12 + 6 * math.sin(0.2)]})
# trim
CROSS = [{"t": "line", "p1": [-10, 0], "p2": [10, 0]}, {"t": "line", "p1": [0, -10], "p2": [0, 10]},
         {"t": "circle", "c": [0, 0], "r": 5}, {"t": "arc", "c": [0, 0], "r": 8, "a0": 0.2, "a1": 2.8}]
add("Trim cross: right end of H line", geo=CROSS, op={"kind": "trim", "geo": 0, "at": [9, 0]})
add("Trim cross: middle piece of H line", geo=CROSS, op={"kind": "trim", "geo": 0, "at": [2.5, 0]})
add("Trim cross: circle quarter", geo=CROSS, op={"kind": "trim", "geo": 2, "at": [3.5, 3.5]})
add("Trim cross: arc piece", geo=CROSS, op={"kind": "trim", "geo": 3, "at": [8 * math.cos(1.0), 8 * math.sin(1.0)]})
add("Trim lone line (deletes)", op={"kind": "trim", "geo": 0, "at": [7, 2.5]})
# extend
for g, inc, pos in [(0, 5, 2), (0, 3, 1), (0, -4, 2), (4, 2, 1), (2, 0.5, 2), (2, 0.3, 1), (6, -0.4, 2)]:
    add(f"Extend {g} by {inc} at {pos}", op={"kind": "extend", "geo": g, "inc": inc, "pos": pos})
# symmetry (geometry only: FreeCAD 1.0.2 adds no symmetric constraints from Python)
for ref in [(4, 0), (3, 1), (-1, 1), (-1, 0), (-2, 0), (0, 0)]:
    lst = [g for g in (0, 1, 2, 3, 5, 6) if g != ref[0]]
    add(f"Mirror {lst} about {ref}", op={"kind": "symmetric", "list": lst, "geo": ref[0], "pos": ref[1]})
# ---------- added for FreeCAD 1.1.2 ----------
LINES3 = [{"t": "line", "p1": [-10, 0], "p2": [10, 4]}, {"t": "line", "p1": [0, -10], "p2": [0, 10]},
          {"t": "line", "p1": [5, -10], "p2": [5, 10]}]
add("Trim lines: middle of slanted line", geo=LINES3, op={"kind": "trim", "geo": 0, "at": [2.5, 2.5]})
add("Trim lines: end of slanted line", geo=LINES3, op={"kind": "trim", "geo": 0, "at": [8, 3.6]})
add("Trim lines: start of slanted line", geo=LINES3, op={"kind": "trim", "geo": 0, "at": [-6, 0.8]})
add("Trim lines: middle with Horizontal", [con("Horizontal", (0, 0))], geo=LINES3, op={"kind": "trim", "geo": 0, "at": [2.5, 2.5]})
ARCX = [{"t": "arc", "c": [0, 0], "r": 8, "a0": 0.2, "a1": 2.8},
        {"t": "line", "p1": [-3, -10], "p2": [-3, 10]}, {"t": "line", "p1": [3, -10], "p2": [3, 10]}]
add("Trim arc: middle piece", geo=ARCX, op={"kind": "trim", "geo": 0, "at": [0, 8]})
add("Trim arc: end piece", geo=ARCX, op={"kind": "trim", "geo": 0, "at": [8 * math.cos(0.3), 8 * math.sin(0.3)]})
add("Split slanted line with constraints", [con("Coincident", (0, 1), (4, 2)), con("Distance", (0, 0), v=12), con("PointOnObject", (3, 1), (0, 0))],
    op={"kind": "split", "geo": 0, "at": [7, 2.5]})
TRI = [{"t": "line", "p1": [2, 1], "p2": [12, 2]}, {"t": "line", "p1": [12, 2], "p2": [6, 9]},
       {"t": "line", "p1": [6, 9], "p2": [2, 1]}, {"t": "circle", "c": [7, 4], "r": 1.5},
       {"t": "line", "p1": [-3, -6], "p2": [-1, 8]}]
TRI_CONS = [con("Coincident", (0, 2), (1, 1)), con("Coincident", (1, 2), (2, 1)), con("Coincident", (2, 2), (0, 1)),
            con("Horizontal", (0, 0)), con("Distance", (0, 0), v=10), con("Radius", (3, 0), v=1.5),
            con("Equal", (1, 0), (2, 0)), con("PointOnObject", (3, 3), (0, 0))]
for ref in [(-2, 0), (-1, 0), (-1, 1), (4, 0)]:
    add(f"Mirror constrained triangle about {ref}", TRI_CONS, geo=TRI, op={"kind": "symmetric", "list": [0, 1, 2, 3], "geo": ref[0], "pos": ref[1]})
# fillet: corners of two lines at several angles
for ang in (90, 60, 120, 30):
    a = math.radians(ang)
    corner = [{"t": "line", "p1": [0, 0], "p2": [20, 0]}, {"t": "line", "p1": [0, 0], "p2": [20 * math.cos(a), 20 * math.sin(a)]}]
    add(f"Fillet corner {ang} deg r=3", [con("Coincident", (0, 1), (1, 1))], geo=corner,
        op={"kind": "fillet", "geo": 0, "pos": 1, "r": 3})

# ---------- ellipses, B-splines, chamfer, offset (added with those features) ----------
ELL = [{"t": "ellipse", "c": [0, 0], "a": 12, "b": 6, "rot": 0.3},                 # 0
       {"t": "line", "p1": [-20, 8], "p2": [20, 10]},                              # 1
       {"t": "point", "p": [3, 9]},                                                # 2
       {"t": "line", "p1": [-15, -2], "p2": [15, 1]},                              # 3
       {"t": "arcOfEllipse", "c": [40, 0], "a": 10, "b": 5, "rot": -0.2, "a0": 0.4, "a1": 2.6},   # 4
       {"t": "bspline", "poles": [[0, 30], [8, 42], [18, 26], [28, 40], [36, 30]], "degree": 3}]  # 5
add("Ellipse: point on ellipse", [con("PointOnObject", (2, 1), (0, 0))], geo=ELL)
add("Ellipse: line tangent to ellipse", [con("Tangent", (1, 0), (0, 0))], geo=ELL)
add("Ellipse: centre on a point", [con("Coincident", (0, 3), (2, 1))], geo=ELL)
add("Ellipse: point on arc of ellipse", [con("PointOnObject", (2, 1), (4, 0))], geo=ELL)
add("Ellipse: line end on arc of ellipse start", [con("Coincident", (1, 2), (4, 1))], geo=ELL)
add("Ellipse: line end tangent to arc of ellipse start", [con("Tangent", (1, 2), (4, 1))], geo=ELL)
add("Ellipse: equal ellipses", [con("Equal", (0, 0), (4, 0))], geo=ELL)
add("Ellipse: drag centre", op={"kind": "move", "geo": 0, "pos": 3, "delta": [3, 2]}, geo=ELL)
add("Ellipse: drag arc of ellipse end", op={"kind": "move", "geo": 4, "pos": 2, "delta": [1, 2]}, geo=ELL)
add("Ellipse: trim by a line", geo=ELL, op={"kind": "trim", "geo": 0, "at": [12 * math.cos(0.3) * 0 + 3.9, 6.9]})
add("Ellipse: split", geo=ELL, op={"kind": "split", "geo": 0, "at": [12 * math.cos(1.0) * math.cos(0.3) - 6 * math.sin(1.0) * math.sin(0.3),
                                                                     12 * math.cos(1.0) * math.sin(0.3) + 6 * math.sin(1.0) * math.cos(0.3)]})
add("Ellipse: split arc of ellipse", geo=ELL, op={"kind": "split", "geo": 4, "at": [40 + 10 * math.cos(1.5) * math.cos(-0.2) - 5 * math.sin(1.5) * math.sin(-0.2),
                                                                                    10 * math.cos(1.5) * math.sin(-0.2) + 5 * math.sin(1.5) * math.cos(-0.2)]})
add("Ellipse: trim middle of arc of ellipse", geo=ELL + [{"t": "line", "p1": [38, -12], "p2": [38, 12]}, {"t": "line", "p1": [33, -12], "p2": [33, 12]}],
    op={"kind": "trim", "geo": 4, "at": [40 + 10 * math.cos(1.7) * math.cos(-0.2) - 5 * math.sin(1.7) * math.sin(-0.2),
                                         10 * math.cos(1.7) * math.sin(-0.2) + 5 * math.sin(1.7) * math.cos(-0.2)]})
add("B-spline: point on B-spline", [con("Coincident", (2, 1), (5, 1))], geo=ELL)
add("B-spline: line end on B-spline start", [con("Coincident", (1, 2), (5, 1))], geo=ELL)
add("B-spline: drag end", op={"kind": "move", "geo": 5, "pos": 2, "delta": [2, -3]}, geo=ELL)
add("B-spline: split", geo=ELL, op={"kind": "split", "geo": 5, "at": [18.0, 33.0]})
# ---- second round: the remaining scriptable actions on the new element types ----
# FreeCAD's GUI puts the B-spline first (doEndpointTangency); the other order is malformed in FreeCAD.
add("B-spline: line end tangent to B-spline start", [con("Tangent", (5, 1), (1, 2))], geo=ELL)
add("B-spline: line end tangent to B-spline start (line first)", [con("Tangent", (1, 2), (5, 1))], geo=ELL)
BSP = ELL + [{"t": "point", "p": [15, 31]}]   # 6, near the spline
add("B-spline: point on B-spline edge", [con("PointOnObject", (6, 1), (5, 0))], geo=BSP)
BSX = ELL + [{"t": "line", "p1": [12, 20], "p2": [12, 45]}, {"t": "line", "p1": [26, 20], "p2": [26, 45]}]   # 6, 7 cross the spline
add("B-spline: trim middle piece", geo=BSX, op={"kind": "trim", "geo": 5, "at": [19.0, 33.4]})
add("B-spline: trim end piece", geo=BSX, op={"kind": "trim", "geo": 5, "at": [33.0, 32.0]})
add("B-spline: trim start piece", geo=BSX, op={"kind": "trim", "geo": 5, "at": [4.0, 34.0]})
for k in range(5):
    add(f"B-spline: control point {k} x fixed", op={"kind": "pole", "geo": 5, "pole": k, "action": "distanceX", "value": 3.0 + 7 * k}, geo=ELL)
for k in (0, 2, 4):
    add(f"B-spline: drag control point {k}", op={"kind": "pole", "geo": 5, "pole": k, "action": "drag", "delta": [2, -3]}, geo=ELL)
for ref in [(3, 0), (-2, 0), (-1, 0), (-1, 1)]:
    add(f"Mirror ellipse, arc of ellipse, B-spline about {ref}", geo=ELL, op={"kind": "symmetric", "list": [0, 4, 5], "geo": ref[0], "pos": ref[1]})
CIRC = ELL + [{"t": "circle", "c": [30, 0], "r": 4}]   # 6
CIRC2 = CIRC + [{"t": "arc", "c": [20, -25], "r": 5, "a0": 0.3, "a1": 2.4}]   # 7
add("Ellipse: tangent to an arc of ellipse (GUI, via point)", geo=ELL, op={"kind": "viaPoint", "geo": 0, "geo2": 4})
add("Ellipse: tangent to a circle (GUI, via point)", geo=CIRC, op={"kind": "viaPoint", "geo": 6, "geo2": 0})
add("Ellipse: tangent to an arc (GUI, via point)", geo=CIRC2, op={"kind": "viaPoint", "geo": 0, "geo2": 7})
add("Ellipse: arc of ellipse tangent to a circle (GUI, via point)", geo=CIRC, op={"kind": "viaPoint", "geo": 4, "geo2": 6})
add("Ellipse: arc of ellipse tangent to a line (GUI, via point)", geo=ELL, op={"kind": "viaPoint", "geo": 3, "geo2": 4})
add("Ellipse: line perpendicular to ellipse (GUI, via point)", geo=ELL, op={"kind": "viaPoint", "geo": 1, "geo2": 0, "perpendicular": True})
add("Ellipse: line perpendicular to arc of ellipse (GUI, via point)", geo=ELL, op={"kind": "viaPoint", "geo": 4, "geo2": 3, "perpendicular": True})
add("Ellipse: arc of ellipse end tangent to line end", [con("Tangent", (4, 2), (1, 1))], geo=ELL)
add("Ellipse: drag ellipse edge", geo=ELL, op={"kind": "drag", "geo": 0, "at": [12.0, 3.5], "delta": [2.0, 1.5]})
add("Ellipse: drag arc of ellipse edge", geo=ELL, op={"kind": "drag", "geo": 4, "at": [46.0, 3.0], "delta": [-1.5, 2.0]})
add("Ellipse: drag ellipse edge, ellipse tied to a line", [con("Tangent", (1, 0), (0, 0))], geo=ELL,
    op={"kind": "drag", "geo": 0, "at": [12.0, 3.5], "delta": [2.0, 1.5]})
add("B-spline: drag edge near start", geo=ELL, op={"kind": "drag", "geo": 5, "at": [6.0, 36.0], "delta": [1.0, 2.0]})
add("B-spline: drag edge near end", geo=ELL, op={"kind": "drag", "geo": 5, "at": [31.0, 34.0], "delta": [-1.0, 2.0]})
add("Line: drag edge", geo=ELL, op={"kind": "drag", "geo": 3, "at": [0.0, -0.5], "delta": [1.0, 2.0]})
add("Circle: drag edge", geo=CIRC, op={"kind": "drag", "geo": 6, "at": [34.0, 0.0], "delta": [1.0, 1.0]})

for ang in (90, 60, 120):
    a = math.radians(ang)
    corner = [{"t": "line", "p1": [0, 0], "p2": [20, 0]}, {"t": "line", "p1": [0, 0], "p2": [20 * math.cos(a), 20 * math.sin(a)]}]
    add(f"Chamfer corner {ang} deg r=3", [con("Coincident", (0, 1), (1, 1))], geo=corner, op={"kind": "chamfer", "geo": 0, "pos": 1, "r": 3})
RECT = [{"t": "line", "p1": [0, 0], "p2": [30, 0]}, {"t": "line", "p1": [30, 0], "p2": [30, 20]},
        {"t": "line", "p1": [30, 20], "p2": [0, 20]}, {"t": "line", "p1": [0, 20], "p2": [0, 0]}]
LOOP = [{"t": "line", "p1": [0, 0], "p2": [20, 0]}, {"t": "arc", "c": [20, 8], "r": 8, "a0": -math.pi / 2, "a1": math.pi / 2},
        {"t": "line", "p1": [20, 16], "p2": [0, 16]}, {"t": "line", "p1": [0, 16], "p2": [0, 0]}]
for nm, g in (("rectangle", RECT), ("slot-like loop", LOOP), ("circle", [{"t": "circle", "c": [5, 5], "r": 6}])):
    for out in (True, False):
        add(f"Offset {nm} {'out' if out else 'in'} by 2", geo=g, op={"kind": "offset", "d": 2, "outward": out})
# Intersection join (FreeCAD's offset tool, 2nd method; makeOffset2D join 2)
HEX = [{"t": "line", "p1": [10 * math.cos(math.radians(60 * k)), 10 * math.sin(math.radians(60 * k))],
        "p2": [10 * math.cos(math.radians(60 * k + 60)), 10 * math.sin(math.radians(60 * k + 60))]} for k in range(6)]
for nm, g in (("rectangle", RECT), ("slot-like loop", LOOP), ("hexagon", HEX)):
    for out in (True, False):
        add(f"Offset {nm} {'out' if out else 'in'} by 2, intersection join", geo=g, op={"kind": "offset", "d": 2, "outward": out, "join": 2})

json.dump(cases, open(sys.argv[1] if len(sys.argv) > 1 else "cases.json", "w"), indent=0)
print(len(cases), "cases")
