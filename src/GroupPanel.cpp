// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#include "GroupPanel.h"
#include "ViewSettings.h"
#include <QCheckBox>
#include <functional>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QMenu>
#include <QPushButton>
#include <QTimer>
#include <QTreeWidget>
#include <QScrollBar>
#include <QVBoxLayout>
#include <QDropEvent>
#include <QMimeData>
#include <QShortcut>
#include <QToolButton>

namespace {
// The list with drag and drop of whole rows: a drop asks to move the group, the panel is then
// rebuilt from the sketch (Qt itself moves nothing, so the list always shows the sketch's order).
class GroupTree : public QTreeWidget {
public:
    std::function<void(int group, int index)> onMove;
    using QTreeWidget::QTreeWidget;
protected:
    // a row of this list (a synthetic drag in the tests has no source, only the list's data)
    bool ours(const QDropEvent *e) const
    {
        return e->source() == this || (!e->source() && e->mimeData()->hasFormat("application/x-qabstractitemmodeldatalist"));
    }
    void dragEnterEvent(QDragEnterEvent *e) override
    {
        if (e->source() == this) QTreeWidget::dragEnterEvent(e);
        else if (ours(e)) e->acceptProposedAction();
        else e->ignore();
    }
    void dragMoveEvent(QDragMoveEvent *e) override
    {
        if (e->source() == this) QTreeWidget::dragMoveEvent(e);   // Qt draws the drop line
        else if (ours(e)) e->acceptProposedAction();
        else e->ignore();
    }
    void dropEvent(QDropEvent *e) override
    {
        QTreeWidgetItem *dragged = currentItem();
        if (!dragged || !ours(e)) { e->ignore(); return; }
        const int from = indexOfTopLevelItem(dragged);
        const QPoint p = e->position().toPoint();
        QTreeWidgetItem *at = itemAt(p);
        int to = topLevelItemCount();   // below the last row
        if (at) {
            const QRect r = visualItemRect(at);
            to = indexOfTopLevelItem(at) + (p.y() >= r.center().y() ? 1 : 0);   // upper or lower half of the row
        }
        if (to > from) --to;   // the row leaves its place first
        e->setDropAction(Qt::IgnoreAction);   // Qt moves nothing: the list is rebuilt from the sketch
        e->accept();
        if (to != from && onMove) { const int g = dragged->data(0, Qt::UserRole).toInt(); QTimer::singleShot(0, this, [this, g, to] { onMove(g, to); }); }
    }
};
}

enum Col { ColShow, ColEdit, ColName, ColCount };

GroupPanel::GroupPanel(QWidget *parent) : QWidget(parent)
{
    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(4, 4, 4, 4);
    auto *tree = new GroupTree(this);
    tree->onMove = [this](int g, int index) { emit moveGroup(g, index); };
    m_tree = tree;
    m_tree->setDragEnabled(true);
    m_tree->setAcceptDrops(true);
    m_tree->setDropIndicatorShown(true);
    m_tree->setDragDropMode(QAbstractItemView::InternalMove);
    m_tree->setHeaderLabels({"Show", "Edit", "Name", "Items"});
    m_tree->headerItem()->setToolTip(ColEdit, "Edit off: drawn plainly, its constraints not shown, nothing can change it.\n"
                                              "Editable geometry can still be constrained to it (it stays fixed).");
    m_editActiveOnly = new QCheckBox("Edit active group only", this);
    m_editActiveOnly->setToolTip("Like separate FreeCAD sketches: only the active group (bold) can be edited.\n"
                                 "Click a group to make it the active one. The others are drawn plainly and can't change,\n"
                                 "but can still be used as references (snap, constrain to them).");
    m_tree->setRootIsDecorated(false);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tree->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_tree->header()->setSectionResizeMode(ColName, QHeaderView::Stretch);
    m_tree->setToolTip("Click a group to make it active: new geometry goes into the active group (bold).\n"
                       "Double-click the name to rename. Right-click for more.\n"
                       "Order: drag a group, or Up / Down (Ctrl+Up / Ctrl+Down). In the SVG export lower groups are drawn on top.");
    auto *row = new QHBoxLayout;
    auto *add = new QPushButton("Add", this), *del = new QPushButton("Remove", this), *mv = new QPushButton("Move/Rotate…", this);
    auto *up = new QToolButton(this), *down = new QToolButton(this);
    up->setArrowType(Qt::UpArrow); down->setArrowType(Qt::DownArrow);
    up->setToolTip("Move the group up (Ctrl+Up): further back in the SVG export");
    down->setToolTip("Move the group down (Ctrl+Down): further to the front in the SVG export");
    up->setObjectName("groupUp"); down->setObjectName("groupDown");
    row->addWidget(add); row->addWidget(del); row->addWidget(mv); row->addStretch(); row->addWidget(up); row->addWidget(down);
    connect(up, &QToolButton::clicked, this, [this] { moveCurrent(-1); });
    connect(down, &QToolButton::clicked, this, [this] { moveCurrent(1); });
    auto *scUp = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Up), m_tree, nullptr, nullptr, Qt::WidgetShortcut);
    auto *scDown = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Down), m_tree, nullptr, nullptr, Qt::WidgetShortcut);
    connect(scUp, &QShortcut::activated, this, [this] { moveCurrent(-1); });
    connect(scDown, &QShortcut::activated, this, [this] { moveCurrent(1); });
    lay->addWidget(m_editActiveOnly);
    lay->addWidget(m_tree);
    lay->addLayout(row);

    connect(add, &QPushButton::clicked, this, &GroupPanel::addGroup);
    connect(m_editActiveOnly, &QCheckBox::toggled, this, [this](bool on) {
        if (!m_updating) QTimer::singleShot(0, this, [this, on] { emit setEditActiveOnly(on); });
    });
    connect(del, &QPushButton::clicked, this, [this] { if (int g = currentGroup()) emit removeGroup(g); });
    connect(mv, &QPushButton::clicked, this, [this] { if (int g = currentGroup()) emit transform(g); });
    connect(m_tree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem *it, int col) {
        const int g = it->data(0, Qt::UserRole).toInt();
        if (col == ColName || col == ColCount) QTimer::singleShot(0, this, [this, g] { emit setActive(g); });
    });
    connect(m_tree, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *it, int col) {
        if (m_updating) return;
        // Emit later: the handlers rebuild this list, which must not happen while Qt is still
        // delivering this item's change (that deleted the item under Qt's feet: crash).
        const int g = it->data(0, Qt::UserRole).toInt();
        const bool on = it->checkState(col) == Qt::Checked;
        const QString name = it->text(ColName).trimmed();
        QTimer::singleShot(0, this, [this, g, col, on, name] {
            if (col == ColShow) emit setVisible(g, on);
            else if (col == ColEdit) emit setEditable(g, on);
            else if (col == ColName) emit rename(g, name);
        });
    });
    connect(m_tree, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        int g = currentGroup();
        if (!g) return;
        QMenu m;
        m.addAction("Make active (new geometry goes here)", [this, g] { emit setActive(g); });
        m.addAction("Rename", [this] { if (auto *it = m_tree->currentItem()) m_tree->editItem(it, ColName); });
        m.addSeparator();
        m.addAction("Show only this group", [this, g] { QTimer::singleShot(0, this, [this, g] { emit showOnly(g); }); });
        m.addAction("Show all groups", [this] { QTimer::singleShot(0, this, [this] { emit showAll(); }); });
        m.addSeparator();
        m.addAction("Edit only this group", [this, g] { QTimer::singleShot(0, this, [this, g] { emit editOnly(g); }); });
        m.addAction("Edit all groups", [this] { QTimer::singleShot(0, this, [this] { emit editAll(); }); });
        m.addSeparator();
        m.addAction("Select all in this group", [this, g] { emit selectAll(g); });
        m.addAction("Move selected geometry into this group", [this, g] { emit moveSelectionHere(g); });
        m.addAction("Move / rotate group…", [this, g] { emit transform(g); });
        m.addSeparator();
        const int row = currentRow(), last = m_tree->topLevelItemCount() - 1;
        m.addAction("Move up", [this] { moveCurrent(-1); })->setEnabled(row > 0);
        m.addAction("Move down", [this] { moveCurrent(1); })->setEnabled(row < last);
        m.addAction("Move to top (back)", [this] { moveCurrent(-1, true); })->setEnabled(row > 0);
        m.addAction("Move to bottom (front)", [this] { moveCurrent(1, true); })->setEnabled(row < last);
        m.addSeparator();
        m.addAction("Remove group…", [this, g] { emit removeGroup(g); });
        m.exec(m_tree->viewport()->mapToGlobal(pos));
    });
}

int GroupPanel::currentRow() const
{
    auto *it = m_tree->currentItem();
    return it ? m_tree->indexOfTopLevelItem(it) : -1;
}

void GroupPanel::moveCurrent(int delta, bool toEnd)
{
    const int g = currentGroup(), row = currentRow();
    if (!g || row < 0) return;
    const int to = toEnd ? (delta < 0 ? 0 : m_tree->topLevelItemCount() - 1) : row + delta;
    if (to < 0 || to >= m_tree->topLevelItemCount() || to == row) return;
    QTimer::singleShot(0, this, [this, g, to] { emit moveGroup(g, to); });   // the handler rebuilds this list
}

int GroupPanel::currentGroup() const
{
    auto *it = m_tree->currentItem();
    return it ? it->data(0, Qt::UserRole).toInt() : 0;
}

void GroupPanel::refresh(const Sketch &s, const QSet<int> &done)
{
    m_updating = true;
    int keep = currentGroup();
    const int scroll = m_tree->verticalScrollBar()->value();   // a click must not move the list under the cursor
    m_tree->clear();
    m_editActiveOnly->setChecked(s.editActiveOnly);
    for (const Group &g : s.groups) {
        int n = 0;
        for (const Geo &e : s.geometry) if (e.group == g.id) ++n;
        auto *it = new QTreeWidgetItem(m_tree);
        it->setData(0, Qt::UserRole, g.id);
        it->setFlags((it->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsEditable | Qt::ItemIsDragEnabled) & ~Qt::ItemIsDropEnabled);
        it->setCheckState(ColShow, g.visible ? Qt::Checked : Qt::Unchecked);
        it->setCheckState(ColEdit, g.edit ? Qt::Checked : Qt::Unchecked);
        if (s.editActiveOnly) it->setToolTip(ColEdit, "Set by \"Edit active group only\": click a group to edit it");
        it->setText(ColName, g.name);
        it->setText(ColCount, QString::number(n));
        it->setTextAlignment(ColCount, Qt::AlignRight);
        if (g.id == s.activeGroup) {
            QFont f = it->font(ColName); f.setBold(true);
            it->setFont(ColName, f);
            it->setToolTip(ColName, "Active group: new geometry goes here");
        }
        if (done.contains(g.id)) {   // m34 (user's idea): green when this group alone is fully constrained
            it->setForeground(ColName, ViewSettings::current().fullyConstrained);
            it->setToolTip(ColName, (g.id == s.activeGroup ? "Active group: new geometry goes here. " : "") + QString("Fully constrained"));
        }
        if (g.id == keep) m_tree->setCurrentItem(it);
    }
    m_tree->doItemsLayout();
    m_tree->verticalScrollBar()->setValue(scroll);
    m_updating = false;
}
