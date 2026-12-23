// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#include "RecentFiles.h"
#include <QDir>
#include <QFileInfo>
#include <QSettings>

namespace RecentFiles {
static QSettings settings() { return QSettings("ConstraintVector", "ConstraintVector"); }

QStringList added(QStringList list, const QString &path, int max)
{
    const QString abs = QFileInfo(path).absoluteFilePath();
    list.removeAll(abs);
    list.prepend(abs);
    while (list.size() > max) list.removeLast();
    return list;
}

QStringList existing(const QStringList &list)
{
    QStringList out;
    for (const QString &p : list) if (QFileInfo(p).isFile()) out << p;
    return out;
}

QStringList load()
{
    QSettings st = settings();
    const QStringList stored = st.value("files/recent").toStringList();
    QStringList ok = existing(stored);
    while (ok.size() > kMax) ok.removeLast();
    if (ok != stored) st.setValue("files/recent", ok);
    return ok;
}

void remember(const QString &path)
{
    if (path.isEmpty()) return;
    QSettings st = settings();
    st.setValue("files/recent", added(existing(st.value("files/recent").toStringList()), path));
    setLastDir(path);
}

void clear() { QSettings st = settings(); st.remove("files/recent"); }

QString lastDir()
{
    const QString d = settings().value("files/lastDir").toString();
    return !d.isEmpty() && QFileInfo(d).isDir() ? d : QDir::homePath();
}

void setLastDir(const QString &fileOrDir)
{
    if (fileOrDir.isEmpty()) return;
    const QFileInfo fi(fileOrDir);
    QSettings st = settings();
    st.setValue("files/lastDir", fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath());
}
}
