// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#pragma once
#include "Sketch.h"
#include "Solver.h"
#include <QWidget>

class QTreeWidget;
class QLabel;

// Lists constraints with their value and state. Double-click edits a dimension.
class ConstraintPanel : public QWidget {
    Q_OBJECT
public:
    explicit ConstraintPanel(QWidget *parent = nullptr);
    void refresh(const Sketch &s, const SolveResult &r);
    void select(int id);   // from a click on the canvas (0 = none)
    QVector<int> selectedIds() const;
    void setShowHidden(bool on) { m_showHidden = on; }
    void setSelectedGeometry(const QVector<int> &geoIds);   // for the "associated with selected elements" filter
    bool filtered(const Sketch &s, const Constraint &c) const;   // true: the filter leaves it out

signals:
    void highlight(int id);
    void editValue(int id);
    void toggleDriving(int id);
    void rename(int id, const QString &name);
    void remove(int id);
    void setHidden(const QVector<int> &ids, bool hidden);
    void setActive(const QVector<int> &ids, bool active);
    void hideAllChanged(bool on);   // override: draw no constraints on the sketch (flags unchanged)
    void setVisible(const QSet<int> &visibleIds);   // "Display only filtered constraints" (FreeCAD)

protected:
    void keyPressEvent(class QKeyEvent *e) override;

private:
    int currentId() const;
    QTreeWidget *m_tree;
    QLabel *m_status;
    bool m_showHidden = false;
    class QCheckBox *m_hideAll, *m_onlyShown, *m_filterOn;
    class QListWidget *m_filterList;
    class QToolButton *m_filterButton;
    class QAction *m_trackFilter, *m_hideInternal, *m_extended;
    QSet<int> m_selectedGeo;
    QSet<int> m_selectionFilter;   // "Selected constraints": the constraints selected now (FreeCAD)
    void updateSelectionFilter();
    void filterItemChanged(class QListWidgetItem *it);
    void filterChanged();
    void applyTracking();
    const Sketch *m_last = nullptr;
    SolveResult m_lastResult;
};
