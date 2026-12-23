// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
// cv-export [options] in.(cov|FCStd|svg|dxf) out.(svg|dxf|pdf) : solve and export without the GUI.
// Options: --margin MM  --stroke MM  --color #RRGGBB  --construction  --no-merge  --no-points  --no-areas
// Without options, the export settings saved in the sketch are used.
#include "FcstdExport.h"
#include "PdfExport.h"
#include "Solver.h"
#include "FcstdImport.h"
#include "Import2D.h"
#include <QGuiApplication>
#include <cstdio>
#include <cstring>

int main(int argc, char **argv)
{
    // Fonts (text elements) and PDF need QtGui; run headless.
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    static char arg0[] = "cv-export";
    static char *gargv[] = {arg0, nullptr};
    int gargc = 1;
    QGuiApplication app(gargc, gargv);
    QStringList files;
    QVector<QPair<QString, QString>> opts;
    for (int i = 1; i < argc; ++i) {
        QString a = argv[i];
        if ((a == "--margin" || a == "--stroke" || a == "--color") && i + 1 < argc) opts.push_back({a, argv[++i]});
        else if (a == "--construction" || a == "--no-merge" || a == "--no-points" || a == "--no-areas") opts.push_back({a, ""});
        else if (a.startsWith("--")) { std::fprintf(stderr, "unknown option %s\n", argv[i]); return 2; }
        else files << a;
    }
    if (files.size() != 2) {
        std::fprintf(stderr, "usage: cv-export [--margin MM] [--stroke MM] [--color #RRGGBB] [--construction] [--no-merge] [--no-points] [--no-areas] in.(cov|FCStd|svg|dxf) out.(svg|dxf|pdf|FCStd)\n");
        return 2;
    }
    Sketch s;
    QString err;
    if (files[0].endsWith(".fcstd", Qt::CaseInsensitive)) {   // FreeCAD file: all sketches, merged at the origin
        QVector<FcSketch> sk;
        if (!readFcstd(files[0], &sk, &err)) { std::fprintf(stderr, "%s\n", qPrintable(err)); return 1; }
        QStringList log;
        for (const FcSketch &f : sk) { for (const QString &l : f.log) log << f.label + ": " + l; mergeImported(s, f, &log); }
        for (const QString &l : log) std::fprintf(stderr, "note: %s\n", qPrintable(l));
    } else if (files[0].endsWith(".svg", Qt::CaseInsensitive) || files[0].endsWith(".dxf", Qt::CaseInsensitive)) {
        ImportedDrawing d;   // drawing -> drawing conversion (e.g. DXF to SVG)
        if (!importDrawingFile(files[0], &d, &err)) { std::fprintf(stderr, "%s\n", qPrintable(err)); return 1; }
        for (const QString &l : d.log) std::fprintf(stderr, "note: %s\n", qPrintable(l));
        s = d.sketch;
    } else if (!s.load(files[0], &err)) { std::fprintf(stderr, "%s\n", qPrintable(err)); return 1; }
    if (!Solver::solve(s).ok) std::fprintf(stderr, "warning: sketch did not solve; exporting as saved\n");
    ExportOptions o = ExportOptions::fromJson(s.exportSettings);
    for (auto &[k, v] : opts) {
        if (k == "--margin") o.margin = v.toDouble();
        else if (k == "--stroke") o.strokeWidth = v.toDouble();
        else if (k == "--color") o.stroke = v;
        else if (k == "--construction") o.includeConstruction = true;
        else if (k == "--no-merge") o.mergePaths = false;
        else if (k == "--no-points") o.points = false;
        else if (k == "--no-areas") o.areas = false;
    }
    if (files[1].endsWith(".fcstd", Qt::CaseInsensitive)) {   // FreeCAD 26.3 sketch
        QStringList notes;
        if (!writeFcstd(s, files[1], &err, &notes)) { std::fprintf(stderr, "%s\n", qPrintable(err)); return 1; }
        for (const QString &l : notes) std::fprintf(stderr, "note: %s\n", qPrintable(l));
        return 0;
    }
    if (formatForPath(files[1]) == ExportFormat::Pdf) {
        if (!exportPdfFile(s, files[1], o, &err)) { std::fprintf(stderr, "%s\n", qPrintable(err)); return 1; }
        return 0;
    }
    if (!exportCoreFile(s, files[1], o, &err)) { std::fprintf(stderr, "%s\n", qPrintable(err)); return 1; }
    return 0;
}
