// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#include "FcstdImport.h"
#include <QJsonObject>
#include <QJsonDocument>
#include <QFontDatabase>
#include "Expression.h"
#include <QFile>
#include <QHash>
#include <QRegularExpression>
#include <functional>
#include <QSet>
#include <QXmlStreamReader>
#include <cmath>
#include <zlib.h>

// ---------------- minimal zip reader (stored / deflate) ----------------
static quint32 u32(const QByteArray &b, qsizetype o) { return quint8(b[o]) | quint8(b[o + 1]) << 8 | quint8(b[o + 2]) << 16 | quint32(quint8(b[o + 3])) << 24; }
static quint16 u16(const QByteArray &b, qsizetype o) { return quint16(quint8(b[o]) | quint8(b[o + 1]) << 8); }

static bool zipExtract(const QByteArray &zip, const QString &wanted, QByteArray *out, QString *error)
{
    // End of central directory: search backwards for its signature.
    qsizetype eocd = -1;
    for (qsizetype i = zip.size() - 22; i >= 0 && i >= zip.size() - 22 - 65535; --i)
        if (u32(zip, i) == 0x06054b50) { eocd = i; break; }
    if (eocd < 0) { *error = "not a zip file (FCStd files are zip archives)"; return false; }
    const int entries = u16(zip, eocd + 10);
    qsizetype p = u32(zip, eocd + 16);
    for (int e = 0; e < entries; ++e) {
        if (p + 46 > zip.size() || u32(zip, p) != 0x02014b50) { *error = "damaged zip directory"; return false; }
        const int method = u16(zip, p + 10);
        const quint32 csize = u32(zip, p + 20), usize = u32(zip, p + 24);
        const int nlen = u16(zip, p + 28), xlen = u16(zip, p + 30), clen = u16(zip, p + 32);
        const quint32 local = u32(zip, p + 42);
        const QString name = QString::fromUtf8(zip.mid(p + 46, nlen));
        p += 46 + nlen + xlen + clen;
        if (name != wanted) continue;
        if (local + 30 > quint32(zip.size()) || u32(zip, local) != 0x04034b50) { *error = "damaged zip entry"; return false; }
        const qsizetype data = local + 30 + u16(zip, local + 26) + u16(zip, local + 28);
        const QByteArray comp = zip.mid(data, csize);
        if (method == 0) { *out = comp; return true; }
        if (method != 8) { *error = QString("unsupported zip compression %1").arg(method); return false; }
        out->resize(usize);
        z_stream zs{};
        if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) { *error = "zlib init failed"; return false; }
        zs.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(comp.constData()));
        zs.avail_in = comp.size();
        zs.next_out = reinterpret_cast<Bytef *>(out->data());
        zs.avail_out = usize;
        int r = inflate(&zs, Z_FINISH);
        inflateEnd(&zs);
        if (r != Z_STREAM_END) { *error = "could not decompress " + wanted; return false; }
        return true;
    }
    *error = wanted + " not found in the file";
    return false;
}

// ---------------- FreeCAD -> Constraint Vector ----------------
namespace {

constexpr int kUndef = -2000;   // FreeCAD GeoEnum::GeoUndef

struct RawGeo { int id = 0; bool ok = false; };          // index -> our id (0 = not imported)
struct RawCons {
    int type = 0; double value = 0; QString name; bool driving = true, active = true, hidden = false, visible = true;
    int f = kUndef, fp = 0, s = kUndef, sp = 0, t = kUndef, tp = 0;
    double labelDistance = 0, labelPosition = 0;
    int alignType = 0, alignIndex = -1;   // InternalAlignment
    int orientation = 0;                  // FreeCAD 26.3 Orientation (0: none / older file)
    QVector<int> elements;                // ElementIds (26.3: Text / Group list all their elements)
    QString metaData;                     // 26.3 Text: {"text", "font", "isTextHeight"}
};

const char *fcTypeName(int t)
{
    static const char *n[] = {"None", "Coincident", "Horizontal", "Vertical", "Parallel", "Tangent", "Distance",
                              "DistanceX", "DistanceY", "Angle", "Perpendicular", "Radius", "Equal", "PointOnObject",
                              "Symmetric", "InternalAlignment", "SnellsLaw", "Block", "Diameter", "Weight", "Group", "Text"};
    return t >= 0 && t < 22 ? n[t] : "unknown";
}

// FreeCAD 26.3 stores a text's font as its file's base name ("DejaVuSans", "DejaVuSans-Bold"):
// find the installed family with that name (spaces left out) and the style from the suffix.
void fontFromFreeCAD(QString name, Geo *t)
{
    const QString low = name.toLower();
    t->bold = low.contains("bold");
    t->italic = low.contains("italic") || low.contains("oblique");
    name.remove(QRegularExpression("[-_ ]?(Bold|Italic|Oblique|Regular|BoldItalic|BoldOblique|Book)+$", QRegularExpression::CaseInsensitiveOption));
    auto squash = [](QString f) { return f.remove(' ').remove('-').toLower(); };
    t->font.clear();
    for (const QString &f : QFontDatabase::families()) if (squash(f) == squash(name)) { t->font = f; break; }
}

class Converter {
public:
    FcSketch &out;
    QVector<RawGeo> geoMap;   // FreeCAD geometry index -> our id
    explicit Converter(FcSketch &o) : out(o) {}

    // FreeCAD GeoId -> our geo id (0 = unusable)
    int geo(int g)
    {
        if (g == -1) return kHAxis;
        if (g == -2) return kVAxis;
        if (g >= 0 && g < geoMap.size() && geoMap[g].ok) return geoMap[g].id;
        return 0;
    }
    bool isLine(int ourId) { const Geo *g = out.sketch.find(ourId); return g && g->type == Geo::Line; }
    bool isCirc(int ourId) { const Geo *g = out.sketch.find(ourId); return g && (g->type == Geo::Circle || g->type == Geo::Arc); }
    bool isArcG(int ourId) { const Geo *g = out.sketch.find(ourId); return g && g->type == Geo::Arc; }
    bool isCurve(int ourId) { const Geo *g = out.sketch.find(ourId); return g && (g->type == Geo::Circle || g->type == Geo::Arc); }
    // FreeCAD B-spline pole circles (geometry index) -> (B-spline geometry index, pole number)
    QHash<int, QPair<int, int>> poleCircles;

    void add(Constraint::Type t, QVector<Ref> refs, const RawCons &r, double value = 0)
    {
        Constraint c;
        c.type = t; c.refs = refs; c.value = value; c.driving = r.driving;
        c.active = r.active; c.hidden = r.hidden; c.visible = r.visible;
        if (c.isDimensional()) c.name = r.name;
        if (c.type == Constraint::Radius || c.type == Constraint::Diameter) {   // free label point: angle + distance
            c.labelPosition = r.labelPosition; c.labelDistance = r.labelDistance;
        } else if (c.type == Constraint::Angle && r.labelDistance != 0) c.labelDistance = std::abs(r.labelDistance);
        // the side it was solved on (point/circle-line distance, line-circle tangency, circle inside circle);
        // older files: read from the geometry
        if ((t == Constraint::Distance || t == Constraint::Tangent)
            && (r.orientation & (Constraint::CounterClockwise | Constraint::Clockwise | Constraint::Internal | Constraint::External)))
            c.orientation = r.orientation;   // circle-circle may record only inside/outside
        int id = out.sketch.addConstraint(c);
        if (!r.driving) if (Constraint *k = out.sketch.findConstraint(id)) k->value = out.sketch.measure(*k);
        idMap.push_back(id);
    }
    QVector<int> idMap;   // filled per source constraint (last added)

    // Returns false (and logs) if this FreeCAD constraint can't be represented.
    bool convert(const RawCons &r, int index)
    {
        auto skip = [&](const QString &why) {
            out.log << QString("constraint %1 (%2%3): %4").arg(index + 1).arg(fcTypeName(r.type))
                           .arg(r.name.isEmpty() ? "" : " '" + r.name + "'").arg(why);
            return false;
        };
        if (r.type == 15 && r.alignType == 9) return false;   // pole circle <-> B-spline: folded into the poles
        if (r.type == 21) return false;                        // text: made in pass 1
        if (r.type == 20) {   // FreeCAD 26.3 Group: handle line, then the members (a rigid group here)
            QVector<Ref> refs;
            for (int e : r.elements) {
                const int g = geo(e);
                if (g <= 0) return skip("Group: an element could not be imported");
                refs << Ref{g, Edge};
            }
            if (refs.size() < 3 || !isLine(refs[0].geo)) return skip("Group: needs a handle line and two or more elements");
            add(Constraint::RigidGroup, refs, r);
            return true;
        }
        if (r.type == 19) return skip("B-spline weight: not supported (weights are kept as imported)");
        // References to a pole circle's centre become the B-spline's pole; its radius (weight) can't be used.
        RawCons rr = r;
        for (auto [gi, pi] : {std::pair<int *, int *>{&rr.f, &rr.fp}, {&rr.s, &rr.sp}, {&rr.t, &rr.tp}}) {
            if (!poleCircles.contains(*gi)) continue;
            if (*pi != Mid) return skip("uses a B-spline control circle's size (weight): not supported");
            const auto [bs, k] = poleCircles[*gi];
            *gi = bs; *pi = kPoleBase + k;
        }
        return convertRemapped(rr, index, skip);
    }

    template <class Skip> bool convertRemapped(const RawCons &r, int index, Skip skip)
    {
        (void)index;
        const int F = r.f == kUndef ? 0 : geo(r.f), S = r.s == kUndef ? 0 : geo(r.s), T = r.t == kUndef ? 0 : geo(r.t);
        auto missing = [&](int fc, int ours) { return fc != kUndef && ours == 0; };
        if (missing(r.f, F) || missing(r.s, S) || missing(r.t, T))
            return skip(r.f <= -3 || r.s <= -3 || r.t <= -3 ? "uses external geometry (not supported)" : "refers to geometry that was not imported");
        const Ref fP{F, r.fp}, sP{S, r.sp}, tP{T, r.tp}, fE{F, Edge}, sE{S, Edge}, tE{T, Edge};
        const bool hasS = r.s != kUndef, hasT = r.t != kUndef;

        switch (r.type) {
        case 1:   // Coincident
            add(Constraint::Coincident, {fP, sP}, r); return true;
        case 2: case 3: {   // Horizontal / Vertical
            auto t = r.type == 2 ? Constraint::Horizontal : Constraint::Vertical;
            if (!hasS) add(t, {fE}, r); else add(t, {fP, sP}, r);
            return true;
        }
        case 4:   // Parallel
            add(Constraint::Parallel, {fE, sE}, r); return true;
        case 10: case 5: {   // Perpendicular / Tangent (endpoint variants: coincident + edge constraint)
            auto t = r.type == 10 ? Constraint::Perpendicular : Constraint::Tangent;
            if (hasT) {   // TangentViaPoint / PerpendicularViaPoint
                if (r.fp || r.sp) return skip("angle-via-point form with end points is not supported");
                add(t, {fE, sE, Ref{T, r.tp}}, r);
                return true;
            }
            if (r.fp && r.sp) add(t, {fP, sP}, r);          // endpoint to endpoint (ends meet)
            else if (r.fp) add(t, {fP, sE}, r);             // endpoint to curve
            else if (r.sp) add(t, {sP, fE}, r);
            else add(t, {fE, sE}, r);                       // curve to curve
            return true;
        }
        case 6:   // Distance
            if (!hasS && r.fp == 0 && isLine(F)) { add(Constraint::Distance, {fE}, r, r.value); return true; }
            if (hasS && r.fp && r.sp) { add(Constraint::Distance, {fP, sP}, r, r.value); return true; }
            if (hasS && r.fp && r.sp == 0 && isLine(S)) { add(Constraint::Distance, {fP, sE}, r, r.value); return true; }
            // FreeCAD Sketch::addDistanceConstraint: arc length, point/circle to circle, circle to line
            if (!hasS && r.fp == 0 && isArcG(F)) { add(Constraint::Distance, {fE}, r, r.value); return true; }
            if (hasS && r.fp && r.sp == 0 && isCirc(S)) { add(Constraint::Distance, {fP, sE}, r, r.value); return true; }
            if (hasS && r.fp == 0 && r.sp == 0 && isCirc(F) && (isCirc(S) || isLine(S))) { add(Constraint::Distance, {fE, sE}, r, r.value); return true; }
            return skip("this distance form is not supported");
        case 7: case 8: {   // DistanceX / DistanceY
            auto t = r.type == 7 ? Constraint::DistanceX : Constraint::DistanceY;
            if (!hasS && r.fp == 0) { add(t, {fE}, r, r.value); return true; }        // line
            if (!hasS) { add(t, {fP}, r, r.value); return true; }                      // point from origin (lock form)
            add(t, {fP, sP}, r, r.value); return true;                                 // value = second - first
        }
        case 9:   // Angle (radians)
            if (hasT) return skip("angle-via-point form is not supported");
            if (!hasS) { add(Constraint::Angle, {fE}, r, r.value); return true; }
            add(Constraint::Angle, {Ref{F, r.fp == End ? End : Start}, Ref{S, r.sp == End ? End : Start}}, r, r.value);
            return true;
        case 11: case 18:   // Radius / Diameter
            if (!isCurve(F)) return skip("not on a circle or arc");
            add(r.type == 11 ? Constraint::Radius : Constraint::Diameter, {fE}, r, r.value); return true;
        case 12:   // Equal
            add(Constraint::Equal, {fE, sE}, r); return true;
        case 13:   // PointOnObject
            add(Constraint::PointOnObject, {fP, sE}, r); return true;
        case 14:   // Symmetric
            add(Constraint::Symmetric, {fP, sP, r.tp ? tP : tE}, r); return true;
        case 17:   // Block
            add(Constraint::Block, {fE}, r); return true;
        case 15: {
            if ((r.alignType >= 1 && r.alignType <= 8) || r.alignType == 11) {   // conic axes / foci
                const bool line = r.alignType == 1 || r.alignType == 2 || r.alignType == 5 || r.alignType == 6 || r.alignType == 11;
                Constraint c; c.type = Constraint::InternalAlignment; c.alignment = r.alignType;
                c.refs = {line ? fE : Ref{F, Start}, sE};
                out.sketch.addConstraint(c);
                idMap.push_back(out.sketch.constraints.last().id);
                return true;
            }
            if (r.alignType == 10) {   // knot point
                const Geo *b = out.sketch.find(S), *q = out.sketch.find(F);
                if (b && b->type == Geo::BSpline && q && q->type == Geo::Point && r.alignIndex >= 0 && r.alignIndex < b->knots.size()
                    && !(b->periodic && r.alignIndex == b->knots.size() - 1)) {
                    Constraint c; c.type = Constraint::InternalAlignment; c.alignment = Constraint::BSplineKnotPoint;
                    c.alignIndex = r.alignIndex; c.refs = {Ref{F, Start}, sE};
                    out.sketch.addConstraint(c);
                    idMap.push_back(out.sketch.constraints.last().id);
                    return true;
                }
                if (b && b->type == Geo::BSpline && !b->periodic && (r.alignIndex == 0 || r.alignIndex == b->knots.size() - 1)) {
                    add(Constraint::Coincident, {fP, Ref{S, r.alignIndex == 0 ? int(Start) : int(End)}}, r);
                    return true;
                }
                add(Constraint::PointOnObject, {fP, sE}, r);
                out.log << QString("constraint %1: B-spline knot point %2 kept as a point on the curve").arg(index + 1).arg(r.alignIndex);
                return true;
            }
            return skip("this internal alignment is not supported");
        }
        default:
            return skip("not supported");
        }
    }
};

QString attr(const QXmlStreamReader &x, const char *n) { return x.attributes().value(QLatin1String(n)).toString(); }
double attrD(const QXmlStreamReader &x, const char *n, double d = 0) { bool ok; double v = attr(x, n).toDouble(&ok); return ok ? v : d; }
int attrI(const QXmlStreamReader &x, const char *n, int d = 0) { bool ok; int v = attr(x, n).toInt(&ok); return ok ? v : d; }

} // namespace


// ---------------------------------------------------------------------------------------------
// Values outside the sketches that sketch formulas use: spreadsheet cells (by alias or address),
// variable sets (App::VarSet) and numeric properties of other objects. Each one a sketch needs
// becomes a parameter named as FreeCAD writes the reference ("Params.width", "Params.B6",
// "Dims.Thickness"), so the formulas keep their FreeCAD wording. Cells keep their own formulas,
// so a cell that depends on other cells brings those along.
// ---------------------------------------------------------------------------------------------
struct FcCell { QString content, alias; };
class FcValues {
public:
    QHash<QString, QString> type, label;                    // object name -> type / label
    QHash<QString, QHash<QString, FcCell>> cells;           // sheet -> address -> cell
    QHash<QString, QHash<QString, double>> numbers;         // object -> property -> value (mm, degrees)
    QHash<QString, QHash<QString, QString>> propType;      // object -> property -> FreeCAD property type
    // FreeCAD quantities keep their unit in formulas ("Box.Length + 3" is a unit mismatch there)
    QString unitFor(const QString &obj, const QString &prop) const
    {
        const QString t = propType.value(obj).value(prop);
        if (t == "App::PropertyLength" || t == "App::PropertyDistance") return " mm";
        if (t == "App::PropertyAngle") return " deg";
        return {};
    }
    QVector<Parameter> made;                                // parameters, dependencies first
    QStringList notes;

    // "<<label>>" or a name -> object name ("" if none)
    QString object(QString ref) const
    {
        if (ref.startsWith("<<") && ref.endsWith(">>")) {
            ref = ref.mid(2, ref.size() - 4);
            for (auto it = label.begin(); it != label.end(); ++it) if (it.value() == ref) return it.key();
            return type.contains(ref) ? ref : QString();
        }
        if (type.contains(ref)) return ref;
        for (auto it = label.begin(); it != label.end(); ++it) if (it.value() == ref) return it.key();   // FreeCAD also accepts labels
        return {};
    }

    // Parameter name for obj.member, creating it (and what it needs) on first use. "" = can't.
    QString param(const QString &obj, const QString &member, QString *why)
    {
        if (type.value(obj) == "Spreadsheet::Sheet") {
            const auto &sheet = cells[obj];
            QString addr;
            for (auto it = sheet.begin(); it != sheet.end(); ++it) if (it.value().alias == member) addr = it.key();
            if (addr.isEmpty() && kCell.match(member).hasMatch()) addr = member;
            if (addr.isEmpty()) { *why = QString("'%1' has no cell or alias '%2'").arg(obj, member); return {}; }
            return cellParam(obj, addr, why);
        }
        if (numbers.value(obj).contains(member)) {
            const QString name = obj + "." + member;
            if (!state.contains(name)) {
                state[name] = Done;
                made << Parameter{name, QString::number(numbers[obj][member], 'g', 15) + unitFor(obj, member), numbers[obj][member]};
                if (type.value(obj) != "App::VarSet")
                    notes << QString("%1: the value of FreeCAD object '%2' (%3), imported as a parameter; it isn't linked to anything here")
                                 .arg(name, label.value(obj, obj)).arg(numbers[obj][member]);
            }
            return name;
        }
        *why = type.contains(obj) ? QString("'%1.%2' isn't a number this import can read").arg(obj, member)
                                  : QString("there is no object '%1'").arg(obj);
        return {};
    }

    // A FreeCAD expression with its outside references replaced by parameter names. `sheet` is set
    // for a cell formula (bare aliases, cell addresses and ranges then refer to that sheet).
    // Dimension references (".Constraints.x") must already be rewritten. false = can't (see why).
    bool rewrite(const QString &in, const QString &sheet, QString *out, QString *why)
    {
        QString r;
        int i = 0;
        const int n = in.size();
        auto identAt = [&](int k) { int b = k; while (k < n && (in[k].isLetterOrNumber() || in[k] == '_')) ++k; return in.mid(b, k - b); };
        while (i < n) {
            const QChar c = in[i];
            QString obj;
            int after = i;
            if (c == '<' && in.mid(i, 2) == "<<") {   // <<label>>
                const int e = in.indexOf(">>", i);
                if (e < 0) { *why = "unmatched <<"; return false; }
                obj = object(in.mid(i, e + 2 - i));
                if (obj.isEmpty()) { *why = "there is no object " + in.mid(i, e + 2 - i); return false; }
                after = e + 2;
            } else if ((c.isLetter() || c == '_') && (i == 0 || !(in[i - 1].isLetterOrNumber() || in[i - 1] == '_' || in[i - 1] == '.'))) {
                const QString id = identAt(i);
                after = i + id.size();
                if (after < n && in[after] == '.') {   // Object.member
                    obj = object(id);
                    if (obj.isEmpty()) {   // not an object: maybe a dimension name followed by a dot? leave it
                        r += id; i = after; continue;
                    }
                } else if (!sheet.isEmpty()) {   // inside a cell: own aliases, addresses, ranges
                    const auto range = kRange.match(in.mid(i));
                    if (range.hasMatch() && range.capturedStart() == 0) {
                        QStringList list;
                        if (!expandRange(sheet, range.captured(1), range.captured(2), &list, why)) return false;
                        r += list.join(", ");
                        i += range.capturedLength();
                        continue;
                    }
                    QString addr;
                    for (auto it = cells[sheet].begin(); it != cells[sheet].end(); ++it) if (it.value().alias == id) addr = it.key();
                    if (addr.isEmpty() && kCell.match(id).hasMatch()) addr = id;
                    if (!addr.isEmpty()) {
                        const QString p = cellParam(sheet, addr, why);
                        if (p.isEmpty()) return false;
                        r += p; i = after; continue;
                    }
                    r += id; i = after; continue;
                } else { r += id; i = after; continue; }
            } else { r += c; ++i; continue; }
            // obj.member
            if (after >= n || in[after] != '.') { *why = "a reference to an object, not to one of its values"; return false; }
            const QString member = identAt(after + 1);
            if (member.isEmpty()) { *why = "a reference without a value name"; return false; }
            int end = after + 1 + member.size();
            if (end < n && in[end] == '.') { *why = QString("'%1.%2.%3' (a part of a property) isn't supported").arg(obj, member, identAt(end + 1)); return false; }
            const QString p = param(obj, member, why);
            if (p.isEmpty()) return false;
            r += p;
            i = end;
        }
        *out = r;
        return true;
    }

private:
    enum State { Busy, Done };
    QHash<QString, State> state;
    inline static const QRegularExpression kCell{"^\\$?[A-Z]{1,2}\\$?[0-9]+$"};
    inline static const QRegularExpression kRange{"^\\$?([A-Z]{1,2}\\$?[0-9]+):\\$?([A-Z]{1,2}\\$?[0-9]+)"};

    static bool splitCell(QString a, int *col, int *row)
    {
        a.remove('$');
        int k = 0, c = 0;
        while (k < a.size() && a[k].isUpper()) c = c * 26 + (a[k++].unicode() - 'A' + 1);
        bool ok = false;
        *row = a.mid(k).toInt(&ok);
        *col = c;
        return ok && c > 0;
    }
    static QString cellName(int col, int row)
    {
        QString s;
        for (int c = col; c > 0; c = (c - 1) / 26) s.prepend(QChar('A' + (c - 1) % 26));
        return s + QString::number(row);
    }
    bool expandRange(const QString &sheet, const QString &a, const QString &b, QStringList *out, QString *why)
    {
        int c0, r0, c1, r1;
        if (!splitCell(a, &c0, &r0) || !splitCell(b, &c1, &r1)) { *why = "bad range " + a + ":" + b; return false; }
        for (int r = std::min(r0, r1); r <= std::max(r0, r1); ++r)
            for (int c = std::min(c0, c1); c <= std::max(c0, c1); ++c) {
                const QString addr = cellName(c, r);
                if (!cells[sheet].contains(addr) || cells[sheet][addr].content.startsWith('\'')) continue;   // empty / text: skipped, as FreeCAD's sum does
                const QString p = cellParam(sheet, addr, why);
                if (p.isEmpty()) return false;
                *out << p;
            }
        if (out->isEmpty()) { *why = "empty range " + a + ":" + b; return false; }
        return true;
    }
    QString cellParam(const QString &sheet, QString addr, QString *why)
    {
        addr.remove('$');
        const FcCell cell = cells[sheet].value(addr);
        const QString name = sheet + "." + (cell.alias.isEmpty() ? addr : cell.alias);
        if (state.value(name, Done) == Busy && state.contains(name)) { *why = "circular reference through " + name; return {}; }
        if (state.contains(name)) return name;
        if (!cells[sheet].contains(addr)) { *why = QString("cell %1.%2 is empty").arg(sheet, addr); return {}; }
        if (cell.content.startsWith('\'')) { *why = QString("cell %1.%2 holds text").arg(sheet, addr); return {}; }
        state[name] = Busy;
        QString expr = cell.content;
        if (expr.startsWith('=')) {
            if (!rewrite(expr.mid(1), sheet, &expr, why)) { state.remove(name); return {}; }
        }
        double v = 0;
        QString err;
        const Expr::Resolver res = [this](const QString &nm, double *out, QString *) {
            for (const Parameter &p : made) if (p.name == nm) { *out = p.value; return true; }
            return false;
        };
        if (!Expr::evaluate(expr, res, &v, &err)) { *why = QString("cell %1.%2 ('%3'): %4").arg(sheet, addr, cell.content, err); state.remove(name); return {}; }
        state[name] = Done;
        made << Parameter{name, expr.trimmed(), v};
        return name;
    }
};

bool readFcstd(const QString &path, QVector<FcSketch> *sketches, QString *error)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) { *error = f.errorString(); return false; }
    QByteArray doc;
    if (!zipExtract(f.readAll(), "Document.xml", &doc, error)) return false;

    QXmlStreamReader x(doc);
    FcValues values;
    QSet<QString> sketchNames;
    QString object, property;
    struct Pending { FcSketch sk; QVector<RawGeo> geos; QVector<RawCons> cons; QVector<QPair<QString, QString>> exprs; };
    QHash<QString, Pending> found;
    QStringList order;
    // Current geometry being read
    bool inGeo = false; Geo cur; bool curOk = false; bool curConstr = false; QString curType;

    while (!x.atEnd()) {
        x.readNext();
        if (x.isStartElement()) {
            const auto n = x.name();
            if (n == QLatin1String("Object")) {
                if (!attr(x, "type").isEmpty()) {   // <Objects> list: remember sketches
                    if (attr(x, "type") == "Sketcher::SketchObject") sketchNames.insert(attr(x, "name"));
                    values.type[attr(x, "name")] = attr(x, "type");
                } else {
                    object = attr(x, "name");
                    if (sketchNames.contains(object) && !found.contains(object)) {
                        found[object].sk.name = object; found[object].sk.label = object; order << object;
                    }
                }
            } else if (n == QLatin1String("Property")) {
                property = attr(x, "name");
                if (!sketchNames.contains(object)) values.propType[object][property] = attr(x, "type");
            } else if (!sketchNames.contains(object)) {   // other objects: values sketch formulas may use
                if (property == "Label" && n == QLatin1String("String")) values.label[object] = attr(x, "value");
                else if (n == QLatin1String("Cell") && values.type.value(object) == "Spreadsheet::Sheet")
                    values.cells[object][attr(x, "address")] = FcCell{attr(x, "content"), attr(x, "alias")};
                else if ((n == QLatin1String("Float") || n == QLatin1String("Integer")) && !property.isEmpty() && x.attributes().hasAttribute("value")) {
                    bool ok = false;
                    const double v = attr(x, "value").toDouble(&ok);
                    if (ok) values.numbers[object][property] = v;
                }
                continue;
            } else if (property == "Label" && n == QLatin1String("String")) {
                found[object].sk.label = attr(x, "value");
                values.label[object] = attr(x, "value");
            } else if (property == "Geometry") {
                if (n == QLatin1String("Geometry")) {
                    inGeo = true; cur = Geo(); curOk = false; curConstr = false; curType = attr(x, "type");
                } else if (inGeo && n == QLatin1String("GeoExtension") && attr(x, "type") == "Sketcher::SketchGeometryExtension") {
                    QString flags = attr(x, "geometryModeFlags");   // std::bitset string, bit 1 = construction
                    if (flags.size() >= 2 && flags[flags.size() - 2] == '1') curConstr = true;
                } else if (inGeo && n == QLatin1String("Construction")) {
                    if (attr(x, "value") == "1") curConstr = true;
                } else if (inGeo && n == QLatin1String("LineSegment")) {
                    cur.type = Geo::Line; curOk = true;
                    cur.p1 = {attrD(x, "StartX"), attrD(x, "StartY")}; cur.p2 = {attrD(x, "EndX"), attrD(x, "EndY")};
                } else if (inGeo && n == QLatin1String("Circle")) {
                    cur.type = Geo::Circle; curOk = true;
                    cur.center = {attrD(x, "CenterX"), attrD(x, "CenterY")}; cur.r = attrD(x, "Radius");
                } else if (inGeo && n == QLatin1String("ArcOfCircle")) {
                    cur.type = Geo::Arc; curOk = true;
                    cur.center = {attrD(x, "CenterX"), attrD(x, "CenterY")}; cur.r = attrD(x, "Radius");
                    double xu = attrD(x, "AngleXU"), s = attrD(x, "StartAngle"), e = attrD(x, "EndAngle");
                    if (attrD(x, "NormalZ", 1) < 0) { double s2 = -(e + xu), e2 = -(s + xu); s = s2; e = e2; xu = 0; }   // mirrored frame
                    cur.a0 = s + xu; cur.a1 = e + xu;
                    double k = std::floor((cur.a0 + M_PI) / (2 * M_PI));
                    cur.a0 -= k * 2 * M_PI; cur.a1 -= k * 2 * M_PI;
                    while (cur.a1 <= cur.a0) cur.a1 += 2 * M_PI;
                } else if (inGeo && n == QLatin1String("GeomPoint")) {
                    cur.type = Geo::Point; curOk = true; cur.p1 = {attrD(x, "X"), attrD(x, "Y")};
                } else if (inGeo && (n == QLatin1String("Ellipse") || n == QLatin1String("ArcOfEllipse"))) {
                    cur.type = n == QLatin1String("Ellipse") ? Geo::Ellipse : Geo::ArcOfEllipse; curOk = true;
                    cur.center = {attrD(x, "CenterX"), attrD(x, "CenterY")};
                    cur.r = attrD(x, "MajorRadius"); cur.r2 = attrD(x, "MinorRadius");
                    cur.rot = attrD(x, "AngleXU");
                    double s0 = attrD(x, "StartAngle"), e0 = attrD(x, "EndAngle");
                    if (attrD(x, "NormalZ", 1) < 0) {   // mirrored frame: same curve, opposite parameter direction
                        cur.rot = M_PI - cur.rot;
                        double s2 = M_PI - e0, e2 = M_PI - s0; s0 = s2; e0 = e2;
                    }
                    cur.a0 = s0; cur.a1 = e0;
                    while (cur.a1 <= cur.a0) cur.a1 += 2 * M_PI;
                } else if (inGeo && (n == QLatin1String("ArcOfHyperbola") || n == QLatin1String("ArcOfParabola"))) {
                    const bool hyp = n == QLatin1String("ArcOfHyperbola");
                    cur.type = hyp ? Geo::ArcOfHyperbola : Geo::ArcOfParabola; curOk = true;
                    cur.center = {attrD(x, "CenterX"), attrD(x, "CenterY")};
                    if (hyp) { cur.r = attrD(x, "MajorRadius"); cur.r2 = attrD(x, "MinorRadius"); }
                    else cur.r = attrD(x, "Focal");
                    cur.rot = attrD(x, "AngleXU");
                    double s0 = attrD(x, "StartAngle"), e0 = attrD(x, "EndAngle");
                    if (attrD(x, "NormalZ", 1) < 0) {   // mirrored frame: axis at -angle, parameter reversed
                        cur.rot = -cur.rot;
                        const double s2 = -e0, e2 = -s0; s0 = s2; e0 = e2;
                    }
                    cur.a0 = s0; cur.a1 = e0;
                } else if (inGeo && n == QLatin1String("BSplineCurve")) {
                    cur.type = Geo::BSpline; curOk = true;
                    cur.degree = attrI(x, "Degree", 3); cur.periodic = attrI(x, "IsPeriodic") != 0;
                } else if (inGeo && cur.type == Geo::BSpline && n == QLatin1String("Pole")) {
                    cur.poles << QPointF(attrD(x, "X"), attrD(x, "Y"));
                    cur.weights << attrD(x, "Weight", 1);
                } else if (inGeo && cur.type == Geo::BSpline && n == QLatin1String("Knot")) {
                    cur.knots << attrD(x, "Value"); cur.mults << attrI(x, "Mult", 1);
                }
            } else if (property == "Constraints" && n == QLatin1String("Constrain")) {
                RawCons c;
                c.type = attrI(x, "Type"); c.value = attrD(x, "Value"); c.name = attr(x, "Name");
                c.driving = attr(x, "IsDriving") != "0"; c.active = attr(x, "IsActive") != "0";
                // FreeCAD shows a constraint when it is in the space on view and visible
                c.hidden = attr(x, "IsInVirtualSpace") == "1";
                c.visible = attr(x, "IsVisible") != "0";
                c.f = attrI(x, "First", kUndef); c.fp = attrI(x, "FirstPos"); c.s = attrI(x, "Second", kUndef); c.sp = attrI(x, "SecondPos");
                c.t = attrI(x, "Third", kUndef); c.tp = attrI(x, "ThirdPos");
                c.labelDistance = attrD(x, "LabelDistance"); c.labelPosition = attrD(x, "LabelPosition");
                c.alignType = attrI(x, "InternalAlignmentType"); c.alignIndex = attrI(x, "InternalAlignmentIndex", -1);
                c.orientation = attrI(x, "Orientation");
                for (const QString &e : attr(x, "ElementIds").split(' ', Qt::SkipEmptyParts)) c.elements << e.toInt();
                c.metaData = attr(x, "MetaData");
                found[object].cons << c;
            } else if (property == "ExpressionEngine" && n == QLatin1String("Expression")) {
                found[object].exprs << qMakePair(attr(x, "path"), attr(x, "expression"));
            }
        } else if (x.isEndElement()) {
            if (x.name() == QLatin1String("Geometry") && inGeo && property == "Geometry" && sketchNames.contains(object)) {
                inGeo = false;
                Pending &p = found[object];
                RawGeo rg;
                if (curOk && cur.type == Geo::BSpline) {
                    int sum = 0;
                    for (int m : cur.mults) sum += m;
                    if (cur.poles.size() < 2 || cur.knots.size() < 2) curOk = false;
                    else if (!cur.periodic && (cur.mults.front() != cur.degree + 1 || cur.mults.back() != cur.degree + 1)) {
                        p.sk.log << QString("geometry %1 (B-spline): unclamped ends are not supported, skipped").arg(p.geos.size() + 1);
                        curOk = false;
                    }
                    (void)sum;
                }
                if (curOk) {
                    cur.construction = curConstr;
                    rg.id = p.sk.sketch.add(cur); rg.ok = true;
                } else {
                    p.sk.log << QString("geometry %1 (%2): not supported, skipped").arg(p.geos.size() + 1).arg(curType);
                }
                p.geos << rg;
            } else if (x.name() == QLatin1String("Property")) property.clear();
        }
    }
    if (x.hasError()) { *error = "Document.xml: " + x.errorString(); return false; }

    // Pass 1: geometry and constraints of every sketch.
    QHash<QString, QHash<int, int>> consIndexToId;   // sketch -> FreeCAD constraint index -> our id
    for (const QString &name : order) {
        Pending &p = found[name];
        p.sk.sourceGeometry = p.geos.size();
        p.sk.sourceConstraints = p.cons.size();
        Converter cv(p.sk);
        cv.geoMap = p.geos;
        // B-spline control circles: FreeCAD helpers that stand for the poles. Drop them; their
        // constraints are redirected to the poles.
        for (const RawCons &c : p.cons)
            if (c.type == 15 && c.alignType == 9 && c.f >= 0 && c.f < cv.geoMap.size() && c.s >= 0 && cv.geoMap[c.f].ok) {
                cv.poleCircles[c.f] = {c.s, c.alignIndex};
                p.sk.sketch.remove(cv.geoMap[c.f].id);
                cv.geoMap[c.f].ok = false;
            }
        // FreeCAD 26.3 texts: a handle line + a Text constraint + the glyph outlines. The handle
        // stays; the glyphs are drawn again from the font (our text follows its handle).
        for (const RawCons &c : p.cons) {
            if (c.type != 21 || c.elements.isEmpty()) continue;
            const int h = c.elements[0];
            if (h < 0 || h >= cv.geoMap.size() || !cv.geoMap[h].ok) continue;
            bool glyphsConstruction = false;   // construction letters make a construction text
            for (int k = 1; k < c.elements.size(); ++k) {
                const int g = c.elements[k];
                if (g < 0 || g >= cv.geoMap.size() || !cv.geoMap[g].ok) continue;
                if (const Geo *gg = p.sk.sketch.find(cv.geoMap[g].id); gg && k == 1) glyphsConstruction = gg->construction;
                p.sk.sketch.remove(cv.geoMap[g].id); cv.geoMap[g].ok = false;
            }
            const QJsonObject meta = QJsonDocument::fromJson(c.metaData.toUtf8()).object();
            Geo t; t.type = Geo::Text;
            t.text = meta["text"].toString();
            t.textHeightMode = meta["isTextHeight"].toBool(true);
            fontFromFreeCAD(meta["font"].toString(), &t);
            t.textHandle = cv.geoMap[h].id;
            if (Geo *hg = p.sk.sketch.find(t.textHandle)) hg->construction = true;
            t.construction = glyphsConstruction;
            p.sk.sketch.add(t);
        }
        p.sk.sketch.updateTexts();
        for (int i = 0; i < p.cons.size(); ++i) {
            int before = p.sk.sketch.constraints.size();
            if (cv.convert(p.cons[i], i) && p.sk.sketch.constraints.size() > before)
                consIndexToId[name][i] = p.sk.sketch.constraints.last().id;
        }
    }
    // Pass 2: formulas. References to dimensions of this or another sketch in the file
    // (".Constraints.x", "Sketch001.Constraints.x", "<<label>>.Constraints.x") become plain "x":
    // everything imported ends up in one sketch, where names are global.
    QHash<QString, QStringList> usedBy;   // sketch -> names its formulas use
    QSet<QString> allNames;
    // FreeCAD refers to dimensions by path, so a dimension may be called "e", "m" or "pi"; here names
    // stand alone in formulas, where those mean the constant or a unit: rename them ("e" -> "e_").
    QHash<QString, QHash<QString, QString>> fixedNames;   // sketch -> old -> new
    {
        QSet<QString> used;
        for (const QString &name : order)
            for (const Constraint &c : found[name].sk.sketch.constraints) if (!c.name.isEmpty()) used.insert(c.name);
        for (const QString &name : order)
            for (Constraint &c : found[name].sk.sketch.constraints) {
                if (c.name.isEmpty() || Expr::isValidName(c.name)) continue;
                QString n = c.name;
                n.replace(QRegularExpression("[^A-Za-z0-9_.]"), "_");
                if (n.isEmpty() || n[0].isDigit()) n.prepend('_');
                while (!Expr::isValidName(n) || used.contains(n)) n += '_';
                used.insert(n);
                fixedNames[name][c.name] = n;
                found[name].sk.log << QString("dimension '%1' renamed to '%2' ('%1' means something else in formulas)").arg(c.name, n);
                c.name = n;
            }
    }
    for (const QString &name : order)
        for (const Constraint &c : found[name].sk.sketch.constraints) if (c.isDimensional() && !c.name.isEmpty()) allNames.insert(c.name);
    for (const QString &name : order) {
        Pending &p = found[name];
        for (const auto &[path, expr] : p.exprs) {
            static const QRegularExpression byName("^\\.?Constraints\\.(\\w+)$"), byIndex("^\\.?Constraints\\[(\\d+)\\]$");
            Constraint *target = nullptr;
            if (auto m = byName.match(path); m.hasMatch()) {
                const QString want = fixedNames[name].value(m.captured(1), m.captured(1));
                for (Constraint &c : p.sk.sketch.constraints) { if (c.name == want) target = &c; }
            }
            else if (auto mi = byIndex.match(path); mi.hasMatch() && consIndexToId[name].contains(mi.captured(1).toInt()))
                target = p.sk.sketch.findConstraint(consIndexToId[name][mi.captured(1).toInt()]);
            if (!target) { if (path.contains("Constraints")) p.sk.log << "formula on " + path + ": constraint not imported"; continue; }
            QString e;   // "...Constraints.x" -> "x" (renamed if it had to be); "Constraints[i]" -> its name
            {
                static const QRegularExpression ref("(<<[^>]*>>|\\b\\w+)?\\.?Constraints(?:\\.(\\w+)|\\[(\\d+)\\])");
                qsizetype last = 0;
                for (auto it = ref.globalMatch(expr); it.hasNext();) {
                    const auto m = it.next();
                    QString owner = m.captured(1);   // the sketch the name belongs to (this one if none)
                    if (owner.startsWith("<<")) owner = owner.mid(2, owner.size() - 4);
                    QString sketchOf = name;   // the sketch the reference is in
                    for (const QString &sk : order) if (!owner.isEmpty() && (sk == owner || found[sk].sk.label == owner)) sketchOf = sk;
                    QString nm = m.captured(2);
                    if (nm.isEmpty()) {   // by index: the dimension's name, giving it one if it has none
                        Constraint *byIdx = consIndexToId[sketchOf].contains(m.captured(3).toInt())
                            ? found[sketchOf].sk.sketch.findConstraint(consIndexToId[sketchOf][m.captured(3).toInt()]) : nullptr;
                        if (byIdx && byIdx->name.isEmpty()) {
                            QString n = found[sketchOf].sk.label + "_c" + m.captured(3);
                            n.replace(QRegularExpression("[^A-Za-z0-9_.]"), "_");
                            if (n[0].isDigit()) n.prepend('_');
                            while (allNames.contains(n)) n += '_';
                            byIdx->name = n;
                            allNames.insert(n);
                            found[sketchOf].sk.log << QString("dimension %1 named '%2' (a formula uses it)").arg(m.captured(3), n);
                        }
                        nm = byIdx ? byIdx->name : QString("Constraints[%1]").arg(m.captured(3));
                    } else if (fixedNames[sketchOf].contains(nm)) nm = fixedNames[sketchOf][nm];
                    e += expr.mid(last, m.capturedStart() - last) + nm;
                    last = m.capturedEnd();
                }
                e += expr.mid(last);
            }
            if (!target->isDimensional()) continue;
            // spreadsheet cells, variable sets, other objects' values -> parameters
            const int madeBefore = values.made.size();
            QString why, rewritten;
            if (!values.rewrite(e, QString(), &rewritten, &why)) {
                p.sk.log << QString("formula '%1' on %2: %3; kept its current value").arg(expr, path, why);
                continue;
            }
            QSet<QString> known = allNames;
            for (const Parameter &q : values.made) known.insert(q.name);
            bool resolvable = true;
            for (const QString &nm : Expr::names(rewritten)) if (!known.contains(nm)) resolvable = false;
            if (!resolvable) {
                p.sk.log << QString("formula '%1' on %2 uses names this import can't find; kept its current value").arg(expr, path);
                continue;
            }
            target->expression = rewritten;
            (void)madeBefore;
            usedBy[name] += Expr::names(rewritten);
        }
        // the parameters this sketch's formulas need (directly or through other cells)
        QSet<QString> need;
        std::function<void(const QString &)> pull = [&](const QString &nm) {
            for (const Parameter &q : values.made)
                if (q.name == nm && !need.contains(nm)) { need.insert(nm); for (const QString &d : Expr::names(q.expression)) pull(d); }
        };
        for (const QString &nm : usedBy[name]) pull(nm);
        for (const Parameter &q : values.made) if (need.contains(q.name)) p.sk.sketch.parameters << q;
        for (const QString &note : values.notes)
            if (need.contains(note.section(':', 0, 0))) p.sk.log << note;
        sketches->push_back(p.sk);
    }
    if (sketches->isEmpty()) { *error = "No sketches found in this file."; return false; }
    return true;
}

bool addFreeCADConstraint(Sketch &sk, int type, double value, int f, int fp, int s, int sp, int t, int tp, QString *why)
{
    FcSketch tmp;
    tmp.sketch = sk;
    Converter cv(tmp);
    int maxId = 0;
    for (const Geo &g : sk.geometry) maxId = std::max(maxId, g.id);
    for (int i = 0; i < maxId; ++i) { RawGeo rg; rg.id = i + 1; rg.ok = sk.find(i + 1) != nullptr; cv.geoMap << rg; }
    RawCons r;
    r.type = type; r.value = value; r.f = f; r.fp = fp; r.s = s; r.sp = sp; r.t = t; r.tp = tp;
    if (!cv.convert(r, int(sk.constraints.size()))) { if (why) *why = tmp.log.value(tmp.log.size() - 1); return false; }
    sk = tmp.sketch;
    return true;
}

void mergeImported(Sketch &target, const FcSketch &src, QStringList *log)
{
    // New group named after the sketch.
    int gid = 1;
    for (const Group &g : target.groups) gid = std::max(gid, g.id + 1);
    if (target.geometry.isEmpty() && target.groups.size() == 1 && target.groups[0].name == "Sketch" && target.constraints.isEmpty()) {
        target.groups.clear(); gid = 1;   // empty document: replace the default group
    }
    target.groups.push_back(Group{gid, src.label});

    QHash<int, int> idMap;
    for (Geo g : src.sketch.geometry) {
        int old = g.id;
        g.group = gid;
        idMap[old] = target.add(g);
    }
    for (auto it = idMap.begin(); it != idMap.end(); ++it)   // texts follow their (renumbered) handles
        if (Geo *t = target.find(it.value()); t && t->type == Geo::Text && t->textHandle) t->textHandle = idMap.value(t->textHandle, 0);
    // Rename dimensions that clash with existing names.
    QSet<QString> taken;
    for (const Constraint &c : target.constraints) if (!c.name.isEmpty()) taken.insert(c.name);
    for (const Parameter &p : target.parameters) taken.insert(p.name);
    QHash<QString, QString> rename;
    // Parameters from spreadsheets / variable sets: one copy when several sketches use the same cell;
    // a different value under the same name gets a new name.
    {
        QHash<QString, QString> pr;
        auto replaceName = [](QString e, const QHash<QString, QString> &map) {
            for (auto it = map.begin(); it != map.end(); ++it)
                e.replace(QRegularExpression("(?<![\\w.])" + QRegularExpression::escape(it.key()) + "(?![\\w.])"), it.value());
            return e;
        };
        for (const Parameter &q : src.sketch.parameters) {
            const Parameter *same = nullptr;
            for (const Parameter &t : target.parameters) if (t.name == q.name) same = &t;
            const bool clashDim = std::any_of(target.constraints.begin(), target.constraints.end(), [&](const Constraint &c) { return c.name == q.name; });
            if (same && same->expression == replaceName(q.expression, pr)) continue;   // already there
            if (same || clashDim) {
                int k = 2;
                while (taken.contains(q.name + "_" + QString::number(k))) ++k;
                pr[q.name] = q.name + "_" + QString::number(k);
            }
        }
        for (Parameter q : src.sketch.parameters) {
            const QString name = pr.value(q.name, q.name);
            if (std::any_of(target.parameters.begin(), target.parameters.end(), [&](const Parameter &t) { return t.name == name; })) continue;
            q.name = name;
            q.expression = replaceName(q.expression, pr);
            target.parameters << q;
            taken.insert(name);
        }
        for (auto it = pr.begin(); it != pr.end(); ++it) {
            rename[it.key()] = it.value();
            if (log) *log << QString("parameter '%1' renamed to '%2' (that name was already used with a different value)").arg(it.key(), it.value());
        }
    }
    for (const Constraint &c : src.sketch.constraints)
        if (!c.name.isEmpty() && taken.contains(c.name) && !rename.contains(c.name)) rename[c.name] = src.label + "." + c.name;

    for (Constraint c : src.sketch.constraints) {
        for (Ref &r : c.refs) if (!isAxis(r.geo)) r.geo = idMap.value(r.geo);
        if (rename.contains(c.name)) c.name = rename[c.name];
        for (auto it = rename.begin(); it != rename.end(); ++it)
            c.expression.replace(QRegularExpression("(?<![\\w.])" + QRegularExpression::escape(it.key()) + "(?![\\w.])"), it.value());
        double v = c.value;
        int id = target.addConstraint(c);
        if (Constraint *k = target.findConstraint(id)) k->value = v;   // keep the stored value
    }
    // Formulas that refer to dimensions which aren't in the target (another sketch that wasn't
    // imported): keep the value, drop the formula, and say so.
    target.evaluateExpressions();
    for (Constraint &c : target.constraints) {
        if (c.expression.isEmpty()) continue;
        QStringList missing;
        for (const QString &n : Expr::names(c.expression)) { double v; if (!target.lookupName(n, &v)) missing << n; }
        if (!missing.isEmpty() && log)
            *log << QString("formula '%1' uses %2, which isn't in this sketch (import that sketch too); kept the value")
                        .arg(c.expression, missing.join(", "));
        if (!missing.isEmpty()) c.expression.clear();
    }
    if (!rename.isEmpty() && log)
        for (auto it = rename.begin(); it != rename.end(); ++it)
            if (!std::any_of(target.parameters.begin(), target.parameters.end(), [&](const Parameter &q) { return q.name == it.value(); }))
                *log << QString("renamed dimension '%1' to '%2' (name already used)").arg(it.key(), it.value());
}
