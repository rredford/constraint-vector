// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#pragma once
#include "Export.h"
#include <QDialog>

class QDoubleSpinBox;
class QCheckBox;
class QPushButton;

class ExportDialog : public QDialog {
    Q_OBJECT
public:
    ExportDialog(const ExportOptions &o, ExportFormat f, QWidget *parent = nullptr);
    ExportOptions options() const;

private:
    QDoubleSpinBox *m_margin, *m_stroke;
    QPushButton *m_color;
    QCheckBox *m_construction, *m_merge, *m_hidden, *m_points, *m_areas = nullptr;
    QString m_colorName;
};
