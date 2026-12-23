// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#pragma once
#include <QString>
#include <QStringList>

// File > Open Recent and the folder file dialogs start in. Kept in QSettings
// ("files/recent", "files/lastDir").
namespace RecentFiles {
constexpr int kMax = 5;
// `path` first (absolute, once), at most kMax.
QStringList added(QStringList list, const QString &path, int max = kMax);
// Only the files that still exist.
QStringList existing(const QStringList &list);
// The stored list, already without missing files (the pruned list is stored back).
QStringList load();
void remember(const QString &path);   // add to the list and make its folder the last location
void clear();
QString lastDir();                     // the last folder a file was opened from / saved to (home if none)
void setLastDir(const QString &fileOrDir);
}
