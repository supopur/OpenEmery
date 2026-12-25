#pragma once
// Ray tracing settings and the sky occlusion grid.

#include "oe/core/math.hpp"

#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace oe::model {
struct Heightfield;
}

namespace oe::render {

enum class RayMode : std::uint8_t { Off, Cpu, Gpu };
enum class RayQuality : std::uint8_t { Low, Medium, High };

struct RaySettings {
    RayMode mode = RayMode::Off;
    RayQuality quality = RayQuality::Medium;
    // Off by default: at the traced resolution the sun shadow is coarser than the shadow maps and
    // smears thin things into blobs.
    bool shadows = false;
    bool reflections = true;
    bool indirect = true;
    bool emergency = true;
    bool sky_occlusion = true;
    bool operator==(const RaySettings&) const = default;
};

// A standing instance as the occlusion bake sees it: a change of one dirties the cells around it.
struct RayStaticItem {
    std::uint64_t key = 0; // the mesh and its transform
    Vec4 sphere;           // world centre and radius
};

// One occlusion ray from above the ground; `distance` receives the hit distance, or a negative
// value for a miss, per ray.
using RayDistances =
    std::function<bool(std::span<const Vec3> origins, std::span<const Vec3> directions, float range,
                       std::span<float> distance)>;

// Sky occlusion of the ground on a square world-space grid, traced against the standing scenery
// a few tiles at a time, so that a change to the scenery (fire, demolition) is baked again where
// it happened. Each cell holds the ground's height and the fraction of the sky that is blocked.
class RayOcclusion {
  public:
    // Makes the grid for `terrain`, every tile to be baked. `max_side` bounds the cells a side.
    bool reset(const model::Heightfield& terrain, std::uint32_t max_side);
    void clear();
    bool empty() const { return side_ == 0; }
    // Dirties the tiles around what appeared or went since the last call.
    void set_statics(std::vector<RayStaticItem>& items);
    // Bakes up to `tiles` dirty tiles, those near `centre` first. False if tracing failed.
    bool bake(std::uint32_t tiles, Vec3 centre, const RayDistances& distances);
    std::uint32_t dirty_tiles() const { return dirty_count_; }
    std::uint32_t side() const { return side_; }
    float step() const { return step_; }
    Vec2 origin() const { return origin_; }
    const std::vector<Vec2>& cells() const { return cells_; }

  private:
    void mark(Vec4 sphere);
    std::uint32_t side_ = 0, tiles_ = 0, dirty_count_ = 0;
    float step_ = 0;
    Vec2 origin_{};
    std::vector<Vec2> cells_;
    std::vector<std::uint8_t> dirty_;
    std::vector<RayStaticItem> statics_; // sorted by key
    std::vector<Vec3> origins_, directions_;
    std::vector<float> distances_;
};

} // namespace oe::render
