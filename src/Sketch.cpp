// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#include "Sketch.h"
#include "DimensionTool.h"
#include "Expression.h"
#include "Curves.h"
#include "TextPath.h"
#include <functional>
#include <utility>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLineF>
#include <QRegularExpression>
#include <cmath>

static constexpr const char *kFormat = "constraint-vector";
static constexpr int kVersion = 1;

// ---------------- Geo ----------------
QPointF Geo::arcStart() const { return center + QPointF(r * std::cos(a0), r * std::sin(a0)); }
QPointF Geo::arcEnd() const { return center + QPointF(r * std::cos(a1), r * std::sin(a1)); }

QPointF Geo::focus() const
{
    if (type == ArcOfParabola) return center + r * majorDir();
    return center + std::sqrt(r * r + r2 * r2) * majorDir();
}

QPointF Geo::point(int pos) const
{
    switch (type) {
    case Line: return pos == End ? p2 : p1;
    case Point: case Text: return p1;
    case Circle: case Ellipse: return center;
    case Arc: return pos == Start ? arcStart() : pos == End ? arcEnd() : center;
    case ArcOfEllipse: return pos == Start ? ellipsePoint(a0) : pos == End ? ellipsePoint(a1) : center;
    case ArcOfHyperbola: return pos == Start ? hyperbolaPoint(a0) : pos == End ? hyperbolaPoint(a1) : center;
    case ArcOfParabola: return pos == Start ? parabolaPoint(a0) : pos == End ? parabolaPoint(a1) : center;
    case BSpline:
        if (isPolePos(pos)) return poles.value(pos - kPoleBase);
        if (pos == Start) return periodic ? Curves::value(*this, Curves::paramStart(*this)) : poles.value(0);
        if (pos == End) return periodic ? Curves::value(*this, Curves::paramEnd(*this)) : poles.value(poles.size() - 1);
        return {};
    }
    return {};
}

QVector<int> Geo::pointPositions() const
{
    switch (type) {
    case Line: return {Start, End};
    case Circle: case Ellipse: return {Mid};
    case Arc: case ArcOfEllipse: case ArcOfHyperbola: case ArcOfParabola: return {Start, End, Mid};
    case Point: return {Start};
    case Text: return textHandle ? QVector<int>{} : QVector<int>{Start};   // with a handle line: constrain that
    case BSpline: {
        QVector<int> v;
        if (!periodic) v << Start << End;
        for (int i = 0; i < poles.size(); ++i) v << kPoleBase + i;
        return v;
    }
    }
    return {};
}

QPointF Geo::labelAnchor() const
{
    switch (type) {
    case Line: return (p1 + p2) / 2;
    case Circle: return center + QPointF(0, r);
    case Arc: { double m = (a0 + a1) / 2; return center + QPointF(r * std::cos(m), r * std::sin(m)); }
    case Point: case Text: return p1;
    case Ellipse: return ellipsePoint(M_PI / 2);
    case ArcOfEllipse: return ellipsePoint((a0 + a1) / 2);
    case ArcOfHyperbola: return hyperbolaPoint((a0 + a1) / 2);
    case ArcOfParabola: return parabolaPoint((a0 + a1) / 2);
    case BSpline: return Curves::value(*this, (Curves::paramStart(*this) + Curves::paramEnd(*this)) / 2);
    }
    return {};
}

double Geo::distanceTo(const QPointF &p) const
{
    switch (type) {
    case Line: {
        QPointF d = p2 - p1;
        double len2 = d.x() * d.x() + d.y() * d.y();
        double t = len2 > 0 ? QPointF::dotProduct(p - p1, d) / len2 : 0;
        t = std::clamp(t, 0.0, 1.0);
        return QLineF(p, p1 + t * d).length();
    }
    case Circle:
        return std::abs(QLineF(p, center).length() - r);
    case Arc: {
        double a = std::atan2(p.y() - center.y(), p.x() - center.x());
        while (a < a0 - 1e-9) a += 2 * M_PI;    // slack: an end at -180° equals +180°
        while (a > a0 + 2 * M_PI - 1e-9) a -= 2 * M_PI;
        if (a <= a1 + 1e-9) return std::abs(QLineF(p, center).length() - r);
        return std::min(QLineF(p, arcStart()).length(), QLineF(p, arcEnd()).length());
    }
    case Point:
        return QLineF(p, p1).length();
    case Ellipse: case ArcOfEllipse: case BSpline: case ArcOfHyperbola: case ArcOfParabola:
        return Curves::distance(*this, p);
    case Text:
        return TextPath::distance(*this, p);
    }
    return 1e30;
}

// ---------------- Constraint names ----------------
static const char *kTypeNames[] = {
    "coincident", "pointOnObject", "horizontal", "vertical", "parallel", "perpendicular",
    "tangent", "equal", "symmetric", "lock", "block", "internalAlignment", "rigidGroup",
    "distance", "distanceX", "distanceY", "radius", "diameter", "angle",
};

QString Constraint::typeName(Type t) { return kTypeNames[t]; }

bool Constraint::typeFromName(const QString &s, Type *t)
{
    for (int i = 0; i <= Angle; ++i)
        if (s == kTypeNames[i]) { *t = Type(i); return true; }
    return false;
}

// ---------------- Sketch ----------------
int Sketch::add(Geo g)
{
    g.id = nextId++;
    if (g.group == 0 || !group(g.group)) g.group = group(activeGroup) ? activeGroup : groups.value(0).id;
    geometry.push_back(g);
    return g.id;
}

int Sketch::addConstraint(Constraint c)
{
    c.id = nextConstraintId++;
    // Made while a group is active and touching it: it belongs to that group (its "sketch").
    if (!c.group && std::any_of(c.refs.begin(), c.refs.end(), [&](const Ref &r) { const Geo *g = find(r.geo); return g && g->group == activeGroup; })
        && constraintGroup(c) != activeGroup)
        c.group = activeGroup;
    if (!c.driving) c.value = measure(c);
    setOrientation(c, false);
    constraints.push_back(c);
    return c.id;
}

void Sketch::setOrientation(Constraint &c, bool reset) const
{
    if (!reset && c.orientation != Constraint::OrientNone) return;
    // ccw2d: the point counter-clockwise from the line's direction
    auto side = [](const Geo &line, QPointF p) {
        const QPointF a = line.p1, b = line.p2;
        const double area = b.x() * p.y() - b.y() * p.x() - a.x() * p.y() + a.y() * p.x() + a.x() * b.y() - a.y() * b.x();
        return area > 0 ? int(Constraint::CounterClockwise) : int(Constraint::Clockwise);
    };
    const DistanceKind dk = c.type == Constraint::Distance ? distanceKind(c) : DistanceKind::None;
    if (dk == DistanceKind::PointLine) {
        c.orientation = side(*find(c.refs[1].geo), pointAt(c.refs[0]));
    } else if (dk == DistanceKind::CircleCircle) {
        // Inside when one circle lies completely within the other; no call otherwise.
        const Geo *a = find(c.refs[0].geo), *b = find(c.refs[1].geo);
        const double d = QLineF(a->center, b->center).length();
        c.orientation = d + a->r < b->r ? int(Constraint::Internal) : d + b->r < a->r ? int(Constraint::External) : int(Constraint::OrientNone);
    } else if (dk == DistanceKind::CircleLine) {
        const Geo *a = find(c.refs[0].geo), *l = find(c.refs[1].geo);
        const QPointF d = l->p2 - l->p1, v = a->center - l->p1;
        const double len = std::hypot(d.x(), d.y());
        const bool internal = len > 0 && std::abs(d.x() * v.y() - d.y() * v.x()) / len < a->r;
        c.orientation = side(*l, a->center) | (internal ? Constraint::Internal : Constraint::External);
    } else if (c.type == Constraint::Tangent && c.refs.size() == 2 && c.refs[0].pos == Edge && c.refs[1].pos == Edge) {
        for (int k = 0; k < 2; ++k) {
            const Geo *a = find(c.refs[k].geo), *b = find(c.refs[1 - k].geo);
            if (a && b && (a->type == Geo::Circle || a->type == Geo::Arc) && b->type == Geo::Line) { c.orientation = side(*b, a->center); return; }
        }
    }
}

int Sketch::constraintGroup(const Constraint &c) const
{
    if (c.group && group(c.group)) return c.group;
    int newest = -1;
    for (const Ref &r : c.refs) if (!isAxis(r.geo) && r.geo > newest && find(r.geo)) newest = r.geo;
    return newest >= 0 ? find(newest)->group : activeGroup;
}

// Off for the edited part: it belongs to a group with edit off (like a constraint of another
// sketch), or every element it uses is in such groups.
bool Sketch::constraintFrozen(const Constraint &c) const
{
    if (const Group *g = group(constraintGroup(c)); g && !g->edit) return true;
    bool any = false;
    for (const Ref &r : c.refs) {
        if (isAxis(r.geo)) continue;
        if (!isFrozen(r.geo)) return false;
        any = true;
    }
    return any;
}

bool Sketch::remove(int id)
{
    // a text and its handle go together
    if (const Geo *g = find(id); g && g->type == Geo::Text && g->textHandle && find(g->textHandle)) { const int h = g->textHandle; geometry.removeIf([h](const Geo &x) { return x.id == h; }); constraints.removeIf([h](const Constraint &c) { return std::any_of(c.refs.begin(), c.refs.end(), [h](const Ref &r) { return r.geo == h; }); }); }
    if (const Geo *t = textOf(id)) { const int tid = t->id; geometry.removeIf([tid](const Geo &x) { return x.id == tid; }); }
    // Internal helpers (ellipse axes and foci) go with their element, as in FreeCAD.
    QVector<int> helpers;
    for (const Constraint &c : constraints)
        if (c.type == Constraint::InternalAlignment && c.refs.size() == 2 && c.refs[1].geo == id) helpers << c.refs[0].geo;
    for (int h : helpers) if (h != id) remove(h);
    for (int i = 0; i < geometry.size(); ++i) {
        if (geometry[i].id != id) continue;
        geometry.removeAt(i);
        constraints.erase(std::remove_if(constraints.begin(), constraints.end(), [id](const Constraint &c) {
            return std::any_of(c.refs.begin(), c.refs.end(), [id](const Ref &r) { return r.geo == id; });
        }), constraints.end());
        return true;
    }
    return false;
}

const Constraint *Sketch::rigidGroupOf(int geoId, bool includeHandle) const
{
    for (const Constraint &c : constraints)
        if (c.type == Constraint::RigidGroup)
            for (int i = includeHandle ? 0 : 1; i < c.refs.size(); ++i) if (c.refs[i].geo == geoId) return &c;
    return nullptr;
}

int Sketch::rigidHandleOf(int geoId) const
{
    const Constraint *c = rigidGroupOf(geoId);
    return c && !c->refs.isEmpty() ? c->refs[0].geo : geoId;
}

QVector<int> Sketch::rigidMembers(int handleId) const
{
    QVector<int> out;
    for (const Constraint &c : constraints)
        if (c.type == Constraint::RigidGroup && !c.refs.isEmpty() && c.refs[0].geo == handleId)
            for (int i = 1; i < c.refs.size(); ++i) out << c.refs[i].geo;
    return out;
}

QHash<int, int> Sketch::rigidHandleMap() const
{
    QHash<int, int> out;
    for (const Constraint &c : constraints)
        if (c.type == Constraint::RigidGroup && !c.refs.isEmpty())
            for (int i = 1; i < c.refs.size(); ++i) out.insert(c.refs[i].geo, c.refs[0].geo);
    return out;
}

const Geo *Sketch::textOf(int handleId) const
{
    if (!handleId) return nullptr;
    for (const Geo &g : geometry) if (g.type == Geo::Text && g.textHandle == handleId) return &g;
    return nullptr;
}

void Sketch::updateTexts()
{
    if (!TextPath::available()) return;
    for (Geo &g : geometry)
        if (g.type == Geo::Text && g.textHandle)
            if (const Geo *h = find(g.textHandle); h && h->type == Geo::Line) TextPath::placeOnHandle(g, *h);
}

QStringList Sketch::migrateTexts()
{
    QStringList notes;
    if (!TextPath::available()) return notes;
    for (int i = 0; i < geometry.size(); ++i) {
        if (geometry[i].type != Geo::Text || geometry[i].textHandle) continue;
        Geo handle; handle.type = Geo::Line; handle.construction = true; handle.group = geometry[i].group;
        const QLineF hl = TextPath::handleFor(geometry[i], true);
        handle.p1 = hl.p1(); handle.p2 = hl.p2();
        const int tid = geometry[i].id;
        const int hid = add(handle);
        Geo *t = find(tid);
        t->textHandle = hid; t->textHeightMode = true;
        TextPath::placeOnHandle(*t, *find(hid));
        // Before, only the anchor could move (size and angle were fixed values): keep it that way.
        // A Block or a Lock carries over to the line; other constraints on the anchor can't (the
        // line starts at the box's corner, not at the anchor).
        QVector<int> drop;
        bool blocked = false;
        for (Constraint &c : constraints) {
            if (!std::any_of(c.refs.begin(), c.refs.end(), [tid](const Ref &r) { return r.geo == tid; })) continue;
            if (c.type == Constraint::Block && c.refs.size() == 1) { c.refs = {Ref{hid, Edge}}; blocked = true; continue; }
            if (c.type == Constraint::Lock && c.refs.size() == 1) { c.refs = {Ref{hid, Start}}; c.value = hl.p1().x(); c.value2 = hl.p1().y(); continue; }
            drop << c.id;
        }
        for (int id : drop) removeConstraint(id);
        if (!blocked) {
            Constraint len; len.type = Constraint::Distance; len.refs = {Ref{hid, Edge}}; len.value = hl.length(); len.hidden = true;
            Constraint ang; ang.type = Constraint::Angle; ang.refs = {Ref{hid, Edge}}; ang.value = std::atan2(hl.dy(), hl.dx()); ang.hidden = true;
            len.group = ang.group = handle.group;
            addConstraint(len); addConstraint(ang);
        }
        if (!drop.isEmpty()) notes << QString("text '%1': %2 constraint(s) on its anchor removed; texts now follow a handle line (constrain that instead)").arg(t->text).arg(drop.size());
    }
    return notes;
}

bool Sketch::removeConstraint(int id)
{
    for (int i = 0; i < constraints.size(); ++i)
        if (constraints[i].id == id) { constraints.removeAt(i); return true; }
    return false;
}

const Group *Sketch::group(int id) const
{
    for (const Group &g : groups) if (g.id == id) return &g;
    return nullptr;
}
Group *Sketch::group(int id) { return const_cast<Group *>(std::as_const(*this).group(id)); }
const Group *Sketch::groupOf(int geoId) const { const Geo *g = find(geoId); return g && !isAxis(geoId) ? group(g->group) : nullptr; }

bool Sketch::moveGroup(int id, int index)
{
    int from = -1;
    for (int i = 0; i < groups.size(); ++i) if (groups[i].id == id) from = i;
    if (from < 0) return false;
    index = std::clamp(index, 0, int(groups.size()) - 1);
    if (index == from) return false;
    groups.move(from, index);
    return true;
}

int Sketch::addGroup(const QString &name)
{
    int id = 1;
    for (const Group &g : groups) id = std::max(id, g.id + 1);
    Group g; g.id = id; g.name = name;
    groups.push_back(g);
    return id;
}

Geo *Sketch::find(int id)
{
    for (auto &g : geometry) if (g.id == id) return &g;
    return nullptr;
}

static Geo makeAxis(int id)
{
    Geo g; g.id = id; g.type = Geo::Line; g.construction = true;
    g.p1 = {0, 0}; g.p2 = id == kHAxis ? QPointF(1, 0) : QPointF(0, 1);
    return g;
}

const Geo *Sketch::find(int id) const
{
    static const Geo h = makeAxis(kHAxis), v = makeAxis(kVAxis);
    if (id == kHAxis) return &h;
    if (id == kVAxis) return &v;
    return const_cast<Sketch *>(this)->find(id);
}

Constraint *Sketch::findConstraint(int id)
{
    for (auto &c : constraints) if (c.id == id) return &c;
    return nullptr;
}

QPointF Sketch::pointAt(const Ref &r) const
{
    const Geo *g = find(r.geo);
    return g ? g->point(r.pos) : QPointF();
}

QPointF Sketch::lineDir(const Ref &r) const
{
    const Geo *g = find(r.geo);
    if (!g) return {1, 0};
    return r.pos == End ? g->p1 - g->p2 : g->p2 - g->p1;
}

Sketch::DistanceKind Sketch::distanceKind(const Constraint &c) const
{
    const int n = c.refs.size();
    auto geo = [&](int i) { return find(c.refs[i].geo); };
    auto isCirc = [](const Geo *g) { return g && (g->type == Geo::Circle || g->type == Geo::Arc); };
    auto isLine = [](const Geo *g) { return g && g->type == Geo::Line; };
    auto edgeOf = [&](int i, auto test) { return !c.refs[i].isPoint() && test(geo(i)); };
    auto isPt = [&](int i) { return c.refs[i].isPoint() && (find(c.refs[i].geo) || isAxis(c.refs[i].geo)); };
    if (n == 1) return edgeOf(0, isLine) ? DistanceKind::Length
                     : edgeOf(0, [](const Geo *g) { return g && g->type == Geo::Arc; }) ? DistanceKind::ArcLength : DistanceKind::None;
    if (n != 2) return DistanceKind::None;
    if (isPt(0) && isPt(1)) return DistanceKind::PointPoint;
    if (isPt(0) && edgeOf(1, isLine)) return DistanceKind::PointLine;
    if (isPt(0) && edgeOf(1, isCirc)) return DistanceKind::PointCircle;
    if (edgeOf(0, isCirc) && edgeOf(1, isCirc)) return DistanceKind::CircleCircle;
    if (edgeOf(0, isCirc) && edgeOf(1, isLine)) return DistanceKind::CircleLine;
    return DistanceKind::None;
}

bool Sketch::distanceMustBePositive(const Constraint &c) const
{
    if (c.type != Constraint::Distance) return false;
    const DistanceKind k = distanceKind(c);
    return k != DistanceKind::PointCircle && k != DistanceKind::CircleCircle && k != DistanceKind::CircleLine;
}

double Sketch::measure(const Constraint &c) const
{
    auto geo = [&](int i) { return i < c.refs.size() ? find(c.refs[i].geo) : nullptr; };
    auto pt = [&](int i) { return pointAt(c.refs[i]); };
    const Geo *g0 = geo(0);
    if (!g0) return 0;
    const int n = c.refs.size();
    const bool line0 = g0->type == Geo::Line && !c.refs[0].isPoint();

    auto lineDist = [](const Geo *l, QPointF p) {
        QPointF d = l->p2 - l->p1, v = p - l->p1;
        double len = std::hypot(d.x(), d.y());
        return len > 0 ? std::abs(d.x() * v.y() - d.y() * v.x()) / len : 0.0;
    };
    switch (c.type) {
    case Constraint::Distance:
        switch (distanceKind(c)) {
        case DistanceKind::Length: return QLineF(g0->p1, g0->p2).length();
        case DistanceKind::ArcLength: return g0->r * (g0->a1 - g0->a0);
        case DistanceKind::PointPoint: return QLineF(pt(0), pt(1)).length();
        case DistanceKind::PointLine: return lineDist(geo(1), pt(0));
        case DistanceKind::PointCircle: return std::abs(QLineF(pt(0), geo(1)->center).length() - geo(1)->r);
        case DistanceKind::CircleLine: return std::abs(lineDist(geo(1), g0->center) - g0->r);
        case DistanceKind::CircleCircle: {   // FreeCAD CmdSketcherConstrainDistance (may be < 0 when overlapping)
            const double d = QLineF(g0->center, geo(1)->center).length(), r1 = g0->r, r2 = geo(1)->r;
            if (d >= r1 && d >= r2) return d - r1 - r2;
            return std::max(r1, r2) - std::min(r1, r2) - d;
        }
        case DistanceKind::None: return 0;
        }
        return 0;
    case Constraint::DistanceX:
    case Constraint::DistanceY: {
        auto comp = [&](QPointF p) { return c.type == Constraint::DistanceX ? p.x() : p.y(); };
        if (n == 1 && line0) return comp(g0->p2) - comp(g0->p1);
        if (n == 1) return comp(pt(0));
        return comp(pt(1)) - comp(pt(0));
    }
    case Constraint::Radius: return g0->r;
    case Constraint::Diameter: return 2 * g0->r;
    case Constraint::Angle: {
        if (n == 1 && g0->type == Geo::Arc) return g0->a1 - g0->a0;   // an arc's sweep
        QPointF d1 = lineDir(c.refs[0]);
        if (n == 1) return std::atan2(d1.y(), d1.x());
        if (!geo(1)) return 0;
        QPointF d2 = lineDir(c.refs[1]);
        return std::atan2(d1.x() * d2.y() - d1.y() * d2.x(), d1.x() * d2.x() + d1.y() * d2.y());
    }
    default:
        return c.value;
    }
}

void Sketch::updateReferenceValues()
{
    for (Constraint &c : constraints)
        if (c.isDimensional() && !c.driving) c.value = measure(c);
}

// ---------------- formulas ----------------
static QString replaceName(QString expr, const QString &from, const QString &to)
{
    return expr.replace(QRegularExpression("(?<![\\w.])" + QRegularExpression::escape(from) + "(?![\\w.])"), to);
}

bool Sketch::nameInUse(const QString &name, int exceptConstraint, int exceptGeo) const
{
    for (const Parameter &p : parameters) if (p.name == name) return true;
    for (const Constraint &k : constraints) if (k.id != exceptConstraint && k.name == name) return true;
    for (const Geo &g : geometry) if (g.id != exceptGeo && g.name == name) return true;
    return false;
}

QString Sketch::typeLabel(const Geo &g)
{
    switch (g.type) {
    case Geo::Line: return "Line";
    case Geo::Circle: return "Circle";
    case Geo::Arc: return "Arc";
    case Geo::Point: return "Point";
    case Geo::Ellipse: return "Ellipse";
    case Geo::ArcOfEllipse: return "Arc of ellipse";
    case Geo::ArcOfHyperbola: return "Arc of hyperbola";
    case Geo::ArcOfParabola: return "Arc of parabola";
    case Geo::BSpline: return "B-spline";
    case Geo::Text: return "Text";
    }
    return "?";
}

bool Sketch::renameElement(int geoId, const QString &name, QString *error)
{
    Geo *g = find(geoId);
    if (!g) { *error = "no such element"; return false; }
    if (!name.isEmpty()) {
        if (!Expr::isValidName(name)) { *error = Expr::nameProblem(name); return false; }
        if (nameInUse(name, 0, geoId)) { *error = "That name is already used (by an element, dimension or parameter)."; return false; }
    }
    g->name = name;
    return true;
}

bool Sketch::renameDimension(int id, const QString &name, QString *error)
{
    Constraint *c = findConstraint(id);
    if (!c) { *error = "no such constraint"; return false; }
    if (c->name == name) return true;
    if (!name.isEmpty()) {
        if (!Expr::isValidName(name)) { *error = Expr::nameProblem(name); return false; }
        for (const Parameter &p : parameters) if (p.name == name) { *error = "A parameter already uses this name."; return false; }
        for (const Constraint &k : constraints) if (k.id != id && k.name == name) { *error = "Another constraint already uses this name."; return false; }
        for (const Geo &g : geometry) if (g.name == name) { *error = "An element already uses this name."; return false; }
    }
    const QString old = c->name;
    c->name = name;
    if (!old.isEmpty() && !name.isEmpty()) {   // keep formulas pointing at it
        for (Constraint &k : constraints) if (!k.expression.isEmpty()) k.expression = replaceName(k.expression, old, name);
        for (Parameter &p : parameters) p.expression = replaceName(p.expression, old, name);
    }
    return true;
}

bool Sketch::lookupName(const QString &name, double *value) const
{
    for (const Parameter &p : parameters) if (p.name == name) { *value = p.value; return true; }
    for (const Constraint &c : constraints)
        if (c.isDimensional() && c.name == name) { *value = toDisplay(c, c.value); return true; }
    return false;
}

Expr::Unit Sketch::nameUnit(const QString &name, int depth) const
{
    for (const Constraint &c : constraints)
        if (c.isDimensional() && c.name == name) return c.isAngle() ? Expr::Unit{0, 1, true} : Expr::Unit{1, 0, true};
    if (depth > 64) return Expr::Unit::unknown();
    for (const Parameter &p : parameters)
        if (p.name == name) {
            double v; QString e; Expr::Unit u = Expr::Unit::unknown();
            const Expr::Resolver res = [this](const QString &n, double *out, QString *) { return lookupName(n, out); };
            const Expr::UnitOf uo = [this, depth](const QString &n) { return nameUnit(n, depth + 1); };
            if (!Expr::evaluate(p.expression, res, &v, &e, uo, &u)) return Expr::Unit::unknown();
            return u;
        }
    return Expr::Unit::unknown();
}

bool Sketch::constraintInShownGroups(const Constraint &c) const
{
    for (const Ref &r : c.refs)
        if (!isAxis(r.geo) && find(r.geo) && isVisible(r.geo)) return true;
    return false;
}

QSet<QString> Sketch::parametersUsedByShownGroups() const
{
    QSet<QString> used;
    QStringList todo;
    for (const Constraint &c : constraints)
        if (!c.expression.isEmpty() && constraintInShownGroups(c)) todo += Expr::names(c.expression);
    while (!todo.isEmpty()) {
        const QString n = todo.takeLast();
        if (used.contains(n)) continue;
        for (const Parameter &p : parameters)
            if (p.name == n) { used.insert(n); todo += Expr::names(p.expression); }
    }
    return used;
}

bool Sketch::evaluateExpressions(QHash<int, QString> *cErr, QHash<QString, QString> *pErr)
{
    enum State { Fresh, Busy, Done, Failed };
    QHash<QString, State> state;   // "p:name" / "c:id"
    bool allOk = true;

    std::function<bool(const QString &, double *, QString *)> resolve;
    QHash<QString, Expr::Unit> paramUnit;   // units of evaluated parameters (FreeCAD's unit check)
    const Expr::UnitOf unitOf = [&](const QString &name) -> Expr::Unit {
        if (paramUnit.contains(name)) return paramUnit[name];
        for (const Constraint &c : constraints)
            if (c.isDimensional() && c.name == name) return c.isAngle() ? Expr::Unit{0, 1, true} : Expr::Unit{1, 0, true};
        return Expr::Unit::unknown();
    };
    auto evalParam = [&](Parameter &p, QString *err) -> bool {
        QString key = "p:" + p.name;
        if (state.value(key) == Done) return true;
        if (state.value(key) == Failed) { *err = "'" + p.name + "' has an error"; return false; }
        if (state.value(key) == Busy) { *err = "circular reference through '" + p.name + "'"; return false; }
        state[key] = Busy;
        double v; QString e;
        Expr::Unit u;
        if (Expr::evaluate(p.expression, resolve, &v, &e, unitOf, &u)) { p.value = v; paramUnit[p.name] = u; state[key] = Done; return true; }
        state[key] = Failed;
        if (pErr && !pErr->contains(p.name)) pErr->insert(p.name, e);
        allOk = false;
        *err = e.startsWith("circular") ? e : "'" + p.name + "' has an error";
        return false;
    };
    auto evalCons = [&](Constraint &c, QString *err) -> bool {
        QString key = "c:" + QString::number(c.id);
        if (c.expression.isEmpty() || !c.driving || !c.active) return true;
        if (state.value(key) == Done) return true;
        if (state.value(key) == Failed) { *err = "'" + c.name + "' has an error"; return false; }
        if (state.value(key) == Busy) { *err = "circular reference through '" + c.name + "'"; return false; }
        state[key] = Busy;
        double v; QString e;
        bool ok = Expr::evaluate(c.expression, resolve, &v, &e, unitOf);
        if (ok && c.type == Constraint::Distance && !distanceMustBePositive(c) && distanceKind(c) != DistanceKind::CircleCircle && v < 0) {
            ok = false; e = QString("must not be negative (got %1)").arg(v);
        }
        if (ok && (distanceMustBePositive(c) || c.type == Constraint::Radius || c.type == Constraint::Diameter) && v <= 0) {
            ok = false; e = QString("must be positive (got %1)").arg(v);
        }
        if (ok) { c.value = fromDisplay(c, v); state[key] = Done; return true; }
        state[key] = Failed;
        if (cErr && !cErr->contains(c.id)) cErr->insert(c.id, e);
        allOk = false;
        *err = e.startsWith("circular") ? e : "'" + (c.name.isEmpty() ? QString::number(c.id) : c.name) + "' has an error";
        return false;
    };
    resolve = [&](const QString &name, double *v, QString *err) -> bool {
        for (Parameter &p : parameters)
            if (p.name == name) { if (!evalParam(p, err)) return false; *v = p.value; return true; }
        for (Constraint &c : constraints)
            if (c.isDimensional() && c.name == name) { if (!evalCons(c, err)) return false; *v = toDisplay(c, c.value); return true; }
        *err = "unknown name '" + name + "'";
        return false;
    };
    QString dummy;
    for (Parameter &p : parameters) evalParam(p, &dummy);
    for (Constraint &c : constraints) evalCons(c, &dummy);
    return allOk;
}

// ---------------- JSON ----------------
static QJsonArray pt(const QPointF &p) { return QJsonArray{p.x(), p.y()}; }
static QPointF pt(const QJsonValue &v)
{
    QJsonArray a = v.toArray();
    return QPointF(a.at(0).toDouble(), a.at(1).toDouble());
}

static const char *kPosNames[] = {"edge", "start", "end", "center"};
static int posFromName(const QString &s)
{
    for (int i = 0; i < 4; ++i) if (s == kPosNames[i]) return i;
    if (s.startsWith("pole")) return kPoleBase + s.mid(4).toInt();
    return s == "mid" ? Mid : Edge;
}
static QString posName(int pos) { return isPolePos(pos) ? QString("pole%1").arg(pos - kPoleBase) : QString(kPosNames[std::clamp(pos, 0, 3)]); }
// FreeCAD's InternalAlignmentType numbers (9, BSplineControlPoint, is folded into the poles here).
static const char *kAlignNames[] = {"", "ellipseMajor", "ellipseMinor", "ellipseFocus1", "ellipseFocus2", "hyperbolaMajor",
                                    "hyperbolaMinor", "hyperbolaFocus", "parabolaFocus", "", "bsplineKnot", "parabolaFocalAxis"};
static QString alignName(int a) { return QString(kAlignNames[std::clamp(a, 0, 11)]); }
static QJsonArray ptArray(const QVector<QPointF> &v)
{
    QJsonArray a;
    for (QPointF p : v) a.append(QJsonArray{p.x(), p.y()});
    return a;
}

QJsonObject Sketch::toJson() const
{
    QJsonArray geos;
    for (const Geo &g : geometry) {
        QJsonObject o{{"id", g.id}, {"group", g.group}, {"construction", g.construction}};
        if (!g.name.isEmpty()) o["name"] = g.name;
        switch (g.type) {
        case Geo::Line:
            o["type"] = "line"; o["p1"] = pt(g.p1); o["p2"] = pt(g.p2); break;
        case Geo::Circle:
            o["type"] = "circle"; o["center"] = pt(g.center); o["r"] = g.r; break;
        case Geo::Arc:
            o["type"] = "arc"; o["center"] = pt(g.center); o["r"] = g.r;
            o["startAngle"] = g.a0; o["endAngle"] = g.a1; break;
        case Geo::Point:
            o["type"] = "point"; o["p"] = pt(g.p1); break;
        case Geo::Ellipse:
        case Geo::ArcOfEllipse:
            o["type"] = g.type == Geo::Ellipse ? "ellipse" : "arcOfEllipse";
            o["center"] = pt(g.center); o["majorRadius"] = g.r; o["minorRadius"] = g.r2; o["angle"] = g.rot;
            if (g.type == Geo::ArcOfEllipse) { o["startAngle"] = g.a0; o["endAngle"] = g.a1; }
            break;
        case Geo::ArcOfHyperbola:
            o["type"] = "arcOfHyperbola"; o["center"] = pt(g.center); o["majorRadius"] = g.r; o["minorRadius"] = g.r2; o["angle"] = g.rot;
            o["startParam"] = g.a0; o["endParam"] = g.a1;
            break;
        case Geo::ArcOfParabola:
            o["type"] = "arcOfParabola"; o["vertex"] = pt(g.center); o["focalLength"] = g.r; o["angle"] = g.rot;
            o["startParam"] = g.a0; o["endParam"] = g.a1;
            break;
        case Geo::BSpline: {
            o["type"] = "bspline"; o["degree"] = g.degree; o["periodic"] = g.periodic;
            o["poles"] = ptArray(g.poles);
            QJsonArray w, k, m;
            for (double x : g.weights) w.append(x);
            for (double x : g.knots) k.append(x);
            for (int x : g.mults) m.append(x);
            o["weights"] = w; o["knots"] = k; o["mults"] = m;
            break;
        }
        case Geo::Text:
            o["type"] = "text"; o["p"] = pt(g.p1); o["text"] = g.text; o["height"] = g.r; o["angle"] = g.rot;
            if (!g.font.isEmpty()) o["font"] = g.font;
            if (g.bold) o["bold"] = true;
            if (g.italic) o["italic"] = true;
            if (g.textHandle) { o["handle"] = g.textHandle; if (!g.textHeightMode) o["mode"] = "width"; }
            break;
        }
        geos.append(o);
    }
    QJsonArray cons;
    for (const Constraint &c : constraints) {
        QJsonArray refs;
        for (const Ref &r : c.refs) refs.append(QJsonObject{{"geo", r.geo}, {"pos", posName(r.pos)}});
        QJsonObject o{{"id", c.id}, {"type", Constraint::typeName(c.type)}, {"refs", refs}};
        if (c.isDimensional()) { o["value"] = c.value; o["driving"] = c.driving; }
        if (c.group) { Constraint d = c; d.group = 0; if (constraintGroup(d) != c.group) o["group"] = c.group; }
        if (c.type == Constraint::Lock) { o["value"] = c.value; o["value2"] = c.value2; }
        if (!c.name.isEmpty()) o["name"] = c.name;
        if (!c.expression.isEmpty()) o["expression"] = c.expression;
        if (!c.active) o["active"] = false;
        if (c.hidden) o["hidden"] = true;
        if (!c.visible) o["visible"] = false;
        if (c.labelDistance != 0 || c.labelPosition != 0) { o["labelDistance"] = c.labelDistance; o["labelPosition"] = c.labelPosition; }
        if (c.orientation) o["orientation"] = c.orientation;
        if (c.type == Constraint::InternalAlignment) { o["alignment"] = alignName(c.alignment); if (c.alignment == Constraint::BSplineKnotPoint) o["knot"] = c.alignIndex; }
        cons.append(o);
    }
    QJsonArray grps;
    for (const Group &g : groups) {
        QJsonObject o{{"id", g.id}, {"name", g.name}};
        if (!g.visible) o["visible"] = false;
        if (!g.edit) o["edit"] = false;
        grps.append(o);
    }
    QJsonArray params;
    for (const Parameter &p : parameters) params.append(QJsonObject{{"name", p.name}, {"expression", p.expression}, {"value", p.value}});

    QJsonObject out{
        {"format", kFormat}, {"version", kVersion}, {"units", "mm"},
        {"parameters", params}, {"groups", grps}, {"activeGroup", activeGroup},
        {"geometry", geos}, {"constraints", cons},
        {"view", QJsonObject{{"center", pt(viewCenter)}, {"zoom", viewZoom}}},
        {"exportSettings", exportSettings},
    };
    if (editActiveOnly) out["editActiveOnly"] = true;
    out["labels"] = "freecad";   // m34: linear dimension labels placed as FreeCAD (older files are converted on load)
    return out;
}

bool Sketch::fromJson(const QJsonObject &o, QString *error)
{
    if (o["format"].toString() != kFormat) { *error = "Not a Constraint Vector file."; return false; }
    if (o["version"].toInt() > kVersion) { *error = "File was made by a newer version."; return false; }

    Sketch s;
    s.groups.clear();
    for (const auto &v : o["groups"].toArray()) {
        QJsonObject g = v.toObject();
        Group gr; gr.id = g["id"].toInt(1); gr.name = g["name"].toString("Sketch");
        gr.visible = g["visible"].toBool(true); gr.edit = g["edit"].toBool(!g["locked"].toBool(false));   // older files: "locked"
        s.groups.push_back(gr);
    }
    if (s.groups.isEmpty()) s.groups.push_back(Group{});
    s.activeGroup = o["activeGroup"].toInt(s.groups[0].id);
    if (!s.group(s.activeGroup)) s.activeGroup = s.groups[0].id;
    s.editActiveOnly = o["editActiveOnly"].toBool(false);
    for (const auto &v : o["parameters"].toArray()) {
        QJsonObject j = v.toObject();
        s.parameters.push_back(Parameter{j["name"].toString(), j["expression"].toString(), j["value"].toDouble()});
    }

    for (const auto &v : o["geometry"].toArray()) {
        QJsonObject j = v.toObject();
        Geo g;
        g.id = j["id"].toInt();
        g.group = j["group"].toInt(1);
        g.construction = j["construction"].toBool();
        g.name = j["name"].toString();
        QString t = j["type"].toString();
        if (t == "line") { g.type = Geo::Line; g.p1 = pt(j["p1"]); g.p2 = pt(j["p2"]); }
        else if (t == "point") { g.type = Geo::Point; g.p1 = pt(j["p"]); }
        else if (t == "circle") { g.type = Geo::Circle; g.center = pt(j["center"]); g.r = j["r"].toDouble(); }
        else if (t == "arc") {
            g.type = Geo::Arc; g.center = pt(j["center"]); g.r = j["r"].toDouble();
            g.a0 = j["startAngle"].toDouble(); g.a1 = j["endAngle"].toDouble();
        } else if (t == "ellipse" || t == "arcOfEllipse") {
            g.type = t == "ellipse" ? Geo::Ellipse : Geo::ArcOfEllipse;
            g.center = pt(j["center"]); g.r = j["majorRadius"].toDouble(); g.r2 = j["minorRadius"].toDouble();
            g.rot = j["angle"].toDouble();
            g.a0 = j["startAngle"].toDouble(); g.a1 = j["endAngle"].toDouble();
        } else if (t == "arcOfHyperbola") {
            g.type = Geo::ArcOfHyperbola;
            g.center = pt(j["center"]); g.r = j["majorRadius"].toDouble(); g.r2 = j["minorRadius"].toDouble(); g.rot = j["angle"].toDouble();
            g.a0 = j["startParam"].toDouble(); g.a1 = j["endParam"].toDouble();
        } else if (t == "arcOfParabola") {
            g.type = Geo::ArcOfParabola;
            g.center = pt(j["vertex"]); g.r = j["focalLength"].toDouble(); g.rot = j["angle"].toDouble();
            g.a0 = j["startParam"].toDouble(); g.a1 = j["endParam"].toDouble();
        } else if (t == "bspline") {
            g.type = Geo::BSpline; g.degree = j["degree"].toInt(3); g.periodic = j["periodic"].toBool();
            for (const auto &p : j["poles"].toArray()) g.poles << pt(p);
            for (const auto &x : j["weights"].toArray()) g.weights << x.toDouble();
            for (const auto &x : j["knots"].toArray()) g.knots << x.toDouble();
            for (const auto &x : j["mults"].toArray()) g.mults << x.toInt();
            Curves::normaliseBSpline(g);
            if (g.poles.size() < 2) continue;
        } else if (t == "text") {
            g.type = Geo::Text; g.p1 = pt(j["p"]); g.text = j["text"].toString(); g.r = j["height"].toDouble(5);
            g.rot = j["angle"].toDouble(); g.font = j["font"].toString();
            g.bold = j["bold"].toBool(); g.italic = j["italic"].toBool();
            g.textHandle = j["handle"].toInt(0); g.textHeightMode = j["mode"].toString() != "width";
        } else continue;  // unknown types are skipped (forward compatibility)
        s.geometry.push_back(g);
        s.nextId = std::max(s.nextId, g.id + 1);
    }
    for (const auto &v : o["constraints"].toArray()) {
        QJsonObject j = v.toObject();
        Constraint c;
        if (!Constraint::typeFromName(j["type"].toString(), &c.type)) continue;
        c.id = j["id"].toInt();
        for (const auto &r : j["refs"].toArray()) {
            QJsonObject ro = r.toObject();
            c.refs.push_back(Ref{ro["geo"].toInt(), posFromName(ro["pos"].toString())});
        }
        c.value = j["value"].toDouble();
        c.value2 = j["value2"].toDouble();
        c.driving = j["driving"].toBool(true);
        c.group = j["group"].toInt(0);
        c.name = j["name"].toString();
        c.expression = j["expression"].toString();
        c.active = j["active"].toBool(true);
        c.hidden = j["hidden"].toBool(false);
        c.visible = j["visible"].toBool(true);
        c.labelDistance = j["labelDistance"].toDouble();
        c.labelPosition = j["labelPosition"].toDouble();
        c.orientation = j["orientation"].toInt(0);
        if (c.type == Constraint::InternalAlignment) {
            const QString a = j["alignment"].toString();
            for (int i = 1; i <= 11; ++i) if (i != 9 && a == kAlignNames[i]) c.alignment = i;
            if (a == "bsplineKnot") { c.alignment = Constraint::BSplineKnotPoint; c.alignIndex = j["knot"].toInt(); }
            if (!c.alignment) continue;
        }
        s.constraints.push_back(c);
        s.nextConstraintId = std::max(s.nextConstraintId, c.id + 1);
    }
    QJsonObject view = o["view"].toObject();
    s.viewCenter = pt(view["center"]);
    s.viewZoom = view["zoom"].toDouble(4.0);
    s.exportSettings = o["exportSettings"].toObject();
    // files from before m30 have no orientation: read the side from the saved geometry (as FreeCAD
    // 26.3's migrateConstraintOrientations)
    for (Constraint &c : s.constraints) s.setOrientation(c, false);
    s.migrateTexts();   // texts from before m30 get their handle line
    if (o["labels"].toString() != "freecad")   // before m34: labels measured from the outer point
        for (Constraint &c : s.constraints) Dimension::migrateLabel(s, c);
    s.updateTexts();
    *this = s;
    return true;
}

bool Sketch::save(const QString &path, QString *error) const
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) { *error = f.errorString(); return false; }
    // "format" goes first (Qt sorts keys), so the file type can be told from its first bytes:
    // ".cov" is shared with other programs (see resources/linux/constraint-vector-mime.xml).
    QJsonObject o = toJson();
    const QString format = o.take("format").toString(), version = QString::number(o.take("version").toInt());
    QByteArray body = QJsonDocument(o).toJson(QJsonDocument::Indented);
    const QByteArray head = "{\n    \"format\": \"" + format.toUtf8() + "\",\n    \"version\": " + version.toUtf8() + (o.isEmpty() ? "\n" : ",\n");
    body.replace(0, body.indexOf('\n') + 1, head);   // "{\n" -> "{\n format, version,\n"
    f.write(body);
    return true;
}

bool Sketch::load(const QString &path, QString *error)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) { *error = f.errorString(); return false; }
    QJsonParseError pe;
    QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
    // ".cov" is also used by other programs (code coverage data from Julia, PHPUnit and others;
    // old Windows fax cover pages): say so when the file isn't ours.
    const QString notOurs = "This is not a Constraint Vector file. Other programs use \".cov\" too "
                            "(code coverage data, Windows fax cover pages).";
    if (doc.isNull()) { *error = notOurs + "\n(" + pe.errorString() + ")"; return false; }
    if (!doc.isObject() || doc.object()["format"].toString() != kFormat) { *error = notOurs; return false; }
    return fromJson(doc.object(), error);
}
