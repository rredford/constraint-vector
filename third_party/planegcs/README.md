planegcs: FreeCAD's 2D geometric constraint solver (src/Mod/Sketcher/App/planegcs), LGPL-2.1-or-later.
Taken from the standalone extraction https://github.com/spookylukey/planegcs (v0.9.6, the PyPI `planegcs` package, = FreeCAD 1.1.2),
then updated to FreeCAD 26.3's planegcs (m30) by a three-way merge (base 1.1.2, ours, 26.3): signed point-line
distance and side-keeping line-circle/arc tangency, SolveStatus, solver changes. Built as C++23 (std::unreachable).
That extraction adds the `shims/` headers so it builds without FreeCAD (m30 added `shims/Base/Tools.h`: Base::TimeElapsed). Its Python/pybind wrapper is not included here.

Local changes (Constraint Vector): DogLegGaussStep::LeastNormSparseLdlt (sparse least-norm Gauss-Newton step) and System::skipDiagnosis, both for fast drags.
