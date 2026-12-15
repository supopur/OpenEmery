#pragma once
// Lights of vehicles and other objects, as the renderer draws them (D-083, docs/presentation.md
// "Lights"): coronas, lit polygons and radiation quads, the original's look. GPU-free.
//
// LightLibrary bakes each prototype's lights once: a table of light records, the polygon and quad
// triangles (every vertex names its light) and the textures. LightFrameBuilder writes, per frame,
// one record per visible object with lights: its transform, which groups are on and when each was
// switched on. Nothing is computed per light on the CPU; whether a light is lit at an instant is
// evaluated on the GPU (flash_level is the same function, kept for tests).
//
// The layout is meant to serve the clustered light binning of later steps too: one (object, light)
// pair is found from the object record and the light table alone.

#include "oe/core/math.hpp"
#include "oe/model/image.hpp"
#include "oe/model/light.hpp"
#include "oe/render/culling.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace oe::render {

inline constexpr std::uint32_t kLightBlock = 16;       // coronas per block of the corona draw
inline constexpr std::uint32_t kMaxSwitchedLights = 256; // lights of an object that can be off singly
inline constexpr float kLightTimeWrap = 1024;          // seconds; flash times are taken modulo this
inline constexpr std::uint32_t kNoLightTexture = 0xffffffffu;
inline constexpr std::uint32_t kCoronaTextureSize = 64, kCoronaTextureLayers = 128;
inline constexpr std::uint32_t kLightmapTextureSize = 64, kLightmapTextureLayers = 64;
// The better look: lights that shine on the surroundings.
inline constexpr std::uint32_t kMaxSurfaceLights = 8;  // per prototype, after merging
inline constexpr std::uint32_t kSurfaceBlock = 8;      // per block of a frame's list
inline constexpr float kUnitsPerMetre = 65;            // prototype and world units
inline constexpr float kSurfaceMergeDistance = 1 * kUnitsPerMetre;
inline constexpr float kSurfaceLodFew = 24, kSurfaceLodNone = 8; // the object's size on screen, pixels

// One light of a prototype as the GPU reads it (std430).
struct LightRecordGpu {
    float position[3] = {}; // object space
    float corona_size = 0;  // the sprite's side; 0: no corona
    float facing[3] = {};   // outward, object space
    float facing_weight = 0; // 0: shows all round
    float rate = 0;          // Hz, a multiple of 1/1024 (so the time wrap is seamless)
    float phase = 0;         // cycles
    float threshold = 0;
    std::uint32_t flags = 0; // bit 0 full brightness; bits 4..7 group; bits 8..9 schedule
    std::uint32_t corona_layer = kNoLightTexture;
    std::uint32_t pad[3] = {};
};
static_assert(sizeof(LightRecordGpu) == 64);

// A vertex of a lit polygon or a radiation quad.
struct LightVertexGpu {
    float position[3] = {};  // object space
    std::uint32_t light = 0; // index into the library's records
    std::uint8_t color[4] = {255, 255, 255, 255}; // display space
    float uv[2] = {};
    std::uint32_t layer = kNoLightTexture; // lightmap layer; none: flat colour
};
static_assert(sizeof(LightVertexGpu) == 32);

// A light that shines on the surroundings (the better look), as the GPU reads it (std430): one or
// more lamps of one flash pattern. It is lit when its `record` is.
struct SurfaceLightGpu {
    float position[3] = {}; // object space
    float range = 0;        // units
    float direction[3] = {0, 0, -1}; // object space, unit: where a directed lamp points
    float cone_cos = -2;             // cosine of the half angle; -2: shines all round
    float color[3] = {};             // linear, times the intensity
    std::uint32_t record = 0;        // the light record that decides when it is lit
};
static_assert(sizeof(SurfaceLightGpu) == 48);

// Where one prototype's lights are in the library.
struct LightSetRange {
    std::uint32_t first_record = 0, record_count = 0;
    std::uint32_t corona_count = 0; // the first records
    std::uint32_t brighten_first = 0, brighten_count = 0; // vertices of lit polygons
    std::uint32_t darken_first = 0, darken_count = 0;
    std::uint32_t glow_first = 0, glow_count = 0; // vertices of radiation quads
    std::uint32_t glow_kept = 0; // of those, the first ones stay in the better look (static lamps)
    std::uint32_t surface_first = 0, surface_count = 0; // the most important first
    // The fixed lamps (steady Standard lights: street lamps, windows), in surfaces() too: baked
    // into the lamp map (render::LampMap) when the object never moves.
    std::uint32_t static_first = 0, static_count = 0;
    float lod_radius = 0; // of the model, for the level of detail
    Vec3 center;          // bounds of everything drawn, object space
    float radius = 0;
    std::uint16_t groups = 0;    // groups its lights belong to (bit per model::LightGroup)
    bool always_lit = false;     // standard lights that need no switch
    std::vector<std::uint32_t> ids; // the legacy light id of each record
};

// The lights of one part of a prototype: placed by `transform` in object space.
struct PlacedLights {
    const std::vector<model::Light>* lights = nullptr;
    Mat4 transform;
};

// Corona: a name in Textures/Coronas/. Lightmap: a name in Textures/Lightmaps/ (radiation quads and
// textured polygons). PolygonGlow: the glow texture of the game, Textures/litpolygon_glow.tga.
enum class LightTextureKind : std::uint8_t { Corona, Lightmap, PolygonGlow };

// Where the library gets a texture from; nullptr if there is none (that part is not drawn).
using LightTextureSource = std::function<const model::Image*(LightTextureKind, const std::string&)>;

// The lights of every prototype seen so far. Grows while a map streams in; `version` changes with
// every change, for the renderer to upload it.
class LightLibrary {
  public:
    // Bakes the lights of one prototype. `bounds`: its model's bounds in object space, to tell which
    // way a lamp faces. Returns the set, or nullopt if there is nothing to draw.
    std::optional<std::uint32_t> add(std::span<const PlacedLights> parts, const Aabb& bounds,
                                     const LightTextureSource& textures);

    const LightSetRange& set(std::uint32_t i) const { return sets_[i]; }
    std::size_t set_count() const { return sets_.size(); }
    const std::vector<LightRecordGpu>& records() const { return records_; }
    const std::vector<LightVertexGpu>& vertices() const { return vertices_; }
    const std::vector<SurfaceLightGpu>& surfaces() const { return surfaces_; }
    // Appends the fixed lamps of set `set` placed at `world` that shine at night, in world space
    // (position, range, colour times intensity).
    void night_lamps(std::uint32_t set, const Mat4& world, std::vector<SurfaceLightGpu>& out) const;
    // Layers of the two texture arrays, resized to the array's size.
    const std::vector<model::Image>& corona_images() const { return corona_images_; }
    const std::vector<model::Image>& lightmap_images() const { return lightmap_images_; }
    std::uint64_t version() const { return version_; }

  private:
    std::uint32_t texture(LightTextureKind kind, const std::string& name, const LightTextureSource& source);

    std::vector<LightSetRange> sets_;
    std::vector<LightRecordGpu> records_;
    std::vector<LightVertexGpu> vertices_;
    std::vector<SurfaceLightGpu> surfaces_;
    std::vector<model::Image> corona_images_, lightmap_images_;
    std::unordered_map<std::string, std::uint32_t> corona_layers_, lightmap_layers_;
    std::uint64_t version_ = 0;
};

// What of an object's lights is switched on (sim::ObjectLights without the sim).
struct LightSwitches {
    std::uint16_t groups = 0;
    std::array<double, model::kLightGroupCount> since{}; // seconds, on the clock of the frame
    std::span<const std::uint32_t> disabled;              // light ids switched off, sorted
};

// One object with lights, as the GPU reads it (std430).
struct LightObjectGpu {
    float rows[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}; // object to world
    std::uint32_t groups = 0;
    std::uint32_t first_record = 0;
    std::uint32_t seed = 0; // of where it stands: which "random at night" lights are on
    std::uint32_t baked = 0; // its fixed lamps are in the lamp map: no radiation quads for them
    float since[12] = {}; // per model::LightGroup, modulo kLightTimeWrap
    std::uint32_t disabled[kMaxSwitchedLights / 32] = {}; // bit per record of the set
};
static_assert(sizeof(LightObjectGpu) == 48 + 16 + 48 + 32);

// The objects [first_object, first_object + count) use set `set`.
struct LightDraw {
    std::uint32_t set = 0, first_object = 0, count = 0;
};

// kLightBlock coronas of one object.
struct LightBlockGpu {
    std::uint32_t object = 0;
    std::uint32_t first_record = 0;
    std::uint32_t count = 0; // used slots
    std::uint32_t pad = 0;
};

// Everything about the lights of one frame.
// What of a LightFrame is drawn (to measure each part's cost).
inline constexpr std::uint8_t kLightCoronas = 1, kLightPolygons = 2, kLightRadiation = 4, kLightAllParts = 7;

struct LightFrame {
    const LightLibrary* library = nullptr;
    std::vector<LightObjectGpu> objects;
    std::vector<LightDraw> draws;
    std::vector<LightBlockGpu> blocks;
    float time = 0;     // seconds, modulo kLightTimeWrap
    float frame_time = 0; // seconds between frames: a flash never falls between two
    bool night = false;
    std::uint8_t parts = kLightAllParts;
    // The better look: the surface lights of the objects, kSurfaceBlock per entry (first_record
    // indexes LightLibrary::surfaces()). Their radiation quads are not drawn then.
    bool enhanced = false;
    std::vector<LightBlockGpu> surface_blocks;
    std::uint32_t surface_lights = 0;
    // What `draws` and `blocks` submit, dark lights included.
    std::uint32_t coronas = 0, polygon_vertices = 0, radiation_vertices = 0;
    float flash_speed = 1.0f; // multiplies the time of flashing lights (debug HUD)

    bool empty() const { return !library || objects.empty(); }
};

// Builds LightFrames, reusing its memory.
class LightFrameBuilder {
  public:
    // `frustum` culls whole objects; null keeps every object.
    void begin(const LightLibrary& library, const Frustum* frustum, double time, double frame_time, bool night);
    // Where the camera is and its focal length in pixels, for the level of detail of surface
    // lights; without it every one is kept.
    void set_view(const Vec3& eye, float focal_pixels) {
        eye_ = eye;
        focal_ = focal_pixels;
    }
    // Debug: flashing lights run this many times faster (1: as made). Call between begin and end.
    void set_flash_speed(float speed) { frame_.flash_speed = speed; }
    void add(std::uint32_t set, const Mat4& world, const LightSwitches& switches, bool baked = false);
    const LightFrame& end(std::uint8_t parts = kLightAllParts, bool enhanced = false);
    const LightFrame& frame() const { return frame_; }

  private:
    struct Pending {
        std::uint32_t set;
        std::uint32_t object;
    };
    LightFrame frame_;
    const Frustum* frustum_ = nullptr;
    Vec3 eye_{};
    float focal_ = 0;
    std::vector<std::uint8_t> surface_counts_; // per scratch object, after the level of detail
    std::vector<LightObjectGpu> scratch_;
    std::vector<Pending> pending_;
};

// The legacy flash curve as the shaders evaluate it: the level of a light `t` seconds after it
// was switched on, with frames `frame_time` seconds apart (0: any instant).
float flash_level(const model::Flash& flash, float t, float frame_time = 0);

} // namespace oe::render
