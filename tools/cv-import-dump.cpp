// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
// cv-import-dump in.(svg|dxf) out.json : imports a drawing and writes every (non-construction)
// element as a sampled polyline, for comparison with FreeCAD's own importers
// (tests/freecad_compare/import_compare.py).
#include "Import2D.h"
#include "Curves.h"
#include <QGuiApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <cstdio>

int main(int argc, char **argv)
{
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    if (argc != 3) { std::fprintf(stderr, "usage: cv-import-dump in.(svg|dxf) out.json\n"); return 2; }
    ImportedDrawing d;
    QString err;
    ImportOptions o;
    o.ellipseHelpers = false;
    if (!importDrawingFile(argv[1], &d, &err, o)) { std::fprintf(stderr, "%s\n", qPrintable(err)); return 1; }
    static const char *names[] = {"line", "circle", "arc", "point", "ellipse", "arcOfEllipse", "bspline", "text"};
    QJsonArray out;
    for (const Geo &g : d.sketch.geometry) {
        if (g.construction || g.type == Geo::Point || g.type == Geo::Text) continue;
        QJsonArray pts;
        for (const QPointF &p : Curves::polyline(g, 0.002)) pts.append(QJsonArray{p.x(), p.y()});
        out.append(QJsonObject{{"t", names[g.type]}, {"pts", pts}});
    }
    QFile f(argv[2]);
    if (!f.open(QIODevice::WriteOnly)) return 1;
    f.write(QJsonDocument(out).toJson(QJsonDocument::Compact));
    for (const QString &l : d.log) std::fprintf(stderr, "note: %s\n", qPrintable(l));
    return 0;
}
