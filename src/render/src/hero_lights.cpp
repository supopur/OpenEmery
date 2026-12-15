#include "oe/render/hero_lights.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>

namespace oe::render {
namespace {

constexpr float kFadeSeconds = 0.4f;
constexpr float kHeld = 0.8f;      // a chosen lamp counts as this much nearer: no flickering between two
constexpr float kLampReach = 4000; // lamps farther from the focus throw no shadows worth a tile
constexpr float kLampRange = 300;  // weaker lamps (bare coronas) neither
constexpr float kLampFov = 2.62f;  // 150 degrees, looking straight down
constexpr float kLampNear = 40;
constexpr float kSpotCos = 0.975f; // a searchlight's cone, 13 degrees from its axis
constexpr float kSpotRange = 5000;
constexpr float kSpotNear = 80;
// Irradiance about 1.2 at 1500 units (23 m).
constexpr float kSpotColor[3] = {2.5e6f, 2.7e6f, 3.0e6f};
constexpr std::uint64_t kSpotKey = 1ull << 40;

// Perspective with depth 0 (near) .. 1 (far), looking down -z of view space.
Mat4 perspective(float fov, float near_plane, float far_plane) {
    const float f = 1.0f / std::tan(fov / 2);
    Mat4 m;
    m.m[0] = {f, 0, 0, 0};
    m.m[1] = {0, f, 0, 0};
    m.m[2] = {0, 0, far_plane / (near_plane - far_plane), near_plane * far_plane / (near_plane - far_plane)};
    m.m[3] = {0, 0, -1, 0};
    return m;
}

} // namespace

const HeroFrame& HeroLights::prepare(InstanceSet& instances, std::span<const Searchlight> searchlights,
                                     std::span<const LampGpu> lamps, float lamp_strength, Vec3 focus,
                                     double dt, bool all, bool shadows) {
    if (!shadows) {
        lamp_strength = 0;
    }
    // The wanted lights: searchlights first, then the nearest lamps.
    struct Wanted {
        std::uint64_t key = 0;
        float distance = 0;
        std::size_t index = 0;
        bool spot = false;
    };
    std::array<Wanted, kMaxHeroLights> wanted{};
    std::uint32_t count = 0;
    const std::uint32_t most = std::min(limit, kMaxHeroLights);
    for (std::size_t i = 0; i < searchlights.size() && count < most; ++i) {
        wanted[count++] = {kSpotKey + searchlights[i].id, 0, i, true};
    }
    const std::uint32_t spots = count;
    for (std::size_t i = 0; lamp_strength > 0 && i < lamps.size(); ++i) {
        const LampGpu& l = lamps[i];
        float distance = std::hypot(l.position[0] - focus.x, l.position[1] - focus.y);
        if (l.range < kLampRange || distance > kLampReach) {
            continue;
        }
        const std::uint64_t key = i + 1;
        for (const Slot& s : slots_) {
            if (s.key == key && !s.spot) {
                distance *= kHeld;
            }
        }
        // Insert by distance after the searchlights.
        std::uint32_t at = count;
        while (at > spots && wanted[at - 1].distance > distance) {
            --at;
        }
        if (at >= most) {
            continue;
        }
        count = std::min(count + 1, most);
        for (std::uint32_t k = count - 1; k > at; --k) {
            wanted[k] = wanted[k - 1];
        }
        wanted[at] = {key, distance, i, false};
    }

    // Slots keep their light while it is wanted and fade out after.
    const float step = all ? 1.0f : static_cast<float>(dt) / kFadeSeconds;
    std::array<bool, kMaxHeroLights> placed{};
    for (Slot& s : slots_) {
        bool keep = false;
        for (std::uint32_t w = 0; s.key != 0 && w < count; ++w) {
            if (wanted[w].key == s.key && !placed[w]) {
                placed[w] = keep = true;
                if (wanted[w].spot) {
                    s.searchlight = searchlights[wanted[w].index];
                } else {
                    s.lamp = lamps[wanted[w].index];
                }
            }
        }
        s.weight = std::clamp(s.weight + (keep ? step : -step), 0.0f, 1.0f);
        if (!keep && s.weight <= 0) {
            s = {};
        }
    }
    for (std::uint32_t w = 0; w < count; ++w) {
        if (placed[w]) {
            continue;
        }
        for (Slot& s : slots_) {
            if (s.key == 0) {
                s.key = wanted[w].key;
                s.spot = wanted[w].spot;
                s.weight = std::min(step, 1.0f);
                if (s.spot) {
                    s.searchlight = searchlights[wanted[w].index];
                } else {
                    s.lamp = lamps[wanted[w].index];
                }
                break;
            }
        }
    }

    frame_.count = 0;
    for (const Slot& s : slots_) {
        if (s.key == 0 || s.weight <= 0 || (!s.spot && lamp_strength <= 0)) {
            continue;
        }
        const std::uint32_t i = frame_.count++;
        HeroLightGpu& g = frame_.lights[i];
        g = {};
        Vec3 at, to;
        Mat4 projection;
        if (s.spot) {
            at = s.searchlight.position;
            to = s.searchlight.target;
            const Vec3 d = normalize(to - at);
            projection = perspective(2 * std::acos(kSpotCos) + 0.04f, kSpotNear, kSpotRange);
            g.position[3] = kSpotRange;
            std::copy(kSpotColor, kSpotColor + 3, g.color);
            g.color[3] = kSpotCos;
            g.direction[0] = d.x;
            g.direction[1] = d.y;
            g.direction[2] = d.z;
            g.direction[3] = s.weight;
        } else {
            at = {s.lamp.position[0], s.lamp.position[1], s.lamp.position[2]};
            to = {at.x, at.y, at.z - 1};
            projection = perspective(kLampFov, kLampNear, std::max(s.lamp.range, 2 * kLampNear));
            g.position[3] = s.lamp.range;
            std::copy(s.lamp.color, s.lamp.color + 3, g.color);
            g.color[3] = -2;
            g.direction[2] = -1;
            g.direction[3] = s.weight * lamp_strength;
        }
        g.position[0] = at.x;
        g.position[1] = at.y;
        g.position[2] = at.z;

        ShadowRender& r = frame_.renders[i];
        r.x = (i % 2) * kHeroTile;
        r.y = (i / 2) * kHeroTile;
        r.width = r.height = kHeroTile;
        r.view_projection = projection * look_at(at, to, {0, 0, 1});
        CullFilter filter;
        filter.statics = s.spot;
        filter.shadow_casters = true;
        if (shadows) {
            instances.cull(frustum_from(r.view_projection), r.list, filter);
        } else {
            r.list.clear(); // an empty tile: nothing shaded
        }
        // Clip space to the tile of the atlas: u = x / 4 + .. , v downwards.
        const float u = 0.25f + 0.5f * static_cast<float>(i % 2),
                    v = 0.25f + 0.5f * static_cast<float>(i / 2);
        const auto& m = r.view_projection.m;
        for (std::size_t c = 0; c < 4; ++c) {
            g.matrix[0][c] = 0.25f * m[0][c] + u * m[3][c];
            g.matrix[1][c] = -0.25f * m[1][c] + v * m[3][c];
            g.matrix[2][c] = m[2][c];
            g.matrix[3][c] = m[3][c];
        }
    }
    return frame_;
}

} // namespace oe::render
