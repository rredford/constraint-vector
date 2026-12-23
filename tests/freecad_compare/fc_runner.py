# Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
# SPDX-FileCopyrightText: 2026 rredford
"""Runs the case matrix in FreeCAD (freecadcmd). CASES / OUT given by environment variables."""
import os, json, math, traceback
import FreeCAD as App, Part, Sketcher
V = App.Vector
U = -2000

def _ell(g):
    c = V(*g["c"], 0); M = V(math.cos(g["rot"]), math.sin(g["rot"]), 0); N = V(-math.sin(g["rot"]), math.cos(g["rot"]), 0)
    return Part.Ellipse(c + M * g["a"], c + N * g["b"], c)

def make_geo(g):
    if g["t"] == "ellipse": return _ell(g)
    if g["t"] == "arcOfEllipse": return Part.ArcOfEllipse(_ell(g), g["a0"], g["a1"])
    if g["t"] == "bspline":
        b = Part.BSplineCurve(); b.buildFromPoles([V(*p, 0) for p in g["poles"]], False, g["degree"]); return b
    if g["t"] == "line": return Part.LineSegment(V(*g["p1"], 0), V(*g["p2"], 0))
    if g["t"] == "circle": return Part.Circle(V(*g["c"], 0), V(0, 0, 1), g["r"])
    if g["t"] == "arc": return Part.ArcOfCircle(Part.Circle(V(*g["c"], 0), V(0, 0, 1), g["r"]), g["a0"], g["a1"])
    return Part.Point(V(*g["p"], 0))

def args_for(c):
    f, s, t, v = c["f"], c["s"], c["t"], c["v"]
    if t[0] != U:
        a = [f[0], f[1], s[0], s[1], t[0]] + ([t[1]] if t[1] else [])
    elif s[0] != U:
        a = [f[0]] + ([f[1]] if (f[1] or s[1]) else []) + [s[0]] + ([s[1]] if s[1] else [])
    else:
        a = [f[0]] + ([f[1]] if f[1] else [])
    if v is not None: a.append(float(v))
    return a

def dump_geo(sk):
    out = []
    internal = {c.First for c in sk.Constraints if c.Type == "InternalAlignment"}   # helpers: not compared
    for i, g in enumerate(sk.Geometry):
        if i in internal and type(g).__name__ in ("Circle", "GeomPoint", "Point"):
            continue
        n = type(g).__name__
        if n == "LineSegment": out.append({"t": "line", "p1": [g.StartPoint.x, g.StartPoint.y], "p2": [g.EndPoint.x, g.EndPoint.y]})
        elif n == "Circle": out.append({"t": "circle", "c": [g.Center.x, g.Center.y], "r": g.Radius})
        elif n == "ArcOfCircle":
            sp, ep = [g.StartPoint.x, g.StartPoint.y], [g.EndPoint.x, g.EndPoint.y]
            if g.Axis.z < 0: sp, ep = ep, sp   # clockwise arc: list its ends counter-clockwise, as sketch arcs run
            out.append({"t": "arc", "c": [g.Center.x, g.Center.y], "r": g.Radius, "s": sp, "e": ep})
        elif n == "GeomPoint" or n == "Point": out.append({"t": "point", "p": [g.X, g.Y]})
        elif n == "Ellipse": out.append({"t": "ellipse", "c": [g.Center.x, g.Center.y], "a": g.MajorRadius, "b": g.MinorRadius, "rot": g.AngleXU})
        elif n == "ArcOfEllipse": out.append({"t": "arcOfEllipse", "c": [g.Center.x, g.Center.y], "a": g.MajorRadius, "b": g.MinorRadius,
                                              "rot": g.AngleXU, "s": [g.StartPoint.x, g.StartPoint.y], "e": [g.EndPoint.x, g.EndPoint.y]})
        elif n == "BSplineCurve": out.append({"t": "bspline", "poles": [[q.x, q.y] for q in g.getPoles()]})
        else: out.append({"t": n})
    return out

def pole_circles(sk, geo):
    """exposeInternalGeometry, then the control circle of each pole, in pole order."""
    if not any(c.Type == "InternalAlignment" and c.Second == geo for c in sk.Constraints):
        sk.exposeInternalGeometry(geo)
        sk.solve()
    poles = sk.Geometry[geo].getPoles()
    circles = [c.First for c in sk.Constraints if c.Type == "InternalAlignment" and c.Second == geo
               and type(sk.Geometry[c.First]).__name__ == "Circle"]
    return [min(circles, key=lambda i: (sk.Geometry[i].Center - p).Length) for p in poles]

def via_point(sk, g1, g2, perpendicular):
    """SketcherGui::makeTangentToEllipseviaNewPoint / makeTangentToArcOfEllipseviaNewPoint and the
    Perpendicular command's line-ellipse branch, as the GUI runs them."""
    kind = lambda g: type(sk.Geometry[g]).__name__
    if perpendicular:
        if kind(g1) == "LineSegment": g1, g2 = g2, g1
    elif kind(g2) == "Ellipse" or (kind(g1) != "Ellipse" and kind(g2) == "ArcOfEllipse"): g1, g2 = g2, g1
    e, o = sk.Geometry[g1], sk.Geometry[g2]
    if perpendicular: towards = o.StartPoint
    elif kind(g2) == "LineSegment": towards = V(0, 0, 0)    # FreeCAD leaves center2 unset for lines
    else: towards = o.Center
    d = towards - e.Center
    phi = math.atan2(e.XAxis.y, e.XAxis.x)
    t = math.atan2(d.y, d.x) - phi
    a, b = e.MajorRadius, e.MinorRadius
    P = V(e.Center.x + a * math.cos(t) * math.cos(phi) - b * math.sin(t) * math.sin(phi),
          e.Center.y + a * math.cos(t) * math.sin(phi) + b * math.sin(t) * math.cos(phi), 0)
    pid = sk.addGeometry(Part.Point(P), True)
    sk.addConstraint(Sketcher.Constraint("PointOnObject", pid, 1, g1))
    sk.addConstraint(Sketcher.Constraint("PointOnObject", pid, 1, g2))
    sk.addConstraint(Sketcher.Constraint("PerpendicularViaPoint" if perpendicular else "TangentViaPoint", g1, g2, pid, 1))

def gui_drag(sk, g, at, delta):
    """ViewProviderSketch's edge drag: lines, ellipses and arcs of ellipse move relatively (only
    their held parameters: line ends, the conic centre), circles and arcs absolutely through the
    grabbed point, B-splines by the control points of the knot span under the cursor
    (Sketch::initBSplinePieceMove; the poles' control circles stand in for it in Python)."""
    geo = sk.Geometry[g]; kind = type(geo).__name__
    if kind in ("Circle", "ArcOfCircle"): sk.moveGeometry(g, 0, at + delta, False)
    elif kind != "BSplineCurve": sk.moveGeometry(g, 0, delta, True)
    else:
        poles, deg = geo.getPoles(), geo.Degree
        if len(poles) <= deg + 1: idx = list(range(len(poles)))
        else:
            u = geo.parameter(at)
            knots, mults = geo.getKnots(), geo.getMultiplicities()
            upper = next((i for i, k in enumerate(knots) if k > u), len(knots) - 1)
            start = 0
            for i in range(1, len(mults)):
                if i == upper: break
                start += mults[i]
            idx = [(start + k) % len(poles) for k in range(deg + 1)]
        circles = pole_circles(sk, g)
        sk.moveGeometries([(circles[i], 3) for i in idx], delta, True)

def run_case(case, doc, r):
    """Builds the case in a new sketch of doc, applies its constraints and operation; returns the sketch."""
    sk = doc.addObject("Sketcher::SketchObject", "S")
    for g in case["geo"]: sk.addGeometry(make_geo(g), False)
    r["rejected"] = []
    for c in case["cons"]:
        try: sk.addConstraint(Sketcher.Constraint(c["type"], *args_for(c)))
        except Exception as e: r["rejected"].append(f'{c["type"]}: {e}')
    sk.solve()
    op = case["op"]
    k = op["kind"]
    move = getattr(sk, "movePoint", None) or sk.moveGeometry   # renamed in FreeCAD 1.1
    if k == "move":
        # Absolute target, like a mouse drag in the GUI (relative=True would translate every
        # held parameter, the arc centre included, which no interactive drag does).
        if op.get("delta"): move(op["geo"], op["pos"], sk.getPoint(op["geo"], op["pos"]) + V(*op["delta"], 0), False)
        else: move(op["geo"], op["pos"], V(*op["to"], 0), False)
    elif k == "split": sk.split(op["geo"], V(*op["at"], 0))
    elif k == "trim": sk.trim(op["geo"], V(*op["at"], 0))
    elif k == "extend": sk.extend(op["geo"], float(op["inc"]), op["pos"])
    elif k == "symmetric": sk.addSymmetric(op["list"], op["geo"], op["pos"])
    elif k == "fillet": sk.fillet(op["geo"], op["pos"], float(op["r"]), True, False)
    elif k == "pole":   # B-spline control point = centre of FreeCAD's control circle (internal geometry)
        circ = pole_circles(sk, op["geo"])[op["pole"]]
        if op["action"] == "distanceX": sk.addConstraint(Sketcher.Constraint("DistanceX", circ, 3, float(op["value"])))
        else: move(circ, 3, sk.getPoint(circ, 3) + V(*op["delta"], 0), False)
    elif k == "viaPoint": via_point(sk, op["geo"], op["geo2"], op.get("perpendicular", False))
    elif k == "drag": gui_drag(sk, op["geo"], V(*op["at"], 0), V(*op["delta"], 0))
    elif k == "chamfer": sk.fillet(op["geo"], op["pos"], float(op["r"]), True, False, True)
    elif k == "offset":   # FreeCAD's offset tool uses OpenCascade's makeOffset2D (Arc join)
        edges = [g.toShape() for g in sk.Geometry]
        shape = Part.Wire(Part.__sortEdges__(edges)) if len(edges) > 1 else edges[0]
        if not shape.isClosed() and len(edges) == 1: shape = Part.Wire(edges)
        off = shape.makeOffset2D(op["d"] if op["outward"] else -op["d"], op.get("join", 0), False, False, False)
        for e in off.Edges:
            c = e.Curve
            if type(c).__name__ in ("Line", "LineSegment"):
                sk.addGeometry(Part.LineSegment(e.Vertexes[0].Point, e.Vertexes[-1].Point), False)
            elif len(e.Vertexes) == 1: sk.addGeometry(Part.Circle(c.Center, V(0, 0, 1), c.Radius), False)
            else: sk.addGeometry(Part.Arc(e.Vertexes[0].Point, e.valueAt((e.FirstParameter + e.LastParameter) / 2), e.Vertexes[-1].Point), False)
    return sk

if __name__ == "__main__" or os.environ.get("OUT") and not os.environ.get("CV"):
    results = []
    for n, case in enumerate(json.load(open(os.environ["CASES"]))):
        r = {"name": case["name"], "op": case["op"]["kind"]}
        doc = App.newDocument("case%d" % n)   # a fresh document per case: no state carried over
        try:
            sk = run_case(case, doc, r)
            r["solve"] = sk.solve()
            r["geo"] = dump_geo(sk)
            r["cons"] = [[c.Type, c.First, c.FirstPos, c.Second, c.SecondPos, c.Third, c.ThirdPos] for c in sk.Constraints]
            r["redundant"] = list(sk.RedundantConstraints)
            r["conflicting"] = list(sk.ConflictingConstraints)
            r["malformed"] = list(getattr(sk, "MalformedConstraints", []))
            r["version"] = ".".join(App.Version()[:3])
        except Exception as e:
            r["error"] = str(e)
        results.append(r)
        App.closeDocument(doc.Name)
    json.dump(results, open(os.environ["OUT"], "w"))
    print("done", len(results))
