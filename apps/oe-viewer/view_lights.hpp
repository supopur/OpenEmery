#pragma once
// The lights of vehicles and objects in the viewer (docs/presentation.md "Lights"): bakes each
// prototype's lights the first time it is drawn (render::LightLibrary) and builds the frame's
// list of lit objects (render::LightFrameBuilder). What is switched on comes from the
// simulation's snapshot (--sim), and from --lights (a view override, for screenshots and
// measuring; it changes no game state).

#include "assets.hpp"
#include "scene.hpp"

#include "oe/render/camera.hpp"
#include "oe/render/emergency_shadows.hpp"
#include "oe/render/hero_lights.hpp"
#include "oe/render/lamps.hpp"
#include "oe/render/lights.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace oe::viewer {

// --lights search: the squad's helicopter switches its searchlight on and follows its crew.
// A bit of ViewLights::forced_groups beside the light groups.
inline constexpr std::uint16_t kForcedSearch = 1u << 15;

class ViewLights {
  public:
    // Groups switched on whatever the simulation says (bits as sim::ObjectLights::groups).
    std::uint16_t forced_groups = 0;
    std::vector<std::string> forced_names; // the same for groups of light sidecars (--lights stage3)
    bool beacons = true;                   // --beacons off: none turn, the lights they replace show
    // --emergency-shadows: whose emergency lamps cast shadows (the vehicles' own maps).
    render::LightFrameBuilder::ShadowCasters emergency_shadows = render::LightFrameBuilder::ShadowCasters::Sidecar;
    std::uint8_t parts = render::kLightAllParts; // --light-parts
    // The better look (lamps shine on the surroundings and reflective stripes answer them), or
    // the original's (--lights legacy, F4 switches).
    bool enhanced = true;
    bool original_headlights = false; // graphics: the original's headlights in the better look
    bool original_vehicle_lights = true; // graphics: light maps for the other lamps
    bool no_lamps = false;    // --light-compare: the better look without the lamp map
    float flash_speed = 1.0f; // debug HUD: how fast flashing lights run (1: as made)
    unsigned ray_lights = 0;
    bool shadows = true;      // --light-shadows: the hero lights' real shadows
    std::uint32_t hero_limit = render::kMaxHeroLights; // debug HUD: at most this many

    // The names --lights takes, comma separated: blue, head, brake, special, left, right,
    // hazard (both blinkers), green, yellow, red, the looks legacy and enhanced, and groups of
    // light sidecars: stage1.., ta_left.. or group:<name>. False on a name it does not know.
    static bool parse(const std::string& list, std::uint16_t& groups, bool& enhanced,
                      std::vector<std::string>& names);

    // A new frame. `time` and `frame_time` in seconds of the simulation (or of the viewer).
    void begin(AssetLoader& loader, const render::Camera& camera, float aspect, std::uint32_t height,
               double time, double frame_time, bool night);
    // Contiguous slots for placed prototypes, explicit slots for reassembled editor previews.
    struct MeshInstances {
        render::InstanceSet& instances;
        render::InstanceSet::Id first = 0;
        std::span<const render::InstanceSet::Id> slots{};
    };
    // A prototype placed at `world`; `switches` as the simulation has them. `fixed`: a map
    // object that never moves, whose fixed lamps are in the lamp map.
    void add(const Prototype& prototype, const Mat4& world, render::LightSwitches switches = {},
             bool fixed = false, bool has_switches = false,
             std::optional<MeshInstances> meshes = std::nullopt);
    // The better look's fixed lamps (street lamps, windows) of a map, baked once it is loaded
    // (render::LampMap). Call every frame that draws them; `all`: bake everything at once. Null
    // while loading, without lamps to show and in the original's look. `hidden`: map ids (sorted)
    // of objects that are gone; when they change, the light is baked again.
    const render::LampFrame* lamps(AssetLoader& loader, const MapStream& stream,
                                   render::InstanceSet& instances, bool night, double dt, bool all,
                                   std::span<const std::uint32_t> hidden = {});
    // As lamps(), for objects that are not a stream's (the editor's): `source` with `revision`
    // names the list, and the light is baked again when either changes.
    const render::LampFrame* lamps(AssetLoader& loader, std::span<const MapStream::LitObject> objects,
                                   const void* source, std::uint64_t revision, render::InstanceSet& instances,
                                   bool night, double dt, bool all);
    // The night windows (render::NightWindowSet) are on: their light on the ground
    // (`ground_lamps`) is added to the fixed lamps of the lamp map, baked again, a few chunks a
    // frame, when `revision` changes. `reach`: where such lamps can be at all; the map covers it (a
    // new reach resets the map). `replace_legacy`: the original's "random at night" windows go
    // dark, in the lamp map and in the lights drawn; the schedule lights the city instead. Cheap
    // when nothing changed: call every frame.
    void set_window_lamps(std::span<const render::LampGpu> ground_lamps, const Aabb& reach,
                          std::uint64_t revision, bool replace_legacy);
    void end();
    // The frame's lights, or null if nothing is lit. Valid until the next begin().
    const render::LightFrame* frame() const;

    // The better look's lights with real shadows (render::HeroLights): the searchlights, then
    // the lamps nearest `focus`. Call after lamps(), in a frame that is drawn. Null without.
    const render::HeroFrame* heroes(render::InstanceSet& instances,
                                    std::span<const render::Searchlight> searchlights, Vec3 focus, double dt,
                                    bool all);

    // The shadows of emergency lamps to draw this frame; call after the frame is built (end()),
    // for a frame that is drawn. `all`: bake everything at once. Null without.
    const render::EmergencyShadowFrame* vehicle_shadows(render::InstanceSet& instances, Vec3 focus, bool all);

    // For the debug HUD.
    std::uint32_t hero_count() const { return heroes_.frame().count; }
    double hero_cpu_ms() const { return hero_cpu_ms_; } // choosing them and culling, last frame
    const render::LampMap& lamp_map() const { return lamp_map_; }
    void rebake_lamps() { lamp_map_.invalidate(); }

  private:
    double hero_cpu_ms_ = 0;
    std::optional<std::uint32_t> bake(const Prototype& prototype);
    void collect_lamps(const Prototype* prototype, const Mat4& world,
                       std::vector<render::SurfaceLightGpu>& out);
    void bake_lamps(const std::vector<render::SurfaceLightGpu>& found, render::InstanceSet& instances,
                    bool fresh);
    const model::Image* image(render::LightTextureKind kind, const std::string& name);

    AssetLoader* loader_ = nullptr;
    render::LightLibrary library_;
    render::LightFrameBuilder builder_;
    render::Frustum frustum_;
    std::unordered_map<const Prototype*, std::optional<std::uint32_t>> sets_;
    struct MeshLink {
        std::uint32_t part;
        float intensity;
        std::vector<std::uint32_t> records;
    };
    std::unordered_map<const Prototype*, std::vector<MeshLink>> links_;
    model::Image decoded_; // the texture being baked
    render::LampMap lamp_map_;
    const void* lamp_stream_ = nullptr; // whose lamps are in it (a stream, or another list)
    std::uint64_t lamp_revision_ = 0;
    Aabb lamp_extent_{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}}; // what a streamed map may still bring
    std::size_t lamp_objects_ = 0; // lit objects the lamps were collected from
    double lamp_age_ = 0;          // seconds since then
    const render::LampFrame* lamp_frame_ = nullptr;
    render::HeroLights heroes_;
    render::EmergencyShadows emergency_;
    std::vector<std::string> names_; // a frame's switched groups, the forced ones included
    std::vector<std::uint32_t> lamp_hidden_; // the gone objects the lamps were collected without
    std::vector<render::LampGpu> window_lamps_; // lit house windows, see set_window_lamps()
    Aabb window_reach_{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
    std::uint64_t window_revision_ = 0;                    // of the window lamps given
    std::uint64_t window_serial_ = 0, window_baked_ = 0;   // what changed, and what the lamp map has
    bool window_replaces_ = false;                         // the original's random windows are dark
    bool window_reach_new_ = false;                        // the lamp map must be made over again
};

} // namespace oe::viewer
