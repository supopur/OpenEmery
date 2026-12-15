#pragma once

namespace oe::model {

// When a map counts as night, in seconds after midnight: from night_from until night_to the next
// morning. Legacy maps have no hours; they are derived from the map's time gradient
// (render::day_cycle), a working assumption until the original's are known.
struct DayCycle {
    float night_from = 18 * 3600.0f;
    float night_to = 7 * 3600.0f;

    bool is_night(double seconds_after_midnight) const {
        const auto t = static_cast<float>(seconds_after_midnight);
        return night_from > night_to ? t >= night_from || t < night_to : t >= night_from && t < night_to;
    }

    bool operator==(const DayCycle&) const = default;
};

} // namespace oe::model
