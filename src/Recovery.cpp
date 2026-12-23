// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#include "Recovery.h"
#include "Sketch.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>
#include <csignal>
#include <cstring>
#include <execinfo.h>
#include <fcntl.h>
#include <unistd.h>

namespace Recovery {

QString dir()
{
    static const QString d = [] {
        QString base = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
        if (base.isEmpty()) base = QDir::homePath() + "/.local/share";
        const QString p = base + "/ConstraintVector/recovery";
        QDir().mkpath(p);
        return p;
    }();
    return d;
}

QString ownFile() { return dir() + QString("/recovery-%1.cov").arg(QCoreApplication::applicationPid()); }
QString crashLog() { return dir() + "/crash.log"; }

bool write(const Sketch &s, const QString &path)
{
    QJsonObject o = s.toJson();
    o["recovery"] = QJsonObject{{"path", path}, {"saved", QDateTime::currentDateTime().toString(Qt::ISODate)}};
    QSaveFile f(ownFile());   // written whole or not at all: a crash while writing leaves the old one
    if (!f.open(QIODevice::WriteOnly)) return false;
    f.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
    return f.commit();
}

void remove() { QFile::remove(ownFile()); }

static bool running(qint64 pid)
{
    if (pid == QCoreApplication::applicationPid()) return true;
    QFile comm(QString("/proc/%1/comm").arg(pid));
    if (!comm.open(QIODevice::ReadOnly)) return false;   // no such process
    return comm.readAll().startsWith("constraint-vec");  // the pid was reused by another program: ours is gone
}

QVector<Found> orphans()
{
    QVector<Found> out;
    const QFileInfoList files = QDir(dir()).entryInfoList({"recovery-*.cov"}, QDir::Files);
    for (const QFileInfo &fi : files) {
        bool ok = false;
        const qint64 pid = fi.baseName().mid(9).toLongLong(&ok);
        if (!ok || running(pid)) continue;
        QFile f(fi.filePath());
        if (!f.open(QIODevice::ReadOnly)) continue;
        const QJsonObject r = QJsonDocument::fromJson(f.readAll()).object()["recovery"].toObject();
        Found x;
        x.file = fi.filePath();
        x.original = r["path"].toString();
        x.saved = QDateTime::fromString(r["saved"].toString(), Qt::ISODate);
        if (!x.saved.isValid()) x.saved = fi.lastModified();
        out << x;
    }
    std::sort(out.begin(), out.end(), [](const Found &a, const Found &b) { return a.saved > b.saved; });
    return out;
}

bool load(const QString &file, Sketch *s, QString *original, QString *error)
{
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly)) { *error = f.errorString(); return false; }
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    if (original) *original = o["recovery"].toObject()["path"].toString();
    return s->fromJson(o, error);
}

// ---- crash report ----
static int g_logFd = -1;
static volatile sig_atomic_t g_inHandler = 0;

static void writeStr(const char *s) { if (g_logFd >= 0) { ssize_t n = ::write(g_logFd, s, std::strlen(s)); (void)n; } }

static void onCrash(int sig)
{
    if (!g_inHandler) {
        g_inHandler = 1;
        writeStr("\n==== Constraint Vector " CV_VERSION " crashed: ");
        writeStr(sig == SIGSEGV ? "SIGSEGV (bad memory access)" : sig == SIGABRT ? "SIGABRT (abort)" : sig == SIGFPE ? "SIGFPE"
                 : sig == SIGBUS ? "SIGBUS" : sig == SIGILL ? "SIGILL" : "signal");
        writeStr(" ====\n");
        void *frames[64];
        const int n = backtrace(frames, 64);
        if (g_logFd >= 0) backtrace_symbols_fd(frames, n, g_logFd);
        writeStr("(Unsaved work up to a second before this is in the recovery file; it is offered at the next start.)\n");
    }
    std::signal(sig, SIG_DFL);
    std::raise(sig);
}

void installCrashHandler()
{
    const QByteArray path = QFile::encodeName(crashLog());
    g_logFd = ::open(path.constData(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    void *warm[1];
    backtrace(warm, 1);   // loads libgcc now: not safe to do for the first time inside the handler
    for (int sig : {SIGSEGV, SIGABRT, SIGFPE, SIGBUS, SIGILL}) std::signal(sig, onCrash);
}

}   // namespace Recovery
