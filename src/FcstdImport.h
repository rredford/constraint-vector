// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#pragma once
#include "Sketch.h"
#include <QStringList>

// Reads Sketcher::SketchObject sketches from a FreeCAD .FCStd file (no FreeCAD needed).
// Each sketch is converted in its own local coordinates (placement/attachment is ignored).
struct FcSketch {
    QString name;          // internal name, e.g. "Sketch001"
    QString label;         // user label
    Sketch sketch;         // converted geometry + constraints (single group)
    int sourceGeometry = 0, sourceConstraints = 0;
    QStringList log;       // what could not be converted
};

bool readFcstd(const QString &path, QVector<FcSketch> *sketches, QString *error);

// Adds an imported sketch to `target` as a new group named after the sketch label.
// Ids are renumbered; dimension names that clash get the label as prefix ("Sketch001.width").
void mergeImported(Sketch &target, const FcSketch &src, QStringList *log);

// One FreeCAD constraint (FreeCAD numbering: geometry index, -1/-2 axes, positions 0..3, -2000 = none)
// added to `sk`, where FreeCAD geometry index i is our element id i + 1. Used by tests and import.
bool addFreeCADConstraint(Sketch &sk, int type, double value, int f, int fp, int s, int sp, int t, int tp, QString *why);
