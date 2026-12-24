// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#include "MainWindow.h"
#include "DesktopIntegration.h"
#include "Recovery.h"
#include "Solver.h"
#include "FcstdExport.h"
#include <QDialogButtonBox>
#include <QCheckBox>
#include <QFormLayout>
#include "Import2D.h"
#include "SketchView.h"
#include "ViewSettings.h"
#include "ConstraintPanel.h"
#include "ToolbarGroups.h"

static constexpr int kWindowStateVersion = 33;   // m33: Geometry split into four toolbars
#include "ParameterPanel.h"
#include "ImportDialog.h"
#include "SettingsDialog.h"
#include "GroupPanel.h"
#include "ElementsPanel.h"
#include "GroupTransformDialog.h"
#include "SketchTools.h"
#include "Icons.h"
#include "ExportDialog.h"
#include "PdfExport.h"
#include <QDockWidget>
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QStatusBar>
#include <QToolBar>
#include <QSettings>
#include "RecentFiles.h"
#include "UpdateChecker.h"
#include <QVBoxLayout>
#include <QComboBox>
#include <QDialog>
#include <QPushButton>
#include <functional>
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QToolButton>
#include <QWidgetAction>
#include <QMenu>
#include <QRegularExpression>

static const char *kFilter = "Constraint Vector sketch (*.cov)";

MainWindow::MainWindow()
{
    m_view = new SketchView(&m_sketch, this);
    setCentralWidget(m_view);
    resize(1100, 750);

    // File menu
    QMenu *file = menuBar()->addMenu("&File");
    file->addAction("&New", QKeySequence::New, this, &MainWindow::newFile);
    file->addAction("&Open…", QKeySequence::Open, this, &MainWindow::open);
    m_recentMenu = file->addMenu("Open &Recent");
    m_recentMenu->setToolTipsVisible(true);   // the full path
    connect(m_recentMenu, &QMenu::aboutToShow, this, &MainWindow::rebuildRecentMenu);   // drops files that are gone
    rebuildRecentMenu();
    file->addAction("&Save", QKeySequence::Save, this, &MainWindow::save);
    file->addAction("Save &As…", QKeySequence::SaveAs, this, &MainWindow::saveAs);
    file->addSeparator();
    file->addAction("&Import FreeCAD sketches…", QKeySequence("Ctrl+I"), this, [this] {
        QString path = QFileDialog::getOpenFileName(this, "Import FreeCAD sketches", dialogDir(), "FreeCAD document (*.FCStd *.fcstd)");
        if (path.isEmpty()) return;
        RecentFiles::setLastDir(path);
        importFreeCAD(path);
    });
    file->addAction("Import &SVG / DXF…", QKeySequence("Ctrl+Shift+I"), this, [this] {
        QString path = QFileDialog::getOpenFileName(this, "Import drawing", dialogDir(), "Drawings (*.svg *.dxf *.SVG *.DXF);;SVG (*.svg);;DXF (*.dxf)");
        if (path.isEmpty()) return;
        RecentFiles::setLastDir(path);
        QDialog opts(this);
        opts.setWindowTitle("Import " + QFileInfo(path).fileName());
        auto *form = new QFormLayout(&opts);
        auto *join = new QCheckBox("Join touching ends (coincident constraints)"); join->setChecked(true);
        auto *helpers = new QCheckBox("Add axis/focus helpers to ellipses (as FreeCAD)"); helpers->setChecked(true);
        form->addRow(join);
        form->addRow(helpers);
        auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        form->addRow(bb);
        connect(bb, &QDialogButtonBox::accepted, &opts, &QDialog::accept);
        connect(bb, &QDialogButtonBox::rejected, &opts, &QDialog::reject);
        if (opts.exec() != QDialog::Accepted) return;
        ImportOptions o;
        o.joinEnds = join->isChecked();
        o.ellipseHelpers = helpers->isChecked();
        ImportedDrawing d;
        QString err;
        if (!importDrawingFile(path, &d, &err, o)) { QMessageBox::warning(this, "Import failed", err); return; }
        pushUndo();
        m_view->storeViewInSketch();
        const QVector<int> ids = mergeDrawing(m_sketch, d.sketch);
        m_view->syncFromSketch();
        m_view->fitAll();
        m_dirty = true;
        updateTitle();
        if (!d.log.isEmpty()) QMessageBox::information(this, "Import notes", QString("Imported %1 element(s), with these notes:\n\n").arg(ids.size()) + d.log.join("\n"));
        else statusBar()->showMessage(QString("Imported %1 element(s)").arg(ids.size()), 4000);
    });
    file->addAction("&Export…", QKeySequence("Ctrl+E"), this, [this] {
        QString base = m_path.isEmpty() ? dialogDir() + "/sketch.svg" : QString(m_path).replace(QRegularExpression("\\.cov$"), ".svg");
        QString filter;
        QString path = QFileDialog::getSaveFileName(this, "Export", base, "SVG (*.svg);;DXF (*.dxf);;PDF (*.pdf)", &filter);
        if (path.isEmpty()) return;
        QString ext = filter.startsWith("DXF") ? ".dxf" : filter.startsWith("PDF") ? ".pdf" : ".svg";
        if (!QRegularExpression("\\.(svg|dxf|pdf)$", QRegularExpression::CaseInsensitiveOption).match(path).hasMatch()) path += ext;
        m_view->storeViewInSketch();   // "as on screen" point dots use the current zoom
        ExportOptions start = ExportOptions::fromJson(m_sketch.exportSettings);
        ExportDialog dlg(start, formatForPath(path), this);
        if (dlg.exec() != QDialog::Accepted) return;
        ExportOptions o = dlg.options();
        if (m_sketch.exportSettings != o.toJson()) { m_sketch.exportSettings = o.toJson(); m_dirty = true; updateTitle(); }
        QString err;
        if (!exportAnyFile(m_sketch, path, o, &err)) QMessageBox::warning(this, "Export failed", err);
        else statusBar()->showMessage("Exported " + path, 4000);
    });
    file->addAction("Save as &FreeCAD file…", this, [this] {
        QString base = m_path.isEmpty() ? dialogDir() + "/sketch.FCStd" : QString(m_path).replace(QRegularExpression("\\.cov$"), ".FCStd");
        QString path = QFileDialog::getSaveFileName(this, "Save as FreeCAD file", base, "FreeCAD (*.FCStd)");
        if (path.isEmpty()) return;
        if (!path.endsWith(".FCStd", Qt::CaseInsensitive)) path += ".FCStd";
        QString err; QStringList notes;
        if (!writeFcstd(m_sketch, path, &err, &notes)) { QMessageBox::warning(this, "Save failed", err); return; }
        if (!notes.isEmpty()) QMessageBox::information(this, "Saved as FreeCAD file", "Saved, with these notes:\n\n" + notes.join("\n"));
        else statusBar()->showMessage("Saved " + path, 4000);
    });
    file->addSeparator();
    file->addAction("&Quit", QKeySequence::Quit, this, &QWidget::close);

    // Edit menu
    QMenu *edit = menuBar()->addMenu("&Edit");
    edit->addAction("&Undo", QKeySequence::Undo, this, &MainWindow::undo);
    edit->addAction("&Redo", QKeySequence::Redo, this, &MainWindow::redo);
    edit->addSeparator();
    edit->addAction("Cu&t", QKeySequence::Cut, m_view, &SketchView::cutSelection);
    edit->addAction("&Copy", QKeySequence::Copy, m_view, &SketchView::copySelection);
    edit->addAction("&Paste", QKeySequence::Paste, m_view, &SketchView::paste);
    edit->addAction("&Delete", QKeySequence::Delete, m_view, &SketchView::deleteSelection);
    edit->addAction("Toggle &construction", QKeySequence("G, N"), m_view, &SketchView::toggleConstructionOnSelection);
    edit->addSeparator();
    edit->addAction("&Preferences…", QKeySequence::Preferences, this, [this] {
        SettingsDialog dlg([this] { m_view->update(); }, this, [this](const SketcherPrefs &p) { applySketcherPrefs(p); });
        dlg.exec();
        m_view->update();
    });

    QMenu *viewMenu = menuBar()->addMenu("&View");
    viewMenu->addAction("&Fit all", QKeySequence("V, F"), m_view, &SketchView::fitAll);

    // Geometry, as four toolbars (user, m33): Shapes (Select, Toggle construction and the drawing
    // tools), Edit tools, Transform tools, B-spline tools. Shortcuts follow FreeCAD.
    QToolBar *tb = addToolBar("Shapes");
    tb->setObjectName("shapesToolbar");
    QToolBar *etb = addToolBar("Edit tools");
    etb->setObjectName("editToolbar");
    addToolBarBreak();
    QToolBar *ttb = addToolBar("Transform tools");
    ttb->setObjectName("transformToolbar");
    QToolBar *btb = addToolBar("B-spline tools");
    btb->setObjectName("bsplineToolbar");
    QHash<int, QAction *> toolAction;   // SketchView::Tool -> its action
    QMenu *gm = menuBar()->addMenu("&Geometry");
    m_tools = new QActionGroup(this);
    struct T { const char *name; const char *key; SketchView::Tool tool; const char *icon; };
    for (T t : {T{"Select", "", SketchView::Select, ""},
                T{"Point", "G, Y", SketchView::DrawPoint, "Sketcher_CreatePoint"},
                T{"Polyline", "G, M", SketchView::DrawPolyline, "Sketcher_CreatePolyline"},
                T{"Line", "G, L", SketchView::DrawLine, "Sketcher_CreateLine"},
                T{"Arc", "G, A", SketchView::DrawArc, "Sketcher_CreateArc"},
                T{"Arc by 3 points", "G, 3, A", SketchView::DrawArc3, "Sketcher_Create3PointArc"},
                T{"Circle", "G, C", SketchView::DrawCircle, "Sketcher_CreateCircle"},
                T{"Ellipse", "G, E, E", SketchView::DrawEllipse, "Sketcher_CreateEllipseByCenter"},
                T{"Arc of ellipse", "G, E, A", SketchView::DrawArcEllipse, "Sketcher_CreateElliptical_Arc"},
                T{"Arc of hyperbola", "G, H", SketchView::DrawArcHyperbola, "Sketcher_CreateHyperbolic_Arc"},
                T{"Arc of parabola", "G, J", SketchView::DrawArcParabola, "Sketcher_CreateParabolic_Arc"},
                T{"B-spline", "G, B, B", SketchView::DrawBSpline, "Sketcher_CreateBSpline"},
                T{"Periodic B-spline", "G, B, P", SketchView::DrawBSplinePeriodic, "Sketcher_CreatePeriodicBSpline"},
                T{"B-spline through points", "G, B, I", SketchView::DrawBSplineInterp, "Sketcher_CreateBSplineByInterpolation"},
                T{"Periodic B-spline through points", "G, B, O", SketchView::DrawBSplineInterpPeriodic, "Sketcher_CreatePeriodicBSplineByInterpolation"},
                T{"Rectangle", "G, R", SketchView::DrawRect, "Sketcher_CreateRectangle"},
                T{"Regular polygon", "G, P", SketchView::DrawPolygon, "Sketcher_CreateRegularPolygon"},
                T{"Slot", "G, S", SketchView::DrawSlot, "Sketcher_CreateSlot"},
                T{"Arc slot", "", SketchView::DrawArcSlot, "Sketcher_CreateArcSlot"},
                T{"Text", "", SketchView::DrawText, "Sketcher_CreateText"},
                T{"Fillet", "G, F, F", SketchView::Fillet, "Sketcher_CreateFillet"},
                T{"Chamfer", "G, F, C", SketchView::Chamfer, "Sketcher_CreateChamfer"},
                T{"Trim", "G, T", SketchView::Trim, "Sketcher_Trimming"},
                T{"Extend", "G, Q", SketchView::Extend, "Sketcher_Extend"},
                T{"Split", "G, Z", SketchView::Split, "Sketcher_Split"},
                T{"Offset", "Z, T", SketchView::Offset, "Sketcher_Offset"},
                T{"Translate", "W", SketchView::TranslateTool, "Sketcher_Translate"},
                T{"Rotate", "Z, P", SketchView::RotateTool, "Sketcher_Rotate"},
                T{"Scale", "", SketchView::ScaleTool, "Sketcher_Scale"},
                T{"Increase knot multiplicity", "", SketchView::KnotMultUp, "Sketcher_BSplineIncreaseKnotMultiplicity"},
                T{"Decrease knot multiplicity", "", SketchView::KnotMultDown, "Sketcher_BSplineDecreaseKnotMultiplicity"},
                T{"Insert knot", "", SketchView::InsertKnot, "Sketcher_BSplineInsertKnot"}}) {
        if (t.tool == SketchView::Fillet) gm->addSeparator();
        QAction *a = *t.icon ? new QAction(Icons::get(t.icon), t.name, this) : new QAction(t.name, this);
        toolAction.insert(int(t.tool), a);
        switch (t.tool) {
        case SketchView::Fillet: case SketchView::Chamfer: case SketchView::Trim: case SketchView::Extend:
        case SketchView::Split: case SketchView::Offset:
            etb->addAction(a); break;
        case SketchView::TranslateTool: case SketchView::RotateTool: case SketchView::ScaleTool:
            ttb->addAction(a); break;
        case SketchView::KnotMultUp: case SketchView::KnotMultDown: case SketchView::InsertKnot:
            break;   // on the B-spline toolbar, after the degree buttons (below)
        default:
            tb->addAction(a);
            if (t.tool == SketchView::Select) tb->addSeparator();   // Toggle construction goes here (below)
        }
        a->setCheckable(true);
        a->setData(int(t.tool));
        a->setProperty("cvIcon", QString(t.icon));
        if (*t.key) a->setShortcut(QKeySequence(t.key));
        a->setToolTip(*t.key ? QString("%1 (%2)").arg(t.name, t.key) : t.tool == SketchView::Select ? QString("Select (Esc)") : QString(t.name));
        m_tools->addAction(a);
        if (*t.icon) gm->addAction(a);
        connect(a, &QAction::triggered, this, [this, t] { m_view->setTool(t.tool); });
    }
    m_tools->actions().first()->setChecked(true);
    {   // number of sides for the polygon tool (FreeCAD offers the same choice)
        auto *sides = new QSpinBox(this);
        sides->setRange(3, 64);
        sides->setValue(6);
        sides->setPrefix("sides ");
        sides->setToolTip("Number of sides for the regular polygon tool");
        QAction *polyAct = nullptr;
        for (QAction *a : m_tools->actions()) if (a->data().toInt() == int(SketchView::DrawPolygon)) polyAct = a;
        QAction *after = nullptr;
        for (int i = 0; i + 1 < tb->actions().size(); ++i) if (tb->actions()[i] == polyAct) after = tb->actions()[i + 1];
        tb->insertWidget(after, sides);
        connect(sides, &QSpinBox::valueChanged, m_view, &SketchView::setPolygonSides);
    }
    connect(m_view, &SketchView::toolChanged, this, [this](SketchView::Tool t) {
        for (QAction *a : m_tools->actions()) if (a->data().toInt() == int(t)) a->setChecked(true);
    });

    // B-spline tools acting on the selection (FreeCAD's B-spline toolbar)
    {
        QMenu *bm = menuBar()->addMenu("&B-spline");
        struct A { const char *name, *icon, *tip; std::function<void()> fn; };
        for (const A &a : {A{"Increase degree", "Sketcher_BSplineIncreaseDegree", "Raise the degree of the selected B-splines (the same curve, more control points).", [this] { m_view->bsplineDegreeOnSelection(1); }},
                           A{"Decrease degree", "Sketcher_BSplineDecreaseDegree", "Lower the degree of the selected B-splines (an approximation).", [this] { m_view->bsplineDegreeOnSelection(-1); }},
                           A{"Convert to B-spline", "Sketcher_BSplineConvertToNURBS", "Turn the selected lines, arcs, circles and conics into B-splines.", [this] { m_view->convertSelectionToBSpline(); }},
                           A{"Join curves", "Sketcher_JoinCurves", "Join two curves at their end points into one B-spline: select the two end points, or the one point where they meet.", [this] { m_view->joinSelection(); }}}) {
            QAction *act = btb->addAction(Icons::get(a.icon), a.name);
            act->setToolTip(a.tip);
            bm->addAction(act);
            connect(act, &QAction::triggered, this, a.fn);
            if (QString(a.name) == "Decrease degree")   // FreeCAD's order: degree, knots, convert, join
                for (SketchView::Tool k : {SketchView::KnotMultUp, SketchView::KnotMultDown, SketchView::InsertKnot})
                    btb->addAction(toolAction.value(int(k)));
        }
        for (QAction *t : m_tools->actions())
            if (t->data().toInt() == int(SketchView::KnotMultUp) || t->data().toInt() == int(SketchView::KnotMultDown) || t->data().toInt() == int(SketchView::InsertKnot)) bm->addAction(t);
    }

    // Mirror (FreeCAD's Symmetry tool): acts on the selection.
    {
        Constraint symIcon; symIcon.type = Constraint::Symmetric;
        QAction *mir = etb->addAction(Icons::get(Icons::forConstraint(symIcon)), "Mirror");
        mir->setToolTip("Mirror: select elements, then (last) the line or point to mirror about. Copies are tied with symmetric constraints.");
        gm->addAction(mir);
        connect(mir, &QAction::triggered, m_view, &SketchView::mirrorSelection);
        mir->setToolTip("Mirror (Symmetry): select elements, click this, then click the line, point or axis to mirror about.");
        auto *keep = gm->addAction("Mirror: tie copies with symmetric constraints");
        auto *del = gm->addAction("Mirror: delete the originals");
        keep->setCheckable(true); keep->setChecked(true);
        del->setCheckable(true);
        auto upd = [this, keep, del] { m_view->setMirrorOptions(keep->isChecked() && !del->isChecked(), del->isChecked()); };
        connect(keep, &QAction::toggled, this, upd);
        connect(del, &QAction::toggled, this, upd);
    }

    // Construction: with a selection, toggles it; otherwise toggles construction mode (as in FreeCAD).
    QAction *constr = new QAction(Icons::get("Sketcher_ToggleConstruction"), "Toggle construction", this);
    {   // on the Shapes toolbar, right after Select
        const QList<QAction *> acts = tb->actions();
        tb->insertAction(acts.size() > 1 ? acts[1] : nullptr, constr);   // before the separator after Select
    }
    constr->setCheckable(true);
    constr->setShortcut(QKeySequence("G, N"));
    constr->setToolTip("Toggle construction (G, N): selected geometry, or the mode for new geometry");
    gm->addSeparator();
    gm->addAction(constr);
    connect(constr, &QAction::triggered, this, [this, constr](bool on) {
        if (m_view->hasSelection()) {
            QSignalBlocker b(constr);
            constr->setChecked(!on);              // it's an edit, not a mode change
            m_view->toggleConstructionOnSelection();
        } else m_view->setConstructionMode(on);
    });
    // FreeCAD: in construction mode the toggle and every drawing tool show their construction
    // (blue) icon (CmdSketcherToggleConstruction::updateAction and the creation commands)
    connect(m_view, &SketchView::constructionModeChanged, this, [this, constr](bool on) {
        QSignalBlocker b(constr);
        constr->setChecked(on);
        constr->setIcon(Icons::get(on ? "Sketcher_ToggleConstruction_Constr" : "Sketcher_ToggleConstruction"));
        constr->setToolTip(on ? "Construction mode is on: new geometry is construction. Toggle construction (G, N): selected geometry, or switch the mode off"
                              : "Toggle construction (G, N): selected geometry, or the mode for new geometry");
        for (QAction *a : m_tools->actions()) {
            const QString icon = a->property("cvIcon").toString();
            if (icon.isEmpty()) continue;
            const QString constrIcon = icon + "_Constr";
            a->setIcon(Icons::get(on && QFile::exists(":/icons/" + constrIcon + ".svg") ? constrIcon : icon));
        }
        statusBar()->showMessage(on ? "Construction mode: new geometry is construction." : "Construction mode off.", 4000);
    });
    // Snap, as FreeCAD 1.1's Sketcher "Snap" dropdown (snap to grid is in its Grid dropdown there).
    {
        QSettings st("ConstraintVector", "ConstraintVector");
        SketchView::SnapSettings ss;
        ss.enabled = st.value("snap/enabled", true).toBool();
        ss.objects = st.value("snap/objects", true).toBool();
        ss.grid = st.value("snap/grid", st.value("view/snapToGrid", false)).toBool();   // FreeCAD: off by default
        ss.angleDeg = st.value("snap/angle", 5.0).toDouble();
        m_view->setSnapSettings(ss);
    }
    auto storeSnap = [this] {
        const SketchView::SnapSettings &ss = m_view->snapSettings();
        QSettings st("ConstraintVector", "ConstraintVector");
        st.setValue("snap/enabled", ss.enabled); st.setValue("snap/objects", ss.objects);
        st.setValue("snap/grid", ss.grid); st.setValue("snap/angle", ss.angleDeg);
    };
    auto snapMenu = new QMenu("&Snap", this);
    QAction *snap = new QAction("Snap", this);
    snap->setCheckable(true);
    snap->setChecked(m_view->snapSettings().enabled);
    snap->setToolTip("Snapping on/off. Hold Ctrl to snap to angle steps from the previous point.");
    QAction *snapObj = snapMenu->addAction("Snap to objects");
    snapObj->setCheckable(true);
    snapObj->setChecked(m_view->snapSettings().objects);
    snapObj->setToolTip("New points snap to the point or curve under the cursor, and to the middle of lines and arcs.");
    QAction *snapGrid = snapMenu->addAction("Snap to grid");
    snapGrid->setCheckable(true);
    snapGrid->setChecked(m_view->snapSettings().grid);
    snapGrid->setToolTip("New points snap to grid lines (within a fifth of the grid step).");
    auto *angleW = new QWidget;
    {
        auto *row = new QHBoxLayout(angleW);
        row->setContentsMargins(24, 2, 8, 2);
        row->addWidget(new QLabel("Snap angle"));
        auto *ang = new QDoubleSpinBox;
        ang->setRange(0.1, 180); ang->setDecimals(2); ang->setSuffix(" °");
        ang->setValue(m_view->snapSettings().angleDeg);
        ang->setToolTip("Angular step for snapping at an angle. Hold Ctrl to use it. The angle starts from the positive X axis.");
        row->addWidget(ang);
        connect(ang, &QDoubleSpinBox::valueChanged, this, [this, storeSnap](double v) {
            auto ss = m_view->snapSettings(); ss.angleDeg = v; m_view->setSnapSettings(ss); storeSnap();
        });
    }
    auto *angleAct = new QWidgetAction(this);
    angleAct->setDefaultWidget(angleW);
    snapMenu->addAction(angleAct);
    auto syncEnabled = [=](bool on) { snapObj->setEnabled(on); snapGrid->setEnabled(on); angleW->setEnabled(on); };
    syncEnabled(snap->isChecked());
    connect(snap, &QAction::toggled, this, [this, storeSnap, syncEnabled](bool on) {
        auto ss = m_view->snapSettings(); ss.enabled = on; m_view->setSnapSettings(ss); storeSnap(); syncEnabled(on);
    });
    connect(snapObj, &QAction::toggled, this, [this, storeSnap](bool on) {
        auto ss = m_view->snapSettings(); ss.objects = on; m_view->setSnapSettings(ss); storeSnap();
    });
    connect(snapGrid, &QAction::toggled, this, [this, storeSnap](bool on) {
        auto ss = m_view->snapSettings(); ss.grid = on; m_view->setSnapSettings(ss); storeSnap();
    });
    auto *snapBtn = new QToolButton(this);
    snapBtn->setDefaultAction(snap);
    snapBtn->setMenu(snapMenu);
    snapBtn->setPopupMode(QToolButton::MenuButtonPopup);
    {   // next to Toggle construction, before the separator that starts the drawing tools
        QAction *sep = nullptr;
        for (QAction *a : tb->actions()) if (a->isSeparator()) { sep = a; break; }
        tb->insertWidget(sep, snapBtn);
    }
    viewMenu->addSeparator();
    snapMenu->insertAction(snapObj, snap);
    snapMenu->insertSeparator(snapObj);
    viewMenu->addMenu(snapMenu);

    // Grid (FreeCAD 1.1's grid button: show, automatic spacing or a fixed size, major lines)
    {
        {   // FreeCAD's B-spline information layer
            QMenu *bi = viewMenu->addMenu("B-spline &information");
            QSettings st("ConstraintVector", "ConstraintVector");
            int flags = st.value("view/bsplineInfo", m_view->bsplineInfo()).toInt();
            m_view->setBSplineInfo(flags);
            struct I { const char *name, *icon; int flag; };
            for (const I &i : {I{"Degree", "Sketcher_BSplineDegree", SketchView::InfoDegree}, I{"Control polygon", "Sketcher_BSplinePolygon", SketchView::InfoPolygon},
                               I{"Curvature comb", "Sketcher_BSplineComb", SketchView::InfoComb}, I{"Knot multiplicity", "Sketcher_BSplineKnotMultiplicity", SketchView::InfoMultiplicity},
                               I{"Control point weight", "", SketchView::InfoWeight}}) {
                QAction *a = *i.icon ? bi->addAction(Icons::get(i.icon), i.name) : bi->addAction(i.name);
                a->setCheckable(true);
                a->setChecked(flags & i.flag);
                const int flag = i.flag;
                m_bsInfoActions << qMakePair(a, flag);
                connect(a, &QAction::toggled, this, [this, flag](bool on) {
                    const int f = on ? (m_view->bsplineInfo() | flag) : (m_view->bsplineInfo() & ~flag);
                    m_view->setBSplineInfo(f);
                    QSettings("ConstraintVector", "ConstraintVector").setValue("view/bsplineInfo", f);
                });
            }
        }
        QMenu *gmenu = viewMenu->addMenu("&Grid");
        QSettings st("ConstraintVector", "ConstraintVector");
        SketchView::GridSettings g;
        g.show = st.value("grid/show", true).toBool();
        g.automatic = st.value("grid/automatic", true).toBool();
        g.size = st.value("grid/size", 10.0).toDouble();
        g.majorEvery = st.value("grid/majorEvery", 5).toInt();
        m_view->setGridSettings(g);
        QAction *show = gmenu->addAction("Show grid");
        show->setCheckable(true); show->setChecked(g.show);
        QAction *autoA = gmenu->addAction("Automatic spacing");
        autoA->setCheckable(true); autoA->setChecked(g.automatic);
        autoA->setToolTip("The spacing follows the zoom; untick to use the size below.");
        auto *sizeBox = new QDoubleSpinBox(gmenu);
        sizeBox->setRange(0.001, 10000); sizeBox->setDecimals(3); sizeBox->setSuffix(" mm"); sizeBox->setPrefix("Spacing ");
        sizeBox->setValue(g.size); sizeBox->setEnabled(!g.automatic);
        auto *sizeAct = new QWidgetAction(gmenu); sizeAct->setDefaultWidget(sizeBox); gmenu->addAction(sizeAct);
        auto *majorBox = new QSpinBox(gmenu);
        majorBox->setRange(1, 100); majorBox->setPrefix("Major line every "); majorBox->setValue(g.majorEvery);
        auto *majorAct = new QWidgetAction(gmenu); majorAct->setDefaultWidget(majorBox); gmenu->addAction(majorAct);
        gmenu->setToolTipsVisible(true);
        auto store = [this, show, autoA, sizeBox, majorBox] {
            SketchView::GridSettings n;
            n.show = show->isChecked(); n.automatic = autoA->isChecked(); n.size = sizeBox->value(); n.majorEvery = majorBox->value();
            sizeBox->setEnabled(!n.automatic);
            m_view->setGridSettings(n);
            QSettings st2("ConstraintVector", "ConstraintVector");
            st2.setValue("grid/show", n.show); st2.setValue("grid/automatic", n.automatic);
            st2.setValue("grid/size", n.size); st2.setValue("grid/majorEvery", n.majorEvery);
        };
        connect(show, &QAction::toggled, this, store);
        connect(autoA, &QAction::toggled, this, store);
        connect(sizeBox, &QDoubleSpinBox::valueChanged, this, store);
        connect(majorBox, &QSpinBox::valueChanged, this, store);
    }

    // On-view parameters (FreeCAD preference "On-View-Parameters"; default: dimensional only)
    {
        QMenu *ovp = viewMenu->addMenu("On-view &parameters");
        auto *grp = new QActionGroup(this);
        const int mode = QSettings("ConstraintVector", "ConstraintVector").value("draw/onViewParameters", 1).toInt();
        m_view->setOnViewParameters(mode);
        const char *names[] = {"Off", "Dimensional only", "Positional and dimensional"};
        for (int i = 0; i < 3; ++i) {
            QAction *a = ovp->addAction(names[i]);
            a->setCheckable(true);
            a->setChecked(i == mode);
            grp->addAction(a);
            connect(a, &QAction::triggered, this, [this, i] {
                m_view->setOnViewParameters(i);
                QSettings("ConstraintVector", "ConstraintVector").setValue("draw/onViewParameters", i);
            });
        }
        ovp->setToolTipsVisible(true);
        ovp->menuAction()->setToolTip("While drawing, type values: Enter locks one and moves to the next, Tab moves, "
                                      "Ctrl+Enter accepts all; typed values become constraints.");
    }

    // Constraint toolbar: dimensions | geometric | driving toggle.
    QMenu *cm = menuBar()->addMenu("&Constrain");
    m_autoConstraintsAction = cm->addAction("&Auto-constraints");   // FreeCAD's toggle (also in Preferences > Sketcher)
    m_autoConstraintsAction->setCheckable(true);
    m_autoConstraintsAction->setToolTip("Tie clicks and dropped points to what they land on (coincident, on an element, horizontal / vertical, tangent).");
    connect(m_autoConstraintsAction, &QAction::toggled, this, [this](bool on) {
        SketcherPrefs p = SketcherPrefs::load();
        p.autoConstraints = on;
        p.save();
        applySketcherPrefs(p);
    });
    cm->addSeparator();
    QToolBar *ctb = addToolBar("Constraints");
    ctb->setObjectName("constraintsToolbar");
    {   // FreeCAD's Dimension tool (D): one tool for all dimensions, M switches the kind; a tool like the drawing ones
        QAction *a = cm->addAction(Icons::get("Constraint_Dimension"), "Dimension");
        a->setProperty("cvDimIcon", QString("Constraint_Dimension"));
        m_dimensionActions << a;
        a->setCheckable(true);
        a->setData(int(SketchView::Dimension));
        a->setShortcut(QKeySequence("D"));
        a->setToolTip("Dimension (D): pick points / edges for the dimension that fits; M switches the kind, empty space finishes");
        m_tools->addAction(a);
        ctb->addAction(a);
        connect(a, &QAction::triggered, this, [this] { m_view->setTool(SketchView::Dimension); });
        ctb->addSeparator();
        cm->addSeparator();
    }
    struct C { const char *name; const char *key; Constraint::Type type; bool sepBefore; };
    for (C c : {C{"Horizontal distance", "K, H", Constraint::DistanceX, false},
                C{"Vertical distance", "K, V", Constraint::DistanceY, false},
                C{"Distance", "K, D", Constraint::Distance, false},
                C{"Diameter", "K, O", Constraint::Diameter, false},
                C{"Radius", "K, R", Constraint::Radius, false},
                C{"Angle", "K, A", Constraint::Angle, false},
                C{"Lock", "K, L", Constraint::Lock, false},
                C{"Coincident", "C", Constraint::Coincident, true},
                C{"Point on object", "O", Constraint::PointOnObject, false},
                C{"Horizontal", "H", Constraint::Horizontal, false},
                C{"Vertical", "V", Constraint::Vertical, false},
                C{"Parallel", "P", Constraint::Parallel, false},
                C{"Perpendicular", "N", Constraint::Perpendicular, false},
                C{"Tangent", "T", Constraint::Tangent, false},
                C{"Equal", "E", Constraint::Equal, false},
                C{"Symmetric", "S", Constraint::Symmetric, false},
                C{"Block", "K, B", Constraint::Block, false},
                C{"Rigid group", "K, G", Constraint::RigidGroup, false}}) {
        if (c.sepBefore) { cm->addSeparator(); ctb->addSeparator(); }
        Constraint tmp; tmp.type = c.type;
        QAction *a = cm->addAction(Icons::get(Icons::forConstraint(tmp)), c.name);
        if (tmp.isDimensional() || c.type == Constraint::Lock) { a->setProperty("cvDimIcon", Icons::forConstraint(tmp)); m_dimensionActions << a; }
        a->setShortcut(QKeySequence(c.key));
        a->setToolTip(QString("%1 (%2)").arg(c.name, c.key));
        ctb->addAction(a);
        connect(a, &QAction::triggered, this, [this, c] { m_view->applyConstraint(c.type); });
    }
    ctb->addSeparator();
    cm->addSeparator();
    QAction *drv = cm->addAction(Icons::get("Sketcher_ToggleConstraint"), "Toggle driving/reference");
    drv->setShortcut(QKeySequence("K, X"));
    drv->setToolTip("Toggle driving/reference for the selected dimension (K, X)");
    ctb->addAction(drv);
    drv->setToolTip("Toggle driving/reference (K, X): the selected dimension, or with nothing selected the mode for new dimensions");
    connect(drv, &QAction::triggered, this, [this] {
        if (int id = m_view->highlightedConstraint()) m_view->toggleConstraintDriving(id);
        else m_view->setReferenceMode(!m_view->referenceMode());   // FreeCAD: no constraint selected -> the mode
    });
    // FreeCAD: in reference mode the toggle and the dimension commands show their reference icons
    connect(m_view, &SketchView::referenceModeChanged, this, [this, drv](bool on) {
        drv->setIcon(Icons::get(on ? "Sketcher_ToggleConstraint_Driven" : "Sketcher_ToggleConstraint"));
        for (QAction *a : std::as_const(m_dimensionActions)) {
            const QString icon = a->property("cvDimIcon").toString();
            a->setIcon(Icons::get(on ? icon + "_Driven" : icon));
        }
        statusBar()->showMessage(on ? "Reference mode: new dimensions are reference (measured, not driving)." : "Driving mode: new dimensions drive the geometry.", 4000);
    });

    // Toolbar buttons the user can hide; groups with hidden buttons get one drop-down (last used).
    {
        auto *groups = new ToolbarGroups(this);
        groups->addToolBar(tb, {{"Points and lines", {"Point", "Polyline", "Line"}},
                                {"Arcs", {"Arc", "Arc by 3 points"}},
                                {"Circles and conics", {"Circle", "Ellipse", "Arc of ellipse", "Arc of hyperbola", "Arc of parabola"}},
                                {"B-splines", {"B-spline", "Periodic B-spline", "B-spline through points", "Periodic B-spline through points"}},
                                {"Shapes", {"Rectangle", "Regular polygon", "Slot", "Arc slot", "Text"}}});
        groups->addToolBar(etb, {{"Edit tools", {"Fillet", "Chamfer", "Trim", "Extend", "Split", "Offset", "Mirror"}}});
        groups->addToolBar(ttb, {{"Transform tools", {"Translate", "Rotate", "Scale"}}});
        groups->addToolBar(btb, {{"B-spline tools", {"Increase degree", "Decrease degree", "Increase knot multiplicity", "Decrease knot multiplicity",
                                                     "Insert knot", "Convert to B-spline", "Join curves"}}});
        groups->addToolBar(ctb, {{"Dimensions", {"Horizontal distance", "Vertical distance", "Distance", "Diameter", "Radius", "Angle", "Lock"}},
                                 {"Geometric constraints", {"Coincident", "Point on object", "Horizontal", "Vertical", "Parallel", "Perpendicular",
                                                            "Tangent", "Equal", "Symmetric", "Block"}}});
        viewMenu->addAction("Toolbar &buttons…", this, [this, groups] {
            QWidget *dlg = groups->dialogFor(this);
            static_cast<QDialog *>(dlg)->exec();
            dlg->deleteLater();
        });
    }

    // Tool panel (FreeCAD's tool widget): the construction method (M cycles it), rectangle
    // options, and what the next click does.
    {
        auto *w = new QWidget(this);
        w->setMinimumWidth(200);   // doesn't jump as the options come and go
        auto *lay = new QVBoxLayout(w);
        lay->setContentsMargins(6, 4, 6, 4);
        auto *name = new QLabel(w);
        auto *methodRow = new QWidget(w);
        auto *ml = new QHBoxLayout(methodRow); ml->setContentsMargins(0, 0, 0, 0);
        ml->addWidget(new QLabel("Method:", methodRow));
        auto *method = new QComboBox(methodRow);
        method->setToolTip("How the shape is clicked in (FreeCAD's construction methods). M switches while drawing.");
        ml->addWidget(method, 1);
        auto *rounded = new QCheckBox("Rounded corners", w);
        rounded->setToolTip("An extra click sets the corner radius.");
        auto *frame = new QCheckBox("Frame", w);
        frame->setToolTip("An extra click sets the frame thickness: outside or inside the rectangle.");
        // Translate / Rotate / Scale options (FreeCAD's tool widget)
        auto *copiesRow = new QWidget(w);
        auto *cl = new QHBoxLayout(copiesRow); cl->setContentsMargins(0, 0, 0, 0);
        cl->addWidget(new QLabel("Copies (U/J):", copiesRow));
        auto *copies = new QSpinBox(copiesRow); copies->setRange(0, 999);
        copies->setToolTip("0 moves (or rotates) the elements; more makes that many copies.");
        cl->addWidget(copies, 1);
        auto *rowsRow = new QWidget(w);
        auto *rl = new QHBoxLayout(rowsRow); rl->setContentsMargins(0, 0, 0, 0);
        rl->addWidget(new QLabel("Rows (R/F):", rowsRow));
        auto *rows = new QSpinBox(rowsRow); rows->setRange(1, 999);
        rows->setToolTip("More than 1: a third click sets the offset between rows (an array).");
        rl->addWidget(rows, 1);
        auto *equal = new QCheckBox("Apply equal constraints", w);
        equal->setToolTip("Copies get Equal constraints to the originals instead of copies of their sizes.");
        auto *keep = new QCheckBox("Keep original geometries (U)", w);
        auto *preserve = new QCheckBox("Preserve corner (U)", w);
        preserve->setToolTip("Keeps the corner: the lines are split at the fillet and the corner pieces stay as construction, with their constraints (FreeCAD).");
        auto *hint = new QLabel(w);
        hint->setWordWrap(true);
        hint->setStyleSheet("color: palette(placeholder-text);");
        lay->addWidget(name); lay->addWidget(methodRow); lay->addWidget(rounded); lay->addWidget(frame);
        lay->addWidget(copiesRow); lay->addWidget(rowsRow); lay->addWidget(equal); lay->addWidget(keep); lay->addWidget(preserve); lay->addWidget(hint);
        lay->addStretch();
        auto *tdock = new QDockWidget("Tool", this);
        tdock->setObjectName("toolDock");
        tdock->setWidget(w);
        addDockWidget(Qt::LeftDockWidgetArea, tdock);   // as FreeCAD's task panel (keeps the lists on the right tall)
        viewMenu->addAction(tdock->toggleViewAction());
        auto sync = [this, name, methodRow, method, rounded, frame, hint, copiesRow, copies, rowsRow, rows, equal, keep, preserve] {
            QString tool;
            for (QAction *a : m_tools->actions()) if (a->isChecked()) tool = a->text();
            name->setText("<b>" + tool + "</b>");
            const QStringList ms = m_view->toolMethods();
            {
                QSignalBlocker b(method);
                method->clear(); method->addItems(ms);
                method->setCurrentIndex(m_view->toolMethod());
            }
            methodRow->setVisible(ms.size() > 1);
            const bool rect = m_view->tool() == SketchView::DrawRect;
            QSignalBlocker b1(rounded), b2(frame);
            rounded->setVisible(rect); frame->setVisible(rect);
            rounded->setChecked(m_view->rectRounded()); frame->setChecked(m_view->rectFrame());
            const SketchView::Tool tl = m_view->tool();
            const bool tr = tl == SketchView::TranslateTool, ro = tl == SketchView::RotateTool, sc = tl == SketchView::ScaleTool;
            QSignalBlocker b3(copies), b4(rows), b5(equal), b6(keep);
            copiesRow->setVisible(tr || ro); rowsRow->setVisible(tr); equal->setVisible(tr || ro); keep->setVisible(sc);
            copies->setValue(m_view->xfCopies()); rows->setValue(m_view->xfRows()); equal->setChecked(m_view->xfEqual()); keep->setChecked(m_view->scaleKeep());
            QSignalBlocker b7(preserve);
            preserve->setVisible(m_view->isFilletTool()); preserve->setChecked(m_view->filletPreserve());
            hint->setText(m_view->toolHint());
        };
        connect(m_view, &SketchView::toolOptionsChanged, this, sync);
        connect(method, &QComboBox::activated, this, [this](int i) { m_view->setToolMethod(i); m_view->setFocus(); });
        connect(copies, &QSpinBox::valueChanged, this, [this](int v) { m_view->setXfCopies(v); });
        connect(rows, &QSpinBox::valueChanged, this, [this](int v) { m_view->setXfRows(v); });
        connect(equal, &QCheckBox::toggled, this, [this](bool on) { m_view->setXfEqual(on); m_view->setFocus(); });
        connect(keep, &QCheckBox::toggled, this, [this](bool on) { m_view->setScaleKeep(on); m_view->setFocus(); });
        connect(preserve, &QCheckBox::toggled, this, [this](bool on) { m_view->setFilletPreserve(on); m_view->setFocus(); });
        connect(rounded, &QCheckBox::toggled, this, [this, frame](bool on) { m_view->setRectOptions(on, frame->isChecked()); m_view->setFocus(); });
        connect(frame, &QCheckBox::toggled, this, [this, rounded](bool on) { m_view->setRectOptions(rounded->isChecked(), on); m_view->setFocus(); });
        sync();
    }

    applySketcherPrefs(SketcherPrefs::load());   // Preferences > Sketcher

    // Constraint panel
    auto *panel = new ConstraintPanel(this);
    auto *dock = new QDockWidget("Constraints", this);
    dock->setWidget(panel);
    dock->setObjectName("constraintsDock");
    addDockWidget(Qt::RightDockWidgetArea, dock);
    viewMenu->addAction(dock->toggleViewAction());
    connect(m_view, &SketchView::solved, panel, [this, panel](const SolveResult &r) { panel->refresh(m_sketch, r); });
    connect(panel, &ConstraintPanel::highlight, m_view, &SketchView::setHighlightedConstraint);
    connect(panel, &ConstraintPanel::editValue, m_view, &SketchView::editConstraintValue);
    connect(panel, &ConstraintPanel::toggleDriving, m_view, &SketchView::toggleConstraintDriving);
    connect(panel, &ConstraintPanel::rename, m_view, &SketchView::renameConstraint);
    connect(panel, &ConstraintPanel::remove, m_view, &SketchView::deleteConstraint);
    connect(panel, &ConstraintPanel::setHidden, m_view, &SketchView::setConstraintsHidden);
    connect(panel, &ConstraintPanel::setActive, m_view, &SketchView::setConstraintsActive);
    connect(panel, &ConstraintPanel::hideAllChanged, m_view, &SketchView::setHideAllConstraints);
    connect(panel, &ConstraintPanel::setVisible, m_view, &SketchView::setConstraintsVisible);
    connect(m_view, &SketchView::selectionChanged, panel, &ConstraintPanel::setSelectedGeometry);
    connect(m_view, &SketchView::showHiddenChanged, panel, [this, panel](bool on) { panel->setShowHidden(on); panel->refresh(m_sketch, m_view->lastResult()); });
    // FreeCAD Sketcher_SwitchVirtualSpace (Z, Z): with constraints selected, move them to the other
    // space (hide / show); with none, show the other space.
    QAction *virt = cm->addAction("Hide / show constraints (virtual space)");
    virt->setShortcut(QKeySequence("Z, Z"));
    virt->setToolTip("With constraints selected: hide them (or show them again). With none: show the hidden constraints instead of the others.");
    connect(virt, &QAction::triggered, this, [this, panel] {
        QVector<int> ids = panel->selectedIds();
        if (ids.isEmpty() && m_view->highlightedConstraint()) ids = {m_view->highlightedConstraint()};
        if (!ids.isEmpty()) m_view->setConstraintsHidden(ids, !m_view->showHidden());
        else m_view->setShowHidden(!m_view->showHidden());
    });
    QAction *deact = cm->addAction("Activate / deactivate constraint");
    deact->setToolTip("Switch the selected constraints off (kept, ignored by the solver) or back on.");
    connect(deact, &QAction::triggered, this, [this, panel] {
        QVector<int> ids = panel->selectedIds();
        if (ids.isEmpty() && m_view->highlightedConstraint()) ids = {m_view->highlightedConstraint()};
        if (ids.isEmpty()) { statusBar()->showMessage("Select constraints first (in the panel, or click one on the sketch).", 4000); return; }
        const Constraint *c = m_sketch.findConstraintConst(ids[0]);
        m_view->setConstraintsActive(ids, c && !c->active);
    });
    panel->refresh(m_sketch, m_view->lastResult());

    // Parameter panel (named values for formulas)
    auto *ppanel = new ParameterPanel(this);
    auto *pdock = new QDockWidget("Parameters", this);
    pdock->setWidget(ppanel);
    pdock->setObjectName("parametersDock");
    addDockWidget(Qt::RightDockWidgetArea, pdock);
    viewMenu->addAction(pdock->toggleViewAction());
    connect(m_view, &SketchView::solved, ppanel, [this, ppanel](const SolveResult &r) { ppanel->refresh(m_sketch, r); });
    connect(ppanel, &ParameterPanel::parametersEdited, this, [this](const QVector<Parameter> &ps) {
        pushUndo();
        m_sketch.parameters = ps;
        m_view->resolve();
        m_dirty = true;
        updateTitle();
    });
    ppanel->refresh(m_sketch, m_view->lastResult());

    // Elements panel (all geometry; names; selection synced with the canvas)
    auto *epanel = new ElementsPanel(this);
    auto *edock = new QDockWidget("Elements", this);
    edock->setWidget(epanel);
    edock->setObjectName("elementsDock");
    addDockWidget(Qt::RightDockWidgetArea, edock);
    viewMenu->addAction(edock->toggleViewAction());
    connect(m_view, &SketchView::solved, epanel, [this, epanel](const SolveResult &r) { epanel->refresh(m_sketch, r); });
    connect(m_view, &SketchView::selectionChanged, epanel, &ElementsPanel::setSelection);
    connect(epanel, &ElementsPanel::selected, m_view, &SketchView::selectGeometry);
    connect(epanel, &ElementsPanel::toggleConstruction, m_view, &SketchView::toggleConstructionOnSelection);
    connect(epanel, &ElementsPanel::deleteSelected, m_view, &SketchView::deleteSelection);
    connect(epanel, &ElementsPanel::rename, this, [this, epanel](int id, const QString &name) {
        Sketch trial = m_sketch;
        QString err;
        if (!trial.renameElement(id, name, &err)) {
            statusBar()->showMessage("Rename: " + err, 6000);
            epanel->refresh(m_sketch, m_view->lastResult());
            return;
        }
        pushUndo();
        m_view->storeViewInSketch();
        m_sketch.renameElement(id, name, &err);
        m_dirty = true;
        updateTitle();
        epanel->refresh(m_sketch, m_view->lastResult());
    });
    connect(m_view, &SketchView::hoverInfo, this, [this](const QString &t) {
        if (t.isEmpty()) statusBar()->clearMessage(); else statusBar()->showMessage(t);
    });
    epanel->refresh(m_sketch, m_view->lastResult());
    tabifyDockWidget(pdock, edock);   // Parameters and Elements share a spot (tabs)
    edock->raise();

    // Group panel
    auto *gpanel = new GroupPanel(this);
    auto *gdock = new QDockWidget("Groups", this);
    gdock->setWidget(gpanel);
    gdock->setObjectName("groupsDock");
    addDockWidget(Qt::RightDockWidgetArea, gdock);
    viewMenu->addAction(gdock->toggleViewAction());
    connect(m_view, &SketchView::solved, gpanel, [this, gpanel](const SolveResult &r) {
        static QSet<int> lastDone;
        if (r.dof >= 0) lastDone = fullyConstrainedGroups(m_sketch, r);   // dof -1: not checked (drag); keep the last
        gpanel->refresh(m_sketch, lastDone);
    });
    gpanel->refresh(m_sketch);
    // Every group edit: undo point, change, re-solve, mark modified.
    // Edit on/off and the active group leave the selection as it is (items in groups with edit off
    // stay usable as references; actions that would change them skip them).
    auto groupEdit = [this](const std::function<void()> &change, bool keepSelection = false) {
        pushUndo();
        m_view->storeViewInSketch();
        change();
        m_sketch.applyEditActiveOnly();
        if (!keepSelection) m_view->clearSelection();
        m_view->resolve();
        m_dirty = true;
        updateTitle();
    };
    connect(gpanel, &GroupPanel::setActive, this, [this, groupEdit](int g) { if (m_sketch.activeGroup != g) groupEdit([&] { m_sketch.activeGroup = g; }, true); });
    connect(gpanel, &GroupPanel::setVisible, this, [this, groupEdit](int g, bool on) { groupEdit([&] { if (Group *gr = m_sketch.group(g)) gr->visible = on; }); });
    connect(gpanel, &GroupPanel::showOnly, this, [this, groupEdit](int g) { groupEdit([&] { for (Group &gr : m_sketch.groups) gr.visible = gr.id == g; }); });
    connect(gpanel, &GroupPanel::showAll, this, [this, groupEdit] { groupEdit([&] { for (Group &gr : m_sketch.groups) gr.visible = true; }); });
    connect(gpanel, &GroupPanel::setEditable, this, [this, groupEdit, gpanel](int g, bool on) {
        if (m_sketch.editActiveOnly) {   // the switch decides: ticking a group makes it the active one
            if (on && m_sketch.activeGroup != g) groupEdit([&] { m_sketch.activeGroup = g; }, true);
            else gpanel->refresh(m_sketch);
            return;
        }
        const Group *gr = m_sketch.group(g);
        if (gr && gr->edit != on) groupEdit([&] { m_sketch.group(g)->edit = on; }, true);
    });
    connect(gpanel, &GroupPanel::editOnly, this, [this, groupEdit](int g) {
        groupEdit([&] { m_sketch.activeGroup = g; for (Group &gr : m_sketch.groups) gr.edit = gr.id == g; }, true);
    });
    connect(gpanel, &GroupPanel::editAll, this, [this, groupEdit] {
        groupEdit([&] { m_sketch.editActiveOnly = false; for (Group &gr : m_sketch.groups) gr.edit = true; }, true);
    });
    connect(gpanel, &GroupPanel::setEditActiveOnly, this, [this, groupEdit](bool on) {
        if (m_sketch.editActiveOnly == on) return;
        groupEdit([&] {
            m_sketch.editActiveOnly = on;
            if (!on) for (Group &gr : m_sketch.groups) gr.edit = true;   // switching it off: all editable again
        }, true);
    });
    connect(gpanel, &GroupPanel::rename, this, [this, groupEdit, gpanel](int g, const QString &name) {
        bool taken = false;
        for (const Group &o : m_sketch.groups) if (o.id != g && o.name == name) taken = true;
        if (name.isEmpty() || taken) {
            statusBar()->showMessage(name.isEmpty() ? "A group needs a name." : "Another group already has that name.", 5000);
            gpanel->refresh(m_sketch);
            return;
        }
        groupEdit([&] { if (Group *gr = m_sketch.group(g)) gr->name = name; });
    });
    connect(gpanel, &GroupPanel::addGroup, this, [this, groupEdit] {
        groupEdit([&] {
            QString n;
            for (int i = 1;; ++i) {
                n = QString("Group %1").arg(i);
                bool used = false;
                for (const Group &g : m_sketch.groups) if (g.name == n) used = true;
                if (!used) break;
            }
            m_sketch.activeGroup = m_sketch.addGroup(n);
        });
    });
    connect(gpanel, &GroupPanel::removeGroup, this, [this, groupEdit](int g) {
        const Group *gr = m_sketch.group(g);
        if (!gr) return;
        if (m_sketch.groups.size() == 1) { statusBar()->showMessage("The last group can't be removed.", 5000); return; }
        int n = 0;
        for (const Geo &e : m_sketch.geometry) if (e.group == g) ++n;
        int target = m_sketch.groups[0].id == g ? m_sketch.groups[1].id : m_sketch.groups[0].id;
        bool deleteGeometry = false;
        if (n > 0) {
            QMessageBox box(QMessageBox::Question, "Remove group",
                            QString("Group '%1' contains %2 element(s).").arg(gr->name).arg(n), QMessageBox::Cancel, this);
            QPushButton *del = box.addButton("Delete them", QMessageBox::DestructiveRole);
            QPushButton *move = box.addButton(QString("Move them to '%1'").arg(m_sketch.group(target)->name), QMessageBox::AcceptRole);
            box.exec();
            if (box.clickedButton() == del) deleteGeometry = true;
            else if (box.clickedButton() != move) return;
        }
        groupEdit([&] {
            QVector<int> ids;
            for (Geo &e : m_sketch.geometry) if (e.group == g) { if (deleteGeometry) ids << e.id; else e.group = target; }
            for (int id : ids) m_sketch.remove(id);
            m_sketch.groups.erase(std::remove_if(m_sketch.groups.begin(), m_sketch.groups.end(), [g](const Group &x) { return x.id == g; }),
                                  m_sketch.groups.end());
            if (m_sketch.activeGroup == g) m_sketch.activeGroup = target;
        });
    });
    connect(gpanel, &GroupPanel::moveGroup, this, [this, groupEdit](int g, int index) {
        Sketch probe = m_sketch;
        if (probe.moveGroup(g, index)) groupEdit([&] { m_sketch.moveGroup(g, index); }, true);
    });
    connect(gpanel, &GroupPanel::selectAll, this, [this](int g) {
        QVector<int> ids;
        for (const Geo &e : m_sketch.geometry) if (e.group == g) ids << e.id;
        if (!m_sketch.isEditable(ids.value(0, -99))) statusBar()->showMessage("That group is hidden or not editable.", 4000);
        m_view->selectGeometry(ids);
    });
    connect(gpanel, &GroupPanel::moveSelectionHere, this, [this, groupEdit](int g) {
        QVector<int> ids = m_view->selectedGeometry();
        ids.erase(std::remove_if(ids.begin(), ids.end(), [this](int id) { return !m_sketch.isEditable(id); }), ids.end());
        if (ids.isEmpty()) { statusBar()->showMessage("Select some geometry first (in a group you can edit).", 4000); return; }
        groupEdit([&] { for (int id : ids) if (Geo *e = m_sketch.find(id)) e->group = g; });
        statusBar()->showMessage(QString("Moved %1 element(s).").arg(ids.size()), 4000);
    });
    connect(gpanel, &GroupPanel::transform, this, [this, groupEdit](int g) {
        const Group *gr = m_sketch.group(g);
        if (!gr) return;
        if (!gr->edit) { statusBar()->showMessage("Edit is off for that group.", 4000); return; }
        GroupTransformDialog dlg(gr->name, Tools::groupLinks(m_sketch, g).size(), this);
        if (dlg.exec() != QDialog::Accepted) return;
        QStringList notes;
        groupEdit([&] {
            QPointF pivot = dlg.aboutOrigin() ? QPointF(0, 0) : Tools::groupCenter(m_sketch, g);
            Tools::transformGroup(m_sketch, g, dlg.offset(), dlg.angleRad(), pivot, &notes);
        });
        if (!notes.isEmpty()) QMessageBox::information(this, "Move / rotate group", "Done. Changes to constraints:\n\n• " + notes.join("\n• "));
    });
    connect(m_view, &SketchView::constraintClicked, panel, &ConstraintPanel::select);

    // Status bar
    m_dof = new QLabel(this);
    statusBar()->addPermanentWidget(m_dof);
    connect(m_view, &SketchView::solved, this, [this](const SolveResult &r) {
        if (r.dof < 0) return;   // not checked (during a drag)
        QString text = !r.conflicting.isEmpty() ? "CONFLICT" : !r.redundant.isEmpty() ? "REDUNDANT"
                       : r.dof == 0 ? "Fully constrained" : QString("DOF %1").arg(r.dof);
        // m34: hidden groups may hold the free part; say when everything shown is done
        if (r.dof > 0 && r.conflicting.isEmpty() && r.redundant.isEmpty()) {
            const QSet<int> done = fullyConstrainedGroups(m_sketch, r);
            bool anyHidden = false, shownDone = true, anyShown = false;
            for (const Group &g : m_sketch.groups) {
                bool used = false;
                for (const Geo &e : m_sketch.geometry) if (e.group == g.id) { used = true; break; }
                if (!used) continue;
                if (!g.visible) { anyHidden = true; continue; }
                anyShown = true;
                if (!done.contains(g.id)) shownDone = false;
            }
            if (anyHidden && anyShown && shownDone) text = QString("Shown groups fully constrained (all: DOF %1)").arg(r.dof);
        }
        m_dof->setText(text);
    });
    connect(m_view, &SketchView::message, this, [this](const QString &m) { statusBar()->showMessage(m, 6000); });
    for (QToolBar *bar : {tb, etb, ttb, btb, ctb}) bar->setIconSize(QSize(24, 24));
    // Where the toolbars and panels were put last time (they can be dragged anywhere). The
    // version tag changes when the toolbars change, so an older layout isn't applied to new ones.
    {
        QSettings st("ConstraintVector", "ConstraintVector");
        if (st.contains("window/geometry")) restoreGeometry(st.value("window/geometry").toByteArray());
        if (st.contains("window/state")) restoreState(st.value("window/state").toByteArray(), kWindowStateVersion);
    }
    m_coords = new QLabel(this);
    statusBar()->addPermanentWidget(m_coords);
    connect(m_view, &SketchView::cursorMoved, this, [this](QPointF p) {
        m_coords->setText(QString("X %1 mm   Y %2 mm").arg(p.x(), 0, 'f', 3).arg(p.y(), 0, 'f', 3));
    });
    connect(m_view, &SketchView::aboutToModify, this, &MainWindow::pushUndo);
    connect(m_view, &SketchView::modified, this, [this] { m_dirty = true; updateTitle(); });

    QMenu *help = menuBar()->addMenu("&Help");
    // m40: updates from GitHub's releases (an AppImage can replace itself)
    m_updates = new UpdateChecker(this);
    help->addAction("Check for &updates…", this, [this] { m_updates->check(false); });
    QAction *onStart = help->addAction("Check for updates on start (once a day)");
    onStart->setCheckable(true);
    onStart->setChecked(UpdateChecker::checkOnStart());
    connect(onStart, &QAction::toggled, this, [](bool on) { UpdateChecker::setCheckOnStart(on); });
    help->addSeparator();
    // m41: menu entry, icons and the .cov file type for this program (an AppImage installs none)
    help->addAction("&Desktop integration…", this, &MainWindow::desktopIntegrationDialog);
    help->addAction("&About Constraint Vector…", this, [this] {
        QMessageBox box(this);
        box.setWindowTitle("About Constraint Vector");
        box.setIconPixmap(QApplication::windowIcon().pixmap(64, 64));
        box.setText(QString("<h3>Constraint Vector %1</h3>"
                            "<p>A standalone 2D constraint sketcher that works like FreeCAD's Sketcher (26.3),<br>"
                            "for precise SVG, DXF and PDF drawings.</p>"
                            "<p>Built %2 with Qt %3 (running on Qt %4)%5.</p>"
                            "<p>LGPL-2.1-or-later. Copyright © 2026 rredford (the parts specific to Constraint Vector).<br>"
                            "Uses FreeCAD's planegcs solver, FreeCAD's Sketcher icons and code ported from FreeCAD's Sketcher "
                            "(LGPL-2.1-or-later, © FreeCAD contributors).</p>"
                            "<p><a href=\"https://github.com/rredford/constraint-vector\">github.com/rredford/constraint-vector</a></p>")
                        .arg(CV_VERSION, QString(__DATE__), QT_VERSION_STR, qVersion(),
                             UpdateChecker::runningAppImage().isEmpty() ? QString() : QString(", as an AppImage")));
        box.setTextFormat(Qt::RichText);
        box.exec();
    });
    help->addAction("About &Qt…", qApp, &QApplication::aboutQt);

    updateTitle();
}

void MainWindow::pushUndo()
{
    m_undo.push_back(QJsonDocument(m_sketch.toJson()).toJson(QJsonDocument::Compact));
    m_redo.clear();
    if (m_undo.size() > 200) m_undo.removeFirst();
}

static void restore(Sketch &s, const QByteArray &json)
{
    QString err;
    QPointF c = s.viewCenter;
    double z = s.viewZoom;
    s.fromJson(QJsonDocument::fromJson(json).object(), &err);
    s.viewCenter = c;   // undo should not move the view
    s.viewZoom = z;
}

void MainWindow::undo()
{
    if (m_undo.isEmpty()) return;
    m_view->storeViewInSketch();
    m_redo.push_back(QJsonDocument(m_sketch.toJson()).toJson(QJsonDocument::Compact));
    restore(m_sketch, m_undo.takeLast());
    m_view->syncFromSketch();
    m_dirty = true;
    updateTitle();
}

void MainWindow::redo()
{
    if (m_redo.isEmpty()) return;
    m_view->storeViewInSketch();
    m_undo.push_back(QJsonDocument(m_sketch.toJson()).toJson(QJsonDocument::Compact));
    restore(m_sketch, m_redo.takeLast());
    m_view->syncFromSketch();
    m_dirty = true;
    updateTitle();
}

void MainWindow::newFile()
{
    if (!maybeSave()) return;
    m_sketch = Sketch();
    m_undo.clear(); m_redo.clear();
    m_view->syncFromSketch();
    setCurrentFile(QString());
}

void MainWindow::open()
{
    if (!maybeSave()) return;
    QString path = QFileDialog::getOpenFileName(this, "Open sketch", dialogDir(), kFilter);
    if (!path.isEmpty()) openFile(path);
}

// Lets the user pick sketches from a FreeCAD file (with previews) and adds them to this sketch.
void MainWindow::importFreeCAD(const QString &path)
{
    QVector<FcSketch> sketches;
    QString err;
    if (!readFcstd(path, &sketches, &err)) { QMessageBox::warning(this, "Import failed", err); return; }
    ImportDialog dlg(path, sketches, this);
    if (dlg.exec() != QDialog::Accepted || dlg.selected().isEmpty()) return;
    pushUndo();
    m_view->storeViewInSketch();
    QStringList log;
    for (int i : dlg.selected()) {
        for (const QString &l : sketches[i].log) log << sketches[i].label + ": " + l;
        mergeImported(m_sketch, sketches[i], &log);
    }
    m_view->syncFromSketch();
    m_view->fitAll();
    m_dirty = true;
    updateTitle();
    if (!log.isEmpty()) QMessageBox::information(this, "Import notes", "Imported, with these notes:\n\n" + log.join("\n"));
    else statusBar()->showMessage(QString("Imported %1 sketch(es)").arg(dlg.selected().size()), 4000);
}

bool MainWindow::openFile(const QString &path)
{
    Sketch s;
    QString err;
    if (!s.load(path, &err)) {
        QMessageBox::warning(this, "Open failed", QString("Could not open %1:\n%2").arg(path, err));
        return false;
    }
    m_sketch = s;
    m_undo.clear(); m_redo.clear();
    m_view->syncFromSketch();
    setCurrentFile(path);
    RecentFiles::remember(path);
    rebuildRecentMenu();
    return true;
}

bool MainWindow::save()
{
    if (m_path.isEmpty()) return saveAs();
    m_view->storeViewInSketch();
    QString err;
    if (!m_sketch.save(m_path, &err)) {
        QMessageBox::warning(this, "Save failed", err);
        return false;
    }
    setCurrentFile(m_path);
    RecentFiles::remember(m_path);
    rebuildRecentMenu();
    statusBar()->showMessage("Saved " + m_path, 3000);
    return true;
}

bool MainWindow::saveAs()
{
    QString path = QFileDialog::getSaveFileName(this, "Save sketch", m_path.isEmpty() ? dialogDir() + "/sketch.cov" : m_path, kFilter);
    if (path.isEmpty()) return false;
    if (!path.endsWith(".cov", Qt::CaseInsensitive)) path += ".cov";
    m_path = path;
    return save();
}

bool MainWindow::maybeSave()
{
    if (!m_dirty) return true;
    auto r = QMessageBox::question(this, "Unsaved changes", "Save changes to this sketch?",
                                   QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
    if (r == QMessageBox::Save) return save();
    return r == QMessageBox::Discard;
}

void MainWindow::checkForUpdatesOnStart() { if (m_updates) m_updates->checkOnStartIfDue(); }

// ---- m41: desktop integration (as PrusaSlicer's AppImage: offered on first start, Help menu after) ----
// Test aid: CV_DESKTOP_CHOICE=add|remove|no answers the questions.
static QString desktopChoice() { return qEnvironmentVariable("CV_DESKTOP_CHOICE"); }

static const char *kIntegrationText =
    "Adds Constraint Vector to your applications menu with its icon, gives .cov files its icon and "
    "opens them with it. For your user only (in ~/.local/share).";

void MainWindow::desktopIntegrationOnStart()
{
    if (QApplication::activeModalWidget()) {   // after any other question (crash recovery)
        QTimer::singleShot(500, this, &MainWindow::desktopIntegrationOnStart);
        return;
    }
    QSettings st("ConstraintVector", "ConstraintVector");
    const QString program = DesktopIntegration::programPath(), integrated = DesktopIntegration::integratedProgram();
    switch (DesktopIntegration::startAction(!UpdateChecker::runningAppImage().isEmpty(), st.value("desktop/asked", false).toBool(),
                                            integrated, program, !integrated.isEmpty() && QFile::exists(integrated))) {
    case DesktopIntegration::StartAction::Nothing:
        return;
    case DesktopIntegration::StartAction::Refresh:   // the AppImage was moved: follow it
        DesktopIntegration::associate(program);
        statusBar()->showMessage("The applications menu entry now starts " + program, 8000);
        return;
    case DesktopIntegration::StartAction::Ask:
        break;
    }
    st.setValue("desktop/asked", true);   // asked once; Help > Desktop integration… afterwards
    bool add = desktopChoice() == "add";
    if (desktopChoice().isEmpty()) {
        QMessageBox box(QMessageBox::Question, "Desktop integration",
                        "Add Constraint Vector to your applications menu and open .cov files with it?", QMessageBox::NoButton, this);
        box.setInformativeText(QString(kIntegrationText) + "\n\nYou can add it later, or remove it again, in Help > Desktop integration.");
        QPushButton *yes = box.addButton("Add", QMessageBox::AcceptRole);
        box.addButton("Not now", QMessageBox::RejectRole);
        box.setDefaultButton(yes);
        box.exec();
        add = box.clickedButton() == yes;
    }
    if (!add) return;
    const DesktopIntegration::Result r = DesktopIntegration::associate(program);
    if (!r.ok) QMessageBox::warning(this, "Desktop integration", r.error);
    else statusBar()->showMessage("Constraint Vector added to the applications menu; .cov files open with it", 8000);
}

void MainWindow::desktopIntegrationDialog()
{
    const QString program = DesktopIntegration::programPath(), integrated = DesktopIntegration::integratedProgram();
    QString state;
    if (integrated.isEmpty()) state = "Not added yet.";
    else if (integrated == program) state = "Added: the menu entry and .cov files start<br><tt>" + program.toHtmlEscaped() + "</tt>";
    else state = "Added for another copy:<br><tt>" + integrated.toHtmlEscaped() + "</tt>"
                 + (QFile::exists(integrated) ? QString() : QString(" (no longer there)"))
                 + "<br>Add points it at this one:<br><tt>" + program.toHtmlEscaped() + "</tt>";
    QString choice = desktopChoice();
    if (choice.isEmpty()) {
        QMessageBox box(QMessageBox::NoIcon, "Desktop integration", "<p>" + state + "</p>", QMessageBox::NoButton, this);
        box.setIconPixmap(QApplication::windowIcon().pixmap(48, 48));
        box.setTextFormat(Qt::RichText);
        box.setInformativeText(QString(kIntegrationText) + (integrated.isEmpty() ? "" : " Remove takes it all away again."));
        QPushButton *add = box.addButton(integrated == program ? "Add again" : "Add", QMessageBox::AcceptRole);
        QPushButton *rem = integrated.isEmpty() ? nullptr : box.addButton("Remove", QMessageBox::DestructiveRole);
        box.addButton(QMessageBox::Close);
        box.setDefaultButton(add);
        box.exec();
        choice = box.clickedButton() == add ? "add" : rem && box.clickedButton() == rem ? "remove" : "";
    }
    if (choice == "add") {
        const DesktopIntegration::Result r = DesktopIntegration::associate(program);
        if (!r.ok) QMessageBox::warning(this, "Desktop integration", r.error);
        else statusBar()->showMessage("Constraint Vector added to the applications menu; .cov files open with it "
                                      "(a file manager that is open may need a restart to show the icons)", 10000);
    } else if (choice == "remove" && !integrated.isEmpty()) {
        const DesktopIntegration::Result r = DesktopIntegration::remove();
        if (!r.ok) QMessageBox::warning(this, "Desktop integration", r.error);
        else statusBar()->showMessage("Constraint Vector removed from the applications menu and from .cov files", 8000);
    }
}

QString MainWindow::dialogDir() const
{
    return m_path.isEmpty() ? RecentFiles::lastDir() : QFileInfo(m_path).absolutePath();
}

void MainWindow::rebuildRecentMenu()
{
    if (!m_recentMenu) return;
    m_recentMenu->clear();
    const QStringList files = RecentFiles::load();   // files no longer there are dropped
    int n = 0;
    for (const QString &f : files) {
        QAction *a = m_recentMenu->addAction(QString("&%1  %2").arg(++n).arg(QFileInfo(f).fileName()));
        a->setToolTip(f);
        a->setStatusTip(f);
        connect(a, &QAction::triggered, this, [this, f] {
            if (!QFileInfo(f).isFile()) {   // gone since the menu was opened
                QMessageBox::information(this, "Open recent", f + "\nis no longer there; it was taken off the list.");
                RecentFiles::load();
                rebuildRecentMenu();
                return;
            }
            if (maybeSave()) openFile(f);
        });
    }
    if (files.isEmpty()) m_recentMenu->addAction("(none)")->setEnabled(false);
    m_recentMenu->addSeparator();
    QAction *clear = m_recentMenu->addAction("Clear list", this, [this] { RecentFiles::clear(); rebuildRecentMenu(); });
    clear->setEnabled(!files.isEmpty());
}

void MainWindow::setCurrentFile(const QString &path)
{
    m_path = path;
    m_dirty = false;
    updateTitle();
}

void MainWindow::updateTitle()
{
    QString name = m_path.isEmpty() ? "Untitled" : QFileInfo(m_path).fileName();
    setWindowTitle(QString("%1%2 — Constraint Vector").arg(name, m_dirty ? " *" : ""));
    // crash recovery (m34): unsaved work goes to the recovery file a second after each change
    if (!m_recoveryTimer) {
        m_recoveryTimer = new QTimer(this);
        m_recoveryTimer->setSingleShot(true);
        m_recoveryTimer->setInterval(1000);
        connect(m_recoveryTimer, &QTimer::timeout, this, [this] {
            if (!m_dirty) return;
            m_view->storeViewInSketch();
            Recovery::write(m_sketch, m_path);
        });
    }
    if (m_dirty) m_recoveryTimer->start();
    else { m_recoveryTimer->stop(); Recovery::remove(); }
}

void MainWindow::offerRecovery()
{
    const QVector<Recovery::Found> found = Recovery::orphans();
    bool restored = false;
    for (const Recovery::Found &f : found) {
        const QString name = f.original.isEmpty() ? QString("an untitled sketch") : QFileInfo(f.original).fileName();
        QMessageBox box(this);
        box.setIcon(QMessageBox::Warning);
        box.setWindowTitle("Recover unsaved work");
        box.setText(QString("Constraint Vector did not close normally. Unsaved changes to %1 (%2) were kept.")
                        .arg(name, f.saved.toString("yyyy-MM-dd hh:mm:ss")));
        QString info = restored ? QString("Another sketch was restored in this window; keep this one to restore it later, or discard it.")
                                : QString("Restore opens them here; save to keep them%1.").arg(f.original.isEmpty() ? "" : " (Save writes to " + f.original + ")");
        if (QFileInfo::exists(Recovery::crashLog())) info += "\n\nA crash report is in " + Recovery::crashLog() + ".";
        box.setInformativeText(info);
        QPushButton *restore = restored ? nullptr : box.addButton("Restore", QMessageBox::AcceptRole);
        QPushButton *later = box.addButton("Keep for later", QMessageBox::RejectRole);
        QPushButton *discard = box.addButton("Discard", QMessageBox::DestructiveRole);
        box.setDefaultButton(restore ? restore : later);
        const QString choice = qEnvironmentVariable("CV_RECOVERY_CHOICE");   // testing aid: restore / discard / later
        if (choice == "restore" && restore) restore->click();
        else if (choice == "discard") discard->click();
        else if (choice == "later") later->click();
        else box.exec();
        if (box.clickedButton() == discard) { QFile::remove(f.file); continue; }
        if (!restore || box.clickedButton() != restore) continue;
        if (!maybeSave()) continue;
        Sketch s;
        QString original, err;
        if (!Recovery::load(f.file, &s, &original, &err)) { QMessageBox::warning(this, "Recovery failed", err); continue; }
        m_sketch = s;
        m_undo.clear(); m_redo.clear();
        m_view->syncFromSketch();
        m_path = original;
        m_dirty = true;
        updateTitle();   // our own recovery file now holds it
        Recovery::write(m_sketch, m_path);
        QFile::remove(f.file);
        restored = true;
        statusBar()->showMessage("Restored unsaved work" + (original.isEmpty() ? QString() : " of " + original) + ". Save to keep it.", 8000);
    }
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    if (!maybeSave()) { e->ignore(); return; }
    QSettings st("ConstraintVector", "ConstraintVector");
    st.setValue("window/geometry", saveGeometry());
    st.setValue("window/state", saveState(kWindowStateVersion));
    if (m_recoveryTimer) m_recoveryTimer->stop();
    Recovery::remove();   // closed normally: nothing to recover
    e->accept();
}

void MainWindow::applySketcherPrefs(const SketcherPrefs &p)
{
    m_view->setAutoConstraints(p.autoConstraints);
    m_view->setDragAutoConstraintDelay(p.dragAutoConstraints ? p.dragAutoConstraintDelay : -1);
    m_view->setBSplineInfo(p.bsplineInfo);
    m_view->setDimensionRadiusMode(p.dimensionRadius);
    if (m_autoConstraintsAction) { QSignalBlocker b(m_autoConstraintsAction); m_autoConstraintsAction->setChecked(p.autoConstraints); }
    for (const auto &[a, flag] : std::as_const(m_bsInfoActions)) { QSignalBlocker b(a); a->setChecked(p.bsplineInfo & flag); }
}
