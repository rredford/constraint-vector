// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#include "ConstraintDialog.h"
#include "Expression.h"
#include <QAbstractItemView>
#include <QCheckBox>
#include <QCompleter>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QRegularExpression>
#include <QStringListModel>
#include <QToolButton>
#include <QVBoxLayout>
#include <cmath>

// ---------------- ExpressionEdit ----------------
ExpressionEdit::ExpressionEdit(QWidget *parent) : QLineEdit(parent)
{
    m_model = new QStringListModel(this);
    m_completer = new QCompleter(m_model, this);
    m_completer->setWidget(this);
    m_completer->setCaseSensitivity(Qt::CaseInsensitive);
    m_completer->setCompletionMode(QCompleter::PopupCompletion);
    connect(m_completer, qOverload<const QString &>(&QCompleter::activated), this, &ExpressionEdit::insertName);
    connect(this, &QLineEdit::textEdited, this, &ExpressionEdit::updatePopup);
}

void ExpressionEdit::setNames(const QStringList &names) { m_model->setStringList(names); }

QString ExpressionEdit::wordBeforeCursor(int *start) const
{
    int c = cursorPosition(), b = c;
    const QString t = text();
    while (b > 0 && (t[b - 1].isLetterOrNumber() || t[b - 1] == '_' || t[b - 1] == '.')) --b;
    *start = b;
    QString w = t.mid(b, c - b);
    return !w.isEmpty() && (w[0].isLetter() || w[0] == '_') ? w : QString();
}

void ExpressionEdit::insertName(const QString &name)
{
    int start;
    QString w = wordBeforeCursor(&start);
    QString t = text();
    int c = cursorPosition();
    if (!w.isEmpty()) { t.replace(start, c - start, name); c = start + name.size(); }
    else { t.insert(c, name); c += name.size(); }
    setText(t);
    setCursorPosition(c);
    m_completer->popup()->hide();
    emit textEdited(t);
}

void ExpressionEdit::updatePopup()
{
    int start;
    QString w = wordBeforeCursor(&start);
    if (w.isEmpty()) { m_completer->popup()->hide(); return; }
    m_completer->setCompletionPrefix(w);
    if (m_completer->completionCount() == 0 || (m_completer->completionCount() == 1 && m_completer->currentCompletion() == w)) {
        m_completer->popup()->hide();
        return;
    }
    QRect r = cursorRect();
    r.setWidth(m_completer->popup()->sizeHintForColumn(0) + 30);
    m_completer->complete(r);
}

void ExpressionEdit::keyPressEvent(QKeyEvent *e)
{
    QAbstractItemView *pop = m_completer->popup();
    if (pop->isVisible() && (e->key() == Qt::Key_Tab || e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter)) {
        QModelIndex i = pop->currentIndex().isValid() ? pop->currentIndex() : m_completer->completionModel()->index(0, 0);
        insertName(i.data().toString());
        return;
    }
    if (e->key() == Qt::Key_Tab) {   // complete the word being typed
        int start;
        QString w = wordBeforeCursor(&start);
        if (!w.isEmpty()) {
            m_completer->setCompletionPrefix(w);
            if (m_completer->completionCount() == 1) insertName(m_completer->currentCompletion());
            else updatePopup();
        }
        return;
    }
    QLineEdit::keyPressEvent(e);
}

// ---------------- ConstraintDialog ----------------
static QString title(Constraint::Type t)
{
    switch (t) {
    case Constraint::Distance: return "Insert Length";
    case Constraint::DistanceX: return "Insert Horizontal Distance";
    case Constraint::DistanceY: return "Insert Vertical Distance";
    case Constraint::Radius: return "Insert Radius";
    case Constraint::Diameter: return "Insert Diameter";
    case Constraint::Angle: return "Insert Angle";
    default: return "Constraint";
    }
}

ConstraintDialog::ConstraintDialog(const Sketch &sketch, const Constraint &c, QWidget *parent)
    : QDialog(parent), m_sketch(sketch), m_c(c)
{
    setWindowTitle(sketch.findConstraintConst(c.id) ? QString(title(c.type)).replace("Insert", "Edit") : title(c.type));
    auto *form = new QFormLayout(this);
    const QString unit = c.isAngle() ? "°" : "mm";

    // Value / formula + ƒx menu of named values
    m_value = new ExpressionEdit(this);
    m_value->setText(!c.expression.isEmpty() ? c.expression
                                             : QString::number(Sketch::toDisplay(c, c.value), 'f', 6).remove(QRegularExpression("\\.?0+$")));
    m_value->selectAll();
    m_value->setToolTip("A number, or a formula using named values, e.g.  width / 2 + 3\nType a name and press Tab to complete it.");
    QStringList names;
    QVector<QPair<QString, QString>> menuItems;   // name, shown value
    for (const Parameter &p : sketch.parameters) {
        names << p.name;
        menuItems << qMakePair(p.name, QString::number(p.value, 'g', 8) + "  (parameter)");
    }
    for (const Constraint &k : sketch.constraints)
        if (k.isDimensional() && !k.name.isEmpty() && k.id != c.id) {
            names << k.name;
            menuItems << qMakePair(k.name, QString::number(Sketch::toDisplay(k, k.value), 'g', 8) + (k.isAngle() ? " °" : " mm"));
        }
    names.sort(Qt::CaseInsensitive);
    m_value->setNames(names);
    auto *fx = new QToolButton(this);
    fx->setText("ƒx");
    fx->setToolTip("Insert a named value");
    fx->setPopupMode(QToolButton::InstantPopup);
    auto *menu = new QMenu(fx);
    if (menuItems.isEmpty()) menu->addAction("(no named values yet: name a dimension or add a parameter)")->setEnabled(false);
    for (const auto &[n, v] : menuItems) {
        QAction *a = menu->addAction(QString("%1   =  %2").arg(n, v));
        connect(a, &QAction::triggered, this, [this, n = n] { m_value->insertName(n); m_value->setFocus(); });
    }
    fx->setMenu(menu);
    auto *row = new QHBoxLayout;
    row->addWidget(m_value);
    row->addWidget(fx);
    form->addRow(QString("Value (%1):").arg(unit), row);
    m_result = new QLabel(this);
    form->addRow("", m_result);

    // Name
    m_name = new QLineEdit(c.name, this);
    m_name->setPlaceholderText("optional, e.g. width");
    form->addRow("Name:", m_name);
    m_nameError = new QLabel(this);
    m_nameError->setStyleSheet("color:#e44");
    form->addRow("", m_nameError);

    m_reference = new QCheckBox("Reference (measure only, doesn't drive the sketch)", this);
    m_reference->setChecked(!c.driving);
    form->addRow(m_reference);

    auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_ok = bb->button(QDialogButtonBox::Ok);
    connect(bb, &QDialogButtonBox::accepted, this, &ConstraintDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    form->addRow(bb);

    connect(m_value, &QLineEdit::textChanged, this, &ConstraintDialog::reevaluate);
    connect(m_name, &QLineEdit::textChanged, this, &ConstraintDialog::reevaluate);
    connect(m_reference, &QCheckBox::toggled, this, [this](bool ref) { m_value->setEnabled(!ref); reevaluate(); });
    m_value->setEnabled(c.driving);
    reevaluate();
    setMinimumWidth(380);
}

void ConstraintDialog::reevaluate()
{
    // Name: optional; must be a valid identifier and unique among parameters and other dimensions.
    const QString n = m_name->text().trimmed();
    QString nameErr;
    if (!n.isEmpty()) {
        if (!Expr::isValidName(n)) nameErr = Expr::nameProblem(n);
        else {
            for (const Parameter &p : m_sketch.parameters) if (p.name == n) nameErr = "A parameter already uses this name.";
            for (const Constraint &k : m_sketch.constraints)
                if (k.id != m_c.id && k.name == n) nameErr = "Another constraint already uses this name.";
            for (const Geo &g : m_sketch.geometry)
                if (g.name == n) nameErr = "An element already uses this name.";
        }
    }
    m_nameOk = nameErr.isEmpty();
    m_nameError->setText(nameErr);
    m_nameError->setVisible(!m_nameOk);

    // Value or formula
    const bool angle = m_c.isAngle();
    const bool positive = m_sketch.distanceMustBePositive(m_c) || m_c.type == Constraint::Radius || m_c.type == Constraint::Diameter;
    // Circular distances: 0 = touching; circle to circle may be negative (overlapping), as FreeCAD
    const bool nonNegative = m_c.type == Constraint::Distance && !positive
        && m_sketch.distanceKind(m_c) != Sketch::DistanceKind::CircleCircle;
    QString text = m_value->text().trimmed(), err;
    double v = 0;
    m_valueOk = true;
    if (m_reference->isChecked()) {
        v = Sketch::toDisplay(m_c, m_sketch.measure(m_c));
    } else if (!Expr::isPlainNumber(text, &v)) {
        Expr::Resolver res = [&](const QString &name, double *out, QString *e) {
            if (!n.isEmpty() && name == n) { *e = "a dimension can't refer to itself"; return false; }
            if (name == m_c.name && !m_c.name.isEmpty()) { *e = "a dimension can't refer to itself"; return false; }
            if (m_sketch.lookupName(name, out)) return true;
            *e = "unknown name '" + name + "'";
            return false;
        };
        m_valueOk = Expr::evaluate(text, res, &v, &err, [this](const QString &nm) { return m_sketch.nameUnit(nm); });
    }
    if (m_valueOk && positive && v <= 0) { m_valueOk = false; err = "must be greater than zero"; }
    if (m_valueOk && nonNegative && v < 0) { m_valueOk = false; err = "must not be negative"; }
    m_display = v;
    if (m_valueOk)
        m_result->setText(QString("Result  %1 %2").arg(QString::number(v, 'f', 6).remove(QRegularExpression("\\.?0+$")), angle ? "°" : "mm"));
    else
        m_result->setText("<span style='color:#e44'>" + err.toHtmlEscaped() + "</span>");
    m_ok->setEnabled(m_valueOk && m_nameOk);
}

void ConstraintDialog::accept()
{
    reevaluate();
    if (!m_valueOk || !m_nameOk) return;
    m_c.name = m_name->text().trimmed();
    m_c.driving = !m_reference->isChecked();
    if (m_c.driving) {
        double v = 0;
        const QString text = m_value->text().trimmed();
        m_c.expression = Expr::isPlainNumber(text, &v) ? QString() : text;
        double d = m_display;
        const bool xy = m_c.type == Constraint::DistanceX || m_c.type == Constraint::DistanceY;
        if (xy && d < 0 && m_c.expression.isEmpty() && m_c.refs.size() == 2) { std::swap(m_c.refs[0], m_c.refs[1]); d = -d; }
        m_c.value = Sketch::fromDisplay(m_c, d);
    } else {
        m_c.expression.clear();
    }
    QDialog::accept();
}
