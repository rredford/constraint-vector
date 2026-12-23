// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
// cv-bench file.cov [steps] | --chain N: times drag solving (as the canvas does: one solve per mouse move).
// For each of a few elements (the most constrained ones first) drags a point in small steps and
// prints the average and worst time per solve. Not part of the test run.
#include "Sketch.h"
#include "Solver.h"
#include "SketchTools.h"
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QJsonDocument>
#include <cmath>
#include <cstdio>

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    if (argc < 2) { std::fprintf(stderr, "usage: cv-bench file.cov [steps]\n"); return 2; }
    Sketch s; QString err;
    if (QString(argv[1]) == "--chain" && argc > 2) {
        // A generated test shape: n lines in a zigzag chain, joined end to end, each with a length
        // (free to fold: n + 2 degrees of freedom), and every 4th one tangent to an arc.
        const int n = atoi(argv[2]);
        argv[2] = argv[1];   // no step count from here
        argc = 2;
        int prev = 0;
        for (int i = 0; i < n; ++i) {
            Geo g; g.type = Geo::Line; g.p1 = QPointF(i * 10, (i % 2) * 6); g.p2 = QPointF((i + 1) * 10, ((i + 1) % 2) * 6);
            const int id = s.add(g);
            Constraint c; c.type = Constraint::Distance; c.refs = {Ref{id, Edge}}; c.value = std::hypot(10.0, 6.0); s.addConstraint(c);
            if (prev) { Constraint k; k.type = Constraint::Coincident; k.refs = {Ref{prev, End}, Ref{id, Start}}; s.addConstraint(k); }
            prev = id;
        }
    } else {
        QFile f(argv[1]);
        if (!f.open(QIODevice::ReadOnly)) return 2;
        if (!s.fromJson(QJsonDocument::fromJson(f.readAll()).object(), &err)) { std::fprintf(stderr, "%s\n", qPrintable(err)); return 2; }
    }
    const int steps = argc > 2 ? atoi(argv[2]) : 30;
    QElapsedTimer t; t.start();
    SolveResult r0 = Solver::solve(s);
    std::printf("full solve: %.1f ms (dof %d)\n", t.nsecsElapsed() / 1e6, r0.dof);
    Solver::dragTrustClean = r0.redundant.isEmpty() && r0.conflicting.isEmpty();
    QHash<int, int> uses;
    for (const Constraint &c : s.constraints) for (const Ref &r : c.refs) uses[r.geo]++;
    QVector<int> ids;
    for (const Geo &g : s.geometry) if (g.type == Geo::Line || g.type == Geo::Arc || g.type == Geo::BSpline || g.type == Geo::Circle) ids << g.id;
    std::sort(ids.begin(), ids.end(), [&](int a, int b) { return uses.value(a) > uses.value(b); });
    double total = 0, worst = 0; int n = 0;
    for (int k = 0; k < std::min<qsizetype>(5, ids.size()); ++k) {
        Sketch d = s;
        const Geo *g = d.find(ids[k]);
        const QPointF grab = g->point(Mid);
        double sum = 0, mx = 0;
        for (int i = 1; i <= steps; ++i) {
            const QPointF delta(0.05 * i, 0.03 * i);
            auto targets = Tools::edgeDragTargets(s, ids[k], grab, delta);
            t.restart();
            Solver::solve(d, targets);
            const double ms = t.nsecsElapsed() / 1e6;
            sum += ms; mx = std::max(mx, ms);
        }
        std::printf("drag element %d (%d constraints on it): avg %.2f ms, worst %.2f ms\n", ids[k], uses.value(ids[k]), sum / steps, mx);
        total += sum; worst = std::max(worst, mx); n += steps;
    }
    std::printf("overall: avg %.2f ms, worst %.2f ms per drag step\n", total / std::max(1, n), worst);
    return 0;
}
