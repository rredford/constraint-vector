// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#include "MainWindow.h"
#include "Recovery.h"
#include "Theme.h"
#include <cstdio>
#include <QApplication>
#include <QTimer>
#include <cstdlib>
#include <cstring>

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--version")) { std::printf("Constraint Vector %s\n", CV_VERSION); return 0; }
    QApplication app(argc, argv);
    Recovery::installCrashHandler();   // m34: a crash writes where it happened to crash.log
    QApplication::setApplicationName("Constraint Vector");
    QApplication::setApplicationVersion(CV_VERSION);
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
    if (qEnvironmentVariable("CV_SCREENSHOT").isEmpty() || qEnvironmentVariableIsSet("CV_SCREENSHOT_RECOVERY"))
        QTimer::singleShot(0, &w, [&w] { w.offerRecovery(); });   // m34: after a crash, offer the unsaved work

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
