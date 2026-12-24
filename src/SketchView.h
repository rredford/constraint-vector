// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#pragma once
#include "Sketch.h"
#include "DimensionTool.h"
#include "Solver.h"
#include <QTransform>
#include <QWidget>
#include <QTimer>

// The drawing canvas. Owns the view transform (pan/zoom), the active tool and the selection.
#include "SketchTools.h"
struct TransformSpecOut { Tools::TransformSpec spec; };
class SketchView : public QWidget {
    Q_OBJECT
public:
    enum Tool { Select, DrawPoint, DrawLine, DrawPolyline, DrawCircle, DrawArc, DrawRect, DrawPolygon, DrawSlot, Fillet, Trim, Split, Extend, Mirror,
                DrawEllipse, DrawArcEllipse, DrawBSpline, DrawText, DrawArc3, DrawArcSlot, Chamfer, Offset,
                DrawBSplinePeriodic, DrawBSplineInterp, DrawBSplineInterpPeriodic, DrawArcHyperbola, DrawArcParabola,
                TranslateTool, RotateTool, ScaleTool, KnotMultUp, KnotMultDown, InsertKnot,
                Dimension };   // FreeCAD's Dimension tool (D): see SketchViewDimension.cpp

    explicit SketchView(Sketch *sketch, QWidget *parent = nullptr);

    void setTool(Tool t);
    Tool tool() const { return m_tool; }
    // Snapping, as FreeCAD 1.1's Sketcher "Snap" menu: master switch, snap to objects (points,
    // curves, line/arc middles, axes), snap to grid (within a fifth of the grid step), and angle
    // snap while Ctrl is held (relative to the previous point).
    struct SnapSettings { bool enabled = true, objects = true, grid = false; double angleDeg = 5; };
    void setSnapSettings(const SnapSettings &s) { m_snapSettings = s; update(); }
    const SnapSettings &snapSettings() const { return m_snapSettings; }
    // On-view parameters (FreeCAD 1.1): type values while drawing. 0 = off, 1 = dimensional only
    // (FreeCAD's default), 2 = positional and dimensional.
    void setOnViewParameters(int mode) { m_ovpMode = std::clamp(mode, 0, 2); ovpReset(); update(); }
    int onViewParameters() const { return m_ovpMode; }
    // FreeCAD's geometry creation mode (Toggle construction with nothing selected)
    void setConstructionMode(bool on) { if (m_construction != on) { m_construction = on; emit constructionModeChanged(on); } }
    bool constructionMode() const { return m_construction; }
    // FreeCAD's constraint creation mode (Toggle driving/reference with nothing selected): new
    // dimensions are made as reference (measured, no value asked)
    void setReferenceMode(bool on) { if (m_referenceMode != on) { m_referenceMode = on; emit referenceModeChanged(on); } }
    bool referenceMode() const { return m_referenceMode; }
    void toggleConstructionOnSelection();
    void deleteSelection();
    void fitAll();
    void syncFromSketch();      // after load / undo: re-solve and redraw
    void storeViewInSketch();
    void resolve();             // run solver, update status + colours
    // FreeCAD Preferences > Sketcher > Dimensioning: radius or diameter first (0 auto, 1 diameter, 2 radius)
    void setDimensionRadiusMode(int m) { m_dimRadius = Dimension::RadiusMode(std::clamp(m, 0, 2)); }
    bool dimensionBusy() const { return m_dimActive; }   // a dimension is being made (shown, not yet added)
    const SolveResult &lastResult() const { return m_result; }
    // Big sketches: after a drag the shape is solved at once and its check (degrees of freedom,
    // redundancy, free elements) runs in the background; until it arrives the previous check is
    // shown. Sketches whose last full solve took less than this many ms are checked at once.
    static inline double asyncCheckMs = 30;
    bool checkPending() const { return m_checkPending; }
    void waitForCheck();        // tests: until the background check has arrived

    // Builds constraint(s) of this type from the current selection.
    void applyConstraint(Constraint::Type type);
    void setHighlightedConstraint(int id) { m_highlight = id; update(); }
    int highlightedConstraint() const { return m_highlight; }
    bool hasSelection() const { return !m_selected.isEmpty(); }
    QVector<int> selectedGeometry() const;                   // ids of selected elements (points count for their element)
    void selectGeometry(const QVector<int> &ids);
    void setSelection(const QVector<Ref> &refs) { m_selected = refs; update(); }   // points and edges (scripts, tests)
    const QVector<Ref> &selection() const { return m_selected; }
    void mirrorSelection();      // FreeCAD Symmetry: with a selection, then click the mirror line / point / axis
    void setMirrorOptions(bool keepConstraints, bool deleteOriginals) { m_mirrorConstraints = keepConstraints; m_mirrorDelete = deleteOriginals; }
    void copySelection();
    void cutSelection();
    void paste();
    void clearSelection() { m_selected.clear(); m_hover = {}; notifySelection(); update(); }
    void setPolygonSides(int n) { m_polygonSides = std::max(3, n); update(); }
    void editConstraintValue(int id);
    void toggleConstraintDriving(int id);
    void renameConstraint(int id, const QString &name);
    void deleteConstraint(int id);
    // FreeCAD's virtual space: hidden constraints are drawn only when the hidden set is shown
    // (Z, Z with nothing selected), and only they are then.
    void setConstraintsHidden(const QVector<int> &ids, bool hidden);
    void setConstraintsVisible(const QSet<int> &visibleIds);   // all others invisible
    void setConstraintsActive(const QVector<int> &ids, bool active);   // FreeCAD Deactivate / Activate
    void setShowHidden(bool on) { m_showHidden = on; update(); emit showHiddenChanged(on); }
    bool showHidden() const { return m_showHidden; }
    // Constraints panel "Hide all on sketch": draw no constraints (except the selected one); the
    // constraints' own hidden flags are left alone.
    void setHideAllConstraints(bool on) { m_hideAllConstraints = on; update(); }

signals:
    void cursorMoved(QPointF mm);
    void aboutToModify();       // emitted before any change (for undo)
    void modified();
    void solved(const SolveResult &r);
    void toolChanged(Tool t);
    void constructionModeChanged(bool on);
    void referenceModeChanged(bool on);
    void toolOptionsChanged();   // construction method or rectangle options
    void message(const QString &text);
    void constraintClicked(int id);
    void selectionChanged(const QVector<int> &geoIds);
    void hoverInfo(const QString &text);
    void showHiddenChanged(bool on);

protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *) override;
    void keyPressEvent(QKeyEvent *) override;
    bool event(QEvent *) override;

private:
    QTransform worldToScreen() const;
    QPointF toWorld(const QPointF &screen) const;
    QPointF snapped(const QPointF &world, Ref *hit) const;
    Ref pick(const QPointF &world, bool editableOnly = false) const;   // editableOnly: skip groups with edit off
    double gridStep() const;
public:
    // Grid (FreeCAD 1.1 Sketcher_Grid): shown or not; spacing automatic (adapts to the zoom) or a
    // fixed size in mm; a major line every n minor lines. Snap to grid uses the same spacing.
    struct GridSettings { bool show = true, automatic = true; double size = 10; int majorEvery = 5; };
    void setGridSettings(const GridSettings &g) { m_grid = g; update(); }
    const GridSettings &gridSettings() const { return m_grid; }
private:
    GridSettings m_grid;
    void drawGeo(class QPainter &p, const Geo &g, const QTransform &t) const;
    void drawConstraintLabels(class QPainter &p, const QTransform &t) const;
    void cancelTool();
public:
    // Construction methods (FreeCAD 1.1 tool widget; M cycles them while drawing).
    QStringList toolMethods() const;
    int toolMethod() const;
    void setToolMethod(int i);
    void cycleToolMethod() { const int n = toolMethods().size(); if (n > 1) setToolMethod((toolMethod() + 1) % n); }
    // Rectangle options (FreeCAD: "Rounded corners", "Frame"): extra clicks set the radius / thickness.
    bool rectRounded() const { return m_rectRounded; }
    bool rectFrame() const { return m_rectFrame; }
    void setRectOptions(bool rounded, bool frame) { m_rectRounded = rounded; m_rectFrame = frame; m_clicks.clear(); m_clickRefs.clear(); ovpReset(); emit toolOptionsChanged(); update(); }
    QString toolHint() const;   // what the next click does
private:
    QHash<int, int> m_methods;   // tool -> method index
    bool m_rectRounded = false, m_rectFrame = false;
    int method(Tool t) const { return m_methods.value(int(t), 0); }
    int rectCornerClicks() const { return method(DrawRect) >= 2 ? 3 : 2; }
    int rectClicks() const { return rectCornerClicks() + (m_rectRounded ? 1 : 0) + (m_rectFrame ? 1 : 0); }
    void finishRectangleShape();
    void finishGeometry(const Geo &g, const Geo *attachText = nullptr);   // attachText: a text whose handle is this line
    void finishRectangle(QPointF a, QPointF b);
    void finishBSpline();
    int tangentCandidate(QPointF start, QPointF end, int skip) const;
public:
    // The constraints the next click would add automatically (FreeCAD draws their icons by the cursor).
    QVector<Constraint::Type> suggestedConstraints() const;
private:
    bool isSplineTool() const { return m_tool == DrawBSpline || m_tool == DrawBSplinePeriodic || m_tool == DrawBSplineInterp || m_tool == DrawBSplineInterpPeriodic; }
    bool splineThroughPoints() const { return m_tool == DrawBSplineInterp || m_tool == DrawBSplineInterpPeriodic; }
    bool splinePeriodic() const { return m_tool == DrawBSplinePeriodic || m_tool == DrawBSplineInterpPeriodic; }
public:
    // B-spline by control points: the degree asked for (FreeCAD: U raises, J lowers; default 3).
    // A curve gets at most (control points - 1), or the number of control points when periodic.
    int splineDegree() const { return m_splineDegree; }
    // Translate / Rotate / Scale (FreeCAD): copies (0 = move; U / J), rows (Translate; R / F),
    // equal constraints instead of copied sizes, keep the originals (Scale; U).
    // B-spline tools acting on the selection (FreeCAD's): degree +1 / -1, convert to B-spline, join.
    // FreeCAD's B-spline information layer (all on by default, as FreeCAD)
    enum BSplineInfo { InfoDegree = 1, InfoPolygon = 2, InfoComb = 4, InfoMultiplicity = 8, InfoWeight = 16 };
    int bsplineInfo() const { return m_bsInfo; }
    void setBSplineInfo(int flags) { m_bsInfo = flags; update(); }
    void bsplineDegreeOnSelection(int delta);
    void convertSelectionToBSpline();
    void joinSelection();
    bool isTransformTool() const { return m_tool == TranslateTool || m_tool == RotateTool || m_tool == ScaleTool; }
    int xfCopies() const { return m_xfCopies; }
    int xfRows() const { return m_xfRows; }
    bool xfEqual() const { return m_xfEqual; }
    bool scaleKeep() const { return m_scaleKeep; }
    void setXfCopies(int n) { m_xfCopies = std::clamp(n, 0, 999); emit toolOptionsChanged(); update(); }
    void setXfRows(int n) { m_xfRows = std::clamp(n, 1, 999); emit toolOptionsChanged(); update(); }
    void setXfEqual(bool on) { m_xfEqual = on; emit toolOptionsChanged(); }
    void setScaleKeep(bool on) { m_scaleKeep = on; emit toolOptionsChanged(); }
    bool filletPreserve() const { return m_filletPreserve; }
    void setFilletPreserve(bool on) { m_filletPreserve = on; emit toolOptionsChanged(); update(); }
    bool isFilletTool() const { return m_tool == Fillet || m_tool == Chamfer; }
    // Auto-constraints (FreeCAD's Autoconstraints switch): constraints added from where a click
    // or a dropped point lands. Off: snapping still places, nothing is tied.
    bool autoConstraints() const { return m_autoConstraints; }
    void setAutoConstraints(bool on) { m_autoConstraints = on; update(); }
    // FreeCAD 26.3: while dragging a point, hold still this long to see what it would be tied to;
    // releasing adds it. < 0: off.
    int dragAutoConstraintDelay() const { return m_dragAutoDelay; }
    void setDragAutoConstraintDelay(int ms) { m_dragAutoDelay = ms; }
    const QVector<Constraint> &dragSuggestions() const { return m_dragSuggest; }
    void setSplineDegree(int d) { m_splineDegree = std::clamp(d, 1, 25); emit toolOptionsChanged(); update(); }
private:
    int m_splineDegree = 3;
    bool editTextGeo(Geo &g, const QString &title);    // text dialog; false = cancelled
    void editText(int id);
    QVector<DragTarget> wholeTargets(int id, const Geo &g0, QPointF delta) const;   // move an element as a unit
    bool askValue(Constraint &c);
    void placeClick();          // a draw-tool click at m_cursor (mouse or typed values)
    void placeClickImpl();
    void updateDrawCursor(QPointF world);   // snapping + typed values + arc sweep tracking
    void addSnapConstraint(Ref point, Ref snap);   // auto-constraint for a click that snapped to `snap`

    // ---- on-view parameters (SketchViewInput.cpp) ----
    struct Ovp {
        enum Kind { X, Y, Length, Angle, Radius, Width, Height, Sweep };
        Kind kind = X;
        bool dimensional = false;
        double value = 0;       // mm or degrees; the live value until set
        QString text;           // typed
        bool set = false;       // typed: the value is enforced
        bool finished = false;  // Enter/Tab: locked
        bool formula = false;   // the text uses names: the constraint keeps it as its formula
        QString error;          // why the text isn't a value (unknown name, wrong unit, ...)
        int step = 0;
        QPointF click;          // (log) where the step's click was
        // label geometry (world): dimension from a to b; angle: centre a, from ang0 by ang1 (rad)
        QPointF a, b;
        double ang0 = 0, ang1 = 0;
    };
    QVector<Ovp::Kind> ovpKinds(int step) const;
    bool ovpVisible(const Ovp &o) const;
    void ovpReset();                    // fresh parameters for the current step
    QPointF ovpEnforce(QPointF p);      // typed values override the cursor
    void ovpUpdateLive();               // unset parameters follow the cursor; label geometry
    bool ovpKey(QKeyEvent *e);          // true = consumed
    bool ovpWantsKey(const QKeyEvent *e) const;   // the key belongs to a box (before shortcuts take it)
    bool ovpEditing() const;            // the focused box is being typed into
    void ovpPaint(class QPainter &p, const QTransform &t);
    int ovpAt(QPointF screen) const;
    void ovpAfterChange();              // re-place the cursor; advance when the step is complete
    void ovpCommitStep();               // log the step's set values (before a click)
    void ovpAddConstraints(const QVector<int> &made);   // constraints for the typed values
    QPointF ovpAnchor() const;          // where lengths and angles of this step are measured from
    QVector<Ovp> m_ovp;                 // current step
    QVector<Ovp> m_ovpLog;              // set values of earlier steps of this shape
    int m_ovpFocus = -1;
    int m_ovpMode = 1;
    int m_ovpStep = -1;
    int m_lengthSign = 0, m_widthSign = 0, m_sideSign = 0;
    mutable QVector<QPair<QRectF, int>> m_ovpRects;
    QPointF m_lastWorld;                // raw mouse position (re-used after typing)
    bool m_ovpBusy = false;
    SnapSettings m_snapSettings;
    double m_angleSnapLast = 0;
    void commit();              // after a model change: solve + notify

    Sketch *m_sketch;
    SolveResult m_result;
    int m_solveGen = 0;         // bumped by every change of the solved state; stale checks are dropped
    double m_lastSolveMs = 0;   // how long the last full solve (with its check) took
    bool m_checkPending = false;
    void checkLater();
    Tool m_tool = Select;
    QPointF m_center;           // world point at widget centre
    double m_zoom = 4.0;        // px per mm
    bool m_construction = false;
    bool m_referenceMode = false;
    int m_polygonSides = 6;
    double m_arcSweep = 0, m_arcLastAngle = 0;
    int m_extendGeo = 0;            // Extend tool: element picked at step 1
    bool m_extendFromStart = false;
    Geo m_extendPreview;
    int m_extendPos = 0;
    QVector<int> m_mirrorIds;       // Mirror tool: elements to mirror
    QVector<int> m_offsetIds;       // Offset tool: elements to offset
    QVector<int> m_xfIds;           // Translate / Rotate / Scale: the elements
    int m_xfCopies = 0, m_xfRows = 1;
    int m_bsInfo = InfoDegree | InfoPolygon | InfoComb | InfoMultiplicity | InfoWeight;
    // Curvature combs, kept per B-spline until it changes; the key is a hash of the spline's shape.
    struct CombCache { size_t key = 0; double scale = 0; QVector<QPointF> at, curv; };
    QHash<int, CombCache> m_combCache;
public:
    QHash<int, QVector<QLineF>> combTeeth() const;   // the last painted combs (sketch coordinates), for tests
private:
    void paintBSplineInfo(QPainter &p, const QTransform &t);
    bool m_xfEqual = false, m_scaleKeep = false;
    bool xfSpec(bool withCursor, struct TransformSpecOut *out) const;
    void transformClick();
    double m_offsetDistance = 0;
    QVector<Geo> m_offsetPreview;
    bool m_autoConstraints = true;
    int m_dragAutoDelay = 400;          // ms (FreeCAD's DragAutoConstraintDelay)
    QTimer *m_dwellTimer = nullptr;
    QVector<Constraint> m_dragSuggest;  // what dropping the dragged point here would add
    QPointF m_dragPointStart;
    void updateDragSuggestions();
    bool singlePointDrag() const;
    // Fillet / Chamfer (FreeCAD 26.3): preserve corner (U), the first picked curve (0: none yet)
    bool m_filletPreserve = true;
    Ref m_filletFirst;
    QPointF m_filletFirstAt;
    bool m_mirrorConstraints = true, m_mirrorDelete = false;   // arc tool: signed sweep followed as the cursor moves (FreeCAD)
    bool m_arcReversed = false;
    QVector<Ref> m_selected;    // in click order (matters for some constraints)
    Ref m_hover;                // geo == 0: nothing
    int m_highlight = 0;        // constraint id highlighted from the panel
    bool m_showHidden = false;  // showing FreeCAD's virtual space (the hidden constraints)
    bool m_hideAllConstraints = false;

    QVector<QPointF> m_clicks;  // points collected by the active draw tool
    QVector<Ref> m_clickRefs;   // what each click snapped to (for auto-coincident)
    QPointF m_cursor;           // world position of cursor (snapped)
    Ref m_cursorRef;
    bool m_panning = false;
    QPoint m_panLast;

    // Dragging in Select mode
    Ref m_dragRef;
    QPointF m_dragStart;
    QPoint m_dragStartPx;
    Geo m_dragGeo;              // geometry as it was when the drag started
    Sketch m_dragBackup;        // whole sketch at drag start: restored if the drag ends invalid
    bool m_dragging = false;
    bool m_pressWasSelected = false;

    // Box selection (left-to-right = window, right-to-left = crossing, as in FreeCAD)
    bool m_boxing = false;
    QPoint m_boxStart, m_boxEnd;
    void finishBoxSelection(bool additive);

    mutable QVector<QPair<QRectF, int>> m_iconHits;   // constraint icon / dimension label rects (screen) -> id

    // FreeCAD-style dimensions
    bool linearDim(const Constraint &c, QPointF *a, QPointF *b, QPointF *u) const;
    bool angleDim(const Constraint &c, QPointF *v, double *a0, double *sweep) const;
    QRectF drawDimension(class QPainter &p, const QTransform &t, const Constraint &c, const QColor &col) const;
    QRectF drawDimText(class QPainter &p, QPointF at, double angleDeg, const QString &s, const QColor &col) const;
    void moveLabel(Constraint &c, QPointF w);
    // ---- the Dimension tool (SketchViewDimension.cpp) ----
    QVector<Ref> m_dimPicks;            // picked points and edges
    int m_dimMode = 0;                  // M cycles
    bool m_dimActive = false;           // m_sketch = m_dimBase + the proposal
    Sketch m_dimBase;
    Dimension::Proposal m_dimProp;
    QVector<int> m_dimIds;              // the proposal's constraints in m_sketch
    Dimension::RadiusMode m_dimRadius = Dimension::RadiusMode::Auto;
    void dimStart();                    // the tool is chosen: the selection becomes the first picks
    void dimRebuild(QPointF cursor);
    void dimPlaceLabels(QPointF cursor);
    void dimMove(QPointF cursor);
    void dimClick(QPointF world);
    void dimFinish();
    void dimCancel();
    void orientConstraint(Constraint &c) const;   // make distances positive / angles FreeCAD-like
    int m_labelDrag = 0;
    bool m_labelMoved = false;
    int iconAt(const QPointF &screen) const;
    void notifySelection();
    QVector<int> m_lastNotified;
    Ref m_lastHoverInfo;
};
