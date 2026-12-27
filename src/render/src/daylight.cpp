#include "oe/render/daylight.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace oe::render {

namespace {

constexpr double kDay = 86400.0;

// One texel row position (between two rows, wrapping over midnight), one column: display RGB 0..1.
Vec3 sample(const model::Image& g, std::uint32_t x, double row) {
    const double at = row - 0.5; // texel centres
    const double low = std::floor(at);
    const auto frac = static_cast<float>(at - low);
    const auto wrap = [&](double r) {
        const auto h = static_cast<long long>(g.height);
        return static_cast<std::uint32_t>(((static_cast<long long>(r) % h) + h) % h);
    };
    const auto texel = [&](std::uint32_t y) {
        const std::uint8_t* p = g.rgba.data() + (std::size_t{y} * g.width + x) * 4;
        return Vec3{p[0] / 255.0f, p[1] / 255.0f, p[2] / 255.0f};
    };
    return texel(wrap(low)) * (1 - frac) + texel(wrap(low + 1)) * frac;
}

// The original's "times 2" of display values, as a linear multiplier.
Vec3 to_irradiance(const Vec3& display) {
    const auto f = [](float v) { return std::pow(2 * v, 2.2f); };
    return {f(display.x), f(display.y), f(display.z)};
}

} // namespace

DaylightColumns daylight_at(const model::Image& gradient, double seconds) {
    double day = std::fmod(seconds, kDay);
    day = day < 0 ? day + kDay : day;
    const double row = day / kDay * gradient.height;
    DaylightColumns out{};
    for (std::uint32_t i = 0; i < kDaylightColumns; ++i) {
        const auto x = static_cast<std::uint32_t>(std::lround(
            static_cast<double>(i) / (kDaylightColumns - 1) * static_cast<double>(gradient.width - 1)));
        out[i] = to_irradiance(sample(gradient, x, row));
    }
    return out;
}

model::DayCycle day_cycle(const model::Image& gradient) {
    const auto brightness = [&](std::uint32_t y) {
        const std::uint8_t* p =
            gradient.rgba.data() + (std::size_t{y} * gradient.width + gradient.width - 1) * 4;
        return static_cast<float>(std::max({p[0], p[1], p[2]}));
    };
    constexpr float kHalf = 127.5f;
    model::DayCycle cycle;
    for (std::uint32_t y = 0; y + 1 < gradient.height; ++y) {
        const float a = brightness(y), b = brightness(y + 1);
        if ((a > kHalf) == (b > kHalf)) {
            continue;
        }
        const float row = static_cast<float>(y) + 0.5f + (kHalf - a) / (b - a);
        const float at = row / static_cast<float>(gradient.height) * static_cast<float>(kDay);
        (b > kHalf ? cycle.night_to : cycle.night_from) = at;
    }
    return cycle;
}

model::DayCycle sun_cycle(const model::Image& gradient) {
    model::DayCycle cycle;
    cycle.night_to = 6.5f * 3600;
    cycle.night_from = 19.5f * 3600;
    if (gradient.width == 0 || gradient.height < 4 ||
        gradient.rgba.size() < std::size_t{gradient.width} * gradient.height * 4) {
        return cycle;
    }
    constexpr int kSamples = 288; // five minutes
    std::array<float, kSamples> light{};
    for (int i = 0; i < kSamples; ++i) {
        const Vec3 c = sample(gradient, gradient.width - 1, (i + 0.5) / kSamples * gradient.height);
        light[static_cast<std::size_t>(i)] = std::max({c.x, c.y, c.z});
    }
    const auto [low, high] = std::minmax_element(light.begin(), light.end());
    if (*high - *low < 0.1f) {
        return cycle; // the same light all day
    }
    const float threshold = *low + 0.25f * (*high - *low);
    const auto hour = [](int i) { return static_cast<float>(i) * 24.0f / kSamples; };
    int rise = kSamples / 2, set = kSamples / 2;
    while (rise > 0 && light[static_cast<std::size_t>(rise)] > threshold) {
        --rise;
    }
    while (set < kSamples - 1 && light[static_cast<std::size_t>(set)] > threshold) {
        ++set;
    }
    cycle.night_to = std::clamp(hour(rise), 4.0f, 9.0f) * 3600;
    cycle.night_from = std::clamp(hour(set), 16.0f, 22.5f) * 3600;
    return cycle;
}

void apply_daylight(FrameParams& frame, const model::Image& gradient, double seconds) {
    frame.daylight = daylight_at(gradient, seconds);
    frame.daylight_on = true;
    const DaylightColumns noon = daylight_at(gradient, kDay / 2);
    const Vec3 away = frame.daylight[2], sunlit = frame.daylight[kDaylightColumns - 1];
    for (std::uint32_t i = 0; i < frame.light_count && i < kMaxLights; ++i) {
        if (frame.lights[i].type == Light::Type::Directional) {
            frame.lights[i].color = {std::max(sunlit.x - away.x, 0.0f), std::max(sunlit.y - away.y, 0.0f),
                                     std::max(sunlit.z - away.z, 0.0f)};
            break;
        }
    }
    frame.sky_ambient = away;
    frame.ground_ambient = frame.daylight[1];
    const auto dim = [](float now, float at_noon) { return at_noon > 0 ? std::min(now / at_noon, 1.0f) : 1.0f; };
    constexpr std::uint32_t kMid = 5;
    frame.background = {frame.background.x * dim(frame.daylight[kMid].x, noon[kMid].x),
                        frame.background.y * dim(frame.daylight[kMid].y, noon[kMid].y),
                        frame.background.z * dim(frame.daylight[kMid].z, noon[kMid].z)};
}

} // namespace oe::render
