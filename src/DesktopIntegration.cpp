// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#include "DesktopIntegration.h"
#include <QBuffer>
#include <QCoreApplication>
#include <QDirIterator>
#include <QSet>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QPainter>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>
#include <QSvgRenderer>

namespace DesktopIntegration {

static const char *kDesktop = "constraint-vector.desktop";
static const char *kMime = "application/x-constraint-vector";

QString programPath()
{
    const QString appImage = qEnvironmentVariable("APPIMAGE");
    return !appImage.isEmpty() ? appImage : QCoreApplication::applicationFilePath();
}

QString dataHome()
{
    const QString xdg = qEnvironmentVariable("XDG_DATA_HOME");
    return !xdg.isEmpty() ? xdg : QDir::homePath() + "/.local/share";
}

static QString quoted(const QString &path)   // desktop entry Exec quoting
{
    QString q = path;
    q.replace('\\', "\\\\").replace('"', "\\\"").replace('`', "\\`").replace('$', "\\$");
    return '"' + q + '"';
}

static QByteArray desktopEntry(const QString &program)
{
    QFile f(":/app/constraint-vector.desktop");   // the installed menu entry, with this program
    f.open(QIODevice::ReadOnly);
    QByteArray out;
    for (const QByteArray &line : f.readAll().split('\n')) {
        // No TryExec: XFCE's menu (garcon) splits it at spaces, so an AppImage in a folder with a space
        // in its name was hidden from the menu. Our own key says which program the entry starts.
        if (line.startsWith("Exec=")) out += "Exec=" + quoted(program).toUtf8() + " %f\nX-ConstraintVector-Program=" + program.toUtf8() + '\n';
        else if (!line.isEmpty()) out += line + '\n';
    }
    return out;
}

bool isAssociated(const QString &program, const QString &dataDir)
{
    QFile f(dataDir + "/applications/" + kDesktop);
    return f.open(QIODevice::ReadOnly) && f.readAll() == desktopEntry(program);
}

QString integratedProgram(const QString &dataDir)
{
    QFile f(dataDir + "/applications/" + kDesktop);
    if (!f.open(QIODevice::ReadOnly)) return {};
    for (const QByteArray &line : f.readAll().split('\n'))
        if (line.startsWith("X-ConstraintVector-Program=")) return QString::fromUtf8(line.mid(27)).trimmed();
        else if (line.startsWith("TryExec=")) return QString::fromUtf8(line.mid(8)).trimmed();   // (written before)
    return {};
}

StartAction startAction(bool appImage, bool askedBefore, const QString &integrated, const QString &program,
                        bool integratedExists)
{
    if (!appImage) return StartAction::Nothing;   // a build or an installed copy: the menu only
    if (integrated.isEmpty()) return askedBefore ? StartAction::Nothing : StartAction::Ask;
    if (integrated != program && !integratedExists) return StartAction::Refresh;
    return StartAction::Nothing;
}

static QString mimeappsPath(const QString &given)
{
    return !given.isEmpty() ? given : QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/mimeapps.list";
}

static bool write(const QString &path, const QByteArray &data, Result &r)
{
    QDir().mkpath(QFileInfo(path).path());
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size() || !f.commit()) {
        r.error = QString("Could not write %1: %2").arg(path, f.errorString());
        return false;
    }
    r.written << path;
    return true;
}

static QByteArray png(int size)   // the icon as drawn at that size (simpler drawings when small)
{
    const QString svg = size <= 24 ? ":/app/constraint-vector-16.svg" : size <= 32 ? ":/app/constraint-vector-32.svg" : ":/app/constraint-vector.svg";
    QImage img(size, size, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QPainter p(&img);
    QSvgRenderer(svg).render(&p);
    p.end();
    QByteArray out;
    QBuffer buf(&out);
    buf.open(QIODevice::WriteOnly);
    img.save(&buf, "PNG");
    return out;
}

QStringList iconThemeDirs()
{
    QStringList dirs{dataHome() + "/icons", QDir::homePath() + "/.icons"};
    const QString xdg = qEnvironmentVariable("XDG_DATA_DIRS", "/usr/local/share:/usr/share");
    for (const QString &d : xdg.split(':', Qt::SkipEmptyParts)) dirs << d + "/icons";
    dirs.removeDuplicates();
    return dirs;
}

// A theme's file-type folders: [folder] -> size (0 = scalable), from its index.theme
static QList<QPair<QString, int>> mimeTypeFolders(const QString &indexTheme)
{
    QFile f(indexTheme);
    if (!f.open(QIODevice::ReadOnly)) return {};
    QStringList dirs;
    QHash<QString, QHash<QString, QString>> groups;
    QString group;
    for (const QByteArray &raw : f.readAll().split('\n')) {
        const QString line = QString::fromUtf8(raw).trimmed();
        if (line.startsWith('[') && line.endsWith(']')) { group = line.mid(1, line.size() - 2); continue; }
        const int eq = line.indexOf('=');
        if (eq <= 0) continue;
        const QString key = line.left(eq).trimmed(), value = line.mid(eq + 1).trimmed();
        if (group == "Icon Theme" && key == "Directories") dirs = value.split(',', Qt::SkipEmptyParts);
        else groups[group][key] = value;
    }
    QList<QPair<QString, int>> out;
    for (QString d : dirs) {
        d = d.trimmed();
        const QHash<QString, QString> g = groups.value(d);
        if (g.value("Context") != "MimeTypes" || g.value("Scale", "1") != "1" || d.contains("symbolic")) continue;   // (one-colour icons)
        const bool scalable = g.value("Type") == "Scalable";
        const int size = g.value("Size").toInt();
        if (!scalable && (size < 8 || size > 512)) continue;
        out << qMakePair(d, scalable ? 0 : size);
    }
    return out;
}

static void run(const QString &tool, const QStringList &args, Result &r)
{
    const QString exe = QStandardPaths::findExecutable(tool);
    if (exe.isEmpty()) return;
    QProcess p;
    p.start(exe, args);
    if (p.waitForFinished(20000) && p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0) r.ran << tool;
}

Result associate(const QString &program, const QString &dataDir, bool runTools, const QStringList &themeDirs)
{
    Result r;
    const QString icons = dataDir + "/icons/hicolor";
    QFile svgFile(":/app/constraint-vector.svg"), mimeFile(":/app/constraint-vector-mime.xml");
    svgFile.open(QIODevice::ReadOnly);
    mimeFile.open(QIODevice::ReadOnly);
    const QByteArray svg = svgFile.readAll();
    // the app's icon, and the same as the icon of .cov files
    for (const QString &kind : {QString("apps/constraint-vector"), QString("mimetypes/application-x-constraint-vector")}) {
        if (!write(icons + "/scalable/" + kind + ".svg", svg, r)) return r;
        for (int size : {16, 22, 24, 32, 48, 64, 128, 256, 512})   // (as kSizes)
            if (!write(QString("%1/%2x%2/%3.png").arg(icons).arg(size).arg(kind), png(size), r)) return r;
    }
    // the .cov icon inside every installed theme (GTK 3 would otherwise show the theme's generic icon)
    QSet<QString> themes;
    for (const QString &base : themeDirs)
        for (const QString &theme : QDir(base).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            if (theme == "hicolor" || themes.contains(theme)) continue;
            const auto folders = mimeTypeFolders(base + "/" + theme + "/index.theme");
            if (folders.isEmpty()) continue;   // cursors, or no file-type icons
            themes << theme;
            for (const auto &[folder, size] : folders) {
                const QString path = dataDir + "/icons/" + theme + "/" + folder + "/application-x-constraint-vector.";
                if (!(size == 0 ? write(path + "svg", svg, r) : write(path + "png", png(size), r))) return r;
            }
        }
    if (!write(dataDir + "/mime/packages/constraint-vector.xml", mimeFile.readAll(), r)) return r;
    if (!write(dataDir + "/applications/" + kDesktop, desktopEntry(program), r)) return r;
    if (runTools) {
        run("update-mime-database", {dataDir + "/mime"}, r);
        run("update-desktop-database", {dataDir + "/applications"}, r);
        run("gtk-update-icon-cache", {"-q", "-t", icons}, r);
        run("xdg-mime", {"default", kDesktop, kMime}, r);
        if (!r.ran.contains("xdg-mime")) {   // no xdg-utils: the default in mimeapps.list directly
            const QString list = mimeappsPath({});
            QFile f(list);
            QStringList lines;
            if (f.open(QIODevice::ReadOnly)) lines = QString::fromUtf8(f.readAll()).split('\n');
            f.close();
            lines.removeIf([](const QString &l) { return l.startsWith(QString(kMime) + '='); });
            int at = lines.indexOf("[Default Applications]");
            if (at < 0) { if (!lines.isEmpty() && !lines.last().isEmpty()) lines << ""; lines << "[Default Applications]"; at = lines.size() - 1; }
            lines.insert(at + 1, QString("%1=%2").arg(kMime, kDesktop));
            if (!write(list, lines.join('\n').toUtf8() + (lines.last().isEmpty() ? "" : "\n"), r)) return r;
        }
        run("kbuildsycoca6", {}, r);   // KDE Plasma 6 reads its menu cache
    }
    r.ok = true;
    return r;
}

static const int kSizes[] = {16, 22, 24, 32, 48, 64, 128, 256, 512};

Result remove(const QString &dataDir, bool runTools, const QString &mimeappsList)
{
    Result r;
    const QString icons = dataDir + "/icons/hicolor";
    QStringList files{dataDir + "/applications/" + kDesktop, dataDir + "/mime/packages/constraint-vector.xml"};
    for (const QString &kind : {QString("apps/constraint-vector"), QString("mimetypes/application-x-constraint-vector")}) {
        files << icons + "/scalable/" + kind + ".svg";
        for (int size : kSizes) files << QString("%1/%2x%2/%3.png").arg(icons).arg(size).arg(kind);
    }
    QDirIterator it(dataDir + "/icons", {"application-x-constraint-vector.png", "application-x-constraint-vector.svg"},
                    QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) files << it.next();
    files.removeDuplicates();
    for (const QString &f : files)
        if (QFile::exists(f)) {
            if (!QFile::remove(f)) { r.error = "Could not remove " + f; return r; }
            r.written << f;   // (removed)
            QDir up = QFileInfo(f).dir();   // folders that held only our icon go too
            while (up.absolutePath().startsWith(dataDir + "/icons/") && up.isEmpty() && up.rmdir(up.absolutePath()))
                up.cdUp();
        }
    // .cov's default: only our own line goes (xdg-mime can't unset)
    QFile list(mimeappsPath(mimeappsList));
    if (list.open(QIODevice::ReadOnly)) {
        const QStringList lines = QString::fromUtf8(list.readAll()).split('\n');
        list.close();
        QStringList kept;
        for (const QString &l : lines)
            if (l != QString("%1=%2").arg(kMime, kDesktop) && l != QString("%1=%2;").arg(kMime, kDesktop)) kept << l;
        if (kept != lines) {
            QSaveFile out(list.fileName());
            const QByteArray data = kept.join('\n').toUtf8();
            if (!out.open(QIODevice::WriteOnly) || out.write(data) != data.size() || !out.commit()) { r.error = "Could not write " + list.fileName(); return r; }
            r.written << list.fileName();
        }
    }
    if (runTools) {
        run("update-mime-database", {dataDir + "/mime"}, r);
        run("update-desktop-database", {dataDir + "/applications"}, r);
        run("gtk-update-icon-cache", {"-q", "-t", icons}, r);
        run("kbuildsycoca6", {}, r);
    }
    r.ok = true;
    return r;
}

} // namespace DesktopIntegration
