// Shim: Base/Tools.h - only what planegcs uses (FreeCAD 26.3: Base::TimeElapsed for debug timing)
#ifndef BASE_TOOLS_H
#define BASE_TOOLS_H

#include <chrono>

namespace Base {

class TimeElapsed {
public:
    TimeElapsed() : t(std::chrono::steady_clock::now()) {}
    static double diffTimeF(const TimeElapsed &a, const TimeElapsed &b)
    {
        return std::chrono::duration<double>(b.t - a.t).count();
    }
private:
    std::chrono::steady_clock::time_point t;
};

} // namespace Base

#endif // BASE_TOOLS_H
