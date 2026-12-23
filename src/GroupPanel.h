// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#pragma once
#include "Sketch.h"
#include <QSet>
#include <QWidget>

class QCheckBox;
class QTreeWidget;

// Groups: show/hide, edit on/off, rename, active group (bold) for new geometry, and group actions.
class GroupPanel : public QWidget {
    Q_OBJECT
public:
    explicit GroupPanel(QWidget *parent = nullptr);
    // done: groups that are fully constrained (names green, as FreeCAD's fully constrained colour)
    void refresh(const Sketch &s, const QSet<int> &done = {});

signals:
    void setActive(int group);
    void setVisible(int group, bool on);
    void setEditable(int group, bool on);
    void editOnly(int group);   // edit off for every other group
    void editAll();
    void setEditActiveOnly(bool on);
    void rename(int group, const QString &name);
    void addGroup();
    void removeGroup(int group);
    void selectAll(int group);
    void moveSelectionHere(int group);
    void transform(int group);
    void showOnly(int group);   // hide every other group
    void showAll();
    // Put a group at `index` in the list (0 = top = drawn first, at the back of the SVG export).
    void moveGroup(int group, int index);

private:
    int currentGroup() const;
    int currentRow() const;
    void moveCurrent(int delta, bool toEnd = false);
    QTreeWidget *m_tree;
    QCheckBox *m_editActiveOnly;
    bool m_updating = false;
};
