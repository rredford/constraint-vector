// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#include "ImportDialog.h"
#include "Solver.h"
#include "Thumbnail.h"
#include <QApplication>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QSplitter>
#include <QTextBrowser>
#include <QVBoxLayout>

static constexpr int kThumb = 72;
static constexpr QSize kPreview(360, 270);

ImportDialog::ImportDialog(const QString &file, const QVector<FcSketch> &sketches, QWidget *parent)
    : QDialog(parent), m_sketches(sketches)
{
    setWindowTitle("Import FreeCAD sketches");
    resize(820, 500);
    auto *lay = new QVBoxLayout(this);
    lay->addWidget(new QLabel(QString("Sketches in <b>%1</b>.<br>Selected sketches are added to this sketch, each as its own group, "
                                      "with their own origin placed at (0, 0).").arg(QFileInfo(file).fileName()), this));

    auto *split = new QSplitter(this);
    m_list = new QListWidget(split);
    m_list->setIconSize(QSize(kThumb, kThumb));
    m_list->setSpacing(2);
    m_list->setUniformItemSizes(true);
    const qreal dpr = devicePixelRatioF();
    ThumbnailStyle small;
    small.showPoints = false;
    for (const FcSketch &s : sketches) {
        QString text = s.label == s.name ? s.label : QString("%1  (%2)").arg(s.label, s.name);
        text += QString("\n%1 geometry, %2 constraints").arg(s.sourceGeometry).arg(s.sourceConstraints);
        if (!s.log.isEmpty()) text += QString("\n⚠ %1 not converted").arg(s.log.size());
        auto *it = new QListWidgetItem(QIcon(QPixmap::fromImage(renderThumbnail(s.sketch, QSize(kThumb, kThumb), small, dpr))), text, m_list);
        it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
        it->setCheckState(Qt::Checked);
        if (!s.log.isEmpty()) it->setToolTip(s.log.join("\n"));
    }

    auto *right = new QWidget(split);
    auto *rl = new QVBoxLayout(right);
    rl->setContentsMargins(6, 0, 0, 0);
    m_preview = new QLabel(right);
    m_preview->setFixedSize(kPreview);
    m_preview->setFrameShape(QFrame::StyledPanel);
    m_preview->setAlignment(Qt::AlignCenter);
    m_info = new QTextBrowser(right);   // scrolls when there are many notes
    m_info->setFrameShape(QFrame::NoFrame);
    m_info->viewport()->setAutoFillBackground(false);
    m_info->setFixedWidth(kPreview.width());
    rl->addWidget(m_preview);
    rl->addWidget(m_info, 1);
    split->addWidget(m_list);
    split->addWidget(right);
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 0);
    split->setSizes({400, kPreview.width() + 10});
    split->setCollapsible(1, false);
    lay->addWidget(split, 1);

    auto *row = new QHBoxLayout;
    auto *all = new QPushButton("Select all", this), *none = new QPushButton("Select none", this);
    row->addWidget(all); row->addWidget(none); row->addStretch();
    lay->addLayout(row);
    auto setAll = [this](Qt::CheckState st) { for (int i = 0; i < m_list->count(); ++i) m_list->item(i)->setCheckState(st); };
    connect(all, &QPushButton::clicked, this, [setAll] { setAll(Qt::Checked); });
    connect(none, &QPushButton::clicked, this, [setAll] { setAll(Qt::Unchecked); });
    connect(m_list, &QListWidget::itemDoubleClicked, this, [](QListWidgetItem *it) {
        it->setCheckState(it->checkState() == Qt::Checked ? Qt::Unchecked : Qt::Checked);
    });
    connect(m_list, &QListWidget::currentRowChanged, this, &ImportDialog::showSketch);
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    bb->button(QDialogButtonBox::Ok)->setText("Import");
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    lay->addWidget(bb);
    if (m_list->count()) m_list->setCurrentRow(0);
}

ImportDialog::State ImportDialog::state(int row)
{
    auto it = m_states.find(row);
    if (it != m_states.end()) return *it;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    Sketch copy = m_sketches[row].sketch;
    const SolveResult r = Solver::solve(copy);
    QApplication::restoreOverrideCursor();
    State st{true, r.fullyConstrained(), r.dof, int(r.conflicting.size()), int(r.redundant.size())};
    m_states.insert(row, st);
    return st;
}

void ImportDialog::showSketch(int row)
{
    if (row < 0 || row >= m_sketches.size()) { m_preview->clear(); m_info->clear(); return; }
    const FcSketch &s = m_sketches[row];
    const State st = state(row);
    ThumbnailStyle big;
    big.constrained = st.full;
    big.showOrigin = true;
    m_preview->setPixmap(QPixmap::fromImage(renderThumbnail(s.sketch, kPreview - QSize(4, 4), big, devicePixelRatioF())));

    int normal = 0, construction = 0;
    for (const Geo &g : s.sketch.geometry) (g.construction ? construction : normal)++;
    QString state;
    if (st.conflicting) state = QString("<span style='color:#c62828'>%1 conflicting constraint(s)</span>").arg(st.conflicting);
    else if (st.redundant) state = QString("<span style='color:#c62828'>%1 redundant constraint(s)</span>").arg(st.redundant);
    else if (st.full) state = "<span style='color:#1f9e3a'>Fully constrained</span>";
    else state = QString("%1 degree(s) of freedom").arg(st.dof);
    QString html = QString("<b>%1</b>%2<br>%3<br>%4 element(s), %5 construction · %6 constraint(s)")
                       .arg(s.label.toHtmlEscaped(), s.label == s.name ? QString() : QString(" (%1)").arg(s.name.toHtmlEscaped()),
                            state).arg(normal).arg(construction).arg(s.sketch.constraints.size());
    if (!s.log.isEmpty()) {
        html += "<br><br><b>Not converted:</b><br>";
        QStringList lines;
        for (const QString &l : s.log.mid(0, 8)) lines << l.toHtmlEscaped();
        if (s.log.size() > 8) lines << QString("… and %1 more").arg(s.log.size() - 8);
        html += lines.join("<br>");
    }
    m_info->setText(html);
}

QVector<int> ImportDialog::selected() const
{
    QVector<int> out;
    for (int i = 0; i < m_list->count(); ++i) if (m_list->item(i)->checkState() == Qt::Checked) out << i;
    return out;
}
