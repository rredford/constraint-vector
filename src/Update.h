// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#pragma once
#include <QByteArray>
#include <QDateTime>
#include <QString>

// Checking GitHub for a newer release (Help > Check for updates). The network part is in the app
// (UpdateChecker); this is what can be tested without one.
namespace Update {
// GitHub's "latest release" of the project (override with CV_UPDATE_URL, for tests).
QString latestReleaseUrl();
// The AppImage asset a release carries, e.g. Constraint_Vector-x86_64.AppImage.
bool isAppImageAsset(const QString &name);

struct Release {
    QString version;      // "0.40.0" (the tag without its "v")
    QString pageUrl;      // the release's page on GitHub
    QString notes;        // its description (Markdown)
    QString appImageUrl;  // the AppImage to download ("" if the release has none)
    qint64 appImageSize = 0;
};
// GitHub's JSON for one release. False (and *error) if it isn't one.
bool parseRelease(const QByteArray &json, Release *out, QString *error);
// < 0: a is older than b, 0 the same, > 0 newer. "v0.40.0", "0.40", "0.40.1-rc1" (a suffix is older).
int compareVersions(const QString &a, const QString &b);
// The automatic check runs at most once a day.
bool dueForCheck(const QDateTime &last, const QDateTime &now);
// Is this file an AppImage (type 2: ELF with "AI\x02" at byte 8)?
bool looksLikeAppImage(const QByteArray &head);
}
