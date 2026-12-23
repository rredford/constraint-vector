// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
// Runs the FreeCAD comparison matrix (tests/freecad_compare/gen_cases.py) through Constraint Vector.
// usage: cv-optest cases.json out.json
#include "FcstdImport.h"
#include "SketchTools.h"
#include "Curves.h"
#include "Solver.h"
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <cmath>
#include <cstdio>

static QPointF P(const QJsonValue &v) { QJsonArray a = v.toArray(); return {a[0].toDouble(), a[1].toDouble()}; }
static QJsonArray J(QPointF p) { return {p.x(), p.y()}; }
static Ref R(int fcGeo, int pos) { return Ref{fcGeo < 0 ? fcGeo : fcGeo + 1, pos}; }

int main(int argc, char **argv)
{
    if (argc != 3) { std::fprintf(stderr, "usage: cv-optest cases.json out.json\n"); return 2; }
    QFile f(argv[1]);
    if (!f.open(QIODevice::ReadOnly)) return 1;
    QJsonArray out;
    for (const QJsonValue &cv : QJsonDocument::fromJson(f.readAll()).array()) {
        QJsonObject c = cv.toObject(), r{{"name", c["name"]}};
        Sketch sk;
        for (const QJsonValue &gv : c["geo"].toArray()) {
            QJsonObject g = gv.toObject();
            Geo e;
            QString t = g["t"].toString();
            if (t == "line") { e.type = Geo::Line; e.p1 = P(g["p1"]); e.p2 = P(g["p2"]); }
            else if (t == "circle") { e.type = Geo::Circle; e.center = P(g["c"]); e.r = g["r"].toDouble(); }
            else if (t == "arc") { e.type = Geo::Arc; e.center = P(g["c"]); e.r = g["r"].toDouble(); e.a0 = g["a0"].toDouble(); e.a1 = g["a1"].toDouble(); while (e.a0 < 0) { e.a0 += 2*M_PI; e.a1 += 2*M_PI; } while (e.a0 >= 2*M_PI) { e.a0 -= 2*M_PI; e.a1 -= 2*M_PI; } }
            else if (t == "ellipse" || t == "arcOfEllipse") {
                e.type = t == "ellipse" ? Geo::Ellipse : Geo::ArcOfEllipse;
                e.center = P(g["c"]); e.r = g["a"].toDouble(); e.r2 = g["b"].toDouble(); e.rot = g["rot"].toDouble();
                e.a0 = g["a0"].toDouble(); e.a1 = g["a1"].toDouble();
            } else if (t == "bspline") {
                e.type = Geo::BSpline; e.degree = g["degree"].toInt(3);
                for (const QJsonValue &q : g["poles"].toArray()) e.poles << P(q);
                Curves::normaliseBSpline(e);
            }
            else { e.type = Geo::Point; e.p1 = P(g["p"]); }
            sk.add(e);
        }
        static const QStringList types = {"None", "Coincident", "Horizontal", "Vertical", "Parallel", "Tangent", "Distance", "DistanceX",
                                          "DistanceY", "Angle", "Perpendicular", "Radius", "Equal", "PointOnObject", "Symmetric",
                                          "InternalAlignment", "SnellsLaw", "Block", "Diameter"};
        QJsonArray rejected;
        for (const QJsonValue &kv : c["cons"].toArray()) {
            QJsonObject k = kv.toObject();
            QJsonArray F = k["f"].toArray(), S = k["s"].toArray(), T = k["t"].toArray();
            QString why;
            if (!addFreeCADConstraint(sk, types.indexOf(k["type"].toString()), k["v"].toDouble(), F[0].toInt(), F[1].toInt(),
                                      S[0].toInt(), S[1].toInt(), T[0].toInt(), T[1].toInt(), &why))
                rejected.append(k["type"].toString() + ": " + why);
        }
        r["rejected"] = rejected;
        Solver::solve(sk);
        QJsonObject op = c["op"].toObject();
        const QString kind = op["kind"].toString();
        r["op"] = kind;
        QString err;
        bool ok = true;
        const int g = op["geo"].toInt(), pos = op["pos"].toInt();
        if (kind == "move") {
            if (op.contains("delta") && !op["delta"].isNull()) {
                QPointF to = std::as_const(sk).pointAt(R(g, pos)) + P(op["delta"]);
                ok = Solver::solve(sk, {DragTarget{R(g, pos), to}}).ok;
            } else {   // circle/arc edge: the solver holds the centre weakly, as FreeCAD does
                ok = Solver::solve(sk, {DragTarget{R(g, Edge), P(op["to"])}}).ok;
            }
        } else if (kind == "split") ok = Tools::split(sk, g + 1, P(op["at"]), &err);
        else if (kind == "trim") ok = Tools::trim(sk, g + 1, P(op["at"]), &err);
        else if (kind == "extend") {
            Geo *e = sk.find(g + 1);
            double inc = op["inc"].toDouble();
            if (e && e->type == Geo::Line) {
                QPointF d = e->p2 - e->p1; d /= std::hypot(d.x(), d.y());
                if (pos == End) e->p2 += d * inc; else e->p1 -= d * inc;
            } else if (e && e->type == Geo::Arc) { if (pos == End) e->a1 += inc; else e->a0 -= inc; }
        } else if (kind == "symmetric") {
            QVector<int> ids;
            for (const QJsonValue &v : op["list"].toArray()) ids << v.toInt() + 1;
            ok = !Tools::mirror(sk, ids, R(g, pos), &err, false).isEmpty();   // Python addSymmetric: free copies
        } else if (kind == "fillet") ok = Tools::fillet(sk, R(g, pos), op["r"].toDouble(), &err) != 0;
        else if (kind == "viaPoint") ok = Tools::constrainViaNewPoint(sk, g + 1, op["geo2"].toInt() + 1, op["perpendicular"].toBool()) != 0 && Solver::solve(sk).ok;
        else if (kind == "drag") ok = Solver::solve(sk, Tools::edgeDragTargets(sk, g + 1, P(op["at"]), P(op["delta"]))).ok;
        else if (kind == "pole") {
            const Ref pr{g + 1, kPoleBase + op["pole"].toInt()};
            if (op["action"].toString() == "distanceX") {
                Constraint k; k.type = Constraint::DistanceX; k.refs = {pr}; k.value = op["value"].toDouble();
                sk.addConstraint(k);
            } else ok = Solver::solve(sk, {DragTarget{pr, std::as_const(sk).pointAt(pr) + P(op["delta"])}}).ok;
        }
        else if (kind == "chamfer") ok = Tools::chamfer(sk, R(g, pos), op["r"].toDouble(), &err) != 0;
        else if (kind == "offset") {
            QVector<int> ids;
            QRectF box;
            for (const Geo &x : sk.geometry) { ids << x.id; box = box.isNull() ? Curves::bounds(x) : box.united(Curves::bounds(x)); }
            const QPointF probe = op["outward"].toBool() ? box.center() + QPointF(box.width() + box.height() + 10, 0.123) : box.center();
            const double side = Tools::offsetSide(sk, ids, probe);
            ok = !Tools::offset(sk, ids, (side >= 0 ? 1 : -1) * op["d"].toDouble(), false, &err, op["join"].toInt() == 2).isEmpty();
        }
        if (!ok) r["opFailed"] = err.isEmpty() ? QString("refused") : err;
        SolveResult res = Solver::solve(sk);
        r["solve"] = res.ok ? 0 : 1;
        QJsonArray geo;
        for (const Geo &e : sk.geometry) {
            switch (e.type) {
            case Geo::Line: geo.append(QJsonObject{{"t", "line"}, {"p1", J(e.p1)}, {"p2", J(e.p2)}}); break;
            case Geo::Circle: geo.append(QJsonObject{{"t", "circle"}, {"c", J(e.center)}, {"r", e.r}}); break;
            case Geo::Arc: geo.append(QJsonObject{{"t", "arc"}, {"c", J(e.center)}, {"r", e.r}, {"s", J(e.arcStart())}, {"e", J(e.arcEnd())}}); break;
            case Geo::Point: geo.append(QJsonObject{{"t", "point"}, {"p", J(e.p1)}}); break;
            case Geo::Ellipse: geo.append(QJsonObject{{"t", "ellipse"}, {"c", J(e.center)}, {"a", e.r}, {"b", e.r2}, {"rot", e.rot}}); break;
            case Geo::ArcOfEllipse: geo.append(QJsonObject{{"t", "arcOfEllipse"}, {"c", J(e.center)}, {"a", e.r}, {"b", e.r2}, {"rot", e.rot},
                                                           {"s", J(e.point(Start))}, {"e", J(e.point(End))}}); break;
            case Geo::BSpline: { QJsonArray ps; for (QPointF q : e.poles) ps.append(J(q)); geo.append(QJsonObject{{"t", "bspline"}, {"poles", ps}}); break; }
            case Geo::Text: case Geo::ArcOfHyperbola: case Geo::ArcOfParabola: break;   // not in the comparison cases
            }
        }
        r["geo"] = geo;
        QJsonArray cons;
        QJsonArray refs;   // FreeCAD numbering: [type, geo, pos, geo, pos, ...]
        for (const Constraint &k : sk.constraints) {
            cons.append(Constraint::typeName(k.type));
            QJsonArray one{Constraint::typeName(k.type)};
            for (const Ref &x : k.refs) { one.append(x.geo > 0 ? x.geo - 1 : x.geo); one.append(x.pos); }
            refs.append(one);
        }
        r["cons"] = cons;
        r["refs"] = refs;
        r["redundant"] = int(res.redundant.size());
        r["conflicting"] = int(res.conflicting.size());
        r["dof"] = res.dof;
        out.append(r);
    }
    QFile o(argv[2]);
    if (!o.open(QIODevice::WriteOnly)) return 1;
    o.write(QJsonDocument(out).toJson());
    return 0;
}
