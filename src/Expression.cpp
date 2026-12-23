// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#include "Expression.h"
#include <QHash>
#include <QRegularExpression>
#include <cmath>

namespace Expr {
namespace {

const QHash<QString, double> kUnits = {
    {"mm", 1}, {"cm", 10}, {"m", 1000}, {"in", 25.4}, {"ft", 304.8}, {"deg", 1}, {"rad", 180 / M_PI}, {"°", 1},
    // more of FreeCAD's units (its spreadsheets use them)
    {"um", 0.001}, {"µm", 0.001}, {"km", 1e6}, {"yd", 914.4}, {"mil", 0.0254}, {"thou", 0.0254}, {"dm", 100},
};
constexpr double kDeg = M_PI / 180;
bool isAngleUnit(const QString &u) { return u == "deg" || u == "rad" || u == "°"; }

// A value with its unit (FreeCAD's Quantity): powers of length and angle. A name the caller
// gives no unit for is "unknown": it matches anything, so nothing is checked against it.
struct Q {
    double v = 0;
    Unit u;
};

Unit mul(Unit a, Unit b, int sign = 1)
{
    if (!a.known || !b.known) return Unit::unknown();
    return Unit{a.length + sign * b.length, a.angle + sign * b.angle, true};
}

class Parser {
public:
    Parser(const QString &t, const Resolver &r, const UnitOf &uo) : s(t), resolve(r), unitOf(uo) {}

    bool run(double *out, QString *err, Unit *unit = nullptr)
    {
        Q v = cond();
        skip();
        if (ok && i < s.size()) fail(QString("unexpected '%1'").arg(s.mid(i, 8)));
        if (!ok) { *err = error; return false; }
        if (!std::isfinite(v.v)) { *err = "result is not a finite number"; return false; }
        *out = v.v;
        if (unit) *unit = v.u;
        return true;
    }
    QStringList seen;   // names encountered

private:
    const QString &s;
    const Resolver &resolve;
    const UnitOf &unitOf;
    int i = 0;
    bool ok = true;
    QString error;

    void fail(const QString &e) { if (ok) { ok = false; error = e; } }
    void skip() { while (i < s.size() && s[i].isSpace()) ++i; }
    bool eat(QChar c) { skip(); if (i < s.size() && s[i] == c) { ++i; return true; } return false; }
    static bool identStart(QChar c) { return c.isLetter() || c == '_'; }
    static bool identChar(QChar c) { return c.isLetterOrNumber() || c == '_' || c == '.'; }
    // FreeCAD: + - min max sum hypot ... need the same unit on both sides ("Unit mismatch")
    void same(const Q &a, const Q &b, const char *op)
    {
        if (a.u.known && b.u.known && !(a.u == b.u))
            fail(QString("units don't match: %1 %2 %3").arg(a.u.text(), QString::fromLatin1(op), b.u.text()));
    }
    static Q pick(const Q &a, const Q &b) { return Q{0, a.u.known ? a.u : b.u}; }

    QString ident()
    {
        skip();
        int b = i;
        if (i < s.size() && identStart(s[i])) while (i < s.size() && identChar(s[i])) ++i;
        return s.mid(b, i - b);
    }

    Q unitSuffix(Q v)
    {
        skip();
        if (i < s.size() && s[i] == QChar(0x00B0)) { ++i; return Q{v.v, mul(v.u, Unit{0, 1, true})}; }   // °
        int save = i;
        QString u = ident();
        if (kUnits.contains(u) && u != "°") {
            // a power of the unit belongs to it, as in FreeCAD: "16 mm^2" is 16 square mm
            int n = 1;
            const int at = i;
            skip();
            if (i < s.size() && s[i] == '^') {
                int j = i + 1;
                while (j < s.size() && s[j].isSpace()) ++j;
                int k = j;
                if (k < s.size() && s[k] == '-') ++k;
                int digits = k;
                while (digits < s.size() && s[digits].isDigit()) ++digits;
                if (digits > k) { n = s.mid(j, digits - j).toInt(); i = digits; }
                else i = at;
            } else i = at;
            const Unit one = isAngleUnit(u) ? Unit{0, n, true} : Unit{n, 0, true};
            return Q{v.v * std::pow(kUnits[u], n), mul(v.u, one)};
        }
        i = save;
        return v;
    }

    // a ? b : c (FreeCAD); only the chosen branch's errors count
    Q cond()
    {
        Q c = compare();
        if (!eat('?')) return c;
        const bool keepOk = ok; const QString keepErr = error;
        Q a = cond();
        const bool aOk = ok; const QString aErr = error;
        ok = keepOk; error = keepErr;
        if (!eat(':')) { fail("missing ':' after '?'"); return {}; }
        Q b = cond();
        const bool bOk = ok; const QString bErr = error;
        if (c.v != 0) { ok = aOk; error = aErr; return a; }
        ok = bOk; error = bErr;
        return b;
    }
    Q compare()   // FreeCAD: == != < > <= >= give 1 or 0 (no unit check)
    {
        Q v = expr();
        while (ok) {
            skip();
            auto two = [&](const char *op) { if (s.mid(i, 2) == QLatin1String(op)) { i += 2; return true; } return false; };
            auto res = [](bool b) { return Q{b ? 1.0 : 0.0, Unit{}}; };
            if (two("==")) v = res(v.v == expr().v);
            else if (two("!=")) v = res(v.v != expr().v);
            else if (two("<=")) v = res(v.v <= expr().v);
            else if (two(">=")) v = res(v.v >= expr().v);
            else if (eat('<')) v = res(v.v < expr().v);
            else if (eat('>')) v = res(v.v > expr().v);
            else break;
        }
        return v;
    }
    Q expr()
    {
        Q v = term();
        while (ok) {
            if (eat('+')) { Q b = term(); same(v, b, "+"); v = Q{v.v + b.v, pick(v, b).u}; }
            else if (eat('-')) { Q b = term(); same(v, b, "-"); v = Q{v.v - b.v, pick(v, b).u}; }
            else break;
        }
        return v;
    }
    Q term()
    {
        Q v = power();
        while (ok) {
            if (eat('*')) { Q b = power(); v = Q{v.v * b.v, mul(v.u, b.u)}; }
            else if (eat('/')) {
                Q d = power();
                if (d.v == 0) { fail("division by zero"); return {}; }
                v = Q{v.v / d.v, mul(v.u, d.u, -1)};
            } else break;
        }
        return v;
    }
    static Unit powUnit(Unit b, double e)
    {
        if (!b.known) return b;
        if (b.length == 0 && b.angle == 0) return b;
        if (e == std::round(e)) return Unit{int(b.length * e), int(b.angle * e), true};
        if (2 * e == std::round(2 * e) && b.length % 2 == 0 && b.angle % 2 == 0) return Unit{int(b.length * e), int(b.angle * e), true};
        return Unit::unknown();
    }
    Q power()
    {
        Q b = unary();
        if (eat('^')) { Q e = power(); return Q{std::pow(b.v, e.v), powUnit(b.u, e.v)}; }   // right associative
        return b;
    }
    Q unary()
    {
        if (eat('-')) { Q v = unary(); v.v = -v.v; return v; }
        if (eat('+')) return unary();
        return primary();
    }
    Q primary()
    {
        skip();
        if (i >= s.size()) { fail("unexpected end"); return {}; }
        if (eat('(')) {
            Q v = cond();
            if (!eat(')')) fail("missing ')'");
            return unitSuffix(v);
        }
        if (s[i].isDigit() || s[i] == '.') {
            int b = i;
            while (i < s.size() && (s[i].isDigit() || s[i] == '.')) ++i;
            if (i < s.size() && (s[i] == 'e' || s[i] == 'E') && i + 1 < s.size()
                && (s[i + 1].isDigit() || ((s[i + 1] == '-' || s[i + 1] == '+') && i + 2 < s.size() && s[i + 2].isDigit()))) {
                i += 2;
                while (i < s.size() && s[i].isDigit()) ++i;
            }
            bool good = false;
            double v = s.mid(b, i - b).toDouble(&good);
            if (!good) { fail("bad number '" + s.mid(b, i - b) + "'"); return {}; }
            return unitSuffix(Q{v, Unit{}});
        }
        QString name = ident();
        if (name.isEmpty()) { fail(QString("unexpected '%1'").arg(s[i])); return {}; }
        if (eat('(')) return call(name);
        if (name == "pi") return Q{M_PI, Unit{}};
        if (name == "e") return Q{M_E, Unit{}};
        seen << name;
        double v = 0;
        QString e;
        if (!resolve(name, &v, &e)) { fail(e.isEmpty() ? "unknown name '" + name + "'" : e); return {}; }
        return Q{v, unitOf ? unitOf(name) : Unit::unknown()};
    }
    Q call(const QString &f)
    {
        QVector<Q> a;
        if (!eat(')')) {
            do a << cond(); while (ok && (eat(',') || eat(';')));   // FreeCAD separates arguments with ';'
            if (!eat(')')) { fail("missing ')' after arguments of " + f); return {}; }
        }
        auto need = [&](int n) { if (a.size() != n) fail(QString("%1() takes %2 argument(s)").arg(f).arg(n)); return ok; };
        const Unit none{}, angle{0, 1, true};
        auto num = [](double v, Unit u = Unit{}) { return Q{v, u}; };
        auto allSame = [&] { for (int k = 1; k < a.size(); ++k) same(a[0], a[k], qPrintable(f + "(…)")); };
        if (f == "sin") return need(1) ? num(std::sin(a[0].v * kDeg)) : Q{};
        if (f == "cos") return need(1) ? num(std::cos(a[0].v * kDeg)) : Q{};
        if (f == "tan") return need(1) ? num(std::tan(a[0].v * kDeg)) : Q{};
        if (f == "asin") return need(1) ? num(std::asin(a[0].v) / kDeg, angle) : Q{};
        if (f == "acos") return need(1) ? num(std::acos(a[0].v) / kDeg, angle) : Q{};
        if (f == "atan") return need(1) ? num(std::atan(a[0].v) / kDeg, angle) : Q{};
        if (f == "atan2") { if (!need(2)) return {}; same(a[0], a[1], "atan2"); return num(std::atan2(a[0].v, a[1].v) / kDeg, angle); }
        if (f == "sqrt") { if (!need(1)) return {}; if (a[0].v < 0) { fail("sqrt of a negative number"); return {}; } return num(std::sqrt(a[0].v), powUnit(a[0].u, 0.5)); }
        if (f == "abs") return need(1) ? num(std::abs(a[0].v), a[0].u) : Q{};
        if (f == "round") return need(1) ? num(std::round(a[0].v), a[0].u) : Q{};
        if (f == "floor") return need(1) ? num(std::floor(a[0].v), a[0].u) : Q{};
        if (f == "ceil") return need(1) ? num(std::ceil(a[0].v), a[0].u) : Q{};
        if (f == "pow") return need(2) ? num(std::pow(a[0].v, a[1].v), powUnit(a[0].u, a[1].v)) : Q{};
        if (f == "hypot") { if (!need(2)) return {}; allSame(); return num(std::hypot(a[0].v, a[1].v), pick(a[0], a[1]).u); }
        if (f == "mod") { if (!need(2)) return {}; if (a[1].v == 0) { fail("mod by zero"); return {}; } return num(std::fmod(a[0].v, a[1].v), a[0].u); }
        if (f == "trunc") return need(1) ? num(std::trunc(a[0].v), a[0].u) : Q{};
        if (f == "exp") return need(1) ? num(std::exp(a[0].v)) : Q{};
        if (f == "log" || f == "log10") {
            if (!need(1)) return {};
            if (a[0].v <= 0) { fail(f + " of a number that isn't positive"); return {}; }
            return num(f == "log" ? std::log(a[0].v) : std::log10(a[0].v));
        }
        if (f == "sinh") return need(1) ? num(std::sinh(a[0].v)) : Q{};
        if (f == "cosh") return need(1) ? num(std::cosh(a[0].v)) : Q{};
        if (f == "tanh") return need(1) ? num(std::tanh(a[0].v)) : Q{};
        if (f == "cath") {   // FreeCAD: the other side of a right triangle, sqrt(a^2 - b^2)
            if (!need(2)) return {};
            allSame();
            if (std::abs(a[1].v) > std::abs(a[0].v)) { fail("cath(): the second side is longer than the first"); return {}; }
            return num(std::sqrt(a[0].v * a[0].v - a[1].v * a[1].v), pick(a[0], a[1]).u);
        }
        if (f == "sum" || f == "average" || f == "count") {   // FreeCAD's range functions (ranges are listed out)
            if (f == "count") return num(a.size());
            if (a.isEmpty()) { fail(f + "() needs arguments"); return {}; }
            allSame();
            double t = 0;
            Unit u = a[0].u;
            for (const Q &x : a) { t += x.v; if (!u.known) u = x.u; }
            return num(f == "sum" ? t : t / a.size(), u);
        }
        if (f == "min" || f == "max") {
            if (a.isEmpty()) { fail(f + "() needs arguments"); return {}; }
            allSame();
            Q v = a[0];
            for (const Q &x : a) if (f == "min" ? x.v < v.v : x.v > v.v) v.v = x.v;
            for (const Q &x : a) if (!v.u.known) v.u = x.u;
            return v;
        }
        (void)none;
        fail("unknown function '" + f + "'");
        return {};
    }
};

} // namespace

bool evaluate(const QString &text, const Resolver &resolve, double *value, QString *error, const UnitOf &unitOf, Unit *unit)
{
    if (text.trimmed().isEmpty()) { *error = "empty expression"; return false; }
    Parser p(text, resolve, unitOf);
    return p.run(value, error, unit);
}

QString Unit::text() const
{
    if (!known) return "?";
    if (length == 0 && angle == 0) return "(no unit)";
    QStringList parts;
    if (length) parts << (length == 1 ? QString("mm") : QString("mm^%1").arg(length));
    if (angle) parts << (angle == 1 ? QString("deg") : QString("deg^%1").arg(angle));
    return parts.join("·");
}

bool isPlainNumber(const QString &text, double *value)
{
    static const QRegularExpression re("^\\s*[-+]?(\\d+\\.?\\d*|\\.\\d+)([eE][-+]?\\d+)?\\s*(mm)?\\s*$");
    auto m = re.match(text);
    if (!m.hasMatch()) return false;
    QString t = text.trimmed();
    if (t.endsWith("mm")) t.chop(2);
    bool ok = false;
    *value = t.trimmed().toDouble(&ok);
    return ok;
}

QStringList names(const QString &text)
{
    Resolver any = [](const QString &, double *v, QString *) { *v = 1; return true; };
    const UnitOf noUnits;
    Parser p(text, any, noUnits);
    double v; QString e;
    p.run(&v, &e);
    return p.seen;
}

bool isValidName(const QString &name) { return nameProblem(name).isEmpty(); }

QString nameProblem(const QString &name)
{
    static const QRegularExpression re("^[A-Za-z_][A-Za-z0-9_.]*$");
    if (!re.match(name).hasMatch()) return "Use letters, digits, _ and . (starting with a letter or _).";
    // Built-in names: a parameter or dimension called "e" would be read as the constant e.
    if (name == "pi" || name == "e") return QString("'%1' is a built-in constant in formulas; pick another name.").arg(name);
    if (kUnits.contains(name)) return QString("'%1' is a unit in formulas; pick another name.").arg(name);
    return {};
}

} // namespace Expr
