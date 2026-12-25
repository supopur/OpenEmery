#include "oe/render/ray_ao.hpp"

#include "oe/model/map.hpp"
#include "oe/render/math.hpp"
#include "oe/render/ray_shared.h"
#include "oe/render/terrain.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace oe::render {
namespace {

constexpr std::uint32_t kTileSide = 32;      // cells
constexpr std::uint32_t kSamples = 16;       // rays per cell
constexpr float kRadius = 800.0f;            // world units a ray reaches
constexpr float kFalloff = 240.0f;           // a hit this far counts half
constexpr float kLift = 4.0f;                // ray origins above the ground
constexpr float kMinStep = 16.0f;            // finer cells add nothing
constexpr std::uint32_t kMinSide = 64;

bool finite(float v) {
    return std::abs(v) < 1e9f;
}

} // namespace

bool RayOcclusion::reset(const model::Heightfield& t, std::uint32_t max_side) {
    clear();
    if (t.width < 2 || t.height < 2 || t.heights.size() != std::size_t{t.width} * t.height ||
        !(t.spacing > 0) || !finite(t.origin.x) || !finite(t.origin.y) || max_side < kMinSide) {
        return false;
    }
    const float extent = t.spacing * static_cast<float>(std::max(t.width, t.height) - 1);
    if (!finite(extent)) {
        return false;
    }
    const auto wanted = static_cast<std::uint32_t>(std::min(extent / kMinStep, 65536.0f)) + 1u;
    const std::uint32_t side =
        (std::clamp(wanted, kMinSide, max_side) / kTileSide) * kTileSide;
    side_ = side;
    tiles_ = side / kTileSide;
    step_ = extent / static_cast<float>(side - 1);
    origin_ = t.origin;
    cells_.resize(std::size_t{side} * side);
    for (std::uint32_t y = 0; y < side; ++y) {
        for (std::uint32_t x = 0; x < side; ++x) {
            const float h = terrain_height(t, origin_.x + static_cast<float>(x) * step_,
                                           origin_.y + static_cast<float>(y) * step_)
                                .value_or(0.0f);
            cells_[std::size_t{y} * side + x] = {finite(h) ? h : 0.0f, 0.0f};
        }
    }
    dirty_.assign(std::size_t{tiles_} * tiles_, 1);
    dirty_count_ = tiles_ * tiles_;
    return true;
}

void RayOcclusion::clear() {
    side_ = tiles_ = dirty_count_ = 0;
    step_ = 0;
    cells_.clear();
    dirty_.clear();
    statics_.clear();
}

void RayOcclusion::mark(Vec4 sphere) {
    if (!side_) {
        return;
    }
    const float reach = sphere.w + kRadius;
    const float tile = step_ * static_cast<float>(kTileSide);
    const auto last = static_cast<float>(tiles_ - 1);
    const auto index = [&](float at) {
        return static_cast<std::uint32_t>(std::clamp(std::floor(at / tile), 0.0f, last));
    };
    if (!finite(sphere.x) || !finite(sphere.y) || !finite(reach)) {
        return;
    }
    const std::uint32_t x0 = index(sphere.x - reach - origin_.x), x1 = index(sphere.x + reach - origin_.x);
    const std::uint32_t y0 = index(sphere.y - reach - origin_.y), y1 = index(sphere.y + reach - origin_.y);
    for (std::uint32_t y = y0; y <= y1; ++y) {
        for (std::uint32_t x = x0; x <= x1; ++x) {
            auto& dirty = dirty_[std::size_t{y} * tiles_ + x];
            if (!dirty) {
                dirty = 1;
                ++dirty_count_;
            }
        }
    }
}

void RayOcclusion::set_statics(std::vector<RayStaticItem>& items) {
    std::sort(items.begin(), items.end(),
              [](const RayStaticItem& a, const RayStaticItem& b) { return a.key < b.key; });
    std::size_t a = 0, b = 0;
    while (a < statics_.size() || b < items.size()) {
        if (b == items.size() || (a < statics_.size() && statics_[a].key < items[b].key)) {
            mark(statics_[a++].sphere);
        } else if (a == statics_.size() || items[b].key < statics_[a].key) {
            mark(items[b++].sphere);
        } else {
            ++a;
            ++b;
        }
    }
    statics_.swap(items);
}

bool RayOcclusion::bake(std::uint32_t tiles, Vec3 centre, const RayDistances& distances) {
    const float tile = step_ * static_cast<float>(kTileSide);
    for (std::uint32_t done = 0; done < tiles && dirty_count_ > 0; ++done) {
        std::size_t best = dirty_.size();
        float nearest = 0;
        for (std::size_t i = 0; i < dirty_.size(); ++i) {
            if (!dirty_[i]) {
                continue;
            }
            const float dx = origin_.x + (static_cast<float>(i % tiles_) + 0.5f) * tile - centre.x;
            const float dy = origin_.y + (static_cast<float>(i / tiles_) + 0.5f) * tile - centre.y;
            const float d = dx * dx + dy * dy;
            if (best == dirty_.size() || d < nearest) {
                best = i;
                nearest = d;
            }
        }
        if (best == dirty_.size()) {
            dirty_count_ = 0;
            break;
        }
        const std::uint32_t x0 = static_cast<std::uint32_t>(best % tiles_) * kTileSide;
        const std::uint32_t y0 = static_cast<std::uint32_t>(best / tiles_) * kTileSide;
        const std::size_t count = std::size_t{kTileSide} * kTileSide * kSamples;
        origins_.resize(count);
        directions_.resize(count);
        distances_.resize(count);
        std::size_t ray = 0;
        for (std::uint32_t y = y0; y < y0 + kTileSide; ++y) {
            for (std::uint32_t x = x0; x < x0 + kTileSide; ++x) {
                const Vec3 from{origin_.x + static_cast<float>(x) * step_,
                                origin_.y + static_cast<float>(y) * step_,
                                cells_[std::size_t{y} * side_ + x].x + kLift};
                // Cosine-weighted directions on the upper hemisphere (golden angle).
                for (std::uint32_t s = 0; s < kSamples; ++s, ++ray) {
                    const float u = (static_cast<float>(s) + 0.5f) / static_cast<float>(kSamples);
                    const float angle = static_cast<float>(s) * std::numbers::pi_v<float> * 0.763932f;
                    const float r = std::sqrt(u);
                    origins_[ray] = from;
                    directions_[ray] = {std::cos(angle) * r, std::sin(angle) * r, std::sqrt(1 - u)};
                }
            }
        }
        if (!distances(origins_, directions_, kRadius, distances_)) {
            return false;
        }
        ray = 0;
        for (std::uint32_t y = y0; y < y0 + kTileSide; ++y) {
            for (std::uint32_t x = x0; x < x0 + kTileSide; ++x) {
                float blocked = 0;
                for (std::uint32_t s = 0; s < kSamples; ++s, ++ray) {
                    if (distances_[ray] >= 0) {
                        blocked += 1 / (1 + distances_[ray] / kFalloff);
                    }
                }
                cells_[std::size_t{y} * side_ + x].y = blocked / static_cast<float>(kSamples);
            }
        }
        dirty_[best] = 0;
        --dirty_count_;
    }
    return true;
}

} // namespace oe::render
