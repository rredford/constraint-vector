// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#include "MainWindow.h"
#include "Recovery.h"
#include "Theme.h"
#include <cstdio>
#include <QApplication>
#include <QFile>
#include <QIcon>
#include <QSslSocket>
#include <QTimer>
#include <cstdlib>
#include <cstring>

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("Constraint Vector %s\n", CV_VERSION); return 0; }
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--check-tls")) {   // can the update check talk to GitHub? (secure connections)
            QCoreApplication core(argc, argv);
            const bool ok = QSslSocket::supportsSsl();
            std::printf("TLS %s\nbackend: %s (available: %s)\nlibrary: %s\n", ok ? "works" : "does NOT work",
                        qPrintable(QSslSocket::activeBackend()), qPrintable(QSslSocket::availableBackends().join(", ")),
                        qPrintable(QSslSocket::sslLibraryVersionString()));
            QFile maps("/proc/self/maps");   // which OpenSSL files were loaded
            if (maps.open(QIODevice::ReadOnly)) {
                QStringList libs;
                for (const QByteArray &line : maps.readAll().split('\n')) {
                    const QString path = QString::fromLocal8Bit(line.mid(line.indexOf('/')));
                    if ((path.contains("/libssl.so") || path.contains("/libcrypto.so")) && !libs.contains(path)) libs << path;
                }
                for (const QString &l : libs) std::printf("loaded: %s\n", qPrintable(l));
            }
            return ok ? 0 : 1;
        }
    QApplication app(argc, argv);
    Recovery::installCrashHandler();   // m34: a crash writes where it happened to crash.log
    QApplication::setApplicationName("Constraint Vector");
    QApplication::setApplicationVersion(CV_VERSION);
    QApplication::setDesktopFileName("constraint-vector");   // Wayland: the window takes the menu entry's icon
    {   // the app icon, drawn simpler for small sizes
        QIcon icon;
        for (int sz : {16, 22, 24}) icon.addFile(":/app/constraint-vector-16.svg", QSize(sz, sz));
        icon.addFile(":/app/constraint-vector-32.svg", QSize(32, 32));
        for (int sz : {48, 64, 128, 256}) icon.addFile(":/app/constraint-vector.svg", QSize(sz, sz));
        QApplication::setWindowIcon(icon);
    }
    Theme::rememberSystem();
    if (const int t = Theme::saved()) Theme::apply(t);

    MainWindow w;
    w.show();
    if (argc > 1) {
        const QString path = QString::fromLocal8Bit(argv[1]);
        if (path.endsWith(".fcstd", Qt::CaseInsensitive))   // a FreeCAD file: pick its sketches
            QTimer::singleShot(0, &w, [&w, path] { w.importFreeCAD(path); });
        else w.openFile(path);
    }
    // m40: a newer release on GitHub? (once a day; Help menu switches it off; not in screenshots / tests
    // unless CV_UPDATE_URL is set)
    if (qEnvironmentVariable("CV_SCREENSHOT").isEmpty() || qEnvironmentVariableIsSet("CV_UPDATE_URL"))
        QTimer::singleShot(1500, &w, [&w] { w.checkForUpdatesOnStart(); });
    if (qEnvironmentVariable("CV_SCREENSHOT").isEmpty() || qEnvironmentVariableIsSet("CV_SCREENSHOT_RECOVERY"))
        QTimer::singleShot(0, &w, [&w] { w.offerRecovery(); });   // m34: after a crash, offer the unsaved work
    if (qEnvironmentVariable("CV_SCREENSHOT").isEmpty() || qEnvironmentVariableIsSet("CV_SCREENSHOT_DESKTOP"))
        QTimer::singleShot(800, &w, [&w] { w.desktopIntegrationOnStart(); });   // m41: an AppImage offers it once

    // Testing aid: CV_SCREENSHOT=out.png saves a capture of the window (or of an open dialog) and exits.
    QString shot = qEnvironmentVariable("CV_SCREENSHOT");
    if (!shot.isEmpty())
        QTimer::singleShot(qEnvironmentVariableIntValue("CV_SCREENSHOT_DELAY") > 0 ? qEnvironmentVariableIntValue("CV_SCREENSHOT_DELAY") : 400,
                           &w, [&w, shot] {
            QWidget *modal = QApplication::activeModalWidget();
            (modal ? modal : static_cast<QWidget *>(&w))->grab().save(shot);
            QApplication::exit(0);
            if (modal) ::exit(0);   // a nested dialog loop would keep running
        });
    return app.exec();
}
