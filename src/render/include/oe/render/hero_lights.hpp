#pragma once
// Hero lights: the few lights that get real shadows from what moves (docs/presentation.md
// "Lights", "Shadows from lights"): searchlights, then the fixed lamps nearest to what the
// camera looks at. Each frame they are chosen (with some hysteresis, faded in and out) and
// each gets a tile of a small shadow atlas. Nothing here touches the GPU.
//
// A fixed lamp's light is already in the lamp map, shadows of the static scene included, so
// its tile holds only what moves and the shader takes its light away where that casts a
// shadow. A searchlight is not in the map: the shader adds its light, all casters in its tile.

#include "oe/core/math.hpp"
#include "oe/render/instances.hpp"
#include "oe/render/lamps.hpp"
#include "oe/render/shadows.hpp"

#include <array>
#include <cstdint>
#include <span>

namespace oe::render {

inline constexpr std::uint32_t kMaxHeroLights = 4;
inline constexpr std::uint32_t kHeroTile = 512; // texels per side; the atlas is 2 x 2 tiles
inline constexpr std::uint32_t kHeroAtlas = 2 * kHeroTile;

// A searchlight that is on: where its lamp is and what it points at, world space.
struct Searchlight {
    std::uint32_t id = 0; // of the object that carries it
    Vec3 position;
    Vec3 target;
};

// As lighting.glsl reads it.
struct HeroLightGpu {
    float position[4] = {};  // world; w: range
    float color[4] = {};     // rgb: linear, times intensity; w: the cone's cosine, -2 for a lamp
    float direction[4] = {}; // of a searchlight; w: how much it shows
    float matrix[4][4] = {}; // rows: world to atlas, (u, v, depth, w)
};
static_assert(sizeof(HeroLightGpu) == 112);

struct HeroFrame {
    std::uint32_t count = 0;
    std::array<HeroLightGpu, kMaxHeroLights> lights{};
    std::array<ShadowRender, kMaxHeroLights> renders{}; // render i draws light i's tile
};

class HeroLights {
  public:
    std::uint32_t limit = kMaxHeroLights; // fewer for a lower setting
    // `lamps`: the fixed lamps of the lamp map, `lamp_strength` how much it shows (0: by day).
    // `focus`: what the camera looks at. `all`: no fading (screenshots). Without `shadows`
    // (the player's setting) the searchlights still shine, and no lamp is chosen.
    const HeroFrame& prepare(InstanceSet& instances, std::span<const Searchlight> searchlights,
                             std::span<const LampGpu> lamps, float lamp_strength, Vec3 focus, double dt,
                             bool all = false, bool shadows = true);
    const HeroFrame& frame() const { return frame_; }

  private:
    struct Slot {
        std::uint64_t key = 0; // 0: free
        float weight = 0;
        bool spot = false;
        Searchlight searchlight;
        LampGpu lamp;
    };
    std::array<Slot, kMaxHeroLights> slots_{};
    HeroFrame frame_;
};

} // namespace oe::render
