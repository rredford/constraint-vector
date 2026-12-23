// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
// SVG and DXF import into a sketch (mm, Y up).
//   SVG: <path> (all commands), <line>, <polyline>, <polygon>, <rect> (also rounded), <circle>,
//        <ellipse>, <text> (simple), <g>, <use>, transforms, units/viewBox. Cubic and quadratic
//        Beziers become B-splines (exact); arcs become arcs or arcs of ellipse. Top-level groups
//        (layers) become groups. The page's bottom-left corner is the origin.
//   DXF: LINE, ARC, CIRCLE, ELLIPSE, SPLINE, LWPOLYLINE/POLYLINE (bulges = arcs), POINT, TEXT/MTEXT,
//        INSERT of blocks; layers become groups; $INSUNITS sets the scale.
// Pieces that touch end to end are joined with coincident constraints.
#pragma once
#include "Sketch.h"
#include <QByteArray>
#include <QStringList>

struct ImportedDrawing {
    Sketch sketch;           // groups = layers
    QStringList log;         // what was skipped or approximated
};

struct ImportOptions {
    bool joinEnds = true;    // coincident constraints where ends meet
    double joinTolerance = 1e-5;   // mm (closes rounding gaps left by dropped zero-length pieces)
    bool ellipseHelpers = true;    // add FreeCAD-style axis/focus helpers to ellipses
};

bool importSvg(const QByteArray &data, ImportedDrawing *out, QString *error, const ImportOptions &o = {});
bool importDxf(const QByteArray &data, ImportedDrawing *out, QString *error, const ImportOptions &o = {});
// By file extension (.svg / .dxf).
bool importDrawingFile(const QString &path, ImportedDrawing *out, QString *error, const ImportOptions &o = {});

// Adds every group of `src` to `target` as new groups (ids renumbered). Returns the new geometry ids.
QVector<int> mergeDrawing(Sketch &target, const Sketch &src, const QString &groupPrefix = {});
