// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#pragma once
#include "Sketch.h"
#include <QStringList>

// Writes the sketch as a FreeCAD .FCStd file: one Sketcher::SketchObject with every element and
// constraint, and (when there are parameters) an App::VarSet "Parameters" holding them, with the
// formulas rewritten for FreeCAD (parameters -> Parameters.name, named dimensions ->
// .Constraints.name, ';' between arguments). FreeCAD rebuilds the shape when it opens the file.
// notes: what could not be written (texts, and the constraints on them; group structure).
bool writeFcstd(const Sketch &sketch, const QString &path, QString *error, QStringList *notes = nullptr);
QByteArray fcstdDocumentXml(const Sketch &sketch, QStringList *notes = nullptr);   // for tests
