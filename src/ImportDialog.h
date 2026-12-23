// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#pragma once
#include "FcstdImport.h"
#include <QDialog>
#include <QHash>

class QLabel;
class QListWidget;
class QTextBrowser;

// Lists the sketches found in a FreeCAD file, each with a thumbnail; the user ticks which to
// import. The current sketch is shown larger, with its counts and constraint state (solved on
// demand; green when fully constrained, as FreeCAD shows it).
class ImportDialog : public QDialog {
    Q_OBJECT
public:
    ImportDialog(const QString &file, const QVector<FcSketch> &sketches, QWidget *parent = nullptr);
    QVector<int> selected() const;

private:
    void showSketch(int row);
    struct State { bool solved = false; bool full = false; int dof = 0; int conflicting = 0, redundant = 0; };
    State state(int row);

    const QVector<FcSketch> &m_sketches;
    QListWidget *m_list;
    QLabel *m_preview;
    QTextBrowser *m_info;
    QHash<int, State> m_states;
};
