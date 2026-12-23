#!/usr/bin/env python3
# Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
# SPDX-FileCopyrightText: 2026 rredford
"""Compares FreeCAD and Constraint Vector results case by case.
Geometry is matched as an unordered set; after an operation (split, trim, mirror, ...) the
resulting constraints must also be the same (type and references).
Usage: compare.py fc.json cv.json [tolerance] [--equivalent=reference/equivalent.json]"""
import json, sys, collections, math
args = [a for a in sys.argv[1:] if not a.startswith("--equivalent=")]
eqfile = [a.split("=", 1)[1] for a in sys.argv[1:] if a.startswith("--equivalent=")]
fc = json.load(open(args[0])); cv = json.load(open(args[1]))
TOL = float(args[2]) if len(args) > 2 else 1e-4
EQ = json.load(open(eqfile[0])) if eqfile else {}
EQUIV = set(EQ.get("cases", []))           # verified equally valid shapes (under-constrained)
FCBUG = set(EQ.get("freecad_malformed", []))  # FreeCAD makes a malformed constraint; we make the valid one
KNOWN = EQ.get("known", {})                    # differences understood and planned (reason given)

def coords(g):
    t = g["t"]
    if t == "line": return [*g["p1"], *g["p2"]]
    if t == "circle": return [*g["c"], g["r"]]
    if t == "arc": return [*g["c"], g["r"], *g["s"], *g["e"]]
    if t == "point": return [*g["p"]]
    if t in ("ellipse", "arcOfEllipse"):   # foci (unordered) instead of the axis angle (defined up to 180 deg)
        c = math.sqrt(max(0.0, g["a"] ** 2 - g["b"] ** 2)); d = (math.cos(g["rot"]) * c, math.sin(g["rot"]) * c)
        f = sorted([(g["c"][0] + d[0], g["c"][1] + d[1]), (g["c"][0] - d[0], g["c"][1] - d[1])])
        out = [*g["c"], g["a"], g["b"], *f[0], *f[1]]
        return out + ([*g["s"], *g["e"]] if t == "arcOfEllipse" else [])
    if t == "bspline": return [x for p in g["poles"] for x in p]
    return []

def match(a, b):
    """Greedy matching; returns (missing in cv, extra in cv, worst distance among matched)."""
    left = list(b); missing = []; worst = 0
    for g in a:
        best, bi = None, -1
        for i, h in enumerate(left):
            if h["t"] != g["t"] or len(coords(g)) != len(coords(h)): continue
            ca, cb = coords(g), coords(h)
            if g["t"] == "line":   # a line reversed is the same line
                d = min(max(abs(x - y) for x, y in zip(ca, cb)), max(abs(x - y) for x, y in zip(ca, cb[2:] + cb[:2])))
            else:
                d = max(abs(x - y) for x, y in zip(ca, cb))
            if best is None or d < best: best, bi = d, i
        if best is None: missing.append(g["t"]); continue
        worst = max(worst, best); left.pop(bi)
    return missing, [h["t"] for h in left], worst

SYMM = {"coincident", "equal", "parallel", "perpendicular", "tangent"}
def key(t, refs):
    return (t, tuple(sorted(refs) if t in SYMM else refs))
def fc_cons(r):
    return collections.Counter(key(c[0][0].lower() + c[0][1:], [(c[i], c[i + 1]) for i in (1, 3, 5) if c[i] != -2000]) for c in r["cons"])
def cv_cons(r):
    return collections.Counter(key(c[0], [(c[i], c[i + 1]) for i in range(1, len(c), 2)]) for c in r.get("refs", []))

ok = 0; equiv = 0; bugs = 0; diffs = []; known_hits = []
for a, b in zip(fc, cv):
    assert a["name"] == b["name"]
    name = a["name"]
    if "error" in a:
        diffs.append((name, "FreeCAD refused: " + a["error"][:80] + " | cv: " + b.get("opFailed", "did it")))
        continue
    notes = []
    if b.get("rejected"): notes.append("cv rejected constraint: " + "; ".join(b["rejected"]))
    if a.get("rejected"): notes.append("FC rejected constraint: " + "; ".join(a["rejected"]))
    if b.get("opFailed"): notes.append("cv op failed: " + b["opFailed"])
    fcbug = name in FCBUG   # listed after checking by hand: FreeCAD's constraint is malformed or not applied
    if (a["solve"] != 0 and not fcbug) or b["solve"] != 0: notes.append(f'solve FC={a["solve"]} cv={b["solve"]}')
    fr, fcn = len(a.get("redundant", [])), len(a.get("conflicting", []))
    if (fr > 0) != (b["redundant"] > 0) or (fcn > 0) != (b["conflicting"] > 0):
        notes.append(f'diagnosis FC redundant={fr} conflicting={fcn} | cv redundant={b["redundant"]} conflicting={b["conflicting"]}')
    if (a.get("op", "none") != "none" or b.get("op", "none") != "none") and a.get("op") not in ("offset", "pole", "drag"):   # offset: tool not scriptable; pole/drag: FreeCAD adds control circles
        A, B = fc_cons(a), cv_cons(b)
        if A != B and not fcbug: notes.append(f"constraints differ: FC-only {dict(A - B)} cv-only {dict(B - A)}")
    miss, extra, worst = match(a["geo"], b["geo"])
    if miss or extra: notes.append(f"element sets differ: FC-only {miss} cv-only {extra}")
    elif worst > TOL and not fcbug:   # FreeCAD failed: its geometry is not a reference
        if name in EQUIV and not notes: equiv += 1; continue
        notes.append(f"geometry differs by up to {worst:.4g}")
    if notes and name in KNOWN: known_hits.append(name); continue
    if notes: diffs.append((name, " | ".join(notes)))
    elif fcbug: bugs += 1
    else: ok += 1
extra = []
if EQUIV: extra.append(f"{equiv} equally valid alternative shapes")
if FCBUG: extra.append(f"{bugs} where FreeCAD makes a malformed or conflicting constraint")
if known_hits: extra.append(f"{len(known_hits)} known difference(s) still to do: " + ", ".join(known_hits))
print(f"{ok}/{len(fc)} cases identical (tolerance {TOL})" + ("; " + ", ".join(extra) if extra else ""))
for n, d in diffs: print(f"- {n}: {d}")
sys.exit(1 if diffs else 0)
