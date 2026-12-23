#!/usr/bin/env python3
# Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
# SPDX-FileCopyrightText: 2026 rredford
"""Generates face.cov: a male head, turned slightly to the right, as a fully constrained sketch.

Every feature is a chain of tangent arcs (biarcs through hand-placed points, Catmull-Rom tangents).
Constraints, per chain:
  first element: both ends locked (+ radius if an arc)
  next elements: tangent to the previous one at the shared point (or coincident at a corner,
                 + radius), far end locked; a closed chain's last element ends coincident on the
                 first point.
Circles: centre locked + radius; pupils share the iris centre; the two highlights are equal.
Each feature is its own group, in drawing order, so the SVG can be coloured per group.
Usage: generate_face.py out.cov
"""
import json, math, sys

def sub(a, b): return (a[0] - b[0], a[1] - b[1])
def add(a, b): return (a[0] + b[0], a[1] + b[1])
def mul(a, k): return (a[0] * k, a[1] * k)
def dot(a, b): return a[0] * b[0] + a[1] * b[1]
def norm(a):
    l = math.hypot(*a)
    return (a[0] / l, a[1] / l)
def perp(a): return (-a[1], a[0])
def ang(c, p): return math.atan2(p[1] - c[1], p[0] - c[0])

def arc_from(P, T, Q):
    """Arc leaving P with tangent T and ending at Q; None if straight."""
    N = perp(T)
    k = dot(N, sub(Q, P))
    if abs(k) < 1e-9 * math.hypot(*sub(Q, P)): return None
    s = dot(sub(Q, P), sub(Q, P)) / (2 * k)
    C = add(P, mul(N, s))
    return {"t": "arc", "c": C, "r": abs(s), "ccw": s > 0, "from": P, "to": Q}

def end_tangent(e):
    if e["t"] == "line": return norm(sub(e["to"], e["from"]))
    R = norm(sub(e["to"], e["c"]))
    return perp(R) if e["ccw"] else mul(perp(R), -1)

def biarc(P0, T0, P1, T1):
    v = sub(P1, P0); t = add(T0, T1)
    denom = 2 * (1 - dot(T0, T1))
    if abs(denom) < 1e-9:
        vt1 = dot(v, T1)
        if abs(vt1) < 1e-12: d = math.hypot(*v) / 2
        else: d = dot(v, v) / (4 * vt1)
    else:
        d = (-dot(v, t) + math.sqrt(dot(v, t) ** 2 + denom * dot(v, v))) / denom
    J = mul(add(add(P0, mul(T0, d)), sub(P1, mul(T1, d))), 0.5)
    a1 = arc_from(P0, T0, J) or {"t": "line", "from": P0, "to": J}
    a2 = arc_from(J, end_tangent(a1), P1) or {"t": "line", "from": J, "to": P1}
    return [a1, a2]

def tangents(pts, closed, corners):
    n = len(pts); tin = [None] * n; tout = [None] * n
    for i in range(n):
        prv = pts[(i - 1) % n] if (closed or i > 0) else None
        nxt = pts[(i + 1) % n] if (closed or i < n - 1) else None
        if prv is not None and nxt is not None and i not in corners:
            tin[i] = tout[i] = norm(sub(nxt, prv))
            continue
        # one-sided (corner or chain end): parabola through three points
        if nxt is not None:
            n2 = pts[(i + 2) % n] if (closed or i < n - 2) else None
            if n2 is None: tout[i] = norm(sub(nxt, pts[i]))
            else: tout[i] = norm(mul(add(add(mul(pts[i], -3), mul(nxt, 4)), mul(n2, -1)), 0.5))
        if prv is not None:
            p2 = pts[(i - 2) % n] if (closed or i > 1) else None
            if p2 is None: tin[i] = norm(sub(pts[i], prv))
            else: tin[i] = norm(mul(add(add(mul(pts[i], 3), mul(prv, -4)), p2), 0.5))
    return tin, tout

class Builder:
    def __init__(self):
        self.geo = []; self.cons = []; self.groups = []
        self.gid = 0
    def group(self, name):
        self.gid = len(self.groups) + 1
        self.groups.append({"id": self.gid, "name": name})
    def add_geo(self, g):
        g["id"] = len(self.geo) + 1; g["group"] = self.gid; g["construction"] = False
        self.geo.append(g); return g["id"]
    def con(self, type, refs, **kw):
        c = {"id": len(self.cons) + 1, "type": type, "refs": [{"geo": g, "pos": p} for g, p in refs]}
        if type in ("radius", "distance", "diameter", "angle", "distanceX", "distanceY"): c["driving"] = True
        c.update(kw); self.cons.append(c)
    def lock(self, ref, p): self.con("lock", [ref], value=p[0], value2=p[1])

    def element(self, e):
        """Adds a line/arc; returns (id, travel-start ref, travel-end ref)."""
        if e["t"] == "line":
            i = self.add_geo({"type": "line", "p1": list(e["from"]), "p2": list(e["to"])})
            return i, (i, "start"), (i, "end")
        a_from, a_to = ang(e["c"], e["from"]), ang(e["c"], e["to"])
        if e["ccw"]:
            a0 = a_from; sweep = (a_to - a_from) % (2 * math.pi)
        else:
            a0 = a_to; sweep = (a_from - a_to) % (2 * math.pi)
        i = self.add_geo({"type": "arc", "center": list(e["c"]), "r": e["r"], "startAngle": a0, "endAngle": a0 + sweep})
        return (i, (i, "start"), (i, "end")) if e["ccw"] else (i, (i, "end"), (i, "start"))

    def chain(self, pts, closed=False, corners=()):
        """Smooth chain of arcs through pts. corners: indices of sharp points.
        A segment between two corners is a straight line."""
        corners = set(corners)
        tin, tout = tangents(pts, closed, corners)
        n = len(pts); segs = n if closed else n - 1
        elems = []   # (element, smooth joint at its start?)
        for i in range(segs):
            j = (i + 1) % n
            if i in corners and j in corners:
                parts = [{"t": "line", "from": pts[i], "to": pts[j]}]
            else:
                parts = biarc(pts[i], tout[i], pts[j], tin[j])
            for k, p in enumerate(parts):
                smooth = k > 0 or (i not in corners and (closed or i > 0))
                elems.append((p, smooth))
        made = []
        for k, (e, smooth) in enumerate(elems):
            i, ts, te = self.element(e)
            last = k == len(elems) - 1
            if k == 0:
                self.lock(ts, e["from"])
                if e["t"] == "arc": self.con("radius", [(i, "edge")], value=e["r"])
            else:
                prev_te = made[-1][2]
                prev_t = made[-1][3]
                if smooth and e["t"] == "arc":
                    self.con("tangent", [prev_te, ts])
                else:
                    self.con("coincident", [prev_te, ts])
                    if e["t"] == "arc": self.con("radius", [(i, "edge")], value=e["r"])
            if closed and last: self.con("coincident", [te, made[0][1]])
            else: self.lock(te, e["to"])
            made.append((i, ts, te, e["t"]))
        return [m[0] for m in made]

    def circle(self, c, r, lock=True):
        i = self.add_geo({"type": "circle", "center": list(c), "r": r})
        if lock: self.lock((i, "center"), c)
        return i

b = Builder()

# ---- drawing order: back to front ----
b.group("neck")
b.chain([(-38, -30), (-36, -70), (-44, -134), (36, -134), (26, -70), (30, -36)], closed=True, corners=[0, 2, 3, 5])

b.group("shirt")
b.chain([(-118, -152), (-104, -116), (-64, -97), (-42, -90), (-4, -128), (30, -92), (52, -96), (94, -112), (110, -152)],
        closed=True, corners=[0, 3, 4, 5, 8])
b.group("collar")   # fold lines of the collar
b.chain([(-42, -90), (-56, -100), (-30, -111), (-4, -128)], corners=[0, 3])
b.chain([(30, -92), (42, -100), (22, -109), (-4, -128)], corners=[0, 3])

b.group("ear")
b.chain([(-60, 40), (-71, 46), (-80, 38), (-81, 18), (-75, 2), (-66, -8), (-58, -4)], closed=True, corners=[0, 6])
b.group("ear_detail")
b.chain([(-64, 33), (-73, 34), (-76, 20), (-71, 8), (-66, 11)])
b.chain([(-70, 26), (-66, 22), (-69, 16)])

b.group("skin")
b.chain([(-62, 72), (-66, 42), (-63, 10), (-56, -18), (-42, -42), (-22, -58), (0, -66), (16, -66), (30, -57),
         (40, -40), (47, -18), (51, 6), (53, 28), (52, 44), (55, 58), (49, 82), (30, 102), (0, 109), (-35, 104), (-55, 90)],
        closed=True)

b.group("hair")
b.chain([(-63, 46), (-70, 66), (-72, 92), (-60, 118), (-30, 136), (10, 139), (40, 129), (58, 106), (62, 82), (56, 62),
         (44, 82), (24, 92), (0, 95), (-26, 92), (-45, 85), (-55, 70), (-57, 52)], closed=True, corners=[0, 9, 16])
b.group("hair_strands")
b.chain([(-42, 120), (-22, 109), (0, 101)])
b.chain([(2, 131), (22, 119), (36, 104)])
b.chain([(-62, 102), (-52, 92), (-40, 93)])
b.chain([(-20, 133), (-8, 120), (12, 112)])

b.group("eyebrows")
b.chain([(-40, 55), (-28, 62), (-10, 63), (0, 59), (-12, 58.5), (-28, 57.5)], closed=True, corners=[0, 3])
b.chain([(24, 59), (32, 63), (44, 62.5), (50, 56), (42, 58.5), (31, 57.5)], closed=True, corners=[0, 3])

b.group("eye_whites")
b.chain([(-33, 39), (-26, 45), (-17, 47), (-8, 43.5), (-6, 39), (-12, 35), (-21, 34), (-29, 36)], closed=True, corners=[0, 4])
b.chain([(26, 39), (31, 44), (38, 45.5), (44, 42.5), (46.5, 38.5), (41, 35.5), (34, 35), (29, 36.5)], closed=True, corners=[0, 4])

b.group("irises")
irisL = b.circle((-19, 40.3), 5.0); b.con("radius", [(irisL, "edge")], value=5.0)
irisR = b.circle((34, 40.2), 4.3); b.con("radius", [(irisR, "edge")], value=4.3)
b.group("pupils")
pupL = b.circle((-19, 40.3), 2.3, lock=False); b.con("coincident", [(pupL, "center"), (irisL, "center")]); b.con("radius", [(pupL, "edge")], value=2.3)
pupR = b.circle((34, 40.2), 2.0, lock=False); b.con("coincident", [(pupR, "center"), (irisR, "center")]); b.con("radius", [(pupR, "edge")], value=2.0)
b.group("highlights")
hiL = b.circle((-17.4, 42.0), 0.9); b.con("radius", [(hiL, "edge")], value=0.9)
hiR = b.circle((35.4, 41.8), 0.9); b.con("equal", [(hiR, "edge"), (hiL, "edge")])

b.group("eyelids")
b.chain([(-34, 41), (-26, 49.5), (-15, 50.5), (-5, 45.5)])
b.chain([(25, 41.5), (32, 48.5), (40, 49), (47.5, 43.5)])
b.chain([(-33, 39), (-26, 45), (-17, 47), (-8, 43.5), (-6, 39)], corners=[0, 4])     # upper lid edge, drawn darker
b.chain([(26, 39), (31, 44), (38, 45.5), (44, 42.5), (46.5, 38.5)], corners=[0, 4])
b.chain([(-28, 30.5), (-18, 29), (-10, 31.5)])
b.chain([(30, 31.5), (37, 30.5), (43, 32.5)])

b.group("nose")
b.chain([(3, 47), (6, 32), (11, 18), (16, 10)])                                       # bridge shadow
b.chain([(-4, 11), (-7.5, 4.5), (-4.5, -0.5), (1.5, 0.2)])                            # left wing
b.chain([(1.5, 0.2), (9, -2.5), (17, 0.5), (21.5, 6), (18.5, 11)], corners=[0])       # tip and right wing
b.group("nostrils")
b.chain([(2.5, 1.2), (5, 3.9), (8.8, 3.3), (7.6, 0.9), (4.2, 0.3)], closed=True)
b.chain([(14.2, 1.4), (16.3, 3.9), (18.9, 2.8), (17.8, 0.9), (15.4, 0.5)], closed=True)

b.group("lip_upper")
b.chain([(-6, -24), (0, -19.5), (7.5, -16.6), (12, -18.0), (16.5, -16.6), (24, -19.0), (30, -23), (20, -23.6), (12, -23.2), (2, -23.7)],
        closed=True, corners=[0, 3, 6])
b.group("lip_lower")
b.chain([(-5, -24.3), (4, -24.1), (12, -23.6), (22, -24), (29, -23.4), (22, -31.5), (12, -33.8), (2, -31.5)], closed=True, corners=[0, 4])
b.group("mouth")
b.chain([(-7, -24), (2, -23.8), (12, -23.4), (22, -23.8), (31, -23)])

b.group("folds")
b.chain([(-10, 9), (-14.5, -5), (-14, -18)])
b.chain([(27, 7), (31, -5), (33, -15)])
b.chain([(6, -38), (13, -40), (20, -38)])                                              # under the lip
b.chain([(-20, -62), (0, -71), (22, -67)])                                             # under the chin
b.chain([(4, -88), (6.5, -94), (3.5, -100)])                                           # Adam's apple

out = {"format": "constraint-vector", "version": 1, "units": "mm", "parameters": [], "groups": b.groups,
       "activeGroup": 1, "geometry": b.geo, "constraints": b.cons, "exportSettings": {},
       "view": {"center": [0, -5], "zoom": 2.5}}
json.dump(out, open(sys.argv[1] if len(sys.argv) > 1 else "face.cov", "w"), indent=1)
print(len(b.geo), "elements,", len(b.cons), "constraints,", len(b.groups), "groups")
