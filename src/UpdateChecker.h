// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#pragma once
#include "Update.h"
#include <QObject>

class QNetworkAccessManager;
class QWidget;

// Help > Check for updates: asks GitHub for the latest release. Run as an AppImage, a newer one can
// be downloaded and put in place of the running file, then started; otherwise its page is offered.
// Never updates without asking. QSettings: updates/checkOnStart (default on), updates/lastCheck.
// Test aid: CV_UPDATE_CHOICE=install|page|later answers the offer, CV_UPDATE_RESTART=no the restart.
class UpdateChecker : public QObject {
    Q_OBJECT
public:
    explicit UpdateChecker(QWidget *window);
    void check(bool quiet);          // quiet (on start): says nothing unless there is a newer version
    void checkOnStartIfDue();        // at most once a day, if switched on
    static bool checkOnStart();
    static void setCheckOnStart(bool on);
    static QString runningAppImage();   // $APPIMAGE when run as an AppImage, else ""

private:
    void offer(const Update::Release &r);
    void install(const Update::Release &r);
    QWidget *m_window;
    QNetworkAccessManager *m_net;
    bool m_busy = false;
};
