// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#include "ParameterPanel.h"
#include "Expression.h"
#include <QHBoxLayout>
#include <QHeaderView>
#include <QMessageBox>
#include <QPushButton>
#include <QTimer>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QCheckBox>
#include <QScrollBar>

ParameterPanel::ParameterPanel(QWidget *parent) : QWidget(parent)
{
    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(4, 4, 4, 4);
    m_table = new QTableWidget(0, 3, this);
    m_table->setHorizontalHeaderLabels({"Name", "Formula", "Value"});
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    m_table->verticalHeader()->hide();
    m_table->setToolTip("Use these names in dimension values, e.g. thickness * 2.\nDouble-click a cell to edit.");
    auto *row = new QHBoxLayout;
    auto *add = new QPushButton("Add", this), *del = new QPushButton("Remove", this);
    row->addWidget(add); row->addWidget(del); row->addStretch();
    m_onlyShown = new QCheckBox("Shown groups only", this);
    m_onlyShown->setToolTip("List only the parameters used by dimensions of the groups being shown\n"
                            "(directly, or through other parameters).");
    lay->addWidget(m_onlyShown);
    lay->addWidget(m_table);
    lay->addLayout(row);
    connect(m_onlyShown, &QCheckBox::toggled, this, [this] { if (m_sketch) refresh(*m_sketch, m_lastResult); });

    connect(add, &QPushButton::clicked, this, [this] {
        if (!m_sketch) return;
        QVector<Parameter> ps = m_sketch->parameters;
        QString n;
        for (int i = 1;; ++i) {
            n = QString("p%1").arg(i);
            double dummy;
            if (!m_sketch->lookupName(n, &dummy)) break;
        }
        ps << Parameter{n, "10", 10};
        emit parametersEdited(ps);
    });
    connect(del, &QPushButton::clicked, this, [this] {
        int r = m_table->currentRow();
        if (!m_sketch || r < 0 || r >= m_sketch->parameters.size()) return;
        QVector<Parameter> ps = m_sketch->parameters;
        ps.removeAt(r);
        emit parametersEdited(ps);
    });
    // Deferred: emitFromTable leads to refresh(), which must not rebuild the table inside cellChanged.
    connect(m_table, &QTableWidget::cellChanged, this, [this] { if (!m_updating) QTimer::singleShot(0, this, [this] { emitFromTable(); }); });
}

void ParameterPanel::emitFromTable()
{
    if (!m_sketch) return;
    QVector<Parameter> ps = m_sketch->parameters;
    for (int r = 0; r < m_table->rowCount() && r < ps.size(); ++r) {
        QString name = m_table->item(r, 0) ? m_table->item(r, 0)->text().trimmed() : QString();
        QString expr = m_table->item(r, 1) ? m_table->item(r, 1)->text().trimmed() : QString();
        if (name != ps[r].name) {
            bool clash = false;
            for (int k = 0; k < ps.size(); ++k) if (k != r && ps[k].name == name) clash = true;
            for (const Constraint &c : m_sketch->constraints) if (c.name == name) clash = true;
            if (!Expr::isValidName(name) || clash) {
                QMessageBox::warning(this, "Parameter name",
                                     clash ? "That name is already used." : Expr::nameProblem(name));
                refresh(*m_sketch, SolveResult{});
                return;
            }
        }
        ps[r].name = name;
        ps[r].expression = expr.isEmpty() ? "0" : expr;
    }
    emit parametersEdited(ps);
}

void ParameterPanel::refresh(const Sketch &s, const SolveResult &r)
{
    m_sketch = &s;
    m_lastResult = r;
    m_updating = true;
    const QSet<QString> used = m_onlyShown->isChecked() ? s.parametersUsedByShownGroups() : QSet<QString>();
    int listed = 0;
    int keep = m_table->currentRow();
    const int scroll = m_table->verticalScrollBar()->value();
    m_table->setRowCount(s.parameters.size());
    for (int i = 0; i < s.parameters.size(); ++i) {
        const Parameter &p = s.parameters[i];
        auto *n = new QTableWidgetItem(p.name), *e = new QTableWidgetItem(p.expression);
        auto *v = new QTableWidgetItem(QString::number(p.value, 'g', 10));
        v->setFlags(v->flags() & ~Qt::ItemIsEditable);
        if (r.paramErrors.contains(p.name)) {
            for (auto *it : {n, e, v}) { it->setForeground(QColor(230, 60, 60)); it->setToolTip(r.paramErrors[p.name]); }
            v->setText("error");
        }
        m_table->setItem(i, 0, n); m_table->setItem(i, 1, e); m_table->setItem(i, 2, v);
        // hidden rows, not left out: rows stay in step with the parameter list (editing relies on it)
        const bool show = !m_onlyShown->isChecked() || used.contains(p.name);
        m_table->setRowHidden(i, !show);
        listed += show;
    }
    m_onlyShown->setText(m_onlyShown->isChecked() ? QString("Shown groups only (%1 of %2)").arg(listed).arg(s.parameters.size())
                                                  : QString("Shown groups only"));
    if (keep >= 0 && keep < m_table->rowCount())
        m_table->setCurrentCell(keep, 0);
    m_table->doItemsLayout();
    m_table->verticalScrollBar()->setValue(scroll);
    m_updating = false;
}
