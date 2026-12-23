// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
// cv-info file.cov : solves the sketch and reports what a script would want to check: degrees of
// freedom, conflicting / redundant / invalid constraints, formula errors, and the elements that
// can still move (per group). Exit code 0 = fully constrained, 1 = not, 2 = error.
#include "Sketch.h"
#include "Solver.h"
#include <QGuiApplication>
#include <QMap>
#include <cstdio>

int main(int argc, char **argv)
{
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    if (argc != 2) { std::fprintf(stderr, "usage: cv-info file.cov\n"); return 2; }
    Sketch s;
    QString err;
    if (!s.load(argv[1], &err)) { std::fprintf(stderr, "%s\n", qPrintable(err)); return 2; }
    const SolveResult r = Solver::solve(s);
    std::printf("%d elements, %d constraints, %d parameters, %d groups\n", int(s.geometry.size()), int(s.constraints.size()),
                int(s.parameters.size()), int(s.groups.size()));
    std::printf("solved: %s   dof: %d\n", r.ok ? "yes" : "NO", r.dof);
    auto list = [](const char *what, const QSet<int> &ids) {
        if (ids.isEmpty()) return;
        QList<int> v(ids.begin(), ids.end());
        std::sort(v.begin(), v.end());
        QStringList t;
        for (int id : v) t << QString::number(id);
        std::printf("%s: %s\n", what, qPrintable(t.join(' ')));
    };
    list("conflicting", r.conflicting);
    list("redundant", r.redundant);
    list("invalid", r.invalid);
    for (auto it = r.exprErrors.begin(); it != r.exprErrors.end(); ++it) std::printf("formula error, constraint %d: %s\n", it.key(), qPrintable(it.value()));
    for (auto it = r.paramErrors.begin(); it != r.paramErrors.end(); ++it) std::printf("formula error, parameter %s: %s\n", qPrintable(it.key()), qPrintable(it.value()));
    QMap<QString, QStringList> free;
    for (const Geo &g : s.geometry)
        if (!r.isGeoConstrained(g.id)) free[s.group(g.group) ? s.group(g.group)->name : QString("?")] << QString::number(g.id);
    for (auto it = free.begin(); it != free.end(); ++it) std::printf("can still move, %s: %s\n", qPrintable(it.key()), qPrintable(it.value().join(' ')));
    const bool full = r.ok && r.fullyConstrained() && r.invalid.isEmpty() && r.exprErrors.isEmpty() && r.paramErrors.isEmpty();
    std::printf("%s\n", full ? "FULLY CONSTRAINED" : "not fully constrained");
    return full ? 0 : 1;
}
