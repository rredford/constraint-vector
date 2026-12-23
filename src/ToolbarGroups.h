// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#pragma once
#include <QObject>
#include <QSet>
#include <QStringList>
#include <QVector>

class QAction;
class QToolBar;
class QToolButton;
class QWidget;
class QWidgetAction;

// Lets the user hide toolbar buttons they don't use (View -> Toolbar buttons...). The buttons are
// in groups (lines, arcs, conics, B-splines, ...); a group with hidden buttons gets one drop-down
// button holding them, which shows the one used last. Hidden buttons keep their shortcuts and
// menu entries (the actions themselves stay; only the toolbar changes).
class ToolbarGroups : public QObject {
    Q_OBJECT
public:
    struct Group { QString name; QStringList actions; };   // action texts, in toolbar order
    explicit ToolbarGroups(QObject *parent = nullptr);
    // Call once a toolbar is complete: remembers its layout. Actions not in any group can be
    // hidden too (each is its own group without a drop-down).
    void addToolBar(QToolBar *tb, const QVector<Group> &groups);
    void setHidden(const QSet<QString> &hiddenTexts);   // saved in the settings; rebuilds the toolbars
    QSet<QString> hidden() const { return m_hidden; }
    QWidget *dialogFor(QWidget *parent);                // the list of buttons with tick boxes
    QToolButton *dropDown(const QString &group) const;  // for tests
    static QString key(const QAction *a);               // the action's text without "&"

private:
    struct Bar { QToolBar *tb; QVector<QAction *> order; QVector<Group> groups; };
    struct Drop { QToolButton *button; QWidgetAction *action; QVector<QAction *> members; };
    void rebuild();
    QVector<Bar> m_bars;
    QHash<QString, Drop> m_drops;   // by group name
    QSet<QString> m_hidden;
};
