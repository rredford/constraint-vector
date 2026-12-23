#!/usr/bin/env python3
# Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
# SPDX-FileCopyrightText: 2026 rredford
"""Colours the SVG exported from face.cov: one fill/stroke per group (the sketch's groups become
<g id="..."> elements in the export). Usage: colorize.py face.svg face-color.svg"""
import re, sys

FILL = {   # group: (fill, stroke, stroke width)
    "neck": ("#d49a76", "#6b3f2a", 0.6),
    "shirt": ("#2f5d8a", "#1b3550", 0.6),
    "collar": ("none", "#1b3550", 0.6),
    "ear": ("#e6b08c", "#6b3f2a", 0.6),
    "ear_detail": ("none", "#8a5640", 0.5),
    "skin": ("#efc19e", "#6b3f2a", 0.6),
    "hair": ("#4a2f1e", "#2a1a10", 0.6),
    "hair_strands": ("none", "#6e4a33", 0.6),
    "eyebrows": ("#3b2516", "#2a1a10", 0.4),
    "eye_whites": ("#f7f3ee", "#6b3f2a", 0.4),
    "irises": ("#4f86b0", "#23435c", 0.35),
    "pupils": ("#111111", "none", 0),
    "highlights": ("#ffffff", "none", 0),
    "eyelids": ("none", "#5a3726", 0.55),
    "nose": ("none", "#8a5640", 0.55),
    "nostrils": ("#7a3f30", "none", 0),
    "lip_upper": ("#b5625a", "#7a3b33", 0.4),
    "lip_lower": ("#c97769", "#7a3b33", 0.4),
    "mouth": ("none", "#5c2a24", 0.6),
    "folds": ("none", "#b07a5c", 0.5),
}

svg = open(sys.argv[1]).read()
def repl(m):
    gid = m.group(1)
    fill, stroke, w = FILL.get(gid, ("none", "#000000", 0.5))
    return f'<g id="{gid}" fill="{fill}" fill-rule="evenodd" stroke="{stroke}" stroke-width="{w}" stroke-linecap="round" stroke-linejoin="round">'
svg = re.sub(r'<g id="([^"]+)"[^>]*>', repl, svg)
# light background behind everything
vb = re.search(r'viewBox="0 0 ([\d.]+) ([\d.]+)"', svg)
svg = svg.replace("</svg>", "</svg>", 1)
svg = re.sub(r'(<svg[^>]*>\n)', r'\1  <rect width="%s" height="%s" fill="#e9eef2"/>\n' % (vb.group(1), vb.group(2)), svg, count=1)
open(sys.argv[2], "w").write(svg)
print("wrote", sys.argv[2])
