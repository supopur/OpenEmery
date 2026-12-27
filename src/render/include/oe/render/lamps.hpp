#pragma once
// The lamp map: the light of fixed lamps (street lamps, windows), baked once into a picture of
// the map seen from above (docs/presentation.md "Lights", "Static lights"). A renderer first draws
// the heights of the static scene from above, then works out each chunk's light on top of them,
// with what stands between a lamp and a place keeping it dark. Nothing here touches the GPU:
// LampMap says what to draw and bake each frame.

#include "oe/core/math.hpp"
#include "oe/render/culling.hpp"
#include "oe/render/instances.hpp"
#include "oe/render/shadows.hpp"

#include <cstdint>
#include <vector>

namespace oe::render {

inline constexpr float kLampTexel = 64;              // world units per light texel (about 1 m)
inline constexpr std::uint32_t kLampChunk = 32;      // light texels per side of a chunk
inline constexpr std::uint32_t kLampHeightScale = 2; // height texels per light texel and side
inline constexpr std::uint32_t kLampMaxSize = 1024;  // light texels per side at most

// A fixed lamp in world space (lamp_bake.frag).
struct LampGpu {
    float position[3] = {};
    float range = 0;
    float color[3] = {}; // linear, times intensity
    float pad = 0;
};
static_assert(sizeof(LampGpu) == 32);

// One chunk to bake: its rectangle of light texels, and its lamps in LampFrame::lamps.
struct LampChunk {
    std::uint32_t x = 0, y = 0, width = 0, height = 0;
    std::uint32_t first = 0, count = 0;
};

// What a renderer does for the lamp map in one frame.
struct LampFrame {
    std::uint32_t generation = 0;    // the textures belong to it: new when it changes
    std::uint32_t width = 0, height = 0; // light texels
    float origin[2] = {};            // world x, y of texel (0, 0)'s corner; rows grow with y
    float texel = kLampTexel;
    float bottom = 0, top = 1;       // heights are stored as (top - z) / (top - bottom)
    float strength = 0;              // how much of the map shows: 0 by day
    // Rectangles of height texels to draw with the static scene, seen from above; the first
    // `render_count` are in use.
    std::vector<ShadowRender> renders;
    std::size_t render_count = 0;
    std::vector<LampChunk> chunks;
    std::vector<LampGpu> lamps;
};

class LampMap {
  public:
    // A new map over `bounds` (of the static scene): no lamps, nothing baked. An empty box: none.
    void reset(const Aabb& bounds);
    // The lamps that shine at night, replacing those before; their light is baked again, chunk
    // by chunk, while what was there stays shown.
    void set_lamps(std::vector<LampGpu> lamps);
    // The static scene changed: heights and light again.
    void invalidate();
    // The scene changed here and there: works everything out again, chunk by chunk in place.
    void refresh() { next_height_ = next_light_ = 0; }

    // The work of this frame: a few chunks of heights first, then of light. `all`: everything at
    // once (screenshots). Null without a map.
    const LampFrame* prepare(InstanceSet& instances, bool night, double dt, bool all = false);

    bool baked() const; // nothing left to draw or bake
    std::uint32_t chunks() const { return across_ * down_; }
    const std::vector<LampGpu>& lamps() const { return lamps_; }

  private:
    void height_render(InstanceSet& instances, std::uint32_t chunk);
    void light_chunk(std::uint32_t chunk);

    LampFrame frame_;
    std::vector<LampGpu> lamps_;
    std::uint32_t across_ = 0, down_ = 0;            // chunks
    std::uint32_t next_height_ = 0, next_light_ = 0; // the first chunks not done
    bool ready_ = false;                             // all of it has been baked once
};

} // namespace oe::render
