// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#include "ExportDialog.h"
#include <QCheckBox>
#include <QColorDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QPushButton>

ExportDialog::ExportDialog(const ExportOptions &o, ExportFormat f, QWidget *parent) : QDialog(parent)
{
    setWindowTitle(f == ExportFormat::Svg ? "Export SVG" : f == ExportFormat::Dxf ? "Export DXF" : "Export PDF");
    auto *form = new QFormLayout(this);
    m_margin = new QDoubleSpinBox(this);
    m_margin->setRange(0, 1000); m_margin->setDecimals(2); m_margin->setSuffix(" mm"); m_margin->setValue(o.margin);
    m_stroke = new QDoubleSpinBox(this);
    m_stroke->setRange(0.001, 100); m_stroke->setDecimals(3); m_stroke->setSingleStep(0.05); m_stroke->setSuffix(" mm"); m_stroke->setValue(o.strokeWidth);
    m_colorName = o.stroke;
    m_color = new QPushButton(m_colorName, this);
    auto paint = [this] { m_color->setText(m_colorName); m_color->setStyleSheet(QString("background:%1; color:%2").arg(m_colorName, QColor(m_colorName).lightness() > 128 ? "black" : "white")); };
    paint();
    connect(m_color, &QPushButton::clicked, this, [this, paint] {
        QColor c = QColorDialog::getColor(QColor(m_colorName), this, "Line colour");
        if (c.isValid()) { m_colorName = c.name(); paint(); }
    });
    m_construction = new QCheckBox("Include construction geometry", this);
    m_construction->setChecked(o.includeConstruction);
    m_hidden = new QCheckBox("Include hidden groups", this);
    m_hidden->setChecked(o.includeHidden);
    m_merge = new QCheckBox("Join connected lines/arcs into paths (closed shapes become closed paths)", this);
    m_merge->setChecked(o.mergePaths);
    m_areas = new QCheckBox("Enclosed areas as shapes to colour (under the lines, white)", this);
    m_areas->setChecked(o.areas);
    m_areas->setToolTip("Every area closed in by lines and curves becomes its own closed shape, ready to fill in Inkscape.\nShapes are cut only where lines join, not where they cross: overlapping circles stay whole.");
    m_points = new QCheckBox(f == ExportFormat::Dxf ? "Include points" : "Points as dots (as wide as the line)", this);
    m_points->setChecked(o.points);

    if (f != ExportFormat::Dxf) {   // DXF is pure geometry in mm: no page, width or colour
        form->addRow("Margin:", m_margin);
        form->addRow("Line width:", m_stroke);
        form->addRow("Line colour:", m_color);
    } else { m_margin->hide(); m_stroke->hide(); m_color->hide(); }
    form->addRow(m_construction);
    form->addRow(m_hidden);
    if (f == ExportFormat::Svg) { form->addRow(m_merge); form->addRow(m_areas); } else { m_merge->hide(); m_areas->hide(); }
    form->addRow(m_points);
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    form->addRow(bb);
}

ExportOptions ExportDialog::options() const
{
    ExportOptions o;
    o.margin = m_margin->value();
    o.strokeWidth = m_stroke->value();
    o.stroke = m_colorName;
    o.includeConstruction = m_construction->isChecked();
    o.mergePaths = m_merge->isChecked();
    o.includeHidden = m_hidden->isChecked();
    o.points = m_points->isChecked();
    o.areas = m_areas->isChecked();
    return o;
}
