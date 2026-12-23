// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
// Crash recovery (m34, as Inkscape / FreeCAD): unsaved work is written to a recovery file shortly
// after each change; if the program ends without cleaning up (a crash), the next start offers it
// back. A crash also writes a short report (where it happened) to crash.log.
#pragma once

#include <QDateTime>
#include <QString>
#include <QVector>

class Sketch;

namespace Recovery {

// Folder of recovery files and crash.log (~/.local/share/ConstraintVector/recovery).
QString dir();
// This process's recovery file.
QString ownFile();
// Write / remove this process's recovery file. path = the file the sketch belongs to ("" = untitled).
bool write(const Sketch &s, const QString &path);
void remove();

struct Found {
    QString file;          // the recovery file
    QString original;      // the file it belongs to, "" = untitled
    QDateTime saved;
};
// Recovery files left by instances that are no longer running (newest first).
QVector<Found> orphans();
// Read a recovery file.
bool load(const QString &file, Sketch *s, QString *original, QString *error);

// SIGSEGV / SIGABRT / SIGFPE / SIGBUS / SIGILL: append a backtrace to crash.log, then end as the
// signal would.
void installCrashHandler();
QString crashLog();

}   // namespace Recovery
