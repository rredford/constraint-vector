// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#include "ViewSettings.h"
#include <QSettings>

ViewSettings ViewSettings::defaults()
{
    ViewSettings v;
    // Canvas (FreeCAD dark theme)
    v.background = QColor(0x1F, 0x1F, 0x1F);
    v.gridMinor = QColor(0x36, 0x36, 0x3A);
    v.gridMajor = QColor(0x5E, 0x5C, 0x64);
    v.axisH = QColor(0xB2, 0xB2, 0xB2);
    v.axisV = QColor(0xB2, 0xB2, 0xB2);
    v.origin = QColor(0xF1, 0xF3, 0xF5);
    // Geometry
    v.geometry = QColor(0xF1, 0xF3, 0xF5);
    v.fullyConstrained = QColor(0x00, 0xAA, 0x7F);
    v.construction = QColor(0x33, 0x9A, 0xF0);
    v.constructionDone = QColor(0x92, 0xC6, 0xF0);
    v.vertex = QColor(0xF1, 0xF3, 0xF5);
    v.preselect = QColor(0x0A, 0xC8, 0xFF);      // FreeCAD PreselectColor
    v.select = QColor(0x00, 0xAB, 0xFF);         // FreeCAD SelectColor
    v.conflict = QColor(0xFF, 0x6D, 0x00);       // FreeCAD InvalidSketchColor
    // Constraints
    v.dimension = QColor(0xFA, 0x52, 0x52);
    v.dimensionReference = QColor(0x4C, 0x7D, 0xFF);   // FreeCAD NonDriving (brightened for dark background)
    v.dimensionFormula = QColor(0xFF, 0x7F, 0x26);     // FreeCAD ExprBasedConstrDimColor
    v.constraintNumber = QColor(0xA0, 0xA0, 0xA8);
    v.iconTint = QColor();
    return v;
}

ViewSettings &ViewSettings::current()
{
    static ViewSettings s = [] { ViewSettings v = defaults(); v.load(); return v; }();
    return s;
}

const QVector<ViewSettings::ColorEntry> &ViewSettings::colorEntries()
{
    static const QVector<ColorEntry> e = {
        {"Canvas", "Background", &ViewSettings::background},
        {"Canvas", "Grid (minor)", &ViewSettings::gridMinor},
        {"Canvas", "Grid (major)", &ViewSettings::gridMajor},
        {"Canvas", "Horizontal axis", &ViewSettings::axisH},
        {"Canvas", "Vertical axis", &ViewSettings::axisV},
        {"Canvas", "Origin point", &ViewSettings::origin},
        {"Geometry", "Normal geometry", &ViewSettings::geometry},
        {"Geometry", "Fully constrained", &ViewSettings::fullyConstrained},
        {"Geometry", "Construction", &ViewSettings::construction},
        {"Geometry", "Fully constrained construction", &ViewSettings::constructionDone},
        {"Geometry", "Vertices", &ViewSettings::vertex},
        {"Geometry", "Preselection (hover)", &ViewSettings::preselect},
        {"Geometry", "Selection", &ViewSettings::select},
        {"Geometry", "Conflicting / redundant", &ViewSettings::conflict},
        {"Constraints", "Dimension", &ViewSettings::dimension},
        {"Constraints", "Reference dimension", &ViewSettings::dimensionReference},
        {"Constraints", "Dimension with formula", &ViewSettings::dimensionFormula},
        {"Constraints", "Constraint numbers", &ViewSettings::constraintNumber},
    };
    return e;
}

void ViewSettings::load()
{
    QSettings q("ConstraintVector", "ConstraintVector");
    q.beginGroup("view");
    const ViewSettings d = defaults();
    for (const ColorEntry &e : colorEntries()) {
        QString v = q.value(QString("color/") + e.label).toString();
        this->*e.field = QColor::isValidColorName(v) ? QColor(v) : d.*e.field;
    }
    QString tint = q.value("iconTint").toString();
    iconTint = QColor::isValidColorName(tint) ? QColor(tint) : QColor();
    iconSize = q.value("iconSize", d.iconSize).toInt();
    dimensionTextPt = q.value("dimensionTextPt", d.dimensionTextPt).toDouble();
    numberTextPt = q.value("numberTextPt", d.numberTextPt).toDouble();
    lineWidth = q.value("lineWidth", d.lineWidth).toDouble();
    vertexSize = q.value("vertexSize", d.vertexSize).toDouble();
    q.endGroup();
}

void ViewSettings::save() const
{
    QSettings q("ConstraintVector", "ConstraintVector");
    q.beginGroup("view");
    for (const ColorEntry &e : colorEntries()) q.setValue(QString("color/") + e.label, (this->*e.field).name());
    q.setValue("iconTint", iconTint.isValid() ? iconTint.name() : QString());
    q.setValue("iconSize", iconSize);
    q.setValue("dimensionTextPt", dimensionTextPt);
    q.setValue("numberTextPt", numberTextPt);
    q.setValue("lineWidth", lineWidth);
    q.setValue("vertexSize", vertexSize);
    q.endGroup();
}

SketcherPrefs SketcherPrefs::load()
{
    QSettings st("ConstraintVector", "ConstraintVector");
    SketcherPrefs p;
    p.autoConstraints = st.value("sketcher/autoConstraints", p.autoConstraints).toBool();
    p.dragAutoConstraints = st.value("sketcher/dragAutoConstraints", p.dragAutoConstraints).toBool();
    p.dragAutoConstraintDelay = std::clamp(st.value("sketcher/dragAutoConstraintDelay", p.dragAutoConstraintDelay).toInt(), 0, 5000);
    p.dimensionRadius = std::clamp(st.value("sketcher/dimensionRadius", p.dimensionRadius).toInt(), 0, 2);
    p.bsplineInfo = st.value("view/bsplineInfo", p.bsplineInfo).toInt();
    return p;
}

void SketcherPrefs::save() const
{
    QSettings st("ConstraintVector", "ConstraintVector");
    st.setValue("sketcher/autoConstraints", autoConstraints);
    st.setValue("sketcher/dragAutoConstraints", dragAutoConstraints);
    st.setValue("sketcher/dragAutoConstraintDelay", dragAutoConstraintDelay);
    st.setValue("sketcher/dimensionRadius", dimensionRadius);
    st.setValue("view/bsplineInfo", bsplineInfo);
}
