// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#pragma once
#include "Expression.h"
#include <QHash>
#include <QJsonObject>
#include <cmath>
#include <QPointF>
#include <QString>
#include <QVector>
#include <QSet>

// Point position on a geometry, numbered as in FreeCAD's Sketcher.
// B-spline control points ("poles") are kPoleBase + index.
enum PointPos { Edge = 0, Start = 1, End = 2, Mid = 3 /* centre */ };
constexpr int kPoleBase = 10;
inline bool isPolePos(int pos) { return pos >= kPoleBase; }

// Reference to a geometry (pos = Edge) or one of its points.
struct Ref {
    int geo = 0;
    int pos = Edge;
    bool isPoint() const { return pos != Edge; }
    bool operator==(const Ref &o) const { return geo == o.geo && pos == o.pos; }
};

// One piece of sketch geometry. Coordinates are in mm, Y axis up.
struct Geo {
    enum Type { Line, Circle, Arc, Point, Ellipse, ArcOfEllipse, BSpline, Text, ArcOfHyperbola, ArcOfParabola };
    int id = 0;
    Type type = Line;
    int group = 0;            // 0 = "the active group" when added to a sketch
    QString name;             // optional, unique (shares the namespace with dimensions and parameters)
    bool construction = false;
    QPointF p1, p2;           // Line endpoints; Point uses p1
    QPointF center;           // Circle / Arc
    double r = 0;             // Circle / Arc
    double a0 = 0, a1 = 0;    // Arc start/end angle (radians, CCW, a1 > a0); ArcOfEllipse: parameter angles
    // Ellipse / ArcOfEllipse: r = major radius, r2 = minor radius, rot = direction of the major
    // axis (radians). A point at parameter u: center + r cos(u) * major + r2 sin(u) * minor.
    // Text: p1 = anchor (left end of the baseline), r = height (cap height), rot = angle.
    // ArcOfHyperbola (FreeCAD's): r = major radius a, r2 = minor radius b, rot = major axis
    // direction; a point at parameter u: center + a cosh(u) * major + b sinh(u) * minor.
    // ArcOfParabola: center = vertex, r = focal length f, rot = direction from vertex to focus;
    // a point at u: vertex + u^2 / (4f) * major + u * minor. a0 < a1 are the parameters.
    double r2 = 0;
    double rot = 0;
    // BSpline (like OpenCascade/FreeCAD): poles, weights, distinct knots with multiplicities.
    // Not periodic: clamped (end multiplicities degree + 1), so Start/End are the first/last pole.
    QVector<QPointF> poles;
    QVector<double> weights;
    QVector<double> knots;
    QVector<int> mults;
    int degree = 3;
    bool periodic = false;
    // Text
    QString text;
    QString font;             // family; empty = default sans
    bool bold = false, italic = false;
    // FreeCAD 26.3: a text follows its handle, a construction line (constrain the line to place,
    // size and turn the text). Height mode: the handle goes up from the bottom-left corner of the
    // text's bounding box and its length is the text's height; width mode: it runs along the
    // bottom and its length is the width. p1 / r / rot are then derived from it (TextPath::placeOnHandle).
    int textHandle = 0;
    bool textHeightMode = true;

    bool isCurve() const { return type != Point && type != Text; }
    bool isConic() const { return type == Ellipse || type == ArcOfEllipse; }
    bool isClosed() const { return type == Circle || type == Ellipse || (type == BSpline && periodic); }
    QPointF majorDir() const { return {std::cos(rot), std::sin(rot)}; }
    QPointF minorDir() const { return {-std::sin(rot), std::cos(rot)}; }
    QPointF ellipsePoint(double u) const { return center + r * std::cos(u) * majorDir() + r2 * std::sin(u) * minorDir(); }
    QPointF hyperbolaPoint(double u) const { return center + r * std::cosh(u) * majorDir() + r2 * std::sinh(u) * minorDir(); }
    QPointF parabolaPoint(double u) const { return center + (u * u / (4 * r)) * majorDir() + u * minorDir(); }
    bool isOpenConic() const { return type == ArcOfHyperbola || type == ArcOfParabola; }
    QPointF focus() const;   // hyperbola: the focus inside the branch; parabola: the focus
    double focusDistance() const { return std::sqrt(std::max(0.0, r * r - r2 * r2)); }

    QPointF arcStart() const;
    QPointF arcEnd() const;
    QPointF point(int pos) const;
    QVector<int> pointPositions() const;   // the PointPos values this type has
    QPointF labelAnchor() const;           // where constraint labels go
    double distanceTo(const QPointF &p) const;  // for picking
};

struct Constraint {
    enum Type {
        Coincident, PointOnObject, Horizontal, Vertical, Parallel, Perpendicular,
        Tangent, Equal, Symmetric, Lock, Block, InternalAlignment,
        RigidGroup,   // FreeCAD 26.3 "Group": refs [handle line, members...]; the members follow the handle rigidly
        Distance, DistanceX, DistanceY, Radius, Diameter, Angle,
    };
    // InternalAlignment kinds, numbered as FreeCAD's InternalAlignmentType.
    // refs: [helper element, ellipse]. Major/minor: a line along that axis (Start at the positive
    // end); foci: points.
    enum Alignment { NoAlignment = 0, EllipseMajorDiameter = 1, EllipseMinorDiameter = 2, EllipseFocus1 = 3, EllipseFocus2 = 4,
                     HyperbolaMajor = 5, HyperbolaMinor = 6, HyperbolaFocus = 7, ParabolaFocus = 8,
                     BSplineKnotPoint = 10, ParabolaFocalAxis = 11 };   // refs: [point, B-spline]; alignIndex = knot index
    int id = 0;
    Type type = Coincident;
    QVector<Ref> refs;
    double value = 0;     // mm or radians; Lock: x
    double value2 = 0;    // Lock: y
    bool driving = true;  // false = reference (measured only)
    bool active = true;   // false = switched off: kept, but the solver ignores it (FreeCAD "Deactivate")
    bool hidden = false;  // in FreeCAD's "virtual space": still solved, not drawn in the normal view
    bool visible = true;  // FreeCAD's IsVisible: drawn (in its space); the list's filter can set it ("display only filtered")
    QString name;
    QString expression;         // dimensional only: formula; when set, value is computed from it
    // Where the dimension is drawn (like FreeCAD's LabelDistance / LabelPosition). 0, 0 = automatic.
    double labelDistance = 0;   // mm: offset of the dimension line (angle: arc radius)
    double labelPosition = 0;   // mm along the dimension (radius/diameter: angle in radians)
    int alignment = NoAlignment;
    int alignIndex = 0;   // BSplineKnotPoint: which knot
    int group = 0;        // owner group (the "sketch" it was made in); 0: the group of its newest element
    // FreeCAD 26.3 constraint orientation (same flag values): the side a point (point-line
    // distance) or circle (line-circle/arc tangency) is on, as seen along the line from its start.
    // 0 = not known yet: taken from the geometry when the constraint is added or a file is loaded.
    enum Orientation { OrientNone = 0, CounterClockwise = 1, Clockwise = 2, Internal = 4, External = 8 };
    int orientation = OrientNone;

    bool isDimensional() const { return type >= Distance; }
    bool isAngle() const { return type == Angle; }
    static QString typeName(Type t);
    static bool typeFromName(const QString &s, Type *t);
};

// Built-in sketch axes, numbered as in FreeCAD: -1 = horizontal axis (its Start is the origin),
// -2 = vertical axis. They are never stored in Sketch::geometry and can't be moved.
constexpr int kHAxis = -1;
constexpr int kVAxis = -2;
inline bool isAxis(int geo) { return geo == kHAxis || geo == kVAxis; }

// A named value usable in formulas (like a FreeCAD spreadsheet cell / varset).
struct Parameter {
    QString name;
    QString expression;   // a number or a formula
    double value = 0;     // last evaluated value (display units: mm / degrees)
};

struct Group {
    int id = 1;
    QString name = "Sketch";
    bool visible = true;   // hidden: not drawn, not pickable, not exported (unless asked)
    // Edit off (FreeCAD's "separate sketch" feel): drawn in plain colours, its constraints not
    // drawn; can be picked as a reference (constraints from editable geometry to it), but nothing
    // can move or change it. Its own constraints are still solved, on their own, first.
    bool edit = true;
};

class Sketch {
public:
    QVector<Geo> geometry;
    QVector<Constraint> constraints;
    QVector<Group> groups{Group{}};
    QVector<Parameter> parameters;
    int activeGroup = 1;            // new geometry goes here
    bool editActiveOnly = false;    // groups: only the active group is editable (switch above the list)
    int nextId = 1;
    int nextConstraintId = 1;
    QPointF viewCenter;
    double viewZoom = 4.0;    // pixels per mm
    QJsonObject exportSettings;   // last-used export options (see ExportOptions)

    int add(Geo g);
    int addConstraint(Constraint c);
    // FreeCAD SketchObject::setOrientation: records the side from the current geometry (reset:
    // even if one is recorded). Point-line and circle-line distances and line-circle/arc tangency
    // have a side; circle-line and circle-circle distances also record inside/outside.
    void setOrientation(Constraint &c, bool reset) const;
    static bool hasOrientation(const Constraint &c) { return c.orientation & (Constraint::CounterClockwise | Constraint::Clockwise); }
    bool remove(int id);            // also removes constraints that reference it (a text and its handle go together)
    const Geo *textOf(int handleId) const;   // the text a handle line drives, or nullptr
    // FreeCAD 26.3 Group constraints, "rigid groups" here (SketchObject::isInGroup / getGroupHandleIfInGroup /
    // getGroupGeometries): the members are not solved; they follow the handle line.
    const Constraint *rigidGroupOf(int geoId, bool includeHandle = false) const;   // the group it is in
    int rigidHandleOf(int geoId) const;              // its group's handle line, or geoId itself
    QVector<int> rigidMembers(int handleId) const;   // empty if it is no group handle
    QHash<int, int> rigidHandleMap() const;          // member id -> its handle (for drawing and picking)
    // Place every text on its handle (after solving or moving its handle). Needs fonts (a
    // QGuiApplication); without them the texts keep their last placement.
    void updateTexts();
    // Texts from before m30 (no handle): give each a handle where it is, so it doesn't move.
    // A Block on the text goes to the handle; other constraints on its anchor are dropped (returned).
    QStringList migrateTexts();
    bool removeConstraint(int id);
    const Group *group(int id) const;
    Group *group(int id);
    const Group *groupOf(int geoId) const;   // the group a geometry belongs to (nullptr for axes)
    bool isVisible(int geoId) const { const Group *g = groupOf(geoId); return !g || g->visible; }
    bool isEditable(int geoId) const { const Group *g = groupOf(geoId); return g ? g->visible && g->edit : false; }
    bool isFrozen(int geoId) const { const Group *g = groupOf(geoId); return g && !g->edit; }   // edit off: solver can't move it
    bool hasFrozen() const { for (const Group &g : groups) if (!g.edit) return true; return false; }
    // Every element it refers to is in a group with edit off: not drawn, not solved with the rest,
    // can't be changed.
    bool constraintFrozen(const Constraint &c) const;
    int constraintGroup(const Constraint &c) const;   // owner: c.group, or the group of its newest element
    // Solver pass for groups with edit off (transient, not saved): 1 = solve them alone, with the
    // editable geometry held fixed (FreeCAD: the other sketch recomputes after this one).
    int solvePass = 0;
    // Applies editActiveOnly: the active group editable, all others not.
    void applyEditActiveOnly() { if (editActiveOnly) for (Group &g : groups) g.edit = g.id == activeGroup; }
    int addGroup(const QString &name);
    // Move a group to position `index` in the list (clamped). The list order is the SVG export's
    // stacking order: later groups are drawn on top. False if nothing moved.
    bool moveGroup(int id, int index);
    Geo *find(int id);              // user geometry only (axes: nullptr)
    const Geo *find(int id) const;  // also returns the built-in axes
    Constraint *findConstraint(int id);
    const Constraint *findConstraintConst(int id) const { return const_cast<Sketch *>(this)->findConstraint(id); }
    // Rename a dimension and update every formula that uses the old name. Returns false if taken/invalid.
    bool renameDimension(int id, const QString &name, QString *error);
    bool renameElement(int geoId, const QString &name, QString *error);
    bool nameInUse(const QString &name, int exceptConstraint = 0, int exceptGeo = 0) const;
    static QString typeLabel(const Geo &g);   // "Line", "Circle", ...
    QPointF pointAt(const Ref &r) const;
    // Direction of a line ref used in an angle: Start/Edge = p1->p2, End = p2->p1 (as in FreeCAD).
    QPointF lineDir(const Ref &r) const;

    double measure(const Constraint &c) const;  // current value from geometry
    // What a Distance constraint measures, from its refs (FreeCAD Sketch::addDistanceConstraint).
    // Circle means a circle or an arc of circle (its edge).
    enum class DistanceKind { None, Length, ArcLength, PointPoint, PointLine, PointCircle, CircleCircle, CircleLine };
    DistanceKind distanceKind(const Constraint &c) const;
    // Distances that must be > 0 (FreeCAD allows 0 and below for the circular ones).
    bool distanceMustBePositive(const Constraint &c) const;

    // Formulas: evaluate parameters and dimension expressions (in dependency order) and set values.
    // Returns false if anything failed; failures are reported per constraint id / parameter name.
    bool evaluateExpressions(QHash<int, QString> *constraintErrors = nullptr,
                             QHash<QString, QString> *parameterErrors = nullptr);
    // Value of a name in formulas (parameter or named dimension), in display units.
    bool lookupName(const QString &name, double *value) const;
    // The unit of a parameter (from its formula) or a named dimension (mm or deg), for FreeCAD's
    // unit check in formulas; unknown for names that aren't there or are in a loop.
    Expr::Unit nameUnit(const QString &name, int depth = 0) const;
    // Panel filters ("only shown groups"): a constraint on an element of a shown group; the
    // parameters such constraints use, directly or through other parameters.
    bool constraintInShownGroups(const Constraint &c) const;
    QSet<QString> parametersUsedByShownGroups() const;
    static double toDisplay(const Constraint &c, double v) { return c.isAngle() ? v * 180 / M_PI : v; }
    static double fromDisplay(const Constraint &c, double v) { return c.isAngle() ? v * M_PI / 180 : v; }
    void updateReferenceValues();

    QJsonObject toJson() const;
    bool fromJson(const QJsonObject &o, QString *error);
    bool save(const QString &path, QString *error) const;
    bool load(const QString &path, QString *error);
};
