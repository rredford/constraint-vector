// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#pragma once
#include <QString>
#include <QStringList>

// m41: Help > Associate .cov files with Constraint Vector. For the user only (~/.local/share, no
// root): a menu entry that starts this program (the AppImage when run as one), the app icon, the
// .cov file type with its own icon, and this program as the default for .cov files.
namespace DesktopIntegration {

struct Result {
    bool ok = false;
    QStringList written;   // files written
    QStringList ran;       // desktop tools run (update-mime-database, xdg-mime, ...)
    QString error;
};

// The program the menu entry starts: $APPIMAGE when run as an AppImage, else this executable.
QString programPath();
// $XDG_DATA_HOME or ~/.local/share
QString dataHome();
// The menu entry already starts `program`.
bool isAssociated(const QString &program, const QString &dataDir = dataHome());
// The program our menu entry starts (empty: not integrated).
QString integratedProgram(const QString &dataDir = dataHome());
// The folders icon themes are installed in ($XDG_DATA_HOME/icons, ~/.icons, $XDG_DATA_DIRS/icons).
QStringList iconThemeDirs();
// Writes the files under dataDir; with runTools, refreshes the desktop's databases and makes this
// the default program for .cov files.
// GTK 3 (Nemo, Thunar, Nautilus) takes a theme's generic file icon before cov's icon in hicolor,
// so the .cov icon also goes into every installed theme's file-type folders, as user overrides under
// dataDir/icons/<theme>.
Result associate(const QString &program, const QString &dataDir = dataHome(), bool runTools = true,
                 const QStringList &themeDirs = iconThemeDirs());
// Removes what associate wrote (and the .cov default in mimeapps.list).
Result remove(const QString &dataDir = dataHome(), bool runTools = true,
              const QString &mimeappsList = QString());   // default: ~/.config/mimeapps.list

// What to do when the program starts (as PrusaSlicer's AppImage: offered once, never automatic).
enum class StartAction { Nothing, Ask, Refresh };
// Ask: an AppImage not integrated and never asked. Refresh: our menu entry starts an AppImage that
// is no longer there (moved), so it is pointed at this one.
StartAction startAction(bool appImage, bool askedBefore, const QString &integrated, const QString &program,
                        bool integratedExists);

} // namespace DesktopIntegration
