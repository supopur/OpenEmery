#pragma once

#include <chrono>
#include <cmath>

namespace oe::sim::detail {

using Clock = std::chrono::steady_clock;
inline double ms_since(Clock::time_point t) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
}

inline constexpr double kSecondsPerDay = 86400.0;
inline double wrap_time_of_day(double seconds) {
    if (!std::isfinite(seconds)) {
        return 0.0;
    }
    double s = std::fmod(seconds, kSecondsPerDay);
    if (s < 0.0) {
        s += kSecondsPerDay;
    }
    return s;
}

} // namespace oe::sim::detail
