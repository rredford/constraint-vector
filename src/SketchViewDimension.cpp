// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
// SPDX-FileCopyrightText: FreeCAD contributors (portions ported from FreeCAD's Sketcher)
// FreeCAD's Dimension tool on the canvas (DrawSketchHandlerDimension, FreeCAD 26.3):
// - pick points and edges one by one; after each pick the fitting constraint(s) are shown at once
//   (added to the sketch, solved), dimensions with their label at the cursor;
// - M switches to the next kind the picks allow (Dimension::propose has FreeCAD's table);
// - for a line or two points, where the cursor is decides distance / horizontal / vertical;
// - clicking a picked element again un-picks it; clicking empty space finishes: the value of each
//   new driving dimension is asked (last first, as FreeCAD), then the next dimension can start;
// - Esc drops the dimension being made (a second Esc leaves the tool).
// The proposal lives in m_sketch on top of m_dimBase (the sketch before it), so finishing is one
// undo step and dropping restores m_dimBase.
#include "SketchView.h"

void SketchView::dimStart()
{
    m_dimPicks.clear();
    m_dimMode = 0;
    m_dimActive = false;
    m_dimIds.clear();
    // FreeCAD handleInitialSelection: what is selected is picked, if it makes a valid selection
    QVector<Ref> picks;
    for (const Ref &r : m_selected)
        if (r.geo && (!isAxis(r.geo) || r.isPoint())) {   // the origin can be picked, the axes not
            bool dup = false;   // coincident points count once (FreeCAD filterCoincidentPoints)
            for (const Ref &q : picks)
                if (q.isPoint() && r.isPoint() && QLineF(m_sketch->pointAt(q), m_sketch->pointAt(r)).length() < 1e-9) dup = true;
            if (!dup) picks << r;
        }
    m_selected.clear();
    if (!picks.isEmpty() && Dimension::propose(*m_sketch, picks, 0, m_lastWorld, m_dimRadius).allowed) {
        m_dimPicks = picks;
        dimRebuild(m_lastWorld);
        return;
    }
    emit message(Dimension::hint({}, false));
}

void SketchView::dimRebuild(QPointF cursor)
{
    if (!m_dimActive) { m_dimBase = *m_sketch; m_dimActive = true; }
    *m_sketch = m_dimBase;
    m_dimProp = Dimension::propose(m_dimBase, m_dimPicks, m_dimMode, cursor, m_dimRadius);
    m_dimIds.clear();
    for (const Geo &g : m_dimProp.moved)
        if (Geo *x = m_sketch->find(g.id)) *x = g;
    for (Constraint c : std::as_const(m_dimProp.constraints)) {
        int newest = -1;   // belongs to the group being edited (its newest editable element's), as applyConstraint
        for (const Ref &r : c.refs) if (!isAxis(r.geo) && m_sketch->isEditable(r.geo) && r.geo > newest) newest = r.geo;
        if (newest >= 0) c.group = m_sketch->find(newest)->group;
        if (m_sketch->constraintFrozen(c)) continue;   // only on groups with edit off: left out
        if (m_referenceMode && c.isDimensional()) c.driving = false;   // FreeCAD's reference mode: not asked
        m_dimIds << m_sketch->addConstraint(c);
    }
    resolve();
    dimPlaceLabels(cursor);   // after solving: H / V / concentric may have moved the geometry
    m_selected = m_dimPicks;
    emit message(Dimension::hint(m_dimProp, !m_dimPicks.isEmpty()));
}

void SketchView::dimPlaceLabels(QPointF cursor)
{
    for (int i = 0; i < m_dimIds.size(); ++i) {
        Constraint *c = m_sketch->findConstraint(m_dimIds[i]);
        if (!c || !c->isDimensional()) continue;
        QPointF at = cursor;
        if (m_dimProp.lockLabels && c->refs.size() == 2) {   // FreeCAD "Block": X label above / below the point, Y label beside it
            const QPointF p = m_sketch->pointAt(isAxis(c->refs[0].geo) ? c->refs[1] : c->refs[0]);
            if (c->type == Constraint::DistanceX) at.setX(p.x());
            else at.setY(p.y());
        }
        moveLabel(*c, at);
    }
}

void SketchView::dimMove(QPointF cursor)
{
    if (!m_dimActive) return;
    if (m_dimProp.distanceZones) {   // the cursor may switch distance / horizontal / vertical
        const Dimension::Proposal p = Dimension::propose(m_dimBase, m_dimPicks, m_dimMode, cursor, m_dimRadius);
        if (!p.constraints.isEmpty() && !m_dimProp.constraints.isEmpty() && p.constraints[0].type != m_dimProp.constraints[0].type) {
            dimRebuild(cursor);
            return;
        }
    }
    dimPlaceLabels(cursor);
    update();
}

void SketchView::dimClick(QPointF world)
{
    const Ref r = pick(world);
    if (!r.geo || (isAxis(r.geo) && !r.isPoint())) { dimFinish(); return; }   // empty space: finish
    const Sketch &base = m_dimActive ? m_dimBase : *m_sketch;
    if (m_dimPicks.contains(r)) {   // picked again: un-pick
        m_dimPicks.removeAll(r);
        m_dimMode = 0;
        if (m_dimPicks.isEmpty()) { dimCancel(); return; }
        if (!Dimension::propose(base, m_dimPicks, 0, world, m_dimRadius).allowed) { dimCancel(); return; }
        dimRebuild(world);
        return;
    }
    QVector<Ref> trial = m_dimPicks;
    trial << r;
    if (!Dimension::propose(base, trial, 0, world, m_dimRadius).allowed) {
        emit message("Dimension: nothing to constrain with that selection; pick something else, or click empty space to finish.");
        return;
    }
    m_dimPicks = trial;
    m_dimMode = 0;   // FreeCAD: a new pick starts from the first kind again
    dimRebuild(world);
}

void SketchView::dimFinish()
{
    if (!m_dimActive || m_dimIds.isEmpty()) { dimCancel(); return; }
    // FreeCAD: the value of each new driving dimension is asked, the last one first
    for (int i = m_dimIds.size() - 1; i >= 0; --i) {
        Constraint *c = m_sketch->findConstraint(m_dimIds[i]);
        if (!c || !c->isDimensional() || !c->driving) continue;
        Constraint copy = *c;
        if (!askValue(copy)) { dimCancel(); return; }
        c = m_sketch->findConstraint(m_dimIds[i]);
        c->value = copy.value;
        c->name = copy.name;
        c->expression = copy.expression;
        c->driving = copy.driving;
        if (!c->driving) c->value = m_sketch->measure(*c);
    }
    const Sketch done = *m_sketch;
    const QVector<int> ids = m_dimIds;
    *m_sketch = m_dimBase;
    m_dimActive = false;
    emit aboutToModify();   // the undo step holds the sketch from before the dimension
    *m_sketch = done;
    m_dimPicks.clear();
    m_dimIds.clear();
    m_dimMode = 0;
    m_selected.clear();
    commit();
    for (int id : ids)
        if (m_result.conflicting.contains(id) || m_result.redundant.contains(id)) {
            emit message("The new constraint conflicts with or duplicates existing ones (shown in red). Ctrl+Z to undo.");
            return;
        }
    emit message(Dimension::hint({}, false));   // FreeCAD continuous mode: ready for the next one
}

void SketchView::dimCancel()
{
    if (m_dimActive) {
        *m_sketch = m_dimBase;
        m_dimActive = false;
        resolve();
    }
    m_dimPicks.clear();
    m_dimIds.clear();
    m_dimMode = 0;
    m_dimProp = {};
    m_selected.clear();
    emit message(Dimension::hint({}, false));
    update();
}
