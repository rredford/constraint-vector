// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#include "UpdateChecker.h"
#include <QApplication>
#include <QDesktopServices>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkProxyFactory>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QProgressDialog>
#include <QPushButton>
#include <QSettings>
#include <QTimer>
#include <QUrl>

static QSettings settings() { return QSettings("ConstraintVector", "ConstraintVector"); }

UpdateChecker::UpdateChecker(QWidget *window)
    : QObject(window), m_window(window), m_net(new QNetworkAccessManager(this))
{
    QNetworkProxyFactory::setUseSystemConfiguration(true);   // http(s)_proxy and the desktop's proxy
}

bool UpdateChecker::checkOnStart() { return settings().value("updates/checkOnStart", true).toBool(); }
void UpdateChecker::setCheckOnStart(bool on) { QSettings st = settings(); st.setValue("updates/checkOnStart", on); }

QString UpdateChecker::runningAppImage()
{
    const QString p = qEnvironmentVariable("APPIMAGE");
    return !p.isEmpty() && QFileInfo(p).isFile() ? p : QString();
}

void UpdateChecker::checkOnStartIfDue()
{
    if (!checkOnStart()) return;
    if (!Update::dueForCheck(settings().value("updates/lastCheck").toDateTime(), QDateTime::currentDateTimeUtc())) return;
    check(true);
}

static QNetworkRequest request(const QUrl &url)
{
    QNetworkRequest rq(url);
    rq.setRawHeader("User-Agent", "ConstraintVector/" CV_VERSION);
    rq.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    return rq;
}

void UpdateChecker::check(bool quiet)
{
    if (m_busy) return;
    m_busy = true;
    QNetworkRequest rq = request(QUrl(Update::latestReleaseUrl()));
    rq.setRawHeader("Accept", "application/vnd.github+json");
    rq.setTransferTimeout(15000);
    QNetworkReply *reply = m_net->get(rq);
    connect(reply, &QNetworkReply::finished, this, [this, reply, quiet] {
        reply->deleteLater();
        m_busy = false;
        const QByteArray body = reply->readAll();
        const int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        Update::Release r;
        QString err;
        if (reply->error() != QNetworkReply::NoError && http != 404) err = reply->errorString();
        else if (http == 404) err = "No release has been published yet.";
        else Update::parseRelease(body, &r, &err);
        if (!err.isEmpty()) {
            if (!quiet) QMessageBox::warning(m_window, "Check for updates", "Could not check for updates:\n" + err);
            return;
        }
        { QSettings st = settings(); st.setValue("updates/lastCheck", QDateTime::currentDateTimeUtc()); }
        if (Update::compareVersions(r.version, CV_VERSION) > 0) offer(r);
        else if (!quiet) QMessageBox::information(m_window, "Check for updates", QString("Constraint Vector %1 is the latest version.").arg(CV_VERSION));
    });
}

void UpdateChecker::offer(const Update::Release &r)
{
    const QString appImage = runningAppImage();
    const bool canInstall = !appImage.isEmpty() && !r.appImageUrl.isEmpty() && QFileInfo(QFileInfo(appImage).absolutePath()).isWritable();
    QMessageBox box(m_window);
    box.setWindowTitle("Update available");
    box.setIcon(QMessageBox::Information);
    box.setText(QString("Constraint Vector %1 is available (you have %2).").arg(r.version, CV_VERSION));
    QString info = canInstall ? "It can be downloaded and put in place of this AppImage; nothing changes until you say so."
                              : appImage.isEmpty() ? "Get it from its release page (or with git pull and ./build.sh)."
                                                   : "Get it from its release page.";
    box.setInformativeText(info);
    if (!r.notes.trimmed().isEmpty()) box.setDetailedText(r.notes.left(4000));
    QPushButton *install = canInstall ? box.addButton("Download and install", QMessageBox::AcceptRole) : nullptr;
    QPushButton *page = box.addButton("Release page", QMessageBox::ActionRole);
    QPushButton *later = box.addButton("Later", QMessageBox::RejectRole);
    box.setDefaultButton(install ? install : page);
    const QString choice = qEnvironmentVariable("CV_UPDATE_CHOICE");
    QAbstractButton *clicked = nullptr;
    if (choice == "install" && install) clicked = install;
    else if (choice == "page") clicked = page;
    else if (choice == "later") clicked = later;
    else { box.exec(); clicked = box.clickedButton(); }
    if (clicked == install && install) this->install(r);
    else if (clicked == page && !r.pageUrl.isEmpty()) QDesktopServices::openUrl(QUrl(r.pageUrl));
}

void UpdateChecker::install(const Update::Release &r)
{
    const QString target = runningAppImage();
    const QString part = target + ".part";
    auto *file = new QFile(part, this);
    if (!file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(m_window, "Update", "Could not write next to the AppImage:\n" + part);
        delete file;
        return;
    }
    auto *progress = new QProgressDialog("Downloading Constraint Vector " + r.version + "…", "Cancel", 0, 100, m_window);
    progress->setWindowModality(Qt::WindowModal);
    progress->setMinimumDuration(300);
    QNetworkReply *reply = m_net->get(request(QUrl(r.appImageUrl)));
    connect(reply, &QNetworkReply::readyRead, this, [reply, file] { file->write(reply->readAll()); });
    connect(reply, &QNetworkReply::downloadProgress, progress, [progress, r](qint64 got, qint64 total) {
        if (total <= 0) total = r.appImageSize;
        if (total > 0) progress->setValue(int(100 * got / total));
    });
    connect(progress, &QProgressDialog::canceled, reply, &QNetworkReply::abort);
    connect(reply, &QNetworkReply::finished, this, [this, reply, file, progress, part, target, r] {
        reply->deleteLater();
        progress->deleteLater();
        file->write(reply->readAll());
        file->close();
        file->deleteLater();
        auto fail = [&](const QString &why) { QFile::remove(part); if (!why.isEmpty()) QMessageBox::warning(m_window, "Update", why); };
        if (reply->error() == QNetworkReply::OperationCanceledError) { fail(QString()); return; }
        if (reply->error() != QNetworkReply::NoError) { fail("The download failed:\n" + reply->errorString()); return; }
        QFile check(part);
        QByteArray head;
        if (check.open(QIODevice::ReadOnly)) { head = check.read(16); check.close(); }
        if (!Update::looksLikeAppImage(head) || (r.appImageSize > 0 && QFileInfo(part).size() != r.appImageSize)) {
            fail("The downloaded file is not a complete AppImage; nothing was changed.");
            return;
        }
        QFile::setPermissions(part, QFile::permissions(target) | QFileDevice::ExeOwner | QFileDevice::ExeGroup | QFileDevice::ExeOther);
        // Linux keeps the running file's data until it exits, so it can be replaced while in use
        QFile::remove(target + ".old");
        if (!QFile::rename(target, target + ".old") || !QFile::rename(part, target)) {
            QFile::rename(target + ".old", target);
            fail("Could not put the new AppImage in place of " + target + ".");
            return;
        }
        QFile::remove(target + ".old");
        QMessageBox ask(m_window);
        ask.setWindowTitle("Update installed");
        ask.setText(QString("Constraint Vector %1 is installed. Restart now to use it?").arg(r.version));
        QPushButton *now = ask.addButton("Restart now", QMessageBox::AcceptRole);
        ask.addButton("Later", QMessageBox::RejectRole);
        const bool restart = qEnvironmentVariable("CV_UPDATE_RESTART") == "no" ? false : (ask.exec(), ask.clickedButton() == now);
        if (!restart) return;
        const QStringList args = QCoreApplication::arguments().mid(1);
        if (!m_window->close()) return;   // closing asks to save unsaved work; cancelled: stay
        QProcess::startDetached(target, args);
        QTimer::singleShot(0, qApp, &QCoreApplication::quit);
    });
}
