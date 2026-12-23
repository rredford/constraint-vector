// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#include "GroupTransformDialog.h"
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QRadioButton>
#include <cmath>

GroupTransformDialog::GroupTransformDialog(const QString &name, int links, QWidget *parent) : QDialog(parent)
{
    setWindowTitle("Move / rotate group");
    auto *form = new QFormLayout(this);
    form->addRow(new QLabel(QString("Group <b>%1</b>. Constraints inside the group are kept.").arg(name.toHtmlEscaped()), this));
    auto spin = [this](double lo, double hi, const QString &suffix) {
        auto *s = new QDoubleSpinBox(this); s->setRange(lo, hi); s->setDecimals(4); s->setSuffix(suffix); return s;
    };
    m_dx = spin(-1e6, 1e6, " mm");
    m_dy = spin(-1e6, 1e6, " mm");
    m_angle = spin(-360, 360, " °");
    form->addRow("Move X:", m_dx);
    form->addRow("Move Y:", m_dy);
    form->addRow("Rotate (counter-clockwise):", m_angle);
    m_center = new QRadioButton("group centre", this);
    m_origin = new QRadioButton("origin (0, 0)", this);
    m_center->setChecked(true);
    auto *piv = new QHBoxLayout; piv->addWidget(m_center); piv->addWidget(m_origin);
    form->addRow("Rotate about:", piv);
    if (links > 0) {
        auto *w = new QLabel(QString("<span style='color:#e80'>%1 constraint(s) connect this group to other geometry; "
                                     "they will be removed so the group can move.</span>").arg(links), this);
        w->setWordWrap(true);
        form->addRow(w);
    }
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    form->addRow(bb);
}

QPointF GroupTransformDialog::offset() const { return {m_dx->value(), m_dy->value()}; }
double GroupTransformDialog::angleRad() const { return m_angle->value() * M_PI / 180; }
bool GroupTransformDialog::aboutOrigin() const { return m_origin->isChecked(); }
