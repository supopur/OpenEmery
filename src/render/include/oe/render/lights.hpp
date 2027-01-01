#pragma once
// Lights of vehicles and other objects, as the renderer draws them (D-083, docs/presentation.md
// "Lights"): coronas, lit polygons and radiation quads, the original's look. GPU-free.
//
// LightLibrary bakes each prototype's lights once: a table of light records, the polygon and quad
// triangles (every vertex names its light) and the textures. LightFrameBuilder writes, per frame,
// one record per visible object with lights: its transform, which groups are on and when each was
// switched on. Nothing is computed per light on the CPU; whether a light is lit at an instant is
// evaluated on the GPU. Linked mesh children evaluate the same records before instance culling.
//
// The layout is meant to serve the clustered light binning of later steps too: one (object, light)
// pair is found from the object record and the light table alone.

#include "oe/core/math.hpp"
#include "oe/model/image.hpp"
#include "oe/model/light.hpp"
#include "oe/model/light_setup.hpp"
#include "oe/render/culling.hpp"
#include "oe/render/ray_shared.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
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
// SurfaceLightGpu::record shape of a radiation quad that lights the surfaces under it. Its
// direction and cone_cos hold the quad's two half axes (x, y, x, y), color[0] the bits of its
// display colour (RGB8) and lightmap layer + 64 (top byte), range a radius around it.
inline constexpr std::uint32_t kQuadShape = 4;
inline constexpr std::uint32_t kMaxQuadLights = 64; // of one prototype
// The better look: lights that shine on the surroundings.
inline constexpr std::uint32_t kMaxSurfaceLights = 12;      // per prototype, after merging
inline constexpr std::uint32_t kMaxSetupSurfaceLights = 24; // of a prototype with a light sidecar
inline constexpr std::uint32_t kMaxBeacons = 8;             // per object (model::kMaxSetupBeacons)
inline constexpr float kUnitsPerMetre = 65;            // prototype and world units
inline constexpr float kSurfaceMergeDistance = 1 * kUnitsPerMetre;
inline constexpr float kSurfaceLodFew = 24, kSurfaceLodNone = 8; // the object's size on screen, pixels
// Sidecar vehicles only: smaller than this, not even a corona.
inline constexpr float kCoronaLodNone = 1.5f;
// A surface light weaker than this part of the lights around its vehicle is dropped (sidecar
// vehicles; the neighbourhood is three by three cells of this size).
inline constexpr float kImportanceShare = 1.0f / 48, kImportanceCell = 10 * kUnitsPerMetre;

// A vehicle's emergency lamps share one shadow map, cast from one point above them
// (render/emergency_shadows.hpp). The map is right only for a lamp near that point: farther
// than this across (units, not above) a lamp gets no shadow, so it counts as lit everywhere.
// Keep in step with cluster_expand.comp.
inline constexpr float kShadowReach = 3 * kUnitsPerMetre;

// Bits of LightRecordGpu::flags.
inline constexpr std::uint32_t kRecordFull = 1;     // full brightness above the threshold
inline constexpr std::uint32_t kRecordOwned = 2;    // dark unless a sidecar rule lights it
inline constexpr std::uint32_t kRecordBeacon = 4;   // rotates; threshold: cos of the cone, phase: slot + 16 beams
inline constexpr std::uint32_t kRecordReplaced = 8; // hidden while the beacons show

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
    std::uint32_t rules = 0;               // first rule | count << 20
    std::uint32_t smooth = 0;              // halogen: rise | fall << 16, each of 2 s
    std::uint32_t tint = 0xffffffffu;      // of the corona, rgba
};
static_assert(sizeof(LightRecordGpu) == 64);

// What a sidecar group does to a light, the highest priority first (std430).
struct LightRuleGpu {
    std::uint32_t what = 0; // group bit | wig-wag (model::WigWag) << 8 | steps << 16 (0: own flash)
    std::uint32_t on_low = 0, on_high = 0;
    float frequency = 0; // of the whole pattern, Hz
};
static_assert(sizeof(LightRuleGpu) == 16);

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
    // The light record that decides when it is lit (low 24 bits) | shape << 24 (1 wide,
    // 2 linear; 0: by the cone) | beacon << 28 (the direction is its first beam, turned by the
    // beacon's angle).
    std::uint32_t record = 0;
};
static_assert(sizeof(SurfaceLightGpu) == 48);

// Where one prototype's lights are in the library.
struct LightSetRange {
    // Only populated for setups with mesh links. One light may take over several lamps.
    std::vector<std::pair<std::string, std::uint32_t>> linked_records;
    std::uint32_t first_record = 0, record_count = 0;
    std::uint32_t corona_count = 0; // the first records
    std::uint32_t brighten_first = 0, brighten_count = 0; // vertices of lit polygons
    std::uint32_t emissive_count = 0; // lenses first: additive instead of multiplying in enhanced mode
    std::uint32_t wash_count = 0; // next: scenery overlays, diffuse gain in enhanced mode
    std::uint32_t darken_first = 0, darken_count = 0;
    std::uint32_t glow_first = 0, glow_count = 0; // vertices of radiation quads
    std::uint32_t glow_kept = 0; // of those, the first ones stay in the better look (static lamps)
    std::uint32_t glow_head = 0; // the headlight quads after them: kept too with original headlights
    std::uint32_t far_first = 0, far_count = 0; // ground glow of a sidecar vehicle far away
    std::uint32_t surface_first = 0, surface_count = 0; // the most important first
    // The fixed lamps (steady Standard lights: street lamps, windows), in surfaces() too: baked
    // into the lamp map (render::LampMap) when the object never moves.
    std::uint32_t static_first = 0, static_count = 0;
    float lod_radius = 0; // of the model, for the level of detail
    Vec3 center;          // bounds of everything drawn, object space
    float radius = 0;
    Aabb body;            // the model's bounds, object space: the vehicle's own casters (no self-shadow)
    std::uint16_t groups = 0;    // groups its lights belong to (bit per model::LightGroup)
    bool always_lit = false;     // standard lights that need no switch
    std::vector<std::uint32_t> ids; // the legacy light id of each record
    std::vector<std::uint8_t> record_states; // parallel to ids, empty if all work in every state
    // Non-empty when any record belongs to an attached child prototype: parallel to `ids`.
    std::vector<std::string> record_attachments;
    std::vector<std::uint8_t> record_default_enabled;
    // From a light sidecar.
    bool has_setup = false;
    std::vector<std::string> group_names;              // bit i of an object's mask
    std::uint32_t blue_mask = 0;                       // groups the legacy blue switch turns on
    bool sync = false;
    std::vector<model::Beacon> beacons;                // slot i of an object's angles
    std::vector<std::uint32_t> beacon_masks;           // the groups that light each
    // Emergency lamps (sidecar lights and beacons, else blue and special): where their shadows
    // are cast from, object space.
    Vec3 shadow_origin;
    bool has_emergency = false;
    bool sidecar() const { return has_setup; }
};

// Where the shadow map of a vehicle's emergency lamps is cast from (object space): above the
// mean of the lamps (the highest one plus 10 units). A lamp farther than kShadowReach from that
// point is not one of them; the farthest are dropped one by one until the rest are in reach.
// Nullopt if there is no lamp. Pure: the tests check it.
std::optional<Vec3> emergency_shadow_origin(std::span<const Vec3> lamps);

// True if a lamp at `lamp` is covered by the map cast from `origin` (same rule as the shader).
inline bool lamp_in_shadow_reach(Vec3 lamp, Vec3 origin) {
    const float dx = lamp.x - origin.x, dy = lamp.y - origin.y;
    return dx * dx + dy * dy <= kShadowReach * kShadowReach;
}

// What lights a surface light, for the CPU: the importance cull and the shadows.
struct SurfaceNeed {
    std::uint32_t mask = 0;   // sidecar groups that light it
    std::uint16_t legacy = 0; // legacy group bit that lights it (0: none, sidecar groups only)
    bool emergency = false;
    // A legacy lamp the original lights by its radiation quad alone (or not at all): its computed
    // light is off with VehicleLights::Original.
    bool mapped = false;
    // The light of a radiation quad: on only with VehicleLights::Original.
    bool quad = false;
};

// The lights of one part of a prototype: placed by `transform` in object space.
struct PlacedLights {
    const std::vector<model::Light>* lights = nullptr;
    Mat4 transform{};
    std::string attachment{};
    bool default_enabled = true;
};

// Corona: a name in Textures/Coronas/. Lightmap: a name in Textures/Lightmaps/ (radiation quads and
// textured polygons). PolygonGlow: the glow texture of the game, Textures/litpolygon_glow.tga.
enum class LightTextureKind : std::uint8_t { Corona, Lightmap, PolygonGlow };

// Where the library gets a texture from; nullptr if there is none (that part is not drawn).
using LightTextureSource = std::function<const model::Image*(LightTextureKind, const std::string&)>;

struct LightFixture {
    bool scenery = false;
    std::optional<Vec3> peak; // single tip of a small fixture, in object space
};

// The lights of every prototype seen so far. Grows while a map streams in; `version` changes with
// every change, for the renderer to upload it.
class LightLibrary {
  public:
    LightLibrary();
    LightLibrary(const LightLibrary&) = delete;
    LightLibrary& operator=(const LightLibrary&) = delete;

    // GPU uploads can outlive a preview. Its replacement may have the same address and version.
    std::uint64_t id() const { return id_; }

    // Bakes the lights of one prototype. `bounds`: its model's bounds in object space, to tell which
    // way a lamp faces. `setup`: its light sidecar, or null. Returns the set, or nullopt if there is
    // nothing to draw.
    std::optional<std::uint32_t> add(std::span<const PlacedLights> parts, const Aabb& bounds,
                                     const LightTextureSource& textures,
                                     const model::LightSetup* setup = nullptr, LightFixture fixture = {});

    const LightSetRange& set(std::uint32_t i) const { return sets_[i]; }
    std::size_t set_count() const { return sets_.size(); }
    const std::vector<LightRecordGpu>& records() const { return records_; }
    const std::vector<LightVertexGpu>& vertices() const { return vertices_; }
    const std::vector<SurfaceLightGpu>& surfaces() const { return surfaces_; }
    const std::vector<float>& surface_weights() const { return surface_weights_; }
    const std::vector<SurfaceNeed>& surface_needs() const { return surface_needs_; }
    const std::vector<LightRuleGpu>& rules() const { return rules_; }
    // Appends the fixed lamps of set `set` placed at `world` that shine at night, in world space
    // (position, range, colour times intensity).
    // `windows`: with the lamps "at random at night" (the original's lit windows); false leaves them
    // out, for when the night windows light the city.
    void night_lamps(std::uint32_t set, const Mat4& world, std::vector<SurfaceLightGpu>& out,
                     bool windows = true) const;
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
    std::vector<float> surface_weights_; // importance of each surface light
    std::vector<SurfaceNeed> surface_needs_;
    std::vector<LightRuleGpu> rules_;
    std::vector<model::Image> corona_images_, lightmap_images_;
    std::unordered_map<std::string, std::uint32_t> corona_layers_, lightmap_layers_;
    std::uint64_t id_;
    std::uint64_t version_ = 0;
};

// What of an object's lights is switched on (sim::ObjectLights without the sim).
struct LightSwitches {
    std::uint16_t groups = 0;
    std::array<double, model::kLightGroupCount> since{}; // seconds, on the clock of the frame
    std::span<const std::uint32_t> disabled;              // light ids switched off, sorted
    // A vehicle with a light sidecar (sim::ObjectLights).
    std::uint32_t object = 0;                              // id, for its random pattern phase
    std::span<const std::string> on_groups{};                // sorted or not
    std::span<const model::BeaconControl> beacon_controls{}; // sorted by name
    std::uint8_t sync = 0;                                 // 0: as the sidecar says, 1: off, 2: on
    // Attached child prototypes toggled on/off (sim::ChildStates::on / off).
    std::span<const std::string> enabled_attachments{};
    std::span<const std::string> disabled_attachments{};
    std::uint8_t burn_state = 1;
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
    std::uint32_t mask = 0;       // sidecar groups on
    float offset = 0;             // of its pattern clock (s)
    std::uint32_t ray_lamp = 0; // one-based rank among the current ray candidates
    std::uint32_t pad = 0;
    float beacons[kMaxBeacons] = {}; // angle of each beacon's first beam, radians
    float shadow[4] = {}; // xyz: where its shadows are cast from; w: slot + 1, 0: none, -1: rays only
};
static_assert(sizeof(LightObjectGpu) == 48 + 16 + 48 + 32 + 16 + 32 + 16);

// The objects [first_object, first_object + count) use set `set`.
struct LightDraw {
    std::uint32_t set = 0, first_object = 0, count = 0;
    bool far = false; // sidecar vehicles too small for surface lights: their ground glow
};

// An object whose emergency lamps are lit, for the shadows (render/emergency_shadows.hpp).
// The vehicles whose lamps are traced, and the planes of the traced texture: three for the
// surfaces and four half-resolution transfer tiles a plane (oe/render/ray_shared.h).
inline constexpr unsigned kRayVehicles = OE_RAY_VEHICLES;
inline constexpr unsigned kSoftwareRayVehicles = 6;
inline constexpr unsigned kRayPlanes = OE_RAY_PLANES;
static_assert(kRayPlanes == 3 + kRayVehicles / 4);

struct RaySource {
    Vec3 origin;
    std::uint32_t id = 0;
};

// One-based transfer tile and motion fade, or zero when no previous capture matches.
Vec2 ray_link(std::span<const RaySource> captured, RaySource current);

struct ShadowCandidate {
    std::uint32_t object = 0; // index into LightFrame::objects
    std::uint32_t id = 0;     // the game object
    Vec3 origin;              // where the shadows are cast from, world
    Aabb body;                // the object's own model, object space: it casts no shadow on its lamps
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
    // The "random at night" lights (windows) are dark: the night windows (render/night_windows.hpp)
    // light the city by their own schedule instead.
    bool windows_replaced = false;
    std::uint8_t parts = kLightAllParts;
    // Dense list in draw order. Even a distant object with one light costs just one GPU slot.
    bool enhanced = false;
    bool original_headlights = false; // the better look with the original's headlights
    bool original_vehicle_lights = false; // the better look with light maps for the other lamps
    struct SurfaceRef {
        std::uint32_t object, surface; // frame object and LightLibrary::surfaces() indices
    };
    static_assert(sizeof(SurfaceRef) == 8);
    std::vector<SurfaceRef> surface_lights;
    // What `draws` and `blocks` submit, dark lights included.
    std::uint32_t coronas = 0, polygon_vertices = 0, radiation_vertices = 0;
    float flash_speed = 1.0f; // multiplies the time of flashing lights (debug HUD)
    bool beacons_on = true;   // false: beacons are off and the lights they replace show
    bool beams = false;       // a beacon lights the air (the fog pass runs for it even in clear air)
    std::vector<ShadowCandidate> shadow_candidates;
    std::vector<ShadowCandidate> ray_candidates; // independent of the raster atlas budget

    bool empty() const { return !library || objects.empty(); }
};

// The cells of the light grid on the ground (shaders/cluster_common.glsl), powers of two.
struct GroundGridShape {
    std::uint32_t across_log2 = 8, down_log2 = 8, cell_log2 = 7;
    std::uint32_t across() const { return 1u << across_log2; }
    std::uint32_t down() const { return 1u << down_log2; }
    std::uint32_t cells() const { return 1u << (across_log2 + down_log2); }
    std::uint32_t packed() const { return across_log2 | down_log2 << 8 | cell_log2 << 16; }
    bool operator==(const GroundGridShape&) const = default;
};
// The finest grid on which the objects of a frame do not meet others a period away: the usual map
// as a whole, or a part of a larger one, on 256 x 256 cells of 128 units; more of a larger one on up
// to 512 x 512 cells, of 256 units or as large as it takes.
GroundGridShape ground_grid_shape(std::span<const LightObjectGpu> objects);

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
    // Which objects' lamps are listed for shadows: none, those with a sidecar, all. Between
    // begin and end.
    enum class ShadowCasters : std::uint8_t { None, Sidecar, All };
    void set_ray_lights(unsigned count, Vec3 pivot) {
        ray_lights_ = count;
        ray_pivot_ = pivot;
    }
    void set_shadow_casters(ShadowCasters casters) { casters_ = casters; }
    // False: beacons are off and the legacy lights they replace show again. Between begin and end.
    void set_beacons(bool on) { frame_.beacons_on = on; }
    // True: in the better look the lamps other than headlights are the original's radiation quads,
    // without computed light (VehicleLights::Original). After begin and before the first add.
    void set_original_vehicle_lights(bool on) { frame_.original_vehicle_lights = on; }
    // True: the "random at night" lights are dark (see LightFrame::windows_replaced). Between begin
    // and end.
    void set_windows_replaced(bool on) { frame_.windows_replaced = on; }
    // The shadow slot of an object of the frame (see LightObjectGpu::shadow), after end().
    void set_shadow(std::uint32_t object, Vec3 origin, std::uint32_t slot);
    double time() const { return time_; } // the frame's, as given to begin()
    // Resolved switches for linked meshes, valid until the next add/begin. Null when dark.
    const LightObjectGpu* add(std::uint32_t set, const Mat4& world, const LightSwitches& switches, bool baked = false);
    const LightFrame& end(std::uint8_t parts = kLightAllParts, bool enhanced = false,
                          bool original_headlights = false);
    const LightFrame& frame() const { return frame_; }

  private:
    struct Pending {
        std::uint32_t set;
        std::uint32_t object;
        bool far;
    };
    // What the importance cull and the shadows need of one object, beside its record.
    struct Extra {
        std::uint32_t id = 0;
        float weight = 0; // of its lit surface lights
        Vec3 at;          // world
        bool caster = false, ray = false;
        Vec3 origin;
        Aabb body;
    };
    void cull_weak(); // drops the weak lights where there are many strong ones
    double time_ = 0; // unwrapped
    LightFrame frame_;
    const Frustum* frustum_ = nullptr;
    Vec3 eye_{};
    float focal_ = 0;
    std::vector<std::uint8_t> surface_counts_; // per scratch object, after the level of detail
    LightObjectGpu culled_{}; // a linked mesh can be in view even with its lamp outside it
    std::vector<LightObjectGpu> scratch_;
    std::vector<Pending> pending_;
    std::vector<Extra> extra_; // per scratch object
    std::vector<std::pair<std::uint64_t, float>> cells_; // importance: a hash table, kept
    unsigned ray_lights_ = 0;
    Vec3 ray_pivot_{};
    ShadowCasters casters_ = ShadowCasters::Sidecar;
};

// Visibility and relative emission of one linked record in the current frame.
float linked_light_level(const LightFrame& frame, const LightObjectGpu& object, std::uint32_t record);

// The legacy flash curve as the shaders evaluate it: the level of a light `t` seconds after it
// was switched on, with frames `frame_time` seconds apart (0: any instant).
float flash_level(const model::Flash& flash, float t, float frame_time = 0);

} // namespace oe::render
