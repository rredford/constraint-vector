// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
// Text elements as vector outlines (sketch coordinates, Y up). Needs a QGuiApplication (fonts).
#pragma once
#include "Sketch.h"
#include <QLineF>
#include <QPainterPath>

namespace TextPath {
QPainterPath outline(const Geo &g);          // glyph outlines, placed at the anchor
QPolygonF frame(const Geo &g);               // rotated bounding box (4 corners)
double distance(const Geo &g, QPointF p);   // 0 inside the box, else distance to it
bool available();                            // fonts usable (a QGuiApplication exists)
// FreeCAD 26.3: fit the text's bounding box to its handle line (height mode: the handle goes up
// from the box's bottom-left corner, its length = the box height; width mode: along the bottom,
// length = width). Sets g.p1 / g.r / g.rot.
void placeOnHandle(Geo &g, const Geo &handle);
// The handle (start, end) that holds the text where it is now.
QLineF handleFor(const Geo &g, bool heightMode);
}
