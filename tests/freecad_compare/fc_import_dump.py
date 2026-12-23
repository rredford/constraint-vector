# Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
# SPDX-FileCopyrightText: 2026 rredford
"""FreeCAD side of the import comparison: imports each file with FreeCAD's own importers
(importSVG.insert for SVG, Import.readDXF for DXF) and writes every edge as sampled points.
Run with freecadcmd. Environment: FILES (paths separated by ':'), OUT (json)."""
import os, json
import FreeCAD as App, Part

def edges_of(doc):
    out = []
    for o in doc.Objects:
        sh = getattr(o, "Shape", None)
        if sh is None or sh.isNull(): continue
        # skip compounds that just repeat their children (a Part::Compound of other objects)
        if o.TypeId == "Part::Compound": continue
        if not getattr(o, "Visibility", True): continue   # e.g. DXF block definitions, hidden SVG elements
        for e in sh.Edges:
            try:
                pts = e.discretize(Deflection=0.002)
            except Exception:
                continue
            out.append({"t": type(e.Curve).__name__, "pts": [[p.x, p.y] for p in pts]})
    return out

res = {}
for n, path in enumerate(os.environ["FILES"].split(":")):
    doc = App.newDocument("i%d" % n)
    try:
        if path.lower().endswith(".svg"):
            import importSVG
            importSVG.insert(path, doc.Name)
        else:
            import Import
            Import.readDXF(path, doc.Name)
        doc.recompute()
        res[path] = edges_of(doc)
    except Exception as ex:
        res[path] = {"error": str(ex)}
    App.closeDocument(doc.Name)
json.dump(res, open(os.environ["OUT"], "w"))
print("dumped", len(res))
