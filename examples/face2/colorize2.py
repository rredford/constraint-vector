#!/usr/bin/env python3
# Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
# SPDX-FileCopyrightText: 2026 rredford
"""Colours the SVG exported from face2.cov: one fill/stroke per group (the sketch's groups become
<g id="..."> elements in the export), as done for face.cov. Usage: colorize2.py face2.svg face2-color.svg"""
import re, sys

STYLE = {   # group: (fill, stroke, stroke width, extra attributes)
    "hair_back": ("#5a2e1a", "#3a1c10", 0.6, ""),
    "neck": ("#e8b48f", "#9a6247", 0.5, ""),
    "top": ("#3f7d6e", "#24493f", 0.6, ""),
    "necklace": ("none", "#c9a227", 0.9, ""),
    "pendant": ("#e0b93b", "#9c7a17", 0.5, ""),
    "initial": ("#7a5c0e", "none", 0, ""),
    "ears": ("#efbf9b", "#9a6247", 0.5, ""),
    "skin": ("#f3c6a5", "#9a6247", 0.6, ""),
    "blush": ("#e88a86", "none", 0, ' fill-opacity="0.35"'),
    "freckles": ("#a8643f", "none", 0, ' fill-opacity="0.75"'),
    "hair_front": ("#6b3820", "#3a1c10", 0.6, ""),
    "hair_strands": ("none", "#9a5a35", 0.7, ""),
    "earrings": ("none", "#d4ad32", 1.1, ""),
    "eyebrows": ("#4a2414", "#3a1c10", 0.3, ""),
    "eye_whites": ("#fbf7f2", "#9a6247", 0.35, ""),
    "irises": ("#5b8f4e", "#2f5228", 0.35, ""),
    "pupils": ("#121212", "none", 0, ""),
    "highlights": ("#ffffff", "none", 0, ""),
    "eyelids": ("none", "#2a1710", 0.9, ""),
    "lower_lids": ("none", "#b9846a", 0.45, ""),
    "creases": ("none", "#b07458", 0.5, ""),
    "nose": ("none", "#a8694b", 0.55, ""),
    "nostrils": ("#8a4a38", "none", 0, ""),
    "lip_upper": ("#c4565e", "#8e3a40", 0.35, ""),
    "lip_lower": ("#d66a70", "#8e3a40", 0.35, ""),
    "mouth": ("none", "#6e2a2e", 0.6, ""),
    "folds": ("none", "#c08a6a", 0.5, ""),
}

svg = open(sys.argv[1]).read()
def repl(m):
    gid = m.group(1)
    fill, stroke, w, extra = STYLE.get(gid, ("none", "#000000", 0.5, ""))
    return (f'<g id="{gid}" fill="{fill}" fill-rule="evenodd" stroke="{stroke}" stroke-width="{w}" '
            f'stroke-linecap="round" stroke-linejoin="round"{extra}>')
svg = re.sub(r'<g id="([^"]+)"[^>]*>', repl, svg)
vb = re.search(r'viewBox="0 0 ([\d.]+) ([\d.]+)"', svg)
svg = re.sub(r'(<svg[^>]*>\n)', r'\1  <rect width="%s" height="%s" fill="#f1ece4"/>\n' % (vb.group(1), vb.group(2)), svg, count=1)
open(sys.argv[2], "w").write(svg)
print("wrote", sys.argv[2])
