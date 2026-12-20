#include "oe/render/ssr.hpp"

#include "oe/render/graphics_settings.hpp"

#include <algorithm>

namespace oe::render {

const char* to_string(SsrQuality quality) {
    switch (quality) {
    case SsrQuality::Off:
        return "off";
    case SsrQuality::Low:
        return "low";
    case SsrQuality::Medium:
        return "medium";
    case SsrQuality::High:
        return "high";
    }
    return "off";
}

std::optional<SsrQuality> parse_ssr_quality(std::string_view text) {
    for (const SsrQuality q : {SsrQuality::Off, SsrQuality::Low, SsrQuality::Medium, SsrQuality::High}) {
        if (text == to_string(q)) {
            return q;
        }
    }
    return std::nullopt;
}

SsrParams ssr_params(SsrQuality quality, std::uint32_t surfaces) {
    SsrParams p;
    p.surfaces = surfaces & kSsrAllSurfaces;
    p.enabled = quality != SsrQuality::Off && p.surfaces != 0;
    // Costs (D-129): Low and Medium trace a quarter-size texture with no history (the trace and the
    // composite); High traces half size and keeps a history (a jittered pixel, one more pass).
    switch (quality) {
    case SsrQuality::Off:
    case SsrQuality::Low:
        p.divide = 4;
        p.max_steps = 10;
        p.max_distance = 3000;
        p.history = 0;
        break;
    case SsrQuality::Medium:
        p.divide = 4;
        p.max_steps = 16;
        p.max_distance = 5000;
        p.history = 0;
        break;
    case SsrQuality::High:
        p.divide = 2;
        p.max_steps = 24;
        p.max_distance = 8000;
        p.history = 0.8f;
        break;
    }
    return p;
}

SsrParams ssr_params(const ReflectionSettings& s) {
    std::uint32_t surfaces = 0;
    surfaces |= s.wet_ground ? kSsrWetGround : 0u;
    surfaces |= s.water ? kSsrWater : 0u;
    surfaces |= s.glass ? kSsrGlass : 0u;
    surfaces |= s.car_paint ? kSsrCarPaint : 0u;
    return ssr_params(s.quality, surfaces);
}

SsrSize ssr_size(const SsrParams& params, std::uint32_t frame_width, std::uint32_t frame_height) {
    const std::uint32_t divide = std::clamp<std::uint32_t>(params.divide, 1, 4);
    SsrSize size;
    size.width = std::max<std::uint32_t>(frame_width / divide, 1);
    size.height = std::max<std::uint32_t>(frame_height / divide, 1);
    return size;
}

} // namespace oe::render
