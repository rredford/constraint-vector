// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#pragma once
#include "Sketch.h"
#include <QColor>
#include <QImage>

// Small pictures of a sketch (FCStd import dialog). Needs a QGuiApplication (text outlines).
struct ThumbnailStyle {
    QColor background = Qt::white;
    QColor normal = QColor(0x20, 0x20, 0x20);
    QColor fullyConstrained = QColor(0x1f, 0x9e, 0x3a);   // FreeCAD shows a fully constrained sketch green
    QColor construction = QColor(0x2a, 0x62, 0xd6);
    bool showConstruction = true;
    bool showPoints = true;
    bool showOrigin = false;    // faint axes through (0, 0) when it is in view
    bool constrained = false;   // draw normal geometry in the fully-constrained colour
    double margin = 0.06;       // fraction of the size
};

// The sketch fitted into `size` pixels (Y up, aspect kept), at the device pixel ratio `dpr`.
QImage renderThumbnail(const Sketch &s, QSize size, const ThumbnailStyle &style = {}, qreal dpr = 1.0);
