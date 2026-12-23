// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
// FreeCAD files whose sketches use spreadsheets, variable sets and other objects' values, and
// constraints that are hidden (virtual space) or switched off. tests/params.FCStd was made by
// FreeCAD 1.1.2 (tests/freecad_files/make_params.py); tests/params_ref.json holds FreeCAD's own
// geometry before and after changing the spreadsheet and the variable set.
#include "Expression.h"
#include "FcstdImport.h"
#include "FcstdExport.h"
#include "TextPath.h"
#include "Curves.h"
#include <QTemporaryDir>
#include "Solver.h"
#include <QFile>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineF>
#include <algorithm>
#include <cmath>
#include <cstdio>

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { ++failures; std::printf("FAIL %s:%d: %s  ", __FILE__, __LINE__, #cond); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static const Parameter *param(const Sketch &s, const QString &n)
{
    for (const Parameter &p : s.parameters) if (p.name == n) return &p;
    return nullptr;
}

// FreeCAD's geometry list (lines, circles, in order) against ours
static double compareGeo(const Sketch &s, const QJsonArray &ref)
{
    double worst = 0;
    QVector<const Geo *> ours;
    for (const Geo &g : s.geometry) if (g.type == Geo::Line || g.type == Geo::Circle) ours << &g;
    if (ours.size() != ref.size()) return 1e9;
    for (int i = 0; i < ref.size(); ++i) {
        const QJsonObject o = ref[i].toObject();
        const Geo &g = *ours[i];
        auto P = [](const QJsonValue &v) { return QPointF(v.toArray()[0].toDouble(), v.toArray()[1].toDouble()); };
        if (o["t"].toString() == "line") worst = std::max({worst, QLineF(g.p1, P(o["p1"])).length(), QLineF(g.p2, P(o["p2"])).length()});
        else worst = std::max({worst, QLineF(g.center, P(o["c"])).length(), std::abs(g.r - o["r"].toDouble())});
    }
    return worst;
}

int main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);

    // ---- formulas: FreeCAD spreadsheet syntax ----
    auto ev = [](const QString &t) { double v = NAN; QString e; Expr::evaluate(t, [](const QString &, double *, QString *) { return false; }, &v, &e); return v; };
    CHECK(ev("60 > 50 ? 6 : 4") == 6 && ev("40 > 50 ? 6 : 4") == 4, "ternary");
    CHECK(ev("1 == 1") == 1 && ev("2 != 2") == 0 && ev("3 <= 2") == 0 && ev("3 >= 3") == 1, "comparisons");
    CHECK(ev("mod(25; 7)") == 4 && ev("sum(1, 2; 3)") == 6 && ev("average(2, 4)") == 3 && ev("count(1, 1, 1)") == 3, "mod, sum, average, count");
    CHECK(std::abs(ev("cath(5, 3)") - 4) < 1e-12 && ev("trunc(-2.7)") == -2, "cath, trunc");
    CHECK(std::abs(ev("2 thou") - 0.0508) < 1e-12 && std::abs(ev("1 yd") - 914.4) < 1e-9, "units");
    CHECK(ev("0 ? 1/0 : 5") == 5, "the branch not taken can't fail");

    // ---- import ----
    QVector<FcSketch> v;
    QString err;
    CHECK(readFcstd(QString(CV_TEST_DIR) + "/params.FCStd", &v, &err), "read: %s", qPrintable(err));
    if (v.isEmpty()) { std::printf("cannot continue\n"); return 1; }
    Sketch s;
    QStringList log;
    for (const FcSketch &f : v) { log += f.log; mergeImported(s, f, &log); }
    for (const QString &l : log) std::printf("  note: %s\n", qPrintable(l));

    // cells become parameters named as FreeCAD refers to them; cells keep their formulas
    const Parameter *w = param(s, "Params.width"), *hole = param(s, "Params.hole"), *corner = param(s, "Params.corner"),
                    *b6 = param(s, "Params.B6"), *spacing = param(s, "Params.spacing"), *b9 = param(s, "Params.B9"),
                    *thick = param(s, "Dims.Thickness"), *box = param(s, "Box.Length");
    CHECK(w && w->expression == "60 mm", "width cell: %s", w ? qPrintable(w->expression) : "missing");
    CHECK(hole && hole->expression == "Params.width / 8", "hole: %s", hole ? qPrintable(hole->expression) : "missing");
    CHECK(corner && corner->expression == "Params.width > 50 ? 6 : 4", "corner: %s", corner ? qPrintable(corner->expression) : "missing");
    CHECK(b6 && b6->expression == "Params.height / 5", "unnamed cell: %s", b6 ? qPrintable(b6->expression) : "missing");
    CHECK(spacing && spacing->expression == "sum(Params.width, Params.height) / 17", "range: %s", spacing ? qPrintable(spacing->expression) : "missing");
    CHECK(b9 && b9->expression == "mod(Params.height; 7)", "mod: %s", b9 ? qPrintable(b9->expression) : "missing");
    CHECK(thick && thick->value == 3, "VarSet value");
    CHECK(box && box->value == 42, "other object's value");
    CHECK(!param(s, "Params.notes") && param(s, "Params.tilt"), "only cells that are used");
    CHECK(std::any_of(log.begin(), log.end(), [](const QString &l) { return l.startsWith("Box.Length"); }), "note about Box.Length");

    // formulas on the dimensions, as FreeCAD wrote them (labels -> names)
    QStringList exprs;
    for (const Constraint &c : s.constraints) if (!c.expression.isEmpty()) exprs << c.expression;
    CHECK(exprs.contains("Params.width") && exprs.contains("Params.height") && exprs.contains("Params.B6 * 2.5")
          && exprs.contains("Dims.Thickness * 5 + Params.corner * 1 mm") && exprs.contains("Box.Length - 7 mm"), "formulas: %s", qPrintable(exprs.join(" | ")));

    // hidden and switched-off constraints come in as such
    int hidden = 0, off = 0;
    for (const Constraint &c : s.constraints) { hidden += c.hidden; off += !c.active; }
    CHECK(hidden == 1 && off == 1, "hidden %d, off %d", hidden, off);

    if (const QByteArray out = qgetenv("CV_PARAMS_COV"); !out.isEmpty()) {   // the imported sketch, as an example file
        Sketch ex = s; QString e3;
        ex.viewCenter = QPointF(30, 12); ex.viewZoom = 8;
        Solver::solve(ex);
        ex.save(QString::fromUtf8(out), &e3);
    }
    // solves like FreeCAD, and follows the spreadsheet like FreeCAD
    QFile rf(QString(CV_TEST_DIR) + "/params_ref.json");
    rf.open(QIODevice::ReadOnly);
    const QJsonObject ref = QJsonDocument::fromJson(rf.readAll()).object();
    SolveResult r = Solver::solve(s);
    CHECK(r.ok && r.fullyConstrained(), "solve ok %d dof %d conflicting %d redundant %d", r.ok, r.dof, int(r.conflicting.size()), int(r.redundant.size()));
    CHECK(compareGeo(s, ref["before"].toArray()) < 1e-6, "as saved: off by %g", compareGeo(s, ref["before"].toArray()));
    for (Parameter &p : s.parameters) {
        if (p.name == "Params.width") p.expression = "80 mm";
        if (p.name == "Params.height") p.expression = "30 mm";
        if (p.name == "Dims.Thickness") p.expression = "4 mm";   // a Length property: imported as "3 mm"
    }
    r = Solver::solve(s);
    CHECK(r.ok, "solve after change");
    CHECK(compareGeo(s, ref["after"].toArray()) < 1e-6, "after changing the sheet: off by %g", compareGeo(s, ref["after"].toArray()));

    // a switched-off constraint is ignored; switching it on conflicts here (it duplicates others)
    Constraint *offOne = nullptr;
    for (Constraint &c : s.constraints) if (!c.active) offOne = &c;
    CHECK(offOne, "the switched-off constraint");
    if (offOne) {
        offOne->active = true;
        r = Solver::solve(s);
        CHECK(!r.conflicting.isEmpty() || !r.redundant.isEmpty(), "switched on: conflict reported");
        offOne->active = false;
    }

    // saved and loaded: flags and parameters survive
    Sketch back;
    QString e2;
    CHECK(back.fromJson(s.toJson(), &e2), "reload: %s", qPrintable(e2));
    int h2 = 0, o2 = 0;
    for (const Constraint &c : back.constraints) { h2 += c.hidden; o2 += !c.active; }
    CHECK(h2 == 1 && o2 == 1 && back.parameters.size() == s.parameters.size(), "after reload: hidden %d off %d", h2, o2);

    // the same file again: shared parameters aren't duplicated; clashing dimension names are renamed
    {
        Sketch twice;
        QStringList l2;
        for (const FcSketch &f : v) mergeImported(twice, f, &l2);
        const int params = twice.parameters.size();
        for (const FcSketch &f : v) mergeImported(twice, f, &l2);
        CHECK(twice.parameters.size() == params, "parameters reused (%d -> %d)", params, int(twice.parameters.size()));
        bool renamed = false;
        for (const Constraint &c : twice.constraints) renamed = renamed || c.name == "Plate.W";
        CHECK(renamed, "second W renamed");
        const SolveResult r2 = Solver::solve(twice);
        QStringList errs; for (auto it = r2.exprErrors.begin(); it != r2.exprErrors.end(); ++it) errs << QString("#%1 %2").arg(it.key()).arg(it.value());
        for (auto it = r2.paramErrors.begin(); it != r2.paramErrors.end(); ++it) errs << it.key() + ": " + it.value();
        CHECK(r2.ok && r2.conflicting.isEmpty() && r2.exprErrors.isEmpty(), "both copies solve: %s", qPrintable(errs.join("; ")));
    }

    // panel filters: what belongs to the groups being shown
    {
        Sketch f;
        QString e4;
        CHECK(f.load(QString(CV_TEST_DIR) + "/../examples/face/face.cov", &e4), "face.cov: %s", qPrintable(e4));
        for (Group &g : f.groups) g.visible = g.name == "folds";
        int listed = 0, geo = 0;
        for (const Constraint &c : f.constraints) listed += f.constraintInShownGroups(c);
        for (const Geo &g : f.geometry) geo += f.isVisible(g.id);
        CHECK(listed > 0 && listed < f.constraints.size() / 4, "folds only: %d of %d constraints", listed, int(f.constraints.size()));
        CHECK(geo > 0 && geo < f.geometry.size() / 4, "folds only: %d elements", geo);
        // parameters: only those (transitively) used by the shown groups' dimensions
        Sketch p2 = s;   // the imported plate
        p2.parameters << Parameter{"unused", "3", 3};
        const QSet<QString> used = p2.parametersUsedByShownGroups();
        CHECK(used.contains("Params.width") && used.contains("Params.height") && !used.contains("unused"), "used parameters");
        for (Group &g : p2.groups) g.visible = false;
        CHECK(p2.parametersUsedByShownGroups().isEmpty(), "nothing shown, nothing used");
    }

    {   // dimensions FreeCAD lets you call "e" and "m" (constant / unit in our formulas): renamed;
        // formulas that refer to dimensions by index ("Constraints[0]") resolve to their names
        QVector<FcSketch> v; QString err;
        CHECK(readFcstd(QString(CV_TEST_DIR) + "/names.FCStd", &v, &err), "read names.FCStd: %s", qPrintable(err));
        Sketch s; QStringList log;
        for (const FcSketch &f : v) { log += f.log; mergeImported(s, f, &log); }
        QHash<QString, const Constraint *> byName;
        for (const Constraint &c : s.constraints) if (!c.name.isEmpty()) byName[c.name] = &c;
        CHECK(byName.contains("e_") && byName.contains("m_") && !byName.contains("e") && !byName.contains("m"), "renamed: %s", qPrintable(log.join("; ")));
        CHECK(byName.contains("m_") && byName["m_"]->expression == "e_ * 2", "index reference: %s", byName.contains("m_") ? qPrintable(byName["m_"]->expression) : "");
        const Constraint *third = nullptr;
        for (const Constraint &c : s.constraints) if (c.expression.contains("e * 3")) third = &c;
        CHECK(third && third->expression == "e * 3 + m_", "constant e kept, dimension renamed: %s", third ? qPrintable(third->expression) : "");
        SolveResult r = Solver::solve(s);
        // FreeCAD 1.1.2 refuses "e * 3 + Constraints[1]" (a plain number plus a length: unit
        // mismatch) and keeps the value as saved, 10; so do we
        CHECK(r.ok && third && r.exprErrors.value(third->id).contains("units"), "unit mismatch reported");
        CHECK(third && std::abs(third->value - 10) < 1e-9, "value %g", third ? third->value : 0.0);
    }

    // ---- writing FreeCAD files: ours -> .FCStd -> ours keeps the drawing, its parameters and
    // its constraint state (tests/freecad_files/check_fcstd_export.py checks the same files in FreeCAD) ----
    {
        QTemporaryDir tmp;
        for (const char *name : {"robot/robot", "face2/face2", "parametric", "glassessmile/glassessmile"}) {
            Sketch a; QString err;
            CHECK(a.load(QString(CV_EXAMPLES_DIR) + "/" + name + ".cov", &err), "%s: %s", name, qPrintable(err));
            const SolveResult ra = Solver::solve(a);
            QStringList notes;
            const QString out = tmp.filePath(QString(name).section('/', -1) + ".FCStd");
            CHECK(writeFcstd(a, out, &err, &notes), "%s write: %s", name, qPrintable(err));
            QVector<FcSketch> back;
            CHECK(readFcstd(out, &back, &err) && back.size() == 1, "%s read back: %s", name, qPrintable(err));
            Sketch b; QStringList log;
            for (const FcSketch &f : back) mergeImported(b, f, &log);
            const SolveResult rb = Solver::solve(b);
            // they come back as FreeCAD names them, "Parameters.size"; the import brings only those a formula uses
            int found = 0;
            for (const Parameter &p : a.parameters) {
                const Parameter *q = param(b, "Parameters." + p.name);
                if (!q) continue;
                ++found;
                CHECK(std::abs(q->value - p.value) < 1e-9, "%s parameter %s: %s = %g", name, qPrintable(p.name), qPrintable(q->expression), q->value);
            }
            CHECK(a.parameters.isEmpty() || found > 0, "%s: no parameters came back", name);
            CHECK(rb.ok && rb.conflicting.isEmpty() && rb.redundant.isEmpty(), "%s solves after the round trip", name);
            CHECK(ra.fullyConstrained() == rb.fullyConstrained(), "%s: fully constrained %d -> %d (%s)", name, ra.fullyConstrained(), rb.fullyConstrained(), qPrintable(log.join("; ")));
            // the drawn (non-text) elements, in order, end where they were
            auto drawn = [](const Sketch &s) { QVector<const Geo *> v; for (const Geo &g : s.geometry) if (g.type != Geo::Text && !g.construction) v << &g; return v; };
            const auto ga = drawn(a), gb = drawn(b);
            CHECK(ga.size() == gb.size(), "%s: %d drawn elements -> %d", name, int(ga.size()), int(gb.size()));
            double worst = 0;
            for (int i = 0; i < std::min(ga.size(), gb.size()); ++i) {
                CHECK(ga[i]->type == gb[i]->type, "%s element %d type", name, i);
                for (double f : {0.0, 0.3, 0.7, 1.0}) {
                    auto at = [f](const Geo &g) { return g.type == Geo::Point ? g.p1 : Curves::value(g, Curves::paramStart(g) + f * (Curves::paramEnd(g) - Curves::paramStart(g))); };
                    const QPointF pa = at(*ga[i]), pb = at(*gb[i]);
                    worst = std::max(worst, QLineF(pa, pb).length());
                }
            }
            CHECK(worst < 1e-6, "%s moved %g", name, worst);
        }
    }

    // ---- FreeCAD 26.3 constraint orientation: tests/orientation.FCStd (tests/freecad_files/make_orientation.py) ----
    {
        QVector<FcSketch> v; QString err;
        CHECK(readFcstd(QString(CV_TEST_DIR) + "/orientation.FCStd", &v, &err) && v.size() == 1, "orientation.FCStd: %s", qPrintable(err));
        if (v.size() == 1) {
            Sketch s; QStringList log;
            mergeImported(s, v[0], &log);
            QVector<int> sides;
            for (const Constraint &c : s.constraints) if (c.type == Constraint::Tangent || c.type == Constraint::Distance) sides << c.orientation;
            CHECK(sides == (QVector<int>{1, 2, 1, 2, 2}), "sides as FreeCAD wrote them: %s", qPrintable([&] { QStringList l; for (int x : sides) l << QString::number(x); return l.join(","); }()));
            CHECK(Solver::solve(s).ok, "solves");
            // the circles and points stay on FreeCAD's sides of the line
            const Geo *line = nullptr;
            for (const Geo &g : s.geometry) if (g.type == Geo::Line && std::abs(g.p1.y() - g.p2.y()) < 1) { line = &g; break; }
            int above = 0, below = 0;
            for (const Geo &g : s.geometry) {
                const QPointF p = g.type == Geo::Circle ? g.center : g.type == Geo::Point ? g.p1 : QPointF(NAN, NAN);
                if (std::isnan(p.x()) || !line) continue;
                const double side = (line->p2.x() - line->p1.x()) * (p.y() - line->p1.y()) - (line->p2.y() - line->p1.y()) * (p.x() - line->p1.x());
                (side > 0 ? above : below)++;
            }
            CHECK(above == 2 && below == 2, "above %d below %d", above, below);
            // written back with the same orientation
            QTemporaryDir tmp;
            CHECK(writeFcstd(s, tmp.filePath("o.FCStd"), &err), "write: %s", qPrintable(err));
            QVector<FcSketch> back;
            CHECK(readFcstd(tmp.filePath("o.FCStd"), &back, &err) && back.size() == 1, "read back");
            if (back.size() == 1) {
                Sketch b; mergeImported(b, back[0], &log);
                QVector<int> sides2;
                for (const Constraint &c : b.constraints) if (c.type == Constraint::Tangent || c.type == Constraint::Distance) sides2 << c.orientation;
                CHECK(sides2 == sides, "orientation round trip");
            }
        }
    }

    // ---- FreeCAD 26.3 circular distances and arc length: tests/circdist.FCStd + circdist.json
    //      (tests/freecad_files/make_circdist.py): import, change the values, solve, compare ----
    {
        QVector<FcSketch> v; QString err;
        CHECK(readFcstd(QString(CV_TEST_DIR) + "/circdist.FCStd", &v, &err) && v.size() == 1, "circdist.FCStd: %s", qPrintable(err));
        QFile rf(QString(CV_TEST_DIR) + "/circdist.json");
        CHECK(rf.open(QIODevice::ReadOnly), "circdist.json");
        const QJsonObject ref = QJsonDocument::fromJson(rf.readAll()).object();
        if (v.size() == 1) {
            Sketch s; QStringList log;
            mergeImported(s, v[0], &log);
            CHECK(log.join("\n").indexOf("not supported") < 0, "all imported: %s", qPrintable(log.join("; ")));
            QVector<Constraint *> dims;
            for (Constraint &c : s.constraints)
                if (c.type == Constraint::Distance && s.distanceKind(c) != Sketch::DistanceKind::Length) dims << &c;
            CHECK(dims.size() == 6, "six distances, got %d", int(dims.size()));
            if (dims.size() == 6) {
                using K = Sketch::DistanceKind;
                const K kinds[] = {K::CircleCircle, K::CircleCircle, K::CircleLine, K::CircleLine, K::PointCircle, K::ArcLength};
                const int sides[] = {0, 8, 9, 5, 0, 0};   // as FreeCAD 26.3 wrote them
                const char *names[] = {"cc_out", "cc_in", "cl_out", "cl_in", "pc", "arc"};
                for (int i = 0; i < 6; ++i) {
                    CHECK(s.distanceKind(*dims[i]) == kinds[i], "%s kind", names[i]);
                    CHECK(dims[i]->orientation == sides[i], "%s orientation %d", names[i], dims[i]->orientation);
                    CHECK(std::abs(s.measure(*dims[i]) - dims[i]->value) < 1e-6, "%s measured %g, value %g", names[i], s.measure(*dims[i]), dims[i]->value);
                    dims[i]->value = ref["values"].toObject()[names[i]].toDouble();
                }
                SolveResult r = Solver::solve(s);
                CHECK(r.ok && r.conflicting.isEmpty() && r.redundant.isEmpty(), "solves");
                CHECK(r.dof == 0, "fully constrained, dof %d", r.dof);
                const QJsonArray geo = ref["geometry"].toArray();
                QVector<const Geo *> ours;
                for (const Geo &g : s.geometry) ours << &g;
                std::sort(ours.begin(), ours.end(), [](const Geo *a, const Geo *b) { return a->id < b->id; });
                CHECK(ours.size() == geo.size(), "geometry count");
                double worst = 0;
                for (int i = 0; i < std::min<int>(ours.size(), geo.size()); ++i) {
                    const QJsonObject e = geo[i].toObject();
                    auto P = [&](const char *k) { QJsonArray a = e[k].toArray(); return QPointF(a[0].toDouble(), a[1].toDouble()); };
                    const Geo &g = *ours[i];
                    if (e.contains("c")) {
                        worst = std::max({worst, QLineF(g.center, P("c")).length(), std::abs(g.r - e["r"].toDouble())});
                        if (e.contains("a")) worst = std::max(worst, std::abs(g.a1 - g.a0 - (P("a").y() - P("a").x())));
                    } else if (e.contains("p1")) worst = std::max({worst, QLineF(g.p1, P("p1")).length(), QLineF(g.p2, P("p2")).length()});
                    else worst = std::max(worst, QLineF(g.p1, P("p")).length());
                }
                CHECK(worst < 1e-6, "same result as FreeCAD 26.3 (worst %g mm)", worst);
                // FCStd round trip keeps kinds and sides
                QTemporaryDir tmp;
                CHECK(writeFcstd(s, tmp.filePath("c.FCStd"), &err), "write: %s", qPrintable(err));
                QVector<FcSketch> back;
                CHECK(readFcstd(tmp.filePath("c.FCStd"), &back, &err) && back.size() == 1, "read back");
                if (back.size() == 1) {
                    Sketch b; mergeImported(b, back[0], &log);
                    int n = 0;
                    for (const Constraint &c : b.constraints)
                        if (c.type == Constraint::Distance && b.distanceKind(c) != K::Length) {
                            CHECK(n < 6 && b.distanceKind(c) == kinds[n] && c.orientation == sides[n], "round trip %d", n);
                            ++n;
                        }
                    CHECK(n == 6, "round trip count %d", n);
                }
            }
        }
    }

    // ---- FreeCAD 26.3 Group (rigid group here): tests/group.FCStd + group.json
    //      (tests/freecad_files/make_group.py): import, place the handle, solve, compare ----
    {
        QVector<FcSketch> v; QString err;
        CHECK(readFcstd(QString(CV_TEST_DIR) + "/group.FCStd", &v, &err) && v.size() == 1, "group.FCStd: %s", qPrintable(err));
        QFile rf(QString(CV_TEST_DIR) + "/group.json");
        CHECK(rf.open(QIODevice::ReadOnly), "group.json");
        const QJsonArray geo = QJsonDocument::fromJson(rf.readAll()).object()["geometry"].toArray();
        if (v.size() == 1) {
            Sketch s; QStringList log;
            mergeImported(s, v[0], &log);
            const Constraint *grp = nullptr;
            for (const Constraint &c : s.constraints) if (c.type == Constraint::RigidGroup) grp = &c;
            CHECK(grp && grp->refs.size() == 5, "rigid group imported: %s", qPrintable(log.join("; ")));
            if (grp && grp->refs.size() == 5) {
                const int h = grp->refs[0].geo;
                CHECK(s.rigidHandleOf(grp->refs[1].geo) == h && s.rigidMembers(h).size() == 4, "handle and members");
                auto add = [&](Constraint::Type t, QVector<Ref> refs, double v) { Constraint c; c.type = t; c.refs = refs; c.value = v; s.addConstraint(c); };
                add(Constraint::DistanceX, {Ref{kHAxis, Start}, Ref{h, Start}}, 20);
                add(Constraint::DistanceY, {Ref{kHAxis, Start}, Ref{h, Start}}, 10);
                add(Constraint::Distance, {Ref{h, Edge}}, 16.5);
                add(Constraint::Angle, {Ref{h, Edge}}, 60 * M_PI / 180);
                SolveResult r = Solver::solve(s);
                CHECK(r.ok && r.conflicting.isEmpty() && r.redundant.isEmpty(), "solves");
                CHECK(r.dof == 0, "the handle is placed; members don't count: dof %d", r.dof);
                QVector<const Geo *> ours;
                for (const Geo &g : s.geometry) ours << &g;
                std::sort(ours.begin(), ours.end(), [](const Geo *a, const Geo *b) { return a->id < b->id; });
                double worst = 0;
                for (int i = 0; i < std::min<int>(ours.size(), geo.size()); ++i) {
                    const QJsonObject e = geo[i].toObject();
                    auto P = [&](const char *k) { QJsonArray a = e[k].toArray(); return QPointF(a[0].toDouble(), a[1].toDouble()); };
                    const Geo &g = *ours[i];
                    if (e.contains("c")) {
                        worst = std::max({worst, QLineF(g.center, P("c")).length(), std::abs(g.r - e["r"].toDouble())});
                        if (e.contains("s")) worst = std::max({worst, QLineF(g.point(Start), P("s")).length(), QLineF(g.point(End), P("e")).length()});
                    } else if (e.contains("p1")) worst = std::max({worst, QLineF(g.p1, P("p1")).length(), QLineF(g.p2, P("p2")).length()});
                    else worst = std::max(worst, QLineF(g.p1, P("p")).length());
                }
                CHECK(ours.size() == geo.size() && worst < 1e-6, "same as FreeCAD 26.3 (worst %g mm); the member's Radius is left out", worst);
                // FCStd round trip keeps the group
                QTemporaryDir tmp;
                CHECK(writeFcstd(s, tmp.filePath("g.FCStd"), &err), "write: %s", qPrintable(err));
                QVector<FcSketch> back;
                CHECK(readFcstd(tmp.filePath("g.FCStd"), &back, &err) && back.size() == 1, "read back");
                if (back.size() == 1) {
                    Sketch b; mergeImported(b, back[0], &log);
                    int n = 0;
                    for (const Constraint &c : b.constraints) if (c.type == Constraint::RigidGroup && c.refs.size() == 5) ++n;
                    CHECK(n == 1, "round trip: rigid group");
                }
                // .cov round trip
                Sketch j; CHECK(j.fromJson(s.toJson(), &err) && j.rigidMembers(h).size() == 4, ".cov round trip");
            }
        }
    }

    // ---- FreeCAD 26.3 text: tests/text.FCStd (tests/freecad_files/make_text.py), DejaVu Sans ----
    {
        QVector<FcSketch> v; QString err;
        CHECK(readFcstd(QString(CV_TEST_DIR) + "/text.FCStd", &v, &err) && v.size() == 1, "text.FCStd: %s", qPrintable(err));
        if (v.size() == 1) {
            Sketch s; QStringList log;
            mergeImported(s, v[0], &log);
            QVector<const Geo *> texts; int lines = 0, splines = 0;
            for (const Geo &g : s.geometry) { if (g.type == Geo::Text) texts << &g; lines += g.type == Geo::Line; splines += g.type == Geo::BSpline; }
            CHECK(texts.size() == 3 && lines == 3 && splines == 0, "3 texts on 3 handles, letters not imported: %d texts %d lines %d splines (%s)", int(texts.size()), lines, splines, qPrintable(log.join("; ")));
            // FreeCAD's letters' exact bounding boxes (FreeCAD 26.3 optimalBoundingBox): the same font fills the same box
            const QRectF want[3] = {QRectF(QPointF(10, 5), QPointF(21.0283, 15)), QRectF(QPointF(0, -20), QPointF(40, 10.7163)), QRectF(QPointF(25.0888, 30), QPointF(43.2183, 45.1948))};   // optimalBoundingBox
            const char *words[3] = {"Hi", "Ag", "R2"};
            for (int i = 0; i < texts.size() && i < 3; ++i) {
                CHECK(texts[i]->text == words[i] && texts[i]->font == "DejaVu Sans", "text %d: '%s' font '%s'", i, qPrintable(texts[i]->text), qPrintable(texts[i]->font));
                const QRectF b = TextPath::outline(*texts[i]).boundingRect();
                const double off = std::max({std::abs(b.left() - want[i].left()), std::abs(b.top() - want[i].top()), std::abs(b.right() - want[i].right()), std::abs(b.bottom() - want[i].bottom())});
                std::printf("  text %s: box off by %.5f mm\n", words[i], off);
                CHECK(off < 0.01, "text '%s': box off by %g mm (ours %g %g %g %g)", words[i], off, b.left(), b.top(), b.right(), b.bottom());
            }
            CHECK(texts.size() == 3 && texts[0]->textHeightMode && !texts[1]->textHeightMode, "modes");
            // written back as FreeCAD text (handle + letters + Text constraint) and read again
            QTemporaryDir tmp;
            CHECK(writeFcstd(s, tmp.filePath("t.FCStd"), &err), "write: %s", qPrintable(err));
            QVector<FcSketch> back;
            CHECK(readFcstd(tmp.filePath("t.FCStd"), &back, &err) && back.size() == 1, "read back");
            if (back.size() == 1) {
                Sketch b; mergeImported(b, back[0], &log);
                int n = 0; for (const Geo &g : b.geometry) n += g.type == Geo::Text;
                CHECK(n == 3 && b.geometry.size() == s.geometry.size(), "text round trip: %d texts, %d elements", n, int(b.geometry.size()));
            }
        }
    }

    if (failures) { std::printf("%d FreeCAD parameter test(s) FAILED\n", failures); return 1; }
    std::printf("all FreeCAD parameter tests passed\n");
    return 0;
}
