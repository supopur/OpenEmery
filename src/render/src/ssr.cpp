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
    switch (quality) {
    case SsrQuality::Off:
    case SsrQuality::Low: // a quarter of the frame's height: soft, for a small GPU
        p.divide = 4;
        p.max_steps = 20;
        p.hiz_levels = 4;
        p.max_distance = 4000;
        p.history = 0.85f;
        break;
    case SsrQuality::Medium:
        p.divide = 2;
        p.max_steps = 32;
        p.hiz_levels = 5;
        p.max_distance = 6000;
        p.history = 0.8f;
        break;
    case SsrQuality::High:
        p.divide = 2;
        p.max_steps = 48;
        p.hiz_levels = 5;
        p.max_distance = 9000;
        p.history = 0.75f;
        break;
    }
    return p;
}

SsrParams ssr_params(const ReflectionSettings& s) {
    std::uint32_t surfaces = 0;
    surfaces |= s.wet_ground ? kSsrWetGround : 0;
    surfaces |= s.water ? kSsrWater : 0;
    surfaces |= s.glass ? kSsrGlass : 0;
    surfaces |= s.car_paint ? kSsrCarPaint : 0;
    return ssr_params(s.quality, surfaces);
}

std::uint32_t ssr_level_size(std::uint32_t level0, std::uint32_t level) {
    return std::max<std::uint32_t>(1, (level0 + (1u << level) - 1) >> level);
}

SsrSize ssr_size(const SsrParams& params, std::uint32_t frame_width, std::uint32_t frame_height) {
    const std::uint32_t divide = std::clamp<std::uint32_t>(params.divide, 1, 4);
    SsrSize size;
    size.width = std::max<std::uint32_t>(frame_width / divide, 1);
    size.height = std::max<std::uint32_t>(frame_height / divide, 1);
    // A level is worth having while its cells are still smaller than the trace's texture.
    const std::uint32_t most = std::clamp<std::uint32_t>(params.hiz_levels, 1, kSsrMaxHizLevels);
    size.levels = 1;
    while (size.levels < most && (size.width >> size.levels) > 0 && (size.height >> size.levels) > 0) {
        ++size.levels;
    }
    return size;
}

} // namespace oe::render
