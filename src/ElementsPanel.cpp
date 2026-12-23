// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#include "ElementsPanel.h"
#include "Icons.h"
#include <QHeaderView>
#include <QKeyEvent>
#include <QMenu>
#include <QHBoxLayout>
#include <QLabel>
#include <QSettings>
#include <QSet>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QCheckBox>
#include <QScrollBar>

enum Col { ColId, ColName, ColType, ColGroup, ColState };

static QString iconFor(const Geo &g)
{
    switch (g.type) {
    case Geo::Line: return "Sketcher_CreateLine";
    case Geo::Circle: return "Sketcher_CreateCircle";
    case Geo::Arc: return "Sketcher_CreateArc";
    case Geo::Point: return "Sketcher_CreatePoint";
    case Geo::Ellipse: return "Sketcher_CreateEllipseByCenter";
    case Geo::ArcOfEllipse: return "Sketcher_CreateElliptical_Arc";
    case Geo::BSpline: return "Sketcher_CreateBSpline";
    case Geo::ArcOfHyperbola: return "Sketcher_CreateHyperbolic_Arc";
    case Geo::ArcOfParabola: return "Sketcher_CreateParabolic_Arc";
    case Geo::Text: return "Sketcher_CreateText";
    }
    return {};
}

ElementsPanel::ElementsPanel(QWidget *parent) : QWidget(parent)
{
    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(4, 4, 4, 4);
    m_tree = new QTreeWidget(this);
    m_tree->setHeaderLabels({"#", "Name", "Type", "Group", "State"});
    m_tree->setRootIsDecorated(false);
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tree->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    m_tree->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_tree->header()->setSectionResizeMode(ColName, QHeaderView::Stretch);
    m_tree->setToolTip("Click to select (Ctrl/Shift for more). Double-click the name to rename.");
    m_onlyShown = new QCheckBox("Shown groups only", this);
    m_onlyShown->setToolTip("List only the elements of the groups being shown.");
    m_extended = new QCheckBox("Extended information", this);
    m_extended->setToolTip("FreeCAD's extended naming: the type with its FreeCAD edge number and index, and Construction or Internal.");
    m_extended->setChecked(QSettings("ConstraintVector", "ConstraintVector").value("elements/extended", false).toBool());
    auto *row = new QHBoxLayout;
    row->addWidget(m_onlyShown);
    row->addWidget(m_extended);
    row->addStretch();
    m_total = new QLabel(this);
    m_total->setObjectName("elementsTotal");
    m_total->setToolTip("How many elements there are. Their numbers have gaps: a deleted element's number is not used again.");
    row->addWidget(m_total);
    lay->addLayout(row);
    lay->addWidget(m_tree);
    connect(m_onlyShown, &QCheckBox::toggled, this, [this] { if (m_last) refresh(*m_last, m_lastResult); });
    connect(m_extended, &QCheckBox::toggled, this, [this](bool on) {
        QSettings("ConstraintVector", "ConstraintVector").setValue("elements/extended", on);
        if (m_last) refresh(*m_last, m_lastResult);
    });

    connect(m_tree, &QTreeWidget::itemSelectionChanged, this, [this] {
        if (m_updating) return;
        QVector<int> ids;
        for (QTreeWidgetItem *it : m_tree->selectedItems()) ids << it->data(0, Qt::UserRole).toInt();
        emit selected(ids);
    });
    connect(m_tree, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *it, int col) {
        if (m_updating || col != ColName) return;
        const int id = it->data(0, Qt::UserRole).toInt();
        const QString name = it->text(ColName).trimmed();
        QTimer::singleShot(0, this, [this, id, name] { emit rename(id, name); });   // deferred: handler rebuilds the list
    });
    connect(m_tree, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        if (m_tree->selectedItems().isEmpty()) return;
        QMenu m;
        m.addAction("Rename", [this] { if (auto *it = m_tree->currentItem()) m_tree->editItem(it, ColName); });
        m.addAction("Toggle construction", [this] { emit toggleConstruction(); });
        m.addSeparator();
        m.addAction("Delete", [this] { emit deleteSelected(); });
        m.exec(m_tree->viewport()->mapToGlobal(pos));
    });
}

void ElementsPanel::keyPressEvent(QKeyEvent *e)
{
    if (e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) emit deleteSelected();
    else QWidget::keyPressEvent(e);
}

void ElementsPanel::refresh(const Sketch &s, const SolveResult &r)
{
    m_last = &s;
    m_lastResult = r;
    m_updating = true;
    int listed = 0;
    const int scroll = m_tree->verticalScrollBar()->value();
    QSet<int> keep;
    for (QTreeWidgetItem *it : m_tree->selectedItems()) keep.insert(it->data(0, Qt::UserRole).toInt());
    m_tree->clear();
    const bool many = s.groups.size() > 1;
    m_tree->setColumnHidden(ColGroup, !many);
    int edgeNo = 0;   // FreeCAD's EdgeN: position in the list, from 1
    QSet<int> internal;   // ellipse axes and foci, B-spline knot points
    for (const Constraint &c : s.constraints) if (c.type == Constraint::InternalAlignment && !c.refs.isEmpty()) internal.insert(c.refs[0].geo);
    for (const Geo &g : s.geometry) {
        auto *it = new QTreeWidgetItem(m_tree);
        it->setData(0, Qt::UserRole, g.id);
        it->setText(ColId, QString::number(g.id));
        it->setText(ColName, g.name);
        if (m_extended->isChecked()) {   // FreeCAD: Line(Edge3#ID2)-Construction / -Internal
            ++edgeNo;
            QString t = Sketch::typeLabel(g) + QString("(Edge%1#ID%2)").arg(edgeNo).arg(edgeNo - 1);
            if (internal.contains(g.id)) t += "-Internal";
            else if (g.construction) t += "-Construction";
            it->setText(ColType, t);
        } else it->setText(ColType, Sketch::typeLabel(g) + (g.construction ? " (construction)" : ""));
        it->setIcon(ColType, Icons::get(iconFor(g)));
        if (const Group *gr = s.group(g.group)) it->setText(ColGroup, gr->name);
        const bool done = r.isGeoConstrained(g.id);
        it->setText(ColState, done ? "fixed" : "free");
        it->setForeground(ColState, done ? QColor(0x00, 0xAA, 0x7F) : palette().text().color());
        Qt::ItemFlags f = it->flags() | Qt::ItemIsEditable;
        if (!s.isEditable(g.id)) {   // hidden group, or edit off
            f &= ~(Qt::ItemIsSelectable | Qt::ItemIsEditable);
            for (int c = 0; c <= ColState; ++c) it->setForeground(c, palette().placeholderText().color());
            it->setToolTip(ColName, s.isVisible(g.id) ? "In a group with edit off" : "In a hidden group");
            if (s.isFrozen(g.id)) it->setText(ColState, "");
        }
        it->setFlags(f);
        if (keep.contains(g.id)) it->setSelected(true);
        const bool show = !m_onlyShown->isChecked() || s.isVisible(g.id);
        it->setHidden(!show);
        listed += show;
    }
    m_total->setText(QString("%1 elements").arg(s.geometry.size()));
    m_onlyShown->setText(m_onlyShown->isChecked() ? QString("Shown groups only (%1 of %2)").arg(listed).arg(s.geometry.size())
                                                  : QString("Shown groups only"));
    m_tree->doItemsLayout();
    m_tree->verticalScrollBar()->setValue(scroll);
    m_updating = false;
}

void ElementsPanel::setSelection(const QVector<int> &ids)
{
    m_updating = true;
    m_tree->clearSelection();
    QTreeWidgetItem *first = nullptr;
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem *it = m_tree->topLevelItem(i);
        if (ids.contains(it->data(0, Qt::UserRole).toInt())) { it->setSelected(true); if (!first) first = it; }
    }
    if (first) m_tree->scrollToItem(first);
    m_updating = false;
}
