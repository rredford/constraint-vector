// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#pragma once
#include "Sketch.h"
#include "Solver.h"
#include <QWidget>

class QTableWidget;

// Table of named parameters (name | formula | value) usable in dimension formulas.
class ParameterPanel : public QWidget {
    Q_OBJECT
public:
    explicit ParameterPanel(QWidget *parent = nullptr);
    void refresh(const Sketch &s, const SolveResult &r);

signals:
    void parametersEdited(const QVector<Parameter> &params);   // request: replace the parameter list

private:
    void emitFromTable();
    QTableWidget *m_table;
    class QCheckBox *m_onlyShown;
    SolveResult m_lastResult;
    const Sketch *m_sketch = nullptr;
    bool m_updating = false;
};
