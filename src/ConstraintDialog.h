// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#pragma once
#include "Sketch.h"
#include <QDialog>
#include <QLineEdit>

class QCompleter;
class QLabel;
class QCheckBox;
class QPushButton;
class QStringListModel;

// Line edit for formulas: completes names of parameters / named dimensions as you type (Tab or the popup).
class ExpressionEdit : public QLineEdit {
    Q_OBJECT
public:
    explicit ExpressionEdit(QWidget *parent = nullptr);
    void setNames(const QStringList &names);
    void insertName(const QString &name);   // replaces the word being typed, or inserts at the cursor

protected:
    void keyPressEvent(QKeyEvent *e) override;
    bool focusNextPrevChild(bool) override { return false; }   // Tab completes instead of moving focus

private:
    QString wordBeforeCursor(int *start) const;
    void updatePopup();
    QCompleter *m_completer;
    QStringListModel *m_model;
};

// FreeCAD-style "Insert Length / Radius / …" dialog: value or formula, name, reference.
class ConstraintDialog : public QDialog {
    Q_OBJECT
public:
    ConstraintDialog(const Sketch &sketch, const Constraint &c, QWidget *parent = nullptr);
    Constraint result() const { return m_c; }

private:
    void reevaluate();
public slots:
    void accept() override;
private:
    const Sketch &m_sketch;
    Constraint m_c;
    ExpressionEdit *m_value;
    QLineEdit *m_name;
    QCheckBox *m_reference;
    QLabel *m_result, *m_nameError;
    QPushButton *m_ok;
    double m_display = 0;   // evaluated value in display units
    bool m_valueOk = false, m_nameOk = true;
};
