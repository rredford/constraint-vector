// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#pragma once
#include "Sketch.h"
#include <QJsonObject>
#include <QPainterPath>
#include <QRectF>
#include <QString>

struct ExportOptions {
    double margin = 1.0;          // mm around the drawing (SVG/PDF)
    double strokeWidth = 0.25;    // mm (SVG/PDF)
    QString stroke = "#000000";   // SVG/PDF line colour
    bool includeConstruction = false;
    bool includeHidden = false;   // geometry in hidden groups
    bool mergePaths = true;       // SVG: connected lines/arcs become one <path> (closed when they loop)
    bool points = true;           // points as filled dots as wide as the line width (SVG/PDF), POINT entities (DXF)
    bool areas = true;            // SVG: every enclosed area as a closed white shape under the outlines, to colour (m35)

    QJsonObject toJson() const;
    static ExportOptions fromJson(const QJsonObject &o);
};

// Radius of exported point dots in mm: half the line width, so a dot is exactly as wide as a line.
double exportPointRadius(const Sketch &s, const ExportOptions &o);

enum class ExportFormat { Svg, Dxf, Pdf, Fcstd };
ExportFormat formatForPath(const QString &path);

// One drawable piece in export order. Chains are connected lines/arcs (for merged SVG paths).
struct ExportSeg {
    Geo geo;
    bool reversed = false;        // walk end -> start
    QPointF from() const;
    QPointF to() const;
};
struct ExportChain {
    QVector<ExportSeg> segs;
    bool closed = false;
    int group = 1;
};

QVector<const Geo *> exportedPoints(const Sketch &s, const ExportOptions &o);   // points to draw as dots
QVector<const Geo *> exportedGeometry(const Sketch &s, const ExportOptions &o);
QRectF exportBounds(const Sketch &s, const ExportOptions &o);   // exact, sketch coordinates (mm, Y up)
QVector<ExportChain> buildChains(const QVector<const Geo *> &geos);
// One element as a painter path in sketch coordinates (curves as cubic Beziers, text as outlines).
QPainterPath exportPath(const Geo &g);

QString exportSvg(const Sketch &s, const ExportOptions &o = {});
QString exportDxf(const Sketch &s, const ExportOptions &o = {});
bool writeTextFile(const QString &path, const QString &text, QString *error);
// SVG and DXF need only QtCore. PDF needs QtGui: see PdfExport.h.
bool exportCoreFile(const Sketch &s, const QString &path, const ExportOptions &o, QString *error);
