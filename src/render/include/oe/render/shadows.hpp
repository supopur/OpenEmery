#pragma once
// Sun shadows without a GPU: which parts of the shadow maps to render this frame,
// with what projection and which casters, and what the shaders need to sample them.
// The design is in docs/shadows.md; in short:
//
// - Light space: a basis of the sun direction. Shadow maps are orthographic in it.
// - Levels: square windows in light space around the camera's focus, each twice
//   the size of the one before (a clipmap), each one layer of an array texture.
// - Cache: static casters (buildings, trees, terrain) are rendered into the levels
//   once and kept. A window is divided into tiles fixed to the world grid; the
//   texture is addressed modulo its size (toroidally), so when a window moves only
//   the tiles that come into it are rendered. A static change invalidates only the
//   tiles under it. Tiles are rendered within a budget per frame; a level whose
//   tile is not ready yet is skipped by the shader for the next coarser one.
// - Dynamic layer: dynamic casters (vehicles, people) are drawn every frame into a
//   second array texture with the same windows; the shader takes the darker of both.
// - Sun changes: the sun direction is quantized. A new direction is baked into the
//   second cache set over several frames, then the sets cross-fade.
//
// SunShadows keeps this bookkeeping and fills a ShadowFrame each frame, which a
// renderer executes (drivers::Renderer::draw). Nothing here touches the GPU.

#include "oe/core/math.hpp"
#include "oe/render/culling.hpp"
#include "oe/render/instances.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace oe::render {

inline constexpr std::uint32_t kMaxShadowLevels = 8;
inline constexpr std::uint32_t kMaxShadowTiles = 8; // tiles per side of a level (validity is a 64-bit mask)

enum class ShadowQuality : std::uint8_t { Off, Low, High };

const char* to_string(ShadowQuality quality);

struct ShadowConfig {
    std::uint32_t resolution = 2048; // texels per side of every level
    std::uint32_t levels = 6;
    std::uint32_t tiles = 8;        // tiles per side of every level (at most kMaxShadowTiles)
    float level0_extent = 2048;     // world units per side of level 0; each level doubles it
    float min_caster_texels = 1;    // casters whose bounding radius is smaller are skipped in a level
    std::uint32_t tile_budget = 16; // cache tiles rendered per frame at most
    float sun_step_degrees = 0.5f;  // quantization of the sun direction for the cache
    float fade_seconds = 0.6f;      // cross-fade after a re-bake
    std::uint32_t filter_taps = 9;  // 4 (2x2 bilinear taps) or 9 (3x3 bilinear taps, tent weights)
    float texels_per_pixel = 4;     // finest texel density used: levels finer than this are skipped

    // The dynamic layer (moving casters) is the cheap part to cut: it is drawn every frame and its
    // passes store whole textures (docs/shadows.md "Cost of the dynamic layer"). The defaults here
    // are the old behaviour; for_quality() sets the tiers' values.
    std::uint32_t dynamic_resolution = 0;    // texels per side of the dynamic layer (0: `resolution`)
    std::uint32_t dynamic_filter_taps = 0;   // 4 or 9 taps on the dynamic layer (0: `filter_taps`)
    std::uint32_t dynamic_interval = 1;      // a level is redrawn every this many frames, levels staggered
    float dynamic_min_radius = 0;            // moving casters with a smaller bounding radius (units) are skipped
    float dynamic_min_pixels = 0;            // ... and those whose radius is under this many screen pixels
    bool dynamic_alpha_test = true;          // false: alpha-tested parts of moving casters cast as solid

    // `OE_SHADOW_TUNE` ("dyn_res=1024,dyn_taps=4,dyn_interval=2,dyn_min_radius=60,dyn_min_px=2,
    // dyn_alpha=0,budget=8") overrides these fields of for_quality(), to measure each one alone.
    static ShadowConfig for_quality(ShadowQuality quality);
    std::uint32_t dynamic_res() const { return dynamic_resolution ? dynamic_resolution : resolution; }
    std::uint32_t dynamic_taps() const { return dynamic_filter_taps ? dynamic_filter_taps : filter_taps; }
    float extent(std::uint32_t level) const { return level0_extent * static_cast<float>(1u << level); }
    float texel(std::uint32_t level) const { return extent(level) / static_cast<float>(resolution); }
    float tile_size(std::uint32_t level) const { return extent(level) / static_cast<float>(tiles); }
};

// Orthonormal basis of light space: x along `right`, y along `up`, depth along
// `forward` (the direction the light travels).
struct LightBasis {
    Vec3 right, up, forward;
};
LightBasis light_basis(Vec3 direction);

// The direction rounded to a grid of azimuth and elevation steps (degrees), so
// that the cache is re-baked only when the sun has moved by a step. Unit length.
Vec3 quantize_direction(Vec3 direction, float step_degrees);

// Sampling data for the shaders, laid out as the `Shadows` uniform block of
// src/drivers/shaders/shadows.glsl (std140).
struct ShadowSetUniform {
    float basis[4][4] = {};                        // right, up, forward (xyz); [3]: x depth scale, y offset
    float window[kMaxShadowLevels][4] = {};        // x, y: light-space min corner; z: 1 / extent; w: texel
    std::uint32_t tiles[kMaxShadowLevels][4] = {}; // x, y: valid tiles (bit ty * tiles + tx); z, w: recent
};
// The dynamic layer's occupancy grid: cells per side. A level's window is cut into
// kOccupancyCells squares; a bit is set where a moving caster's shadow can be, so the shader reads the
// dynamic layer only there.
inline constexpr std::uint32_t kOccupancyCells = 16;
inline constexpr std::uint32_t kOccupancyWords = kOccupancyCells * kOccupancyCells / 32;

struct ShadowUniforms {
    float params[4] =
        {}; // x: levels (0: off), y: first level in use, z: weight of the old set, w: debug view
    float params2[4] = {}; // x: world size of a pixel per unit of distance, y: texels per side, z: tiles per
                           // side, w: light index
    float params3[4] = {}; // x: filter taps, y: normal offset (texels), z: blend band (fraction of the
                           // window), w: depth bias (texels)
    float params4[4] = {}; // x: texels per pixel at the finest level used, y: texels per side of the dynamic
                           // layer, z: its filter taps, w: 1 if the dynamic layer is coarser than the cache
    float dynamic[kMaxShadowLevels][4] =
        {};                   // x: depth scale, y: depth offset, z: 1 if the level has dynamic casters
    ShadowSetUniform sets[2]; // [0]: current; [1]: previous, during a cross-fade
    // Per level, bit (cell y * kOccupancyCells + cell x) of the dynamic layer's window where a moving
    // caster's shadow can be (word w, bit b: cell w * 32 + b).
    std::uint32_t occupancy[kMaxShadowLevels][kOccupancyWords] = {};
};
static_assert(sizeof(ShadowSetUniform) == 320);
static_assert(sizeof(ShadowUniforms) == 64 + 128 + 640 + 256);

// One rectangle of one level to render this frame.
struct ShadowRender {
    enum class Target : std::uint8_t {
        Cache,   // static casters into cache set `set`; the rectangle is cleared first
        Dynamic, // dynamic casters into the dynamic layer; the whole layer is cleared first
    };
    Target target = Target::Cache;
    std::uint32_t set = 0;
    std::uint32_t level = 0;
    std::uint32_t x = 0, y = 0, width = 0, height = 0; // viewport in texels
    Mat4 view_projection; // world to clip space (x, y in -1..1 with y up, depth 0..1)
    DrawList list;        // casters
};

struct ShadowStats {
    std::uint32_t cache_tiles = 0;   // cache tiles rendered this frame
    std::uint32_t cache_renders = 0; // rectangles they were merged into
    std::uint32_t dynamic_levels = 0;   // levels of the dynamic layer redrawn this frame
    std::uint32_t dynamic_skipped = 0;  // levels shown from an earlier frame (dynamic_interval)
    std::uint32_t cache_casters = 0, dynamic_casters = 0; // instances drawn
    std::uint32_t missing_tiles = 0; // tiles of levels in use that are not ready yet (current set)
    bool rebaking = false;           // a new sun direction is being baked
    bool fading = false;
};

// What the renderer does for shadows in one frame.
struct ShadowFrame {
    ShadowQuality quality = ShadowQuality::Off; // Off: nothing is drawn or sampled
    std::uint32_t resolution = 0, levels = 0;   // size of the cache textures
    std::uint32_t dynamic_resolution = 0;       // size of the dynamic layer's texture
    bool dynamic_alpha_test = true;             // false: draw alpha-tested parts of moving casters as solid
    // Some level of the dynamic layer is shown without being redrawn this frame: the renderer must
    // keep the texture's other layers (no cycling).
    bool dynamic_retained = false;
    std::uint32_t current_set = 0;              // cache texture of uniforms.sets[0]
    std::uint32_t old_set = 1;                  // cache texture of uniforms.sets[1]
    ShadowUniforms uniforms;
    std::vector<ShadowRender> renders; // the first render_count are in use; kept to reuse their memory
    std::size_t render_count = 0;
    ShadowStats stats;

    ShadowRender& add_render();
};

// The camera's side of the shadows for one frame.
struct ShadowView {
    Vec3 sun_direction{0, 0, -1}; // direction the light travels
    Vec3 eye;
    Vec3 focus;                // the levels are centered here (the point the camera looks at)
    float pixel_angle = 1e-3f; // world size of a pixel per unit of distance from the eye
    float near_distance = 1;   // distance from the eye of the nearest ground that matters
    double dt = 0;             // seconds since the last frame
    // The camera's view: dynamic casters whose shadow cannot fall into it are skipped.
    Frustum view_frustum{};
    bool use_view_frustum = false;
    std::uint32_t light_index = 0;
    std::uint32_t debug_view = 0; // 0: off, 1: levels and tiles
};

class SunShadows {
  public:
    // Resets everything for a quality (Off frees nothing but draws nothing).
    void configure(ShadowQuality quality);
    void configure(const ShadowConfig& config, ShadowQuality quality = ShadowQuality::High);
    ShadowQuality quality() const { return quality_; }
    const ShadowConfig& config() const { return config_; }

    // Bounds of everything that can cast or receive shadows: they fix the depth
    // range of the cache. Changing them re-bakes everything.
    void set_world_bounds(const Aabb& bounds);
    // A static caster changed inside this world sphere (x, y, z, radius).
    void invalidate(const Vec4& sphere);
    void invalidate_all();
    // The same, but what the tiles hold is still shown until their turn comes, a few per frame.
    void outdate(const Vec4& sphere);
    void outdate_all();

    // Advances the cache for this frame and fills `out`: rectangles to render with
    // their casters (culled from `instances`, whose static changes are taken and
    // invalidated first) and the uniforms. Allocates only while `out` grows.
    void prepare(const ShadowView& view, InstanceSet& instances, ShadowFrame& out);

    // State, for tests and statistics.
    struct Window {
        std::int32_t x = 0, y = 0; // world tile index of the min corner
    };
    std::uint32_t current_set() const { return current_; }
    bool set_live(std::uint32_t set) const { return sets_[set].live; }
    Vec3 set_sun(std::uint32_t set) const { return sets_[set].sun; }
    Window window(std::uint32_t set, std::uint32_t level) const;
    bool tile_valid(std::uint32_t set, std::uint32_t level, std::int32_t world_x, std::int32_t world_y) const;
    std::uint32_t missing_tiles(std::uint32_t set) const; // in the levels in use
    std::uint32_t first_level() const { return first_level_; }
    bool rebaking() const { return rebaking_; }
    float fade() const { return fade_; }
    // Light-space (x, y, depth) of a world point in a set's basis.
    Vec3 to_light(std::uint32_t set, Vec3 world) const;

  private:
    using TileKey = std::int64_t;
    static constexpr TileKey kNoTile = INT64_MIN;
    struct Level {
        Window window;
        bool placed = false;
        std::array<TileKey, kMaxShadowTiles * kMaxShadowTiles> held{}; // world tile in each texture tile
        std::array<std::uint32_t, kMaxShadowTiles * kMaxShadowTiles> rendered{}; // frame number
        std::uint64_t outdated = 0; // texture tiles shown although their casters changed
    };
    struct Set {
        bool live = false;
        Vec3 sun;
        LightBasis basis;
        float depth_min = 0, depth_scale = 1;
        std::array<Level, kMaxShadowLevels> levels;
    };

    void start_set(std::uint32_t set, Vec3 sun);
    void place_windows(Set& s, Vec3 focus);
    void invalidate_in(Set& s, const Vec4& sphere, bool keep_showing);
    // Lets the oldest outdated tiles of a set be drawn again, within what the budget leaves.
    void renew_outdated(Set& s, std::uint32_t budget);
    std::uint32_t dirty_tiles(const Set& s, std::uint32_t level, std::array<std::uint8_t, 64>& dirty) const;
    // Renders dirty tiles of `set` within `budget` tiles; returns the tiles used.
    std::uint32_t schedule(std::uint32_t set, std::uint32_t budget, InstanceSet& instances, ShadowFrame& out);
    void fill_uniforms(const ShadowView& view, ShadowFrame& out) const;
    Mat4 rect_projection(const Set& s, float x0, float y0, float x1, float y1, float depth_min,
                         float depth_scale) const;
    void prepare_dynamic(const ShadowView& view, InstanceSet& instances, ShadowFrame& out);
    // The finest level the shader samples at `distance` from the eye.
    std::uint32_t footprint_level(const ShadowView& view, float distance) const;

    ShadowConfig config_;
    ShadowQuality quality_ = ShadowQuality::Off;
    std::array<Set, 2> sets_;
    std::uint32_t current_ = 0;
    bool rebaking_ = false; // the other set is being baked
    float fade_ = 0;        // weight of the other (old) set while cross-fading
    std::uint32_t first_level_ = 0;
    std::uint32_t frame_ = 1;
    Aabb world_{{-1, -1, -1}, {1, 1, 1}};
    std::vector<Vec4> changes_;
    std::array<AxisRange, kMaxShadowLevels> dynamic_range_;
    std::array<std::size_t, kMaxShadowLevels> dynamic_render_{};
    // What the dynamic layer's levels hold, for the levels that are not redrawn every frame.
    struct DynamicLevel {
        bool valid = false;
        Window window;
        Vec3 sun;
        float scale = 0, offset = 0, flag = 0; // uniforms.dynamic[level]
        std::array<std::uint32_t, kOccupancyWords> occupancy{};
    };
    std::array<DynamicLevel, kMaxShadowLevels> dynamic_state_;
};

} // namespace oe::render
