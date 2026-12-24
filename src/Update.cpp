// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#include "Update.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStringList>

namespace Update {

QString latestReleaseUrl()
{
    const QString o = qEnvironmentVariable("CV_UPDATE_URL");
    return o.isEmpty() ? QStringLiteral("https://api.github.com/repos/rredford/constraint-vector/releases/latest") : o;
}

bool isAppImageAsset(const QString &name)
{
    return name.endsWith(".AppImage") && name.contains("x86_64");
}

bool parseRelease(const QByteArray &json, Release *out, QString *error)
{
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &pe);
    if (!doc.isObject()) { *error = "GitHub's answer is not a release (" + pe.errorString() + ")."; return false; }
    const QJsonObject o = doc.object();
    QString tag = o.value("tag_name").toString();
    if (tag.isEmpty()) { *error = o.value("message").toString("No release found."); return false; }
    Release r;
    r.version = tag.startsWith('v') || tag.startsWith('V') ? tag.mid(1) : tag;
    r.pageUrl = o.value("html_url").toString();
    r.notes = o.value("body").toString();
    for (const QJsonValue &a : o.value("assets").toArray()) {
        const QJsonObject ao = a.toObject();
        if (!isAppImageAsset(ao.value("name").toString())) continue;
        r.appImageUrl = ao.value("browser_download_url").toString();
        r.appImageSize = qint64(ao.value("size").toDouble());
        break;
    }
    *out = r;
    return true;
}

int compareVersions(const QString &a, const QString &b)
{
    auto split = [](QString v, QString *suffix) {
        if (v.startsWith('v') || v.startsWith('V')) v = v.mid(1);
        const int dash = v.indexOf(QRegularExpression("[-+]"));
        *suffix = dash >= 0 ? v.mid(dash + 1) : QString();
        if (dash >= 0) v = v.left(dash);
        QList<int> n;
        for (const QString &p : v.split('.')) n << p.toInt();
        while (n.size() < 3) n << 0;
        return n;
    };
    QString sa, sb;
    const QList<int> na = split(a, &sa), nb = split(b, &sb);
    for (int i = 0; i < std::max(na.size(), nb.size()); ++i) {
        const int x = na.value(i), y = nb.value(i);
        if (x != y) return x < y ? -1 : 1;
    }
    if (sa.isEmpty() != sb.isEmpty()) return sa.isEmpty() ? 1 : -1;   // 1.0 is newer than 1.0-rc1
    return QString::compare(sa, sb);
}

bool dueForCheck(const QDateTime &last, const QDateTime &now)
{
    return !last.isValid() || last.secsTo(now) >= 20 * 3600 || last > now;
}

bool looksLikeAppImage(const QByteArray &head)
{
    return head.size() >= 11 && head.startsWith("\x7f" "ELF") && head.mid(8, 3) == QByteArray("AI\x02", 3);
}
}
