// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#include "SettingsDialog.h"
#include "Theme.h"
#include <QComboBox>
#include <QCheckBox>
#include <QColorDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QMap>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QVBoxLayout>

static void paintButton(QPushButton *b, const QColor &c)
{
    b->setText(c.isValid() ? c.name().toUpper() : "original");
    b->setStyleSheet(c.isValid() ? QString("background:%1; color:%2; min-width:7em").arg(c.name(), c.lightness() > 128 ? "black" : "white")
                                 : QString("min-width:7em"));
    b->setProperty("color", c);
}

SettingsDialog::SettingsDialog(std::function<void()> refresh, QWidget *parent, std::function<void(const SketcherPrefs &)> applySketcher)
    : QDialog(parent), m_refresh(std::move(refresh)), m_original(ViewSettings::current()), m_applySketcher(std::move(applySketcher))
{
    setWindowTitle("Preferences");
    auto *outer = new QVBoxLayout(this);
    auto *tabs = new QTabWidget(this);
    outer->addWidget(tabs);
    auto *appearance = new QWidget(tabs);
    tabs->addTab(appearance, "Appearance");
    auto *top = new QVBoxLayout(appearance);
    auto *cols = new QHBoxLayout;
    top->addLayout(cols);

    // Colour groups (one column per group)
    QMap<QString, QFormLayout *> forms;
    for (const auto &e : ViewSettings::colorEntries()) {
        if (!forms.contains(e.group)) {
            auto *box = new QGroupBox(e.group, this);
            forms[e.group] = new QFormLayout(box);
            cols->addWidget(box, 0, Qt::AlignTop);
        }
        auto *b = new QPushButton(this);
        b->setProperty("label", e.label);
        connect(b, &QPushButton::clicked, this, [this, b, e] {
            QColor c = QColorDialog::getColor(b->property("color").value<QColor>(), this, e.label);
            if (c.isValid()) { paintButton(b, c); apply(); }
        });
        forms[e.group]->addRow(QString(e.label) + ":", b);
        m_colorButtons << b;
    }
    // Icons & sizes (in the constraints column)
    QFormLayout *cf = forms["Constraints"];
    m_tintOn = new QCheckBox("Recolour constraint icons", this);
    m_tint = new QPushButton(this);
    connect(m_tintOn, &QCheckBox::toggled, this, [this](bool on) {
        m_tint->setEnabled(on);
        if (on && !m_tint->property("color").value<QColor>().isValid()) paintButton(m_tint, QColor(0xFF, 0x26, 0x00));
        apply();
    });
    connect(m_tint, &QPushButton::clicked, this, [this] {
        QColor c = QColorDialog::getColor(m_tint->property("color").value<QColor>(), this, "Icon colour");
        if (c.isValid()) { paintButton(m_tint, c); apply(); }
    });
    cf->addRow(m_tintOn);
    cf->addRow("Icon colour:", m_tint);
    m_iconSize = new QSpinBox(this); m_iconSize->setRange(8, 64); m_iconSize->setSuffix(" px");
    m_dimPt = new QDoubleSpinBox(this); m_dimPt->setRange(5, 40); m_dimPt->setSuffix(" pt"); m_dimPt->setDecimals(1);
    m_numPt = new QDoubleSpinBox(this); m_numPt->setRange(4, 30); m_numPt->setSuffix(" pt"); m_numPt->setDecimals(1);
    m_lineWidth = new QDoubleSpinBox(this); m_lineWidth->setRange(0.5, 10); m_lineWidth->setSuffix(" px"); m_lineWidth->setSingleStep(0.5);
    m_vertex = new QDoubleSpinBox(this); m_vertex->setRange(1, 12); m_vertex->setSuffix(" px"); m_vertex->setSingleStep(0.5);
    auto *sizes = new QGroupBox("Sizes", this);
    auto *sf = new QFormLayout(sizes);
    sf->addRow("Constraint icons:", m_iconSize);
    sf->addRow("Dimension text:", m_dimPt);
    sf->addRow("Constraint numbers:", m_numPt);
    sf->addRow("Line width:", m_lineWidth);
    sf->addRow("Vertex size:", m_vertex);
    top->addWidget(sizes);
    // Interface theme (menus, panels, dialogs); the canvas keeps the colours above.
    auto *ui = new QGroupBox("Interface", this);
    auto *uf = new QFormLayout(ui);
    m_theme = new QComboBox(this);
    m_theme->addItems({"System", "Light", "Dark"});
    m_theme->setToolTip("System follows the desktop. Light and dark look the same everywhere (Qt's Fusion style).");
    m_theme->setCurrentIndex(Theme::saved());
    m_originalTheme = Theme::saved();
    uf->addRow("Theme:", m_theme);
    connect(m_theme, &QComboBox::currentIndexChanged, this, [](int i) { Theme::apply(i); });
    top->addWidget(ui);
    for (QAbstractSpinBox *sb : std::initializer_list<QAbstractSpinBox *>{m_iconSize, m_dimPt, m_numPt, m_lineWidth, m_vertex})
        connect(sb, &QAbstractSpinBox::editingFinished, this, [this] { apply(); });
    connect(m_iconSize, &QSpinBox::valueChanged, this, [this] { apply(); });
    for (QDoubleSpinBox *sb : {m_dimPt, m_numPt, m_lineWidth, m_vertex})
        connect(sb, &QDoubleSpinBox::valueChanged, this, [this] { apply(); });

    // ---- Sketcher behaviour ----
    auto *sketcher = new QWidget(tabs);
    tabs->addTab(sketcher, "Sketcher");
    auto *sl = new QVBoxLayout(sketcher);
    auto *ac = new QGroupBox("Auto-constraints", sketcher);
    auto *af = new QFormLayout(ac);
    m_auto = new QCheckBox("Add constraints from where clicks land (coincident, on an element, horizontal / vertical, tangent)", ac);
    m_auto->setToolTip("FreeCAD's Auto-constraints switch. Snapping still places the points when this is off; nothing gets tied.");
    m_dragAuto = new QCheckBox("Also when a dragged point is dropped (FreeCAD 26.3)", ac);
    m_dragAuto->setToolTip("Hold a dragged point still: the constraints it would get show beside the cursor; releasing adds them.");
    m_dragDelay = new QSpinBox(ac); m_dragDelay->setRange(0, 5000); m_dragDelay->setSingleStep(50); m_dragDelay->setSuffix(" ms");
    m_dragDelay->setToolTip("How long the point must rest before the suggestion shows (FreeCAD: 400 ms).");
    af->addRow(m_auto);
    af->addRow(m_dragAuto);
    af->addRow("Hold still for:", m_dragDelay);
    connect(m_auto, &QCheckBox::toggled, this, [this](bool on) { m_dragAuto->setEnabled(on); m_dragDelay->setEnabled(on && m_dragAuto->isChecked()); });
    connect(m_dragAuto, &QCheckBox::toggled, this, [this](bool on) { m_dragDelay->setEnabled(on && m_auto->isChecked()); });
    sl->addWidget(ac);
    auto *dg = new QGroupBox("Dimension tool (D)", sketcher);
    auto *df = new QFormLayout(dg);
    m_dimRadius = new QComboBox(dg);
    m_dimRadius->addItems({"Auto (circle: diameter, arc: radius)", "Diameter", "Radius"});
    m_dimRadius->setToolTip("What the Dimension tool gives a circle or an arc (FreeCAD's \"Dimensioning constraints\" choice). M switches to the other kinds.");
    df->addRow("Circles and arcs:", m_dimRadius);
    sl->addWidget(dg);
    auto *bs = new QGroupBox("B-spline information (also in View > B-spline information)", sketcher);
    auto *bl = new QVBoxLayout(bs);
    for (const char *n : {"Degree", "Control polygon", "Curvature comb", "Knot multiplicity", "Control point weight"}) {
        auto *c = new QCheckBox(n, bs);
        bl->addWidget(c);
        m_bsInfo << c;
    }
    sl->addWidget(bs);
    sl->addStretch();

    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    QPushButton *reset = bb->addButton("FreeCAD defaults", QDialogButtonBox::ResetRole);
    connect(reset, &QPushButton::clicked, this, [this, tabs] {
        if (tabs->currentIndex() == 0) { loadFrom(ViewSettings::defaults()); apply(); }
        else loadSketcher(SketcherPrefs{});
    });
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    outer->addWidget(bb);
    loadFrom(m_original);
    loadSketcher(SketcherPrefs::load());
}

void SettingsDialog::loadSketcher(const SketcherPrefs &p)
{
    m_auto->setChecked(p.autoConstraints);
    m_dragAuto->setChecked(p.dragAutoConstraints);
    m_dragDelay->setValue(p.dragAutoConstraintDelay);
    m_dragAuto->setEnabled(p.autoConstraints);
    m_dragDelay->setEnabled(p.autoConstraints && p.dragAutoConstraints);
    m_dimRadius->setCurrentIndex(p.dimensionRadius);
    for (int i = 0; i < m_bsInfo.size(); ++i) m_bsInfo[i]->setChecked(p.bsplineInfo & (1 << i));
}

SketcherPrefs SettingsDialog::sketcherPrefs() const
{
    SketcherPrefs p;
    p.autoConstraints = m_auto->isChecked();
    p.dragAutoConstraints = m_dragAuto->isChecked();
    p.dragAutoConstraintDelay = m_dragDelay->value();
    p.dimensionRadius = m_dimRadius->currentIndex();
    p.bsplineInfo = 0;
    for (int i = 0; i < m_bsInfo.size(); ++i) if (m_bsInfo[i]->isChecked()) p.bsplineInfo |= 1 << i;
    return p;
}

void SettingsDialog::loadFrom(const ViewSettings &v)
{
    m_loading = true;
    const auto &entries = ViewSettings::colorEntries();
    for (int i = 0; i < entries.size(); ++i) paintButton(m_colorButtons[i], v.*entries[i].field);
    m_tintOn->setChecked(v.iconTint.isValid());
    paintButton(m_tint, v.iconTint);
    m_tint->setEnabled(v.iconTint.isValid());
    m_iconSize->setValue(v.iconSize);
    m_dimPt->setValue(v.dimensionTextPt);
    m_numPt->setValue(v.numberTextPt);
    m_lineWidth->setValue(v.lineWidth);
    m_vertex->setValue(v.vertexSize);
    m_loading = false;
}

void SettingsDialog::apply()
{
    if (m_loading) return;
    ViewSettings &v = ViewSettings::current();
    const auto &entries = ViewSettings::colorEntries();
    for (int i = 0; i < entries.size(); ++i) v.*entries[i].field = m_colorButtons[i]->property("color").value<QColor>();
    v.iconTint = m_tintOn->isChecked() ? m_tint->property("color").value<QColor>() : QColor();
    v.iconSize = m_iconSize->value();
    v.dimensionTextPt = m_dimPt->value();
    v.numberTextPt = m_numPt->value();
    v.lineWidth = m_lineWidth->value();
    v.vertexSize = m_vertex->value();
    if (m_refresh) m_refresh();
}

void SettingsDialog::done(int r)
{
    if (r == QDialog::Accepted) {
        apply(); ViewSettings::current().save(); Theme::save(m_theme->currentIndex());
        const SketcherPrefs p = sketcherPrefs();
        p.save();
        if (m_applySketcher) m_applySketcher(p);
    }
    else { ViewSettings::current() = m_original; if (m_refresh) m_refresh(); if (m_theme->currentIndex() != m_originalTheme) Theme::apply(m_originalTheme); }
    QDialog::done(r);
}
