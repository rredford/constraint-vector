# Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
# SPDX-FileCopyrightText: 2026 rredford
# Checks files written by "Save as FreeCAD file" (or cv-export x.FCStd) in FreeCAD itself.
#   for f in robot/robot face2/face2 parametric; do build/cv-export examples/$f.cov /tmp/out/$(basename $f).FCStd; done
#   freecadcmd tests/freecad_files/check_fcstd_export.py      (reads every .FCStd in $CV_FCSTD_DIR, default /tmp/out)
# Each file must open, recompute with no errors, solve with no conflicting, redundant or malformed
# constraints, and keep its geometry where we wrote it (FreeCAD re-solves it on opening). With
# FreeCAD 26.3 every example is also fully constrained there, as it is here (1.1.2 has no texts:
# robot and face2, which have some, show their letters as free curves there).
import FreeCAD as App, glob, os, sys

folder = os.environ.get('CV_FCSTD_DIR', '/tmp/out')
bad = 0
for path in sorted(glob.glob(os.path.join(folder, '*.FCStd'))):
    name = os.path.basename(path)
    doc = App.openDocument(path)
    sk = doc.getObject('Sketch')
    before = [g.copy() for g in sk.Geometry]
    status = sk.solve()
    doc.recompute()
    def pts(g):
        out = []
        for a in ('StartPoint', 'EndPoint', 'Center'):
            if hasattr(g, a): v = getattr(g, a); out.append((v.x, v.y))
        if hasattr(g, 'X') and hasattr(g, 'Y') and not out: out.append((g.X, g.Y))
        return out
    move = 0.0
    for a, b in zip(before, sk.Geometry):
        for p, q in zip(pts(a), pts(b)): move = max(move, abs(p[0] - q[0]), abs(p[1] - q[1]))
    problems = []
    if status != 0: problems.append('solve %d' % status)
    if 'Invalid' in sk.State or 'Error' in sk.State: problems.append('state %s' % sk.State)
    for what in ('ConflictingConstraints', 'RedundantConstraints', 'MalformedConstraints'):
        if list(getattr(sk, what, [])): problems.append('%s %s' % (what, list(getattr(sk, what))))
    if move > 1e-4: problems.append('moved %g' % move)
    if not sk.FullyConstrained: problems.append('not fully constrained')
    print('%-24s %s (geometry %d, constraints %d, moved %.2g)' % (name, 'OK' if not problems else 'FAIL ' + '; '.join(problems), len(sk.Geometry), sk.ConstraintCount, move))
    bad += bool(problems)
    App.closeDocument(doc.Name)
print('%d file(s) failed' % bad if bad else 'all files OK')
