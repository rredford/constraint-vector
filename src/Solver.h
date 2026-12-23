// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
// SPDX-FileCopyrightText: FreeCAD contributors (portions ported from FreeCAD's Sketcher)
#pragma once
#include "Sketch.h"
#include <QSet>

// A point the user is dragging toward (low-priority, so real constraints win).
struct DragTarget {
    Ref ref;
    QPointF pos;
};

struct SolveResult {
    bool ok = false;          // solution found and applied
    int status = -1;          // planegcs status (0 = Success, 1 = Converged, 2 = Failed, ...)
    int dof = 0;              // remaining degrees of freedom
    QSet<int> conflicting;    // constraint ids
    QSet<int> redundant;      // constraint ids
    QSet<int> invalid;        // constraint ids whose refs don't fit their type
    QHash<int, QString> exprErrors;          // constraint id -> formula error
    QHash<QString, QString> paramErrors;     // parameter name -> formula error
    QSet<int> freeGeos;       // geometry ids that still have a free parameter
    QSet<qint64> freePoints;  // pointKey(ref) of points that can still move
    QVector<int> dependentParams;   // planegcs dependent parameters, as indices into the unknowns (diagnostics)
    static qint64 pointKey(const Ref &r) { return qint64(r.geo) * 8 + r.pos; }
    bool isGeoConstrained(int geo) const { return !freeGeos.contains(geo); }
    bool isPointConstrained(const Ref &r) const { return !freePoints.contains(pointKey(r)); }
    bool fullyConstrained() const { return dof == 0 && conflicting.isEmpty() && redundant.isEmpty(); }
};

// Groups whose elements are all fixed by constraints and that have no conflicting / redundant
// constraint (m34: their names turn green in the Groups list). Empty groups are not counted.
QSet<int> fullyConstrainedGroups(const Sketch &s, const SolveResult &r);

// Every coordinate finite and within 1e8 mm (results that aren't are never applied).
bool saneGeometry(const Sketch &s);

// Bridges Sketch <-> FreeCAD's planegcs. Stateless: rebuilds the system each call
// (fast enough for interactive sketches of a few hundred elements).
class Solver {
public:
    // Solves the sketch in place. On failure the sketch is left unchanged. skipDiagnosis: no
    // degrees of freedom, redundancy or free-element check (dof is then -1 and the lists empty);
    // for a solve whose diagnosis is known or done later (big sketches after a drag).
    static SolveResult solve(Sketch &sketch, const QVector<DragTarget> &drag = {}, bool skipDiagnosis = false);
    // Solve independent shapes as separate systems (default). Off: one system, as FreeCAD does
    // (used by benchmarks).
    static inline bool splitComponents = true;
    // Drags of shapes with at least this many unknowns try the cursor as an ordinary constraint
    // first (fast); otherwise, or if that fails, FreeCAD's low-priority SQP way.
    static inline bool fastDrag = true;
    static inline int fastDragMinUnknowns = 150;   // small shapes: exactly FreeCAD's drag
    // Set by the canvas for the length of a drag when the sketch had no redundant or conflicting
    // constraints at its start: the drag steps then skip the diagnosis.
    static inline bool dragTrustClean = false;
    // Systems with at least this many unknowns are solved with sparse least-norm DogLeg steps.
    static inline int sparseSolveMinUnknowns = 150;
};
