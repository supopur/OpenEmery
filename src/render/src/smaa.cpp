#include "oe/render/smaa.hpp"

namespace oe::render {

const char* to_string(SmaaQuality quality) {
    switch (quality) {
    case SmaaQuality::Off:
        return "off";
    case SmaaQuality::Low:
        return "low";
    case SmaaQuality::High:
        return "high";
    }
    return "off";
}

std::optional<SmaaQuality> parse_smaa_quality(std::string_view text) {
    if (text == "off") {
        return SmaaQuality::Off;
    }
    if (text == "low") {
        return SmaaQuality::Low;
    }
    if (text == "high") {
        return SmaaQuality::High;
    }
    return std::nullopt;
}

SmaaParams smaa_params(SmaaQuality quality) {
    SmaaParams p;
    switch (quality) {
    case SmaaQuality::Off:
        p.enabled = false;
        break;
    case SmaaQuality::Low: // the reference's SMAA_PRESET_MEDIUM
        p.enabled = true;
        p.threshold = 0.1f;
        p.max_search_steps = 8;
        p.max_search_steps_diag = 0;
        p.corner_rounding = 100;
        break;
    case SmaaQuality::High: // SMAA_PRESET_HIGH
        p.enabled = true;
        p.threshold = 0.1f;
        p.max_search_steps = 16;
        p.max_search_steps_diag = 8;
        p.corner_rounding = 25;
        break;
    }
    return p;
}

} // namespace oe::render
