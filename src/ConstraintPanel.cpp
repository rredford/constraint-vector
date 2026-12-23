// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#include "ConstraintPanel.h"
#include "Icons.h"
#include <QHeaderView>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QRegularExpression>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QCheckBox>
#include <QScrollBar>
#include <QListWidget>
#include <QSettings>
#include <QToolButton>
#include <QWidgetAction>
#include <cmath>
#include <cstring>

// FreeCAD's constraint filter (ConstraintFilters.h): types grouped as geometric / datums, plus
// named, reference (non-driving) and the special "associated with the selected elements".
namespace {
struct FilterEntry { const char *key; const char *label; int level; int type; };   // type: Constraint::Type, -1 group/special
const FilterEntry kFilters[] = {
    {"all", "All", 0, -1},
    {"geometric", "Geometric", 1, -1},
    {"coincident", "Coincident", 2, Constraint::Coincident},
    {"pointOnObject", "Point on object", 2, Constraint::PointOnObject},
    {"vertical", "Vertical", 2, Constraint::Vertical},
    {"horizontal", "Horizontal", 2, Constraint::Horizontal},
    {"parallel", "Parallel", 2, Constraint::Parallel},
    {"perpendicular", "Perpendicular", 2, Constraint::Perpendicular},
    {"tangent", "Tangent", 2, Constraint::Tangent},
    {"equal", "Equality", 2, Constraint::Equal},
    {"symmetric", "Symmetric", 2, Constraint::Symmetric},
    {"block", "Block", 2, Constraint::Block},
    {"rigidGroup", "Rigid group", 2, Constraint::RigidGroup},
    {"internal", "Internal alignment", 2, Constraint::InternalAlignment},
    {"datums", "Datums", 1, -1},
    {"distanceX", "Horizontal distance", 2, Constraint::DistanceX},
    {"distanceY", "Vertical distance", 2, Constraint::DistanceY},
    {"distance", "Distance", 2, Constraint::Distance},
    {"radius", "Radius", 2, Constraint::Radius},
    {"diameter", "Diameter", 2, Constraint::Diameter},
    {"angle", "Angle", 2, Constraint::Angle},
    {"lock", "Lock", 2, Constraint::Lock},
    {"named", "Named", 1, -1},
    {"reference", "Reference (non-driving)", 1, -1},
    {"selected", "Selected constraints", 0, -1},
    {"associated", "Associated with selected elements", 0, -1},
};
constexpr int kFilterCount = int(sizeof(kFilters) / sizeof(kFilters[0]));
int filterIndex(const char *key) { for (int i = 0; i < kFilterCount; ++i) if (!std::strcmp(kFilters[i].key, key)) return i; return -1; }
// Children of an entry: the following entries with a deeper level.
QVector<int> filterChildren(int i)
{
    QVector<int> out;
    for (int j = i + 1; j < kFilterCount && kFilters[j].level > kFilters[i].level; ++j) out << j;
    return out;
}
} // namespace

ConstraintPanel::ConstraintPanel(QWidget *parent) : QWidget(parent)
{
    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(4, 4, 4, 4);
    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    m_tree = new QTreeWidget(this);
    m_tree->setHeaderLabels({"#", "Name", "Type", "Value"});
    m_tree->headerItem()->setToolTip(0, "Tick = shown on the sketch. Untick to hide a constraint (it still works); "
                                        "Z, Z with nothing selected shows the hidden ones (FreeCAD's virtual space).");
    m_tree->setRootIsDecorated(false);
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tree->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    lay->addWidget(m_status);
    auto *opts = new QHBoxLayout;
    m_hideAll = new QCheckBox("Hide all", this);
    m_hideAll->setToolTip("Draw no constraints on the sketch, whatever their own show/hide ticks say (those are kept).\n"
                          "The constraint you select in this list is still drawn.");
    m_onlyShown = new QCheckBox("Shown groups only", this);
    m_onlyShown->setToolTip("List only constraints on elements of the groups being shown.");
    opts->addWidget(m_hideAll);
    opts->addWidget(m_onlyShown);
    opts->addStretch();
    lay->addLayout(opts);
    // Filter (FreeCAD's): a tick to switch it on, a drop-down list of what to list, and settings.
    QSettings st("ConstraintVector", "ConstraintVector");
    auto *frow = new QHBoxLayout;
    m_filterOn = new QCheckBox("Filter", this);
    m_filterOn->setToolTip("List only the kinds of constraints ticked in the list next to it.");
    m_filterOn->setChecked(st.value("constraintFilter/on", false).toBool());
    m_filterButton = new QToolButton(this);
    m_filterButton->setText("Types");
    m_filterButton->setPopupMode(QToolButton::InstantPopup);
    m_filterList = new QListWidget(this);
    m_filterList->setMinimumHeight(kFilterCount * 18 + 8);
    const QStringList saved = st.value("constraintFilter/types", QStringList{"all"}).toStringList();
    for (int i = 0; i < kFilterCount; ++i) {
        auto *it = new QListWidgetItem(QString(kFilters[i].level * 4, ' ') + kFilters[i].label, m_filterList);
        it->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled);
        it->setData(Qt::UserRole, i);
        const bool on = saved.contains("all") ? kFilters[i].type >= 0 || (kFilters[i].level < 2 && i != filterIndex("associated") && i != filterIndex("selected"))
                                             : saved.contains(kFilters[i].key);
        it->setCheckState(on ? Qt::Checked : Qt::Unchecked);
    }
    auto *menu = new QMenu(m_filterButton);
    auto *wa = new QWidgetAction(menu);
    wa->setDefaultWidget(m_filterList);
    menu->addAction(wa);
    m_filterButton->setMenu(menu);
    m_filterButton->setEnabled(m_filterOn->isChecked());
    auto *settings = new QToolButton(this);
    settings->setText("⚙");
    settings->setToolTip("Filter settings");
    settings->setPopupMode(QToolButton::InstantPopup);
    auto *smenu = new QMenu(settings);
    m_trackFilter = smenu->addAction("Display only filtered constraints");
    m_trackFilter->setCheckable(true);
    m_trackFilter->setChecked(st.value("constraintFilter/track", false).toBool());
    m_trackFilter->setToolTip("The sketch draws only the constraints the filter lists (FreeCAD: sets their visibility).");
    m_hideInternal = smenu->addAction("Hide internal alignment (in list)");
    m_hideInternal->setCheckable(true);
    m_hideInternal->setChecked(st.value("constraintFilter/hideInternal", false).toBool());
    m_extended = smenu->addAction("Extended information (in list)");
    m_extended->setCheckable(true);
    m_extended->setChecked(st.value("constraintFilter/extended", false).toBool());
    m_extended->setToolTip("After each type: the elements and points it uses, as [(element, point)…]; point 0 = the edge, 1 start, 2 end, 3 centre (FreeCAD's numbers).");
    settings->setMenu(smenu);
    frow->addWidget(m_filterOn);
    frow->addWidget(m_filterButton);
    frow->addStretch();
    frow->addWidget(settings);
    lay->addLayout(frow);
    connect(m_filterOn, &QCheckBox::toggled, this, [this](bool on) { m_filterButton->setEnabled(on); filterChanged(); });
    connect(m_filterList, &QListWidget::itemChanged, this, &ConstraintPanel::filterItemChanged);
    connect(m_trackFilter, &QAction::toggled, this, [this] { filterChanged(); });
    connect(m_hideInternal, &QAction::toggled, this, [this] { filterChanged(); });
    connect(m_extended, &QAction::toggled, this, [this] { filterChanged(); });
    connect(m_tree, &QTreeWidget::itemSelectionChanged, this, [this] {   // "Selected constraints" follows the selection
        if (!m_filterOn->isChecked() || m_filterList->item(filterIndex("selected"))->checkState() != Qt::Checked) return;
        updateSelectionFilter();
        if (m_last) QMetaObject::invokeMethod(this, [this] { if (m_last) refresh(*m_last, m_lastResult); }, Qt::QueuedConnection);
    });
    lay->addWidget(m_tree);
    connect(m_hideAll, &QCheckBox::toggled, this, &ConstraintPanel::hideAllChanged);
    connect(m_onlyShown, &QCheckBox::toggled, this, [this] { if (m_last) refresh(*m_last, m_lastResult); });

    connect(m_tree, &QTreeWidget::currentItemChanged, this, [this] { emit highlight(currentId()); });
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this] { if (int id = currentId()) emit editValue(id); });
    connect(m_tree, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *it, int col) {
        if (col != 0) return;
        // ticked = in the space being shown (as FreeCAD's list)
        const bool shownHere = it->checkState(0) == Qt::Checked;
        const int id = it->data(0, Qt::UserRole).toInt();
        QVector<int> ids = selectedIds();
        if (!ids.contains(id)) ids = {id};   // a tick on a selected row applies to the whole selection
        // Applied once Qt has finished with this click: the change rebuilds the list, and the
        // row being clicked must not be deleted while Qt is still handling it.
        const bool hide = m_showHidden ? shownHere : !shownHere;
        QMetaObject::invokeMethod(this, [this, ids, hide] { emit setHidden(ids, hide); }, Qt::QueuedConnection);
    });
    connect(m_tree, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        int id = currentId();
        if (!id) return;
        QVector<int> ids = selectedIds();
        if (!ids.contains(id)) ids = {id};
        const bool off = m_tree->currentItem()->data(0, Qt::UserRole + 1).toBool();
        QMenu m;
        m.addAction(off ? "Activate" : "Deactivate", [this, ids, off] {
            QMetaObject::invokeMethod(this, [this, ids, off] { emit setActive(ids, off); }, Qt::QueuedConnection);
        });
        const bool hide = !m_showHidden;
        m.addAction(m_showHidden ? "Show in the normal view" : "Hide", [this, ids, hide] {
            QMetaObject::invokeMethod(this, [this, ids, hide] { emit setHidden(ids, hide); }, Qt::QueuedConnection);
        });
        m.addSeparator();
        m.addAction("Edit value…", [this, id] { emit editValue(id); });
        m.addAction("Toggle driving / reference", [this, id] { emit toggleDriving(id); });
        m.addAction("Rename…", [this, id] {
            bool ok;
            QString old = m_tree->currentItem()->text(1);
            QString n = QInputDialog::getText(this, "Rename constraint", "Name:", QLineEdit::Normal, old, &ok);
            if (ok) emit rename(id, n.trimmed());
        });
        m.addSeparator();
        m.addAction("Delete", [this, id] { emit remove(id); });
        m.exec(m_tree->viewport()->mapToGlobal(pos));
    });
}

QVector<int> ConstraintPanel::selectedIds() const
{
    QVector<int> out;
    for (QTreeWidgetItem *it : m_tree->selectedItems()) out << it->data(0, Qt::UserRole).toInt();
    return out;
}

int ConstraintPanel::currentId() const
{
    auto *it = m_tree->currentItem();
    return it ? it->data(0, Qt::UserRole).toInt() : 0;
}

void ConstraintPanel::keyPressEvent(QKeyEvent *e)
{
    if ((e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) && currentId()) emit remove(currentId());
    else QWidget::keyPressEvent(e);
}

void ConstraintPanel::refresh(const Sketch &s, const SolveResult &r)
{
    m_last = &s;
    m_lastResult = r;
    int keep = currentId();
    const QVector<int> keepSelected = selectedIds();
    int listed = 0;
    const int scroll = m_tree->verticalScrollBar()->value();   // rebuilding must not move the list under the cursor
    QSignalBlocker block(m_tree);
    m_tree->clear();
    const QHash<int, int> rigidMember = s.rigidHandleMap();
    for (const Constraint &c : s.constraints) {
        QString val;
        if (c.isDimensional()) {
            auto fmt = [](double v) {
                QString t = QString::number(v, 'f', 3);
                while (t.contains('.') && (t.endsWith('0') || t.endsWith('.'))) t.chop(1);
                return t;
            };
            val = c.isAngle() ? fmt(c.value * 180 / M_PI) + "°" : fmt(c.value) + " mm";
            if (!c.expression.isEmpty() && c.driving) val += "  = " + c.expression;
            if (!c.driving) val = "(" + val + ") ref";
        } else if (c.type == Constraint::Lock) {
            val = QString("%1, %2").arg(c.value, 0, 'g', 10).arg(c.value2, 0, 'g', 10);
        }
        if (!c.active) val = val.isEmpty() ? "off" : val + "  (off)";
        // FreeCAD 26.3: constraints on a rigid group's members are left out by the solver
        const bool onMember = c.type != Constraint::RigidGroup && std::any_of(c.refs.begin(), c.refs.end(), [&](const Ref &r) { return rigidMember.contains(r.geo); });
        if (onMember && c.active) val = val.isEmpty() ? "left out" : val + "  (left out)";
        if (c.type == Constraint::RigidGroup) val = QString("%1 elements").arg(c.refs.size() - 1);
        QString typeText = Constraint::typeName(c.type);
        if (m_extended->isChecked()) {   // FreeCAD's extended information: [(element, point), ...]
            QStringList parts;
            for (const Ref &r : c.refs) {
                const int pos = r.pos == Edge ? 0 : r.pos == Start ? 1 : r.pos == End ? 2 : r.pos == Mid ? 3 : r.pos;
                parts << QString("(%1,%2)").arg(r.geo).arg(pos);
            }
            typeText += " [" + parts.join(",") + "]";
        }
        auto *it = new QTreeWidgetItem(m_tree, {QString::number(c.id), c.name, typeText, val});
        it->setData(0, Qt::UserRole, c.id);
        it->setData(0, Qt::UserRole + 1, !c.active);
        it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
        it->setCheckState(0, c.hidden == m_showHidden ? Qt::Checked : Qt::Unchecked);
        if (onMember && c.active)
            for (int col = 0; col < 4; ++col) {
                it->setForeground(col, QColor(140, 140, 140));
                QFont fi = it->font(col); fi.setItalic(true); it->setFont(col, fi);
                it->setToolTip(col, "On an element of a rigid group: the solver leaves it out (the group follows its handle line).");
            }
        if (!c.active)
            for (int col = 0; col < 4; ++col) {
                it->setForeground(col, QColor(140, 140, 140));
                QFont fi = it->font(col); fi.setItalic(true); it->setFont(col, fi);
                it->setToolTip(col, "Switched off: kept in the sketch, ignored by the solver. Right-click → Activate.");
            }
        if (s.constraintFrozen(c)) {   // only on groups with edit off: read-only here
            it->setFlags(it->flags() & ~Qt::ItemIsUserCheckable);
            it->setData(0, Qt::CheckStateRole, QVariant());
            for (int col = 0; col < 4; ++col) {
                it->setForeground(col, QColor(140, 140, 140));
                it->setToolTip(col, "In a group with edit off: not drawn, can't be changed.");
            }
        }
        it->setIcon(2, Icons::get(Icons::forConstraint(c)));
        QString state = r.exprErrors.contains(c.id) ? "formula: " + r.exprErrors[c.id]
                      : r.conflicting.contains(c.id) ? "conflicting" : r.redundant.contains(c.id) ? "redundant"
                      : r.invalid.contains(c.id) ? "invalid" : "";
        if (!state.isEmpty()) {
            for (int col = 0; col < 4; ++col) it->setForeground(col, QColor(230, 60, 60));
            for (int col = 0; col < 4; ++col) it->setToolTip(col, state);
        }
        if (c.id == keep) m_tree->setCurrentItem(it, 0, QItemSelectionModel::NoUpdate);
        if (keepSelected.contains(c.id)) it->setSelected(true);
        const bool show = (!m_onlyShown->isChecked() || s.constraintInShownGroups(c)) && !filtered(s, c)
                       && !(m_hideInternal->isChecked() && c.type == Constraint::InternalAlignment);
        it->setHidden(!show);
        listed += show;
    }
    // the total always (numbers have gaps: a deleted constraint's number is not used again)
    const QString listing = listed < s.constraints.size() ? QString(" · listing %1 of %2 constraints").arg(listed).arg(s.constraints.size())
                                                          : QString(" · %1 constraints").arg(s.constraints.size());
    m_tree->doItemsLayout();   // so the scroll range is right before restoring the position
    m_tree->verticalScrollBar()->setValue(scroll);
    QString st;
    if (s.geometry.isEmpty()) st = "Empty sketch";
    else if (!r.conflicting.isEmpty()) st = QString("<b style='color:#e44'>Conflicting constraints: %1</b>").arg(r.conflicting.size());
    else if (!r.redundant.isEmpty()) st = QString("<b style='color:#e44'>Redundant constraints: %1</b>").arg(r.redundant.size());
    else if (r.dof == 0) st = "<b style='color:#3b3'>Fully constrained</b>";
    else st = QString("Under-constrained: %1 DOF").arg(r.dof);
    if (!r.ok && !s.geometry.isEmpty()) st += "<br><span style='color:#e44'>Solver failed</span>";
    if (!r.exprErrors.isEmpty() || !r.paramErrors.isEmpty())
        st += QString("<br><span style='color:#e44'>Formula errors: %1 (hover the red rows)</span>").arg(r.exprErrors.size() + r.paramErrors.size());
    m_status->setText(st + listing);
    applyTracking();
}

bool ConstraintPanel::filtered(const Sketch &s, const Constraint &c) const
{
    if (!m_filterOn->isChecked()) return false;
    auto on = [&](int i) { return m_filterList->item(i)->checkState() == Qt::Checked; };
    bool listed = false;
    for (int i = 0; i < kFilterCount && !listed; ++i)
        if (kFilters[i].type == int(c.type) && on(i)) listed = true;
    if (!listed && on(filterIndex("named")) && !c.name.isEmpty()) listed = true;
    if (!listed && on(filterIndex("reference")) && c.isDimensional() && !c.driving) listed = true;
    if (listed && on(filterIndex("selected"))) listed = m_selectionFilter.contains(c.id);   // and selected
    else if (listed && on(filterIndex("associated"))) {   // and on a selected element
        listed = std::any_of(c.refs.begin(), c.refs.end(), [&](const Ref &r) { return m_selectedGeo.contains(r.geo); });
    }
    (void)s;
    return !listed;
}

void ConstraintPanel::setSelectedGeometry(const QVector<int> &geoIds)
{
    m_selectedGeo = QSet<int>(geoIds.begin(), geoIds.end());
    if (m_filterOn->isChecked() && m_filterList->item(filterIndex("associated"))->checkState() == Qt::Checked && m_last)
        refresh(*m_last, m_lastResult);
}

// A group (all, geometric, datums) ticks or unticks everything under it; a group shows partly
// ticked when only some of its entries are (FreeCAD's list).
void ConstraintPanel::filterItemChanged(QListWidgetItem *it)
{
    const int i = it->data(Qt::UserRole).toInt();
    const Qt::CheckState stt = it->checkState() == Qt::Unchecked ? Qt::Unchecked : Qt::Checked;
    QSignalBlocker b(m_filterList);
    const int assoc = filterIndex("associated"), sel = filterIndex("selected");
    // the two special filters exclude each other (FreeCAD)
    if (i == sel && stt == Qt::Checked) { m_filterList->item(assoc)->setCheckState(Qt::Unchecked); updateSelectionFilter(); }
    if (i == assoc && stt == Qt::Checked) m_filterList->item(sel)->setCheckState(Qt::Unchecked);
    if (i != assoc && i != sel) for (int j : filterChildren(i)) if (j != assoc && j != sel) m_filterList->item(j)->setCheckState(stt);
    for (int g : {filterIndex("geometric"), filterIndex("datums"), filterIndex("all")}) {   // innermost first
        bool all = true, none = true;
        for (int j : filterChildren(g)) {
            if (j == assoc || j == sel || !filterChildren(j).isEmpty()) continue;   // leaves only
            const bool c = m_filterList->item(j)->checkState() == Qt::Checked;
            all = all && c; none = none && !c;
        }
        m_filterList->item(g)->setCheckState(all ? Qt::Checked : none ? Qt::Unchecked : Qt::PartiallyChecked);
    }
    filterChanged();
}

void ConstraintPanel::filterChanged()
{
    QSettings st("ConstraintVector", "ConstraintVector");
    QStringList on;
    for (int i = 0; i < kFilterCount; ++i) if (m_filterList->item(i)->checkState() == Qt::Checked) on << kFilters[i].key;
    st.setValue("constraintFilter/on", m_filterOn->isChecked());
    st.setValue("constraintFilter/types", on);
    st.setValue("constraintFilter/track", m_trackFilter->isChecked());
    st.setValue("constraintFilter/hideInternal", m_hideInternal->isChecked());
    st.setValue("constraintFilter/extended", m_extended->isChecked());
    if (m_last) refresh(*m_last, m_lastResult);
}

// "Display only filtered constraints": the sketch's visibility flags follow the filter (all
// visible when it is off), as FreeCAD's VisualisationTrackingFilter. Sent only when it changes.
void ConstraintPanel::applyTracking()
{
    if (!m_last) return;
    QSet<int> vis;
    bool differs = false;
    for (const Constraint &c : m_last->constraints) {
        const bool v = !m_trackFilter->isChecked() || !filtered(*m_last, c);
        if (v) vis.insert(c.id);
        differs = differs || v != c.visible;
    }
    if (differs) QMetaObject::invokeMethod(this, [this, vis] { emit setVisible(vis); }, Qt::QueuedConnection);
}

void ConstraintPanel::select(int id)
{
    {
        QSignalBlocker block(m_tree);
        m_tree->setCurrentItem(nullptr);
        for (int i = 0; i < m_tree->topLevelItemCount(); ++i)
            if (m_tree->topLevelItem(i)->data(0, Qt::UserRole).toInt() == id) {
                m_tree->setCurrentItem(m_tree->topLevelItem(i));
                m_tree->scrollToItem(m_tree->topLevelItem(i));
            }
    }
    if (m_filterOn->isChecked() && m_filterList->item(filterIndex("selected"))->checkState() == Qt::Checked) {
        m_selectionFilter = id ? QSet<int>{id} : QSet<int>{};   // a click on the sketch selects that one
        if (m_last) refresh(*m_last, m_lastResult);
    }
}

void ConstraintPanel::updateSelectionFilter()
{
    const QVector<int> ids = selectedIds();
    m_selectionFilter = QSet<int>(ids.begin(), ids.end());
    if (int c = currentId(); c && m_tree->currentItem() && m_tree->currentItem()->isSelected()) m_selectionFilter.insert(c);
}
