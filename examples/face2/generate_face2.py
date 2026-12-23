#!/usr/bin/env python3
# Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
# SPDX-FileCopyrightText: 2026 rredford
"""Generates face2.cov: a woman with long wavy hair, facing the camera, as a fully constrained
sketch that uses the newer features (face.cov uses only lines, arcs and circles):

- B-splines for the face, hair, eyebrows, eyes, lips, nose and necklace (control points locked);
- symmetry: the face is mirror-symmetric about the vertical axis, held by Symmetric constraints
  (right-hand control points / helper points mirror the left-hand ones), not by locking both;
- ellipses (earrings, nostrils, blush) and arcs of ellipse (eyelid creases), sized through their
  FreeCAD-style axis helpers;
- parameters and formulas: iris, pupil, earring, freckle and pendant sizes are named values,
  and a few depend on others (pupil_r = iris_r * 0.45);
- a text (the pendant's initial);
- hidden constraints (FreeCAD's virtual space): the many Lock constraints are hidden, so the
  sketch shows the symmetry and the dimensions; the Constraints panel still lists them.
The neck and the top are tangent arc chains, as in face.cov.
Each feature is its own group, in drawing order, so the SVG can be coloured per group.
Usage: generate_face2.py out.cov
"""
import json, math, os, sys

# the arc-chain builder from face.cov (lines/arcs through points, tangent joints)
_src = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "face", "generate_face.py")).read()
exec(_src[:_src.index("b = Builder()")])

V_AXIS = (-2, "edge")

class Builder2(Builder):
    def __init__(self):
        super().__init__()
        self.params = []
    def param(self, name, expr):
        self.params.append({"name": name, "expression": str(expr)})
    def lock(self, ref, p):
        self.con("lock", [ref], value=p[0], value2=p[1], hidden=True)   # hidden: virtual space
    def bspline(self, poles, periodic=False, degree=3):
        return self.add_geo({"type": "bspline", "degree": degree, "periodic": periodic, "poles": [list(p) for p in poles]})
    def locked_bspline(self, poles, periodic=False):
        i = self.bspline(poles, periodic)
        for k, p in enumerate(poles): self.lock((i, f"pole{k}"), p)
        return i
    def mirror_bspline(self, left, poles, periodic=False):
        """Right-hand copy of a locked B-spline: each control point symmetric to its partner."""
        i = self.bspline([(-x, y) for x, y in poles], periodic)
        for k in range(len(poles)): self.con("symmetric", [(left, f"pole{k}"), (i, f"pole{k}"), V_AXIS])
        return i
    def symmetric_bspline(self, half, periodic):
        """A B-spline that is its own mirror image. `half` lists the control points from the
        axis round the left side: periodic -> [top on axis, left..., bottom on axis];
        open -> [left end ..., middle on axis]. Axis points are locked, left ones locked,
        right ones symmetric to their partners."""
        if periodic:
            n = 2 * (len(half) - 1)
            poles = list(half) + [(-x, y) for x, y in reversed(half[1:-1])]
            partner = lambda k: n - k
            on_axis = {0, len(half) - 1}
        else:
            n = 2 * len(half) - 1
            poles = list(half) + [(-x, y) for x, y in reversed(half[:-1])]
            partner = lambda k: n - 1 - k
            on_axis = {len(half) - 1}
        i = self.bspline(poles, periodic)
        for k, p in enumerate(poles):
            if k in on_axis or p[0] < 0: self.lock((i, f"pole{k}"), p)
            else: self.con("symmetric", [(i, f"pole{partner(k)}"), (i, f"pole{k}"), V_AXIS])
        return i
    def ellipse(self, c, a, b, rot, arc=None):
        """Ellipse / arc of ellipse with FreeCAD's helpers (major line, minor line, foci)."""
        g = {"type": "ellipse" if arc is None else "arcOfEllipse", "center": list(c), "majorRadius": a, "minorRadius": b, "angle": rot}
        if arc: g["startAngle"], g["endAngle"] = arc
        e = self.add_geo(g)
        M = (a * math.cos(rot), a * math.sin(rot)); N = (-b * math.sin(rot), b * math.cos(rot))
        f = math.sqrt(a * a - b * b); F = (f * math.cos(rot), f * math.sin(rot))
        helper = lambda h: (h.update(construction=True), h)[1]
        mj = self.add_geo({"type": "line", "p1": [c[0] + M[0], c[1] + M[1]], "p2": [c[0] - M[0], c[1] - M[1]]})
        mn = self.add_geo({"type": "line", "p1": [c[0] + N[0], c[1] + N[1]], "p2": [c[0] - N[0], c[1] - N[1]]})
        f1 = self.add_geo({"type": "point", "p": [c[0] + F[0], c[1] + F[1]]})
        f2 = self.add_geo({"type": "point", "p": [c[0] - F[0], c[1] - F[1]]})
        for h in (mj, mn, f1, f2): self.geo[h - 1]["construction"] = True
        for h, pos, k in [(mj, "edge", "ellipseMajor"), (mn, "edge", "ellipseMinor"), (f1, "start", "ellipseFocus1"), (f2, "start", "ellipseFocus2")]:
            self.con("internalAlignment", [(h, pos), (e, "edge")], alignment=k)
        return e, mj, mn
    def locked_ellipse(self, c, a, b, rot, minor_expr, arc=None, major_expr=None):
        """Left-hand ellipse: major axis ends locked (or one end, its length from a formula and
        its angle), minor axis from a formula; an arc's ends are placed by their x."""
        e, mj, mn = self.ellipse(c, a, b, rot, arc)
        g = self.geo[mj - 1]
        self.lock((mj, "start"), g["p1"])
        if major_expr:
            self.con("distance", [(mj, "edge")], value=2 * a, expression=major_expr)
            self.con("angle", [(mj, "edge")], value=math.atan2(g["p2"][1] - g["p1"][1], g["p2"][0] - g["p1"][0]))
        else: self.lock((mj, "end"), g["p2"])
        self.con("distance", [(mn, "edge")], value=2 * b, expression=minor_expr)
        if arc: self.arc_ends(e, c, a, b, rot, arc)
        return e, mj, mn
    def mirror_ellipse(self, left, c, a, b, rot, minor_expr, arc=None):
        """Right-hand copy: major axis ends symmetric to the left ones, same minor formula."""
        lc = (-c[0], c[1])
        rrot = math.pi - rot
        rarc = (math.pi - arc[1], math.pi - arc[0]) if arc else None
        e, mj, mn = self.ellipse((c[0], c[1]), a, b, rot, rarc) if False else self.ellipse(lc, a, b, rrot, rarc)
        _, lmj, _ = left
        # mirrored: the left major line's start mirrors onto this one's start (see the M vector)
        self.con("symmetric", [(lmj, "start"), (mj, "start"), V_AXIS])
        self.con("symmetric", [(lmj, "end"), (mj, "end"), V_AXIS])
        self.con("distance", [(mn, "edge")], value=2 * b, expression=minor_expr)
        if rarc: self.arc_ends(e, lc, a, b, rrot, rarc)
        return e, mj, mn
    def arc_ends(self, e, c, a, b, rot, arc):
        for pos, t in (("start", arc[0]), ("end", arc[1])):
            x = c[0] + a * math.cos(t) * math.cos(rot) - b * math.sin(t) * math.sin(rot)
            self.con("distanceX", [(e, pos)], value=x, hidden=True)

b = Builder2()
b.param("iris_r", 5.0)
b.param("pupil_r", "iris_r * 0.45")
b.param("highlight_r", "pupil_r / 2")
b.param("hoop_major", 7.5)
b.param("hoop_minor", "hoop_major / 3")
b.param("nostril_minor", 1.1)
b.param("blush_minor", 5.5)
b.param("crease_minor", 9)
b.param("freckle_r", 0.7)
b.param("pendant_r", 4.6)

# ---- back to front ----
b.group("hair_back")
b.locked_bspline([(0, 138), (-54, 134), (-84, 102), (-92, 44), (-90, -26), (-86, -92), (-44, -98), (0, -92),
                  (44, -98), (86, -92), (90, -26), (92, 44), (84, 102), (54, 134)], periodic=True)

b.group("neck")
b.chain([(-25, -50), (-26, -78), (-40, -102), (-46, -126), (46, -126), (40, -102), (26, -78), (25, -50)], closed=True, corners=[0, 3, 4, 7])
b.group("top")
b.chain([(-122, -170), (-112, -126), (-74, -104), (-36, -100), (0, -116), (36, -100), (74, -104), (112, -126), (122, -170)],
        closed=True, corners=[0, 3, 5, 8])

b.group("necklace")
b.symmetric_bspline([(-27, -82), (-25, -106), (-10, -124), (0, -127)], periodic=False)
b.group("pendant")
pend = b.circle((0, -126.5), 4.6, lock=False)
b.con("pointOnObject", [(pend, "center"), V_AXIS])
b.con("distanceY", [(pend, "center")], value=-126.5, hidden=True)
b.con("radius", [(pend, "edge")], value=4.6, expression="pendant_r")
b.group("initial")
txt = b.add_geo({"type": "text", "p": [-1.65, -128.3], "text": "A", "height": 3.8, "angle": 0.0, "font": "DejaVu Serif", "bold": True})
b.lock((txt, "start"), (-1.65, -128.3))

b.group("ears")
ear = [(-50, 46), (-63, 50), (-70, 37), (-68, 18), (-61, 5), (-53, 12)]
earL = b.locked_bspline(ear, periodic=True)
b.mirror_bspline(earL, ear, periodic=True)
b.group("skin")
b.symmetric_bspline([(0, 106), (-38, 102), (-56, 74), (-57, 30), (-52, -8), (-37, -42), (-16, -63), (0, -66)], periodic=True)

b.group("blush")
blushL = b.locked_ellipse((-34, 8), 9, 5.5, 0.15, "blush_minor * 2")
b.mirror_ellipse(blushL, (-34, 8), 9, 5.5, 0.15, "blush_minor * 2")
b.group("freckles")
for p in [(-27, 15), (-22, 12), (-29, 9.5), (-17, 16), (-8, 19), (8, 19), (17, 16), (29, 9.5), (22, 12), (27, 15), (-3, 16), (3, 16.5)]:
    f = b.circle(p, 0.7)
    b.con("radius", [(f, "edge")], value=0.7, expression="freckle_r")

b.group("hair_front")   # side-swept fringe and two locks falling over the shoulders, all in one group
b.locked_bspline([(22, 118), (-20, 120), (-54, 104), (-62, 74), (-56, 56), (-42, 72), (-22, 82), (6, 88), (34, 86), (54, 72),
                  (56, 92), (44, 112)], periodic=True)
b.locked_bspline([(-56, 80), (-66, 52), (-64, 14), (-58, -26), (-64, -66), (-58, -104), (-70, -138), (-84, -150),
                  (-98, -126), (-92, -86), (-96, -40), (-92, 6), (-86, 52), (-74, 84)], periodic=True)
b.locked_bspline([(56, 78), (65, 48), (62, 8), (58, -30), (66, -72), (62, -110), (76, -146), (92, -144),
                  (100, -110), (92, -70), (96, -28), (92, 18), (86, 58), (72, 86)], periodic=True)
b.group("hair_strands")
for poles in [[(-40, 112), (-30, 100), (-12, 94), (10, 96)], [(-50, 96), (-54, 84), (-48, 76)], [(30, 108), (46, 100), (50, 86)],
              [(-74, 40), (-80, 0), (-74, -40), (-80, -80), (-76, -116)], [(-86, 20), (-84, -30), (-88, -70)],
              [(76, 36), (80, -4), (74, -44), (82, -88), (80, -124)], [(88, 0), (84, -50), (90, -96)]]:
    b.locked_bspline(poles)

b.group("earrings")   # in front of the hair: tucked behind the ears
hoopL = b.locked_ellipse((-60, -4), 7.5, 2.5, 1.38, "hoop_minor * 2", major_expr="hoop_major * 2")
b.mirror_ellipse(hoopL, (-60, -4), 7.5, 2.5, 1.38, "hoop_minor * 2")

b.group("eyebrows")
brow = [(-39, 48.5), (-28, 55.5), (-14, 56.5), (-7.5, 53), (-15, 51), (-29, 49.6)]
browL = b.locked_bspline(brow, periodic=True)
b.mirror_bspline(browL, brow, periodic=True)

b.group("eye_whites")
eye = [(-37, 36), (-31, 43.5), (-20, 45.5), (-10, 42.5), (-6.5, 37), (-12, 32), (-22, 30.5), (-31, 32)]
eyeL = b.locked_bspline(eye, periodic=True)
b.mirror_bspline(eyeL, eye, periodic=True)
b.group("irises")
irisL = b.circle((-21, 37.5), 5.0)
b.con("radius", [(irisL, "edge")], value=5.0, expression="iris_r")
irisR = b.circle((21, 37.5), 5.0, lock=False)
b.con("symmetric", [(irisL, "center"), (irisR, "center"), V_AXIS])
b.con("equal", [(irisL, "edge"), (irisR, "edge")])
b.group("pupils")
for iris, x in ((irisL, -21), (irisR, 21)):
    pu = b.circle((x, 37.5), 2.25, lock=False)
    b.con("coincident", [(pu, "center"), (iris, "center")])
    b.con("radius", [(pu, "edge")], value=2.25, expression="pupil_r")
b.group("highlights")   # the light comes from the upper left: same offset in both eyes
for p in [(-22.8, 39.4), (19.2, 39.4)]:
    h = b.circle(p, 1.125)
    b.con("radius", [(h, "edge")], value=1.125, expression="highlight_r")
b.group("eyelids")
lid = [(-38, 35.5), (-32, 44.5), (-20, 47), (-9.5, 43.5), (-5.5, 37.5)]
lidL = b.locked_bspline(lid)
b.mirror_bspline(lidL, lid)
lash = [(-38, 35.5), (-41.5, 37.5), (-43, 40.5)]   # the flick at the outer corner
lashL = b.locked_bspline(lash)
b.mirror_bspline(lashL, lash)
b.group("lower_lids")
under = [(-33, 31), (-22, 28.6), (-11, 31)]
underL = b.locked_bspline(under)
b.mirror_bspline(underL, under)
b.group("creases")   # arcs of ellipse above the eyes
creaseL = b.locked_ellipse((-21, 39), 17, 9, 0.0, "crease_minor * 2", arc=(0.45, 2.7))
b.mirror_ellipse(creaseL, (-21, 39), 17, 9, 0.0, "crease_minor * 2", arc=(0.45, 2.7))

b.group("nose")
bridge = [(-6.5, 28), (-7, 17), (-9, 8)]
b.locked_bspline(bridge)                                   # a shadow on one side only
b.symmetric_bspline([(-10, 3), (-12.5, -4.5), (-6, -8.5), (0, -6.5)], periodic=False)
b.group("nostrils")
nosL = b.locked_ellipse((-4.6, -5.2), 2.1, 1.1, 0.4, "nostril_minor * 2")
b.mirror_ellipse(nosL, (-4.6, -5.2), 2.1, 1.1, 0.4, "nostril_minor * 2")

b.group("lip_upper")
b.symmetric_bspline([(0, -23.5), (-5, -20.4), (-12, -23), (-20, -27.6), (-11, -28.6), (0, -28.9)], periodic=True)
b.group("lip_lower")
b.symmetric_bspline([(0, -28.9), (-11, -29), (-20, -27.6), (-12, -35.5), (0, -37.5)], periodic=True)
b.group("mouth")
b.symmetric_bspline([(-20.5, -27.6), (-10, -29.2), (0, -28.6)], periodic=False)

b.group("folds")
b.locked_bspline([(-14, -40), (-6, -43.5), (0, -42.5)])    # under the lip
b.symmetric_bspline([(-13, -53), (-6, -56.5), (0, -57)], periodic=False)   # the chin's curve
b.locked_bspline([(-22, -80), (-16, -92), (-10, -97)])     # collarbones
b.locked_bspline([(22, -80), (16, -92), (10, -97)])

out = {"format": "constraint-vector", "version": 1, "units": "mm", "parameters": b.params, "groups": b.groups,
       "activeGroup": 1, "geometry": b.geo, "constraints": b.cons, "exportSettings": {},
       "view": {"center": [0, -10], "zoom": 2.4}}
json.dump(out, open(sys.argv[1] if len(sys.argv) > 1 else "face2.cov", "w"), indent=1)
print(len(b.geo), "elements,", len(b.cons), "constraints,", len(b.groups), "groups,", len(b.params), "parameters")
