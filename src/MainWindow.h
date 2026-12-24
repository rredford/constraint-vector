// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#pragma once
#include "Sketch.h"
#include <QByteArray>
#include <QMainWindow>
#include <QVector>

class SketchView;
class QLabel;
class QActionGroup;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow();
    bool openFile(const QString &path);
    void importFreeCAD(const QString &path);
    void offerRecovery();   // after a crash: offer the unsaved work it left

protected:
    void closeEvent(QCloseEvent *) override;

private:
    void newFile();
    void open();
    bool save();
    bool saveAs();
    bool maybeSave();
    void undo();
    void redo();
    void pushUndo();
    void setCurrentFile(const QString &path);
    void updateTitle();
    void rebuildRecentMenu();   // File > Open Recent: the last 5 files that still exist
    QString dialogDir() const;   // where file dialogs start: the open file's folder, else the last one used

    Sketch m_sketch;
    SketchView *m_view;
    QLabel *m_coords;
    QLabel *m_dof;
    QVector<QAction *> m_dimensionActions;   // icons follow the reference mode
    QActionGroup *m_tools;
    QVector<QPair<QAction *, int>> m_bsInfoActions;   // View > B-spline information (action, flag)
    QAction *m_autoConstraintsAction = nullptr;
    void applySketcherPrefs(const struct SketcherPrefs &p);
    QString m_path;
    class QMenu *m_recentMenu = nullptr;
    class UpdateChecker *m_updates = nullptr;
public:
    void checkForUpdatesOnStart();
    void desktopIntegrationOnStart();   // m41: an AppImage offers the menu entry once (main, after the window shows)
    void desktopIntegrationDialog();    // m41: Help > Desktop integration…   // m40: once a day, if switched on (main, after the window shows)
private:
    bool m_dirty = false;
    class QTimer *m_recoveryTimer = nullptr;   // writes the recovery file a second after a change
    QVector<QByteArray> m_undo, m_redo;   // JSON snapshots of the whole sketch
};
