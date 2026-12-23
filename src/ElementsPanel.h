// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#pragma once
#include "Sketch.h"
#include "Solver.h"
#include <QWidget>

class QTreeWidget;

// List of all geometry: id, name (editable), type, group, construction, constrained state.
// Selection is kept in sync with the canvas.
class ElementsPanel : public QWidget {
    Q_OBJECT
public:
    explicit ElementsPanel(QWidget *parent = nullptr);
    void refresh(const Sketch &s, const SolveResult &r);
    void setSelection(const QVector<int> &geoIds);   // from the canvas

signals:
    void selected(const QVector<int> &geoIds);       // to the canvas
    void rename(int geoId, const QString &name);
    void toggleConstruction();
    void deleteSelected();

protected:
    void keyPressEvent(class QKeyEvent *e) override;

private:
    QTreeWidget *m_tree;
    class QCheckBox *m_onlyShown, *m_extended;
    class QLabel *m_total = nullptr;   // the element count (numbers have gaps: deleted ones are not reused)
    const Sketch *m_last = nullptr;
    SolveResult m_lastResult;
    bool m_updating = false;
};
