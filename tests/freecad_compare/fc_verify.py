# Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
# SPDX-FileCopyrightText: 2026 rredford
"""Cross-check in FreeCAD: for each case, put Constraint Vector's resulting geometry into a sketch
with the constraints FreeCAD itself ends up with (the case's constraints, or what FreeCAD's own
operation produced) and solve. If FreeCAD moves nothing, our answer is an equally valid solution.
Environment: CASES, CV (cv-optest output), OUT."""
import os, json, math
import FreeCAD as App, Part, Sketcher
HERE = os.path.dirname(os.path.abspath(os.environ.get("VERIFY_DIR", "") or __file__))
exec(open(os.path.join(HERE, "fc_runner.py")).read().split("if __name__")[0])

def from_cv(g):
    if g["t"] in ("ellipse", "arcOfEllipse"):
        e = {"t": g["t"], "c": g["c"], "a": g["a"], "b": g["b"], "rot": g["rot"]}
        if g["t"] == "arcOfEllipse":
            cx, cy = g["c"]; ca, sa = math.cos(g["rot"]), math.sin(g["rot"])
            def u(p):
                dx, dy = p[0] - cx, p[1] - cy
                return math.atan2((-sa * dx + ca * dy) / g["b"], (ca * dx + sa * dy) / g["a"])
            a0, a1 = u(g["s"]), u(g["e"])
            while a1 <= a0: a1 += 2 * math.pi
            e["a0"], e["a1"] = a0, a1
        return make_geo(e)
    if g["t"] == "bspline":
        return make_geo({"t": "bspline", "poles": g["poles"], "degree": 3})
    if g["t"] == "arc":
        a0 = math.atan2(g["s"][1] - g["c"][1], g["s"][0] - g["c"][0])
        a1 = math.atan2(g["e"][1] - g["c"][1], g["e"][0] - g["c"][0])
        while a1 <= a0: a1 += 2 * math.pi
        return make_geo({"t": "arc", "c": g["c"], "r": g["r"], "a0": a0, "a1": a1})
    return make_geo(g)

def flat(gs):
    return [x for g in gs for k in ("p1", "p2", "c", "s", "e", "p") if k in g for x in g[k]] + [g["r"] for g in gs if "r" in g]

cases = json.load(open(os.environ["CASES"])); cv = {r["name"]: r for r in json.load(open(os.environ["CV"]))}
out = []
for n, case in enumerate(cases):
    r = cv[case["name"]]
    if "geo" not in r: continue
    doc = App.newDocument("v%d" % n)
    try:
        ref = run_case(case, doc, {})          # FreeCAD's own result: its constraint list
        if len(dump_geo(ref)) != len(r["geo"]): raise RuntimeError("element count differs")
        sk = doc.addObject("Sketcher::SketchObject", "T")
        for g in r["geo"]: sk.addGeometry(from_cv(g), False)
        # B-spline control circles FreeCAD added for the case (pole constraints, drags): add them too
        for b in sorted({c.Second for c in ref.Constraints if c.Type == "InternalAlignment"
                         and type(ref.Geometry[c.First]).__name__ == "Circle"}):
            sk.exposeInternalGeometry(b)
        if len(sk.Geometry) != len(ref.Geometry): raise RuntimeError("internal geometry differs")
        before = dump_geo(sk)
        sk.Constraints = ref.Constraints
        st = sk.solve()
        moved = max([abs(a - b) for a, b in zip(flat(before), flat(dump_geo(sk)))] or [0])
        out.append({"name": case["name"], "solve": st, "moved": moved})
    except Exception as e:
        out.append({"name": case["name"], "error": str(e)})
    App.closeDocument(doc.Name)
json.dump(out, open(os.environ["OUT"], "w")); print("verified", len(out))
