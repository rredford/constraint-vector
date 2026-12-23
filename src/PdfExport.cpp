// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#include "PdfExport.h"
#include <QPageSize>
#include <QPainter>
#include <QPainterPath>
#include <QPdfWriter>
#include <cmath>

bool exportPdfFile(const Sketch &s, const QString &path, const ExportOptions &o, QString *error)
{
    const QRectF box = exportBounds(s, o);
    const double m = o.margin, W = std::max(box.width() + 2 * m, 1.0), H = std::max(box.height() + 2 * m, 1.0);
    QPdfWriter pdf(path);
    pdf.setCreator("Constraint Vector");
    pdf.setResolution(1200);
    pdf.setPageSize(QPageSize(QSizeF(W, H), QPageSize::Millimeter, "Drawing", QPageSize::ExactMatch));
    pdf.setPageMargins(QMarginsF(0, 0, 0, 0), QPageLayout::Millimeter);
    QPainter p;
    if (!p.begin(&pdf)) { *error = "Cannot write " + path; return false; }
    // Device units -> mm, origin at top-left of the page, then flip Y and move the drawing in.
    const double dpmm = pdf.resolution() / 25.4;
    p.scale(dpmm, dpmm);
    p.translate(m - box.left(), m + box.bottom());
    p.scale(1, -1);
    p.setRenderHint(QPainter::Antialiasing);
    QPen pen(QColor(o.stroke), o.strokeWidth);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    for (const Geo *g : exportedGeometry(s, o)) {
        QPen gp = pen;
        if (g->construction) gp.setDashPattern({2 / o.strokeWidth, 1 / o.strokeWidth});
        p.setPen(gp);
        QPainterPath path;
        if (g->type == Geo::Arc) {
            // In this flipped painter, Qt's angles are measured clockwise; negate to keep sketch CCW.
            QRectF r(g->center.x() - g->r, g->center.y() - g->r, 2 * g->r, 2 * g->r);
            path.arcMoveTo(r, -g->a0 * 180 / M_PI);
            path.arcTo(r, -g->a0 * 180 / M_PI, -(g->a1 - g->a0) * 180 / M_PI);
        } else path = exportPath(*g);
        p.drawPath(path);
    }
    const double pr = exportPointRadius(s, o);   // points: filled dots
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(o.stroke));
    for (const Geo *g : exportedPoints(s, o)) p.drawEllipse(g->p1, pr, pr);
    p.end();
    return true;
}

bool exportAnyFile(const Sketch &s, const QString &path, const ExportOptions &o, QString *error)
{
    if (formatForPath(path) == ExportFormat::Pdf) return exportPdfFile(s, path, o, error);
    return exportCoreFile(s, path, o, error);
}
