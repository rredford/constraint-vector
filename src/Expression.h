// Constraint Vector - SPDX-License-Identifier: LGPL-2.1-or-later
// SPDX-FileCopyrightText: 2026 rredford
#pragma once
#include <QString>
#include <QStringList>
#include <functional>

// Small expression evaluator for dimensions and parameters (no external dependency).
//   numbers, + - * / ^ (right-assoc), unary -, parentheses
//   units after a number or ")": mm cm m in ft (lengths -> mm), deg rad (angles -> degrees)
//   constants: pi, e
//   more units (as FreeCAD): um µm dm km yd mil thou
//   functions: sin cos tan (degrees), asin acos atan atan2 (-> degrees), sqrt abs min max pow
//              round floor ceil hypot; as FreeCAD: mod trunc exp log log10 sinh cosh tanh cath
//              sum average count (arguments separated by ',' or ';')
//   comparisons == != < > <= >= (1 or 0) and a ? b : c
//   names: [A-Za-z_][A-Za-z0-9_.]* resolved through a callback (parameters, named dimensions)
namespace Expr {

using Resolver = std::function<bool(const QString &name, double *value, QString *error)>;

// Units, as FreeCAD's Quantity: powers of length (mm) and angle (deg). FreeCAD refuses + - min max
// sum hypot ... of different units ("2 mm + 3" is an error, "2 mm * 3" is not); a dimension's
// formula may end in any unit (FreeCAD does not compare it with the dimension's kind).
struct Unit {
    int length = 0, angle = 0;
    bool known = true;   // false: a name with no unit given (matches anything)
    static Unit unknown() { Unit u; u.known = false; return u; }
    bool operator==(const Unit &o) const { return length == o.length && angle == o.angle; }
    QString text() const;
};
// The unit of a name (a parameter: of its own formula; a named dimension: mm or deg). Without
// one, names are unknown and nothing is checked against them.
using UnitOf = std::function<Unit(const QString &name)>;

bool evaluate(const QString &text, const Resolver &resolve, double *value, QString *error,
              const UnitOf &unitOf = {}, Unit *unit = nullptr);
bool isPlainNumber(const QString &text, double *value);   // "12.5" / "-3" -> true
QStringList names(const QString &text);                   // identifiers the expression refers to
bool isValidName(const QString &name);
QString nameProblem(const QString &name);   // why a name can't be used (empty: it can)

}
