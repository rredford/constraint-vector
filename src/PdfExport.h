// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#pragma once
#include "Export.h"

// Vector PDF at true scale: page = drawing + margin (mm). Needs a QGuiApplication.
bool exportPdfFile(const Sketch &s, const QString &path, const ExportOptions &o, QString *error);
bool exportAnyFile(const Sketch &s, const QString &path, const ExportOptions &o, QString *error);
