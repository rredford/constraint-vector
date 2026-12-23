// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#pragma once
#include "ViewSettings.h"
#include <QDialog>
#include <functional>

class QPushButton;
class QCheckBox;
class QSpinBox;
class QDoubleSpinBox;

// Colours and sizes of the canvas. Changes preview live; Cancel restores.
class SettingsDialog : public QDialog {
    Q_OBJECT
public:
    // applySketcher: called with the Sketcher page's settings when OK is pressed
    SettingsDialog(std::function<void()> refresh, QWidget *parent = nullptr, std::function<void(const SketcherPrefs &)> applySketcher = {});
    void done(int r) override;

private:
    void loadFrom(const ViewSettings &v);
    void apply();
    std::function<void()> m_refresh;
    ViewSettings m_original;
    QVector<QPushButton *> m_colorButtons;
    QCheckBox *m_tintOn;
    QPushButton *m_tint;
    QSpinBox *m_iconSize;
    QDoubleSpinBox *m_dimPt, *m_numPt, *m_lineWidth, *m_vertex;
    bool m_loading = false;
    class QComboBox *m_theme = nullptr;
    std::function<void(const SketcherPrefs &)> m_applySketcher;
    QCheckBox *m_auto = nullptr, *m_dragAuto = nullptr;
    QSpinBox *m_dragDelay = nullptr;
    QComboBox *m_dimRadius = nullptr;
    QVector<QCheckBox *> m_bsInfo;
    void loadSketcher(const SketcherPrefs &p);
    SketcherPrefs sketcherPrefs() const;
    int m_originalTheme = 0;
};
