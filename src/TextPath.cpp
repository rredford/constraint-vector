// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#include "TextPath.h"
#include <QFont>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QHash>
#include <QLineF>
#include <QTransform>
#include <cmath>

namespace TextPath {

bool available() { return qobject_cast<QGuiApplication *>(QCoreApplication::instance()) != nullptr; }

// Unscaled outline (font at 100 units, Qt coordinates: Y down, baseline of the first line at 0),
// and the cap height used to scale it. Cached: drawing asks for it on every repaint.
struct Raw { QPainterPath path; double capHeight = 70; double lineSpacing = 120; };

static const Raw &raw(const Geo &g)
{
    static QHash<QString, Raw> cache;
    const QString key = g.font + '\x1f' + g.text + '\x1f' + QString::number(int(g.bold) * 2 + int(g.italic));
    auto it = cache.find(key);
    if (it != cache.end()) return *it;
    Raw r;
    if (available()) {
        QFont f(g.font.isEmpty() ? QString("Sans Serif") : g.font);
        f.setPointSizeF(100);
        f.setBold(g.bold);
        f.setItalic(g.italic);
        f.setKerning(true);
        // the font's own outlines, as FreeCAD reads them: no hinting (which differs between Qt
        // versions and font settings, and moved letters by up to 0.04 mm on another machine)
        f.setHintingPreference(QFont::PreferNoHinting);
        f.setStyleStrategy(QFont::StyleStrategy(QFont::PreferOutline | QFont::NoSubpixelAntialias));
        QFontMetricsF fm(f);
        r.capHeight = fm.capHeight() > 0 ? fm.capHeight() : fm.ascent() * 0.7;
        r.lineSpacing = fm.lineSpacing();
        const QStringList lines = g.text.split('\n');
        for (int i = 0; i < lines.size(); ++i) r.path.addText(0, i * r.lineSpacing, f, lines[i]);
    }
    if (!available()) { static Raw empty; empty = r; return empty; }   // don't remember "no fonts"
    if (cache.size() > 500) cache.clear();
    return *cache.insert(key, r);
}

static QTransform place(const Geo &g, const Raw &r)
{
    const double s = g.r > 0 ? g.r / r.capHeight : 1;
    QTransform t;
    t.translate(g.p1.x(), g.p1.y());
    t.rotateRadians(g.rot);
    t.scale(s, -s);   // Qt text is Y down; the sketch is Y up
    return t;
}

void placeOnHandle(Geo &g, const Geo &handle)
{
    const Raw &r = raw(g);
    const QRectF b = r.path.boundingRect();   // Qt units, Y down
    const QPointF d = handle.p2 - handle.p1;
    const double len = std::hypot(d.x(), d.y());
    if (b.isEmpty() || len < 1e-9) return;
    const double s = g.textHeightMode ? len / b.height() : len / b.width();
    g.rot = std::atan2(d.y(), d.x()) - (g.textHeightMode ? M_PI / 2 : 0);
    g.r = s * r.capHeight;
    // the box's bottom-left corner (sketch axes, before turning) goes on the handle's start
    const QPointF corner(s * b.left(), -s * b.bottom());
    const double c = std::cos(g.rot), sn = std::sin(g.rot);
    g.p1 = handle.p1 - QPointF(c * corner.x() - sn * corner.y(), sn * corner.x() + c * corner.y());
}

QLineF handleFor(const Geo &g, bool heightMode)
{
    const Raw &r = raw(g);
    const QRectF b = r.path.boundingRect();
    const double s = g.r > 0 ? g.r / r.capHeight : 1;
    const double c = std::cos(g.rot), sn = std::sin(g.rot);
    auto map = [&](QPointF q) { return g.p1 + QPointF(c * q.x() - sn * q.y(), sn * q.x() + c * q.y()); };
    const QPointF corner(s * b.left(), -s * b.bottom());
    const QPointF tip = heightMode ? corner + QPointF(0, s * b.height()) : corner + QPointF(s * b.width(), 0);
    return QLineF(map(corner), map(tip));
}

QPainterPath outline(const Geo &g)
{
    const Raw &r = raw(g);
    return place(g, r).map(r.path);
}

QPolygonF frame(const Geo &g)
{
    const Raw &r = raw(g);
    QRectF b = r.path.boundingRect();
    if (b.isEmpty()) b = QRectF(0, -r.capHeight, r.capHeight * 0.6 * std::max<qsizetype>(1, g.text.size()), r.capHeight);
    b = b.united(QRectF(0, -r.capHeight, 1e-6, r.capHeight));   // always include the anchor
    return place(g, r).map(QPolygonF(b));
}

double distance(const Geo &g, QPointF p)
{
    const QPolygonF f = frame(g);
    if (f.containsPoint(p, Qt::OddEvenFill)) return 0;
    double d = 1e30;
    for (int i = 0; i < f.size(); ++i) {
        QPointF a = f[i], b = f[(i + 1) % f.size()], ab = b - a;
        double l2 = QPointF::dotProduct(ab, ab);
        double t = l2 > 0 ? std::clamp(QPointF::dotProduct(p - a, ab) / l2, 0.0, 1.0) : 0;
        d = std::min(d, QLineF(p, a + t * ab).length());
    }
    return d;
}

} // namespace TextPath
