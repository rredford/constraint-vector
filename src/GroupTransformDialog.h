// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#pragma once
#include <QDialog>
#include <QPointF>

class QDoubleSpinBox;
class QRadioButton;

// Move / rotate a whole group.
class GroupTransformDialog : public QDialog {
    Q_OBJECT
public:
    GroupTransformDialog(const QString &groupName, int links, QWidget *parent = nullptr);
    QPointF offset() const;
    double angleRad() const;
    bool aboutOrigin() const;

private:
    QDoubleSpinBox *m_dx, *m_dy, *m_angle;
    QRadioButton *m_center, *m_origin;
};
