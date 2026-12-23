# Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
# SPDX-FileCopyrightText: 2026 rredford
"""Compares Constraint Vector's SVG/DXF import with FreeCAD 1.1's own importers.
usage: import_compare.py fc_import.json[.gz] cv_dir [expected.json]
  fc_import.json : output of fc_import_dump.py (FreeCAD); reference/fc_import.json.gz is FreeCAD 1.1.2's
  expected.json  : files known to differ, each with the reason (checked by hand; FreeCAD's deviations)
  cv_dir         : cv-import-dump output for each file, named <basename>.json
For each file both imports are sampled densely; FreeCAD places SVG pages differently (origin and
y direction), so the two point sets are aligned by their bounding boxes first (a pure translation;
the scale must already agree). Reported: the scale ratio of the bounding boxes, and the largest
distance from any sampled point of one import to the curves of the other, both ways (mm)."""
import json, math, os, sys, gzip

def segs(elems):
    out = []
    for e in elems:
        p = e["pts"]
        out += [(p[i], p[i + 1]) for i in range(len(p) - 1)]
        if len(p) == 1: out.append((p[0], p[0]))
    return out

def bbox(elems):
    xs = [q[0] for e in elems for q in e["pts"]]; ys = [q[1] for e in elems for q in e["pts"]]
    return min(xs), min(ys), max(xs), max(ys)

class Grid:
    def __init__(self, segments, cell):
        self.c = cell; self.g = {}
        for s in segments:
            (x0, y0), (x1, y1) = s
            for i in range(int(math.floor(min(x0, x1) / cell)), int(math.floor(max(x0, x1) / cell)) + 1):
                for j in range(int(math.floor(min(y0, y1) / cell)), int(math.floor(max(y0, y1) / cell)) + 1):
                    self.g.setdefault((i, j), []).append(s)
    def dist(self, p, limit):
        i0, j0 = int(math.floor(p[0] / self.c)), int(math.floor(p[1] / self.c))
        best = math.inf
        for r in range(0, int(limit / self.c) + 2):
            for i in range(i0 - r, i0 + r + 1):
                for j in range(j0 - r, j0 + r + 1):
                    if max(abs(i - i0), abs(j - j0)) != r: continue
                    for s in self.g.get((i, j), ()): best = min(best, seg_dist(p, s))
            if best <= r * self.c: break
        return best

def seg_dist(p, s):
    (x0, y0), (x1, y1) = s
    dx, dy = x1 - x0, y1 - y0
    L = dx * dx + dy * dy
    t = 0 if L == 0 else max(0, min(1, ((p[0] - x0) * dx + (p[1] - y0) * dy) / L))
    return math.hypot(p[0] - x0 - t * dx, p[1] - y0 - t * dy)

def one_way(a, b, size):
    g = Grid(segs(b), max(size / 40, 0.2))
    worst = 0
    for e in a:
        pts = e["pts"]
        for p in pts[::max(1, len(pts) // 100)] + pts[-1:]: worst = max(worst, g.dist(p, size))
    return worst

def main():
    fc = json.load(gzip.open(sys.argv[1], "rt") if sys.argv[1].endswith(".gz") else open(sys.argv[1])); cvdir = sys.argv[2]
    expected = json.load(open(sys.argv[3])) if len(sys.argv) > 3 else {}
    rows = []; bad = 0; known = 0
    for path, f in fc.items():
        name = os.path.basename(path)
        cvp = os.path.join(cvdir, name + ".json")
        if isinstance(f, dict) or not os.path.exists(cvp):
            rows.append((name, "FreeCAD error: %s" % f.get("error") if isinstance(f, dict) else "no cv output")); bad += 1; continue
        c = json.load(open(cvp))
        # zero-size pieces (FreeCAD turns r=0 circles into points; SVG says not to draw them)
        tiny = lambda e: (lambda b: max(b[2] - b[0], b[3] - b[1]) < 1e-4)(bbox([e]))
        nf, nc = sum(map(tiny, f)), sum(map(tiny, c))
        f = [e for e in f if not tiny(e)]; c = [e for e in c if not tiny(e)]
        if not f or not c:
            rows.append((name, "empty: FreeCAD %d, cv %d elements" % (len(f), len(c)))); bad += 1; continue
        fb, cb = bbox(f), bbox(c)
        fw, fh, cw, ch = fb[2] - fb[0], fb[3] - fb[1], cb[2] - cb[0], cb[3] - cb[1]
        scale = (cw + ch) / (fw + fh) if fw + fh else 0
        # FreeCAD puts SVG y = -y (page top at 0); we put the page's bottom-left corner at the origin.
        # The page height isn't in either output, so try the shifts that line up a bounding-box edge
        # (or none, as for DXF) and keep the best.
        size = max(cw, ch, 1)
        allp = [q for e in f for q in e["pts"]]
        probe = [{"t": "", "pts": allp[::max(1, len(allp) // 300)]}]
        best = None
        for dx in {0.0, cb[0] - fb[0], cb[2] - fb[2]}:
            for dy in {0.0, cb[1] - fb[1], cb[3] - fb[3]}:
                pr = [{"t": "", "pts": [[q[0] + dx, q[1] + dy] for q in probe[0]["pts"]]}]
                d = one_way(pr, c, size)
                if best is None or d < best[0]: best = (d, dx, dy)
        _, dx, dy = best
        f2 = [{"t": e["t"], "pts": [[q[0] + dx, q[1] + dy] for q in e["pts"]]} for e in f]
        d1, d2 = one_way(f2, c, size), one_way(c, f2, size)
        kinds = {}
        for e in f: kinds[e["t"]] = kinds.get(e["t"], 0) + 1
        ok = max(d1, d2) < 0.01
        if not ok and name in expected: known += 1; rows.append((name, "known: " + expected[name])); continue
        bad += not ok
        rows.append((name, "%s  bbox ratio %.4f  FreeCAD->cv %.4f mm  cv->FreeCAD %.4f mm  (FreeCAD %d edges %s, cv %d)%s"
                     % ("ok  " if ok else "DIFF", scale, d1, d2, len(f), kinds, len(c),
                        "; zero-size skipped: FreeCAD %d, cv %d" % (nf, nc) if nf or nc else "")))
    for n, r in rows: print("%-40s %s" % (n, r))
    print("%d/%d files match within 0.01 mm; %d known FreeCAD differences" % (len(rows) - bad - known, len(rows), known))
    sys.exit(1 if bad else 0)

main()
