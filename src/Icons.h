// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#pragma once
#include "Sketch.h"
#include <QIcon>
#include <QPixmap>

// FreeCAD Sketcher icons (bundled as Qt resources).
namespace Icons {
QIcon get(const QString &name);                        // e.g. "Constraint_Horizontal"
QPixmap pixmap(const QString &name, int px, const QColor &tint = QColor()); // cached; tint recolours
QString forConstraint(const Constraint &c);           // icon name for a constraint
}
