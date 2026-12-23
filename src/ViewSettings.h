// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#pragma once
#include <QColor>
#include <QString>
#include <QVector>

// Look of the sketch canvas. Saved per user (QSettings), not per sketch.
// Defaults follow FreeCAD's Sketcher (dark theme).
struct ViewSettings {
    // Canvas
    QColor background, gridMinor, gridMajor, axisH, axisV, origin;
    // Geometry
    QColor geometry, fullyConstrained, construction, constructionDone, vertex;
    QColor preselect, select, conflict;
    // Constraints
    QColor dimension, dimensionReference, dimensionFormula, constraintNumber;
    QColor iconTint;            // invalid = keep FreeCAD's icon colours
    // Sizes
    int iconSize = 16;          // px
    double dimensionTextPt = 10;
    double numberTextPt = 8;
    double lineWidth = 2;       // px, geometry
    double vertexSize = 3;      // px, radius

    static ViewSettings defaults();
    static ViewSettings &current();   // the active settings (loaded at start)
    void load();
    void save() const;

    // For the settings dialog: every colour with a label and group.
    struct ColorEntry { const char *group; const char *label; QColor ViewSettings::*field; };
    static const QVector<ColorEntry> &colorEntries();
};

inline const ViewSettings &S() { return ViewSettings::current(); }

// Sketcher behaviour (Preferences > Sketcher). Saved per user (QSettings).
struct SketcherPrefs {
    bool autoConstraints = true;         // FreeCAD's Autoconstraints: tie clicks / dropped points to what they land on
    bool dragAutoConstraints = true;     // FreeCAD 26.3: also when dropping a dragged point
    int dragAutoConstraintDelay = 400;   // ms the point must rest before the suggestion shows (FreeCAD's default)
    int bsplineInfo = 31;                // B-spline information overlays (SketchView::BSplineInfo flags; all on, as FreeCAD)
    int dimensionRadius = 0;             // Dimension tool, circles and arcs: 0 auto (circle diameter, arc radius), 1 diameter, 2 radius (FreeCAD)
    static SketcherPrefs load();
    void save() const;
};
