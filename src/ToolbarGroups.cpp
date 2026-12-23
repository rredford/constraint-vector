// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#include "ToolbarGroups.h"
#include <QAction>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHash>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QSettings>
#include <QToolBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWidgetAction>

ToolbarGroups::ToolbarGroups(QObject *parent) : QObject(parent)
{
    const QStringList saved = QSettings("ConstraintVector", "ConstraintVector").value("toolbar/hidden").toStringList();
    m_hidden = QSet<QString>(saved.begin(), saved.end());
}

QString ToolbarGroups::key(const QAction *a)
{
    QString t = a->text();
    t.remove('&');
    return t;
}

void ToolbarGroups::addToolBar(QToolBar *tb, const QVector<Group> &groups)
{
    Bar b{tb, tb->actions(), groups};
    for (const Group &g : groups) {
        Drop d;
        d.button = new QToolButton(tb);
        d.button->setPopupMode(QToolButton::MenuButtonPopup);
        d.button->setMenu(new QMenu(d.button));
        d.button->setToolTip(g.name);
        d.button->setObjectName("group:" + g.name);
        d.action = new QWidgetAction(tb);
        d.action->setDefaultWidget(d.button);
        for (QAction *a : b.order) if (g.actions.contains(key(a))) d.members << a;
        // The drop-down shows the hidden button used last (remembered between sessions).
        for (QAction *a : d.members)
            connect(a, &QAction::triggered, this, [this, a, name = g.name] {
                if (!m_hidden.contains(key(a))) return;
                m_drops[name].button->setDefaultAction(a);
                QSettings("ConstraintVector", "ConstraintVector").setValue("toolbar/last/" + name, key(a));
            });
        m_drops.insert(g.name, d);
    }
    m_bars << b;
    rebuild();
}

void ToolbarGroups::setHidden(const QSet<QString> &hiddenTexts)
{
    m_hidden = hiddenTexts;
    QStringList l(m_hidden.begin(), m_hidden.end());
    l.sort();
    QSettings("ConstraintVector", "ConstraintVector").setValue("toolbar/hidden", l);
    rebuild();
}

QToolButton *ToolbarGroups::dropDown(const QString &group) const
{
    auto it = m_drops.find(group);
    return it == m_drops.end() || !it->action->isVisible() ? nullptr : it->button;
}

void ToolbarGroups::rebuild()
{
    QSettings st("ConstraintVector", "ConstraintVector");
    for (Bar &b : m_bars) {
        b.tb->clear();   // removes, doesn't delete
        QSet<QString> placed;
        for (QAction *a : b.order) {
            if (!m_hidden.contains(key(a)) || a->isSeparator()) b.tb->addAction(a);
            // After a group's last member: its drop-down, if any member is hidden.
            for (const Group &g : b.groups) {
                Drop &d = m_drops[g.name];
                if (d.members.isEmpty() || d.members.last() != a || placed.contains(g.name)) continue;
                placed << g.name;
                QVector<QAction *> hid;
                for (QAction *m : d.members) if (m_hidden.contains(key(m))) hid << m;
                d.button->menu()->clear();
                for (QAction *m : hid) d.button->menu()->addAction(m);
                d.action->setVisible(!hid.isEmpty());
                if (hid.isEmpty()) continue;
                QAction *def = hid.first();
                const QString last = st.value("toolbar/last/" + g.name).toString();
                for (QAction *m : hid) if (key(m) == last) def = m;
                d.button->setDefaultAction(def);
                b.tb->addAction(d.action);
            }
        }
    }
}

QWidget *ToolbarGroups::dialogFor(QWidget *parent)
{
    auto *dlg = new QDialog(parent);
    dlg->setWindowTitle("Toolbar buttons");
    auto *lay = new QVBoxLayout(dlg);
    auto *info = new QLabel("Untick the buttons you don't use. A group with hidden buttons gets one drop-down button\n"
                            "holding them (it shows the one used last). Shortcuts and menus keep working.", dlg);
    lay->addWidget(info);
    auto *tree = new QTreeWidget(dlg);
    tree->setHeaderHidden(true);
    for (const Bar &b : m_bars) {
        auto *top = new QTreeWidgetItem(tree, {b.tb->windowTitle()});
        QSet<QAction *> grouped;
        for (const Group &g : b.groups) {
            auto *gi = new QTreeWidgetItem(top, {g.name});
            gi->setFlags(gi->flags() | Qt::ItemIsAutoTristate | Qt::ItemIsUserCheckable);
            for (QAction *a : m_drops[g.name].members) {
                auto *it = new QTreeWidgetItem(gi, {key(a)});
                it->setIcon(0, a->icon());
                it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
                it->setCheckState(0, m_hidden.contains(key(a)) ? Qt::Unchecked : Qt::Checked);
                it->setData(0, Qt::UserRole, key(a));
                grouped << a;
            }
        }
        for (QAction *a : b.order) {   // the rest, each on its own
            if (a->isSeparator() || grouped.contains(a) || key(a).isEmpty()) continue;
            auto *it = new QTreeWidgetItem(top, {key(a)});
            it->setIcon(0, a->icon());
            it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
            it->setCheckState(0, m_hidden.contains(key(a)) ? Qt::Unchecked : Qt::Checked);
            it->setData(0, Qt::UserRole, key(a));
        }
    }
    tree->expandAll();
    lay->addWidget(tree);
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::RestoreDefaults, dlg);
    lay->addWidget(bb);
    auto collect = [tree] {
        QSet<QString> h;
        QTreeWidgetItemIterator it(tree);
        for (; *it; ++it) if (!(*it)->data(0, Qt::UserRole).toString().isEmpty() && (*it)->checkState(0) == Qt::Unchecked) h << (*it)->data(0, Qt::UserRole).toString();
        return h;
    };
    connect(bb, &QDialogButtonBox::accepted, dlg, [this, dlg, collect] { setHidden(collect()); dlg->accept(); });
    connect(bb, &QDialogButtonBox::rejected, dlg, &QDialog::reject);
    connect(bb->button(QDialogButtonBox::RestoreDefaults), &QPushButton::clicked, dlg, [tree] {
        QTreeWidgetItemIterator it(tree);
        for (; *it; ++it) if (!(*it)->data(0, Qt::UserRole).toString().isEmpty()) (*it)->setCheckState(0, Qt::Checked);
    });
    dlg->resize(420, 600);
    return dlg;
}
