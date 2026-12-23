// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#include "Icons.h"
#include <QHash>
#include <QPainter>
#include <QSvgRenderer>

namespace Icons {

QIcon get(const QString &name)
{
    static QHash<QString, QIcon> cache;   // the constraint list asks for hundreds of these
    auto it = cache.find(name);
    if (it == cache.end()) it = cache.insert(name, QIcon(":/icons/" + name + ".svg"));
    return *it;
}

QPixmap pixmap(const QString &name, int px, const QColor &tint)
{
    static QHash<QString, QPixmap> cache;
    QString key = QString("%1/%2/%3").arg(name).arg(px).arg(tint.isValid() ? tint.name() : "");
    auto it = cache.find(key);
    if (it != cache.end()) return *it;

    QPixmap pm(px, px);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    QSvgRenderer(":/icons/" + name + ".svg").render(&p, QRectF(0, 0, px, px));
    if (tint.isValid()) {   // keep the shape, replace the colours
        p.setCompositionMode(QPainter::CompositionMode_SourceAtop);
        QColor t = tint;
        t.setAlpha(170);
        p.fillRect(pm.rect(), t);
    }
    p.end();
    cache.insert(key, pm);
    return pm;
}

QString forConstraint(const Constraint &c)
{
    QString n;
    switch (c.type) {
    case Constraint::Coincident: n = "PointOnPoint"; break;
    case Constraint::PointOnObject: n = "PointOnObject"; break;
    case Constraint::Horizontal: n = "Horizontal"; break;
    case Constraint::Vertical: n = "Vertical"; break;
    case Constraint::Parallel: n = "Parallel"; break;
    case Constraint::Perpendicular: n = "Perpendicular"; break;
    case Constraint::Tangent: n = "Tangent"; break;
    case Constraint::Equal: n = "EqualLength"; break;
    case Constraint::Symmetric: n = "Symmetric"; break;
    case Constraint::Lock: n = "Lock"; break;
    case Constraint::Block: n = "Block"; break;
    case Constraint::RigidGroup: n = "Group"; break;
    case Constraint::InternalAlignment: n = "InternalAlignment"; break;
    case Constraint::Distance: n = "Length"; break;
    case Constraint::DistanceX: n = "HorizontalDistance"; break;
    case Constraint::DistanceY: n = "VerticalDistance"; break;
    case Constraint::Radius: n = "Radius"; break;
    case Constraint::Diameter: n = "Diameter"; break;
    case Constraint::Angle: n = "InternalAngle"; break;
    }
    if (c.isDimensional() && !c.driving) n += "_Driven";
    return "Constraint_" + n;
}

} // namespace Icons
