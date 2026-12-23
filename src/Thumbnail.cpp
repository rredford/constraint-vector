// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#include "Thumbnail.h"
#include "Curves.h"
#include "Export.h"
#include <QPainter>
#include <QPen>

QImage renderThumbnail(const Sketch &s, QSize size, const ThumbnailStyle &st, qreal dpr)
{
    QImage img(size * dpr, QImage::Format_ARGB32_Premultiplied);
    img.setDevicePixelRatio(dpr);
    img.fill(st.background);
    // Bounds of what is drawn. Internal helpers (ellipse axes, foci) are left out: they only clutter
    // a small picture, and an ellipse's helpers stay inside the ellipse anyway.
    QRectF box;
    QVector<const Geo *> geos;
    for (const Geo &g : s.geometry) {
        if (g.construction && !st.showConstruction) continue;
        if (g.type == Geo::Point && !st.showPoints) continue;
        geos << &g;
        const QRectF b = g.type == Geo::Text ? exportPath(g).boundingRect() : Curves::bounds(g);
        box = box.isNull() ? b : box.united(b.isNull() ? QRectF(b.topLeft(), QSizeF(1e-9, 1e-9)) : b);
    }
    if (geos.isEmpty()) return img;
    if (box.width() < 1e-9 && box.height() < 1e-9) box.adjust(-1, -1, 1, 1);
    const double m = st.margin * std::min(size.width(), size.height());
    const double k = std::min((size.width() - 2 * m) / std::max(box.width(), 1e-9),
                              (size.height() - 2 * m) / std::max(box.height(), 1e-9));
    QTransform t;   // sketch (Y up) -> image (Y down), centred
    t.translate(size.width() / 2.0, size.height() / 2.0);
    t.scale(k, -k);
    t.translate(-box.center().x(), -box.center().y());

    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    if (st.showOrigin) {   // the sketch's own origin, as FreeCAD's H/V axes
        const QPointF o = t.map(QPointF(0, 0));
        if (QRectF(QPointF(0, 0), size).contains(o)) {
            QPen ax(QColor(0xc0, 0x40, 0x40, 110), 1);
            p.setPen(ax);
            p.drawLine(QPointF(0, o.y()), QPointF(size.width(), o.y()));
            ax.setColor(QColor(0x40, 0x90, 0x40, 110));
            p.setPen(ax);
            p.drawLine(QPointF(o.x(), 0), QPointF(o.x(), size.height()));
        }
    }
    const qreal w = std::clamp(std::min(size.width(), size.height()) / 160.0, 1.0, 1.6);
    // construction first, so real geometry draws on top
    for (int pass = 0; pass < 2; ++pass) {
        for (const Geo *g : geos) {
            if (g->construction != (pass == 0)) continue;
            QColor c = g->construction ? st.construction : (st.constrained ? st.fullyConstrained : st.normal);
            if (g->type == Geo::Point) {
                p.setPen(Qt::NoPen);
                p.setBrush(c);
                p.drawEllipse(t.map(g->p1), w * 1.2, w * 1.2);
                continue;
            }
            QPen pen(c, g->construction ? w * 0.8 : w);
            if (g->construction) pen.setDashPattern({4, 3});
            pen.setCosmetic(true);
            p.setPen(pen);
            p.setBrush(Qt::NoBrush);
            if (g->type == Geo::Text) { p.setBrush(c); p.setPen(Qt::NoPen); }
            p.drawPath(t.map(exportPath(*g)));
        }
    }
    return img;
}
