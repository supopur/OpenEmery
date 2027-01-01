#pragma once
// What the viewer shows: instances of meshes, an optional animated model, the
// camera and the lights. Loaders fill a Scene from a model, prototype or map;
// maps stream in while the window is already open.

#include "assets.hpp"
#include "look_view.hpp"

#include "oe/model/daylight.hpp"
#include "oe/model/image.hpp"

#include "oe/drivers/renderer.hpp"
#include "oe/model/map.hpp"
#include "oe/render/animation.hpp"
#include "oe/render/camera.hpp"
#include "oe/render/dents.hpp"
#include "oe/render/frame.hpp"
#include "oe/render/water_mask.hpp"
#include "oe/render/instances.hpp"
#include "oe/render/model_streaming.hpp"
#include "oe/render/pick_grid.hpp"
#include "oe/render/shadows.hpp"
#include "oe/render/ray_lighting.hpp"
#include "oe/render/water.hpp"
#include "oe/render/water_ripples.hpp"
#include "oe/sim/crane.hpp"
#include "oe/sim/ladder.hpp"
#include "oe/sim/vec.hpp"

#include <chrono>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace oe::sim {
struct ChildTransform;
}

namespace oe::viewer {

bool mesh_children_visible(const PrototypePart& part, std::span<const std::int32_t> on,
                           std::span<const std::int32_t> off);
Mat4 mesh_child_pose(const PrototypePart& part, std::span<const sim::ChildTransform> transforms,
                     const Mat4& rest);

struct ViewOptions {
    bool allow_empty_model = false;
    std::string clip;
    double time_ms = 0;
    std::optional<std::vector<float>> camera; // x, y, z, yaw, pitch, distance (degrees)
    render::ShadowQuality shadows = render::ShadowQuality::High;
    float sun_azimuth = 37;   // degrees, counter-clockwise from +X (east)
    float sun_elevation = 45; // degrees above the horizon
    float sun_speed = 0;      // degrees of azimuth per second (time of day)
    bool shadow_debug = false;
    render::WaterQuality water = render::WaterQuality::High;
    bool overlays = true; // decals and detail polygons
    bool ground = true;   // a model or prototype stands on a ground plane
    bool use_map_camera = false; // play starts at the saved view, previews centre the terrain
    bool editable_surfaces = false; // the editor uploads and replaces its own surface meshes
    bool daylight = true; // maps: light by their time gradient (--time-of-day off: a plain sun)
    std::optional<double> time_of_day; // seconds after midnight, instead of the map's
    // Memory for the models of a map and the small levels of their textures. What does not fit is
    // loaded and dropped as the camera moves (MapStream).
    std::uint64_t model_budget = std::uint64_t{4} << 30;
    // The map's simulation will run (or the editor has it): vehicles, persons and named objects can be
    // moved, charred and clicked, so their instances are kept in placed_objects() and never dropped.
    bool simulated = false;
};

// Per part of `p`: whether a map object of `kind` that lists `children` leaves it off
// (model::child_on_at_start). Empty: every part is there.
std::vector<bool> children_left_off(const Prototype& p, model::MapObjectKind kind,
                                    const std::vector<std::uint32_t>& children);

class Scene {
  public:
    render::Camera camera;
    bool camera_pan_locked = false; // script controls the view
    render::FrameParams lighting;
    float zoom_min = 1, zoom_max = 1e6f;
    // What ray tracing knows of each mesh handle it should see.
    render::RayRegistry ray_models;
    bool preview_floor = false; // a model or lineup view on a ground plane
    void ray_register(std::uint32_t mesh, const std::shared_ptr<const CpuModel>& model);
    // For a mesh made from `model` with vertices of its own (a morph pose).
    void ray_register(std::uint32_t mesh, render::RenderMesh&& posed, const CpuModel& model);
    Aabb world_bounds;              // what the scene covers (for camera paths)
    std::vector<std::string> notes; // printed after loading
    render::InstanceSet instances;
    std::vector<std::pair<std::uint32_t, render::InstanceSet::Id>> liquid_instances;
    std::vector<std::uint32_t> inactive_liquids;
    struct GroundChunk {
        render::InstanceSet::Id instance;
        std::uint32_t mesh;
        // Uploaded with its levels of detail among the other ground, like in the game: a map of 16384
        // chunks is slow to draw otherwise. The first edit gives the chunk a mesh of its own to rewrite.
        bool own_mesh = false;
        render::Material material;
    };
    std::unordered_map<std::size_t, GroundChunk> editable_ground;
    // Ground tiles carry a border of their neighbours' texels: tile UV = chunk UV * scale + offset.
    float ground_uv_scale = 1, ground_uv_offset = 0;
    std::optional<model::Heightfield> terrain; // maps: the ground's heights
    std::optional<render::WaterMask> water_mask; // maps with water: no snow or wet ground on it
    Aabb shadow_bounds{{-1, -1, -1}, {1, 1, 1}}; // what can cast or receive shadows

    // Sun and shadows.
    float sun_azimuth = 37, sun_elevation = 45, sun_speed = 0; // degrees, degrees per second
    bool shadow_debug = false;
    render::SunShadows shadows;

    // An instance and its transform relative to the object it belongs to.
    struct Part {
        render::InstanceSet::Id id = 0;
        Mat4 offset;
        const CpuModel* model = nullptr; // kept alive by the loader's prototype; null for placeholders
        // A part of an entry of the prototype's Children list: the entry's ID (-1: none) and
        // whether it shows when no script switched it (SetChildEnabled, sim::ChildStates).
        std::int64_t child = -1;
        bool child_on = true;
        bool burn_visible = true;
        // A wheel (PrototypePart::wheel): its hub in the object's space (Y: left of the middle),
        // its radius, and whether it steers (the front axle, found from where the wheels are).
        // It spins and turns about its hub as the vehicle drives.
        bool wheel = false, steers = false;
        Vec3 hub{};
        float radius = 0;
        std::string attachment{};
        std::shared_ptr<const std::vector<render::PartTrack>> tracks{};
        GpuAssets* morph_assets = nullptr;
        float door_phase = 0;
        std::int32_t door = 0; // PrototypePart::door
        Mat4 door_pose(const Mat4& rest) const;
    };

    // A part of a turntable ladder that moves with it (sim::LadderPose), by its attachment's name.
    static bool ladder_part(std::string_view attachment);
    static Mat4 ladder_transform(const sim::LadderPose& pose, std::string_view attachment);
    // The same for a part of a crane (sim::CranePose).
    static Mat4 crane_transform(const sim::CranePose& pose, const Part& part);

    void release_pose(drivers::Renderer& renderer, render::InstanceSet::Id id);
    // Instances at the same sample share a dynamic mesh.
    void door_pose(drivers::Renderer& renderer, const Part& part, float openness, bool opening);
    void morph_pose(drivers::Renderer& renderer, GpuAssets& gpu, render::InstanceSet::Id id,
                    const CpuModel& model, const model::MorphAnimation& clip, double phase, bool loop = false);
    struct AnimatedMesh {
        const CpuModel* model;
        const model::MorphAnimation* clip;
        int frame;
        std::uint32_t mesh;
        std::vector<render::Vertex> vertices;
        bool ray_dirty = false;
    };
    using Pose = std::shared_ptr<AnimatedMesh>;
    std::unordered_map<const CpuModel*, std::vector<Pose>> pose_pool;
    std::unordered_map<render::InstanceSet::Id, Pose> animated_meshes;

    // Bent bodywork (docs/presentation.md "Dents"): a part with dents has a mesh of its own, made
    // once when they change. No dents, or a part that shows an animated pose: its model's mesh.
    void set_dents(drivers::Renderer& renderer, GpuAssets& gpu, const Part& part,
                   std::span<const render::Dent> dents);
    struct DentedMesh {
        const CpuModel* model = nullptr;
        std::vector<render::Dent> dents;
        std::optional<std::uint32_t> mesh; // none: no dent reaches this part
    };
    std::unordered_map<render::InstanceSet::Id, DentedMesh> dented_meshes;

    // Water and overlays (map_surfaces.hpp); time animates the water.
    render::WaterRipples ripples;
    render::WaterQuality water = render::WaterQuality::High;
    bool overlays = true;
    double time_s = 0;
    // Light and colour of the mounted look files (docs/modding/look.md).
    LookView look;
    // The original's time-of-day light (render/daylight.hpp): maps with a time gradient.
    std::optional<model::Image> time_gradient;
    model::DayCycle day_cycle;
    model::DayCycle sun_cycle{19.5f * 3600, 6.5f * 3600}; // sunset and sunrise for the sky
    double day_seconds = 12 * 3600.0; // after midnight
    bool day_forced = false;          // --time-of-day: nothing else sets the start
    bool daylight_enabled = true;     // false: ignore time_gradient and use plain sun
    bool night() const { return daylight_enabled && time_gradient && day_cycle.is_night(day_seconds); }

    // Places the parts of a prototype at `world`. Returns the instance of the first part.
    // `dynamic`: as a moving object even if the prototype is not one; `parts`: receives
    // the instances placed; `hidden`: per part of the prototype, placed but not drawn (children
    // the map leaves off, model::child_on_at_start).
    std::optional<render::InstanceSet::Id> place(GpuAssets& gpu, const Prototype& p, const Mat4& world,
                                                 bool dynamic = false, std::vector<Part>* parts = nullptr,
                                                 const std::vector<bool>* hidden = nullptr,
                                                 bool acquired = false); // the caller holds its models

    // Animates the instance `instance` of `model`: skeletal clips from its
    // animation sets on a bone palette of its own, or its morph animations on a
    // dynamic copy of its mesh. `clip` selects the first clip by name.
    void animate(drivers::Renderer& renderer, GpuAssets& gpu, const CpuModel& model,
                 render::InstanceSet::Id instance, const std::string& clip);
    // After an editor rebuild, reuse the dynamic mesh or bone palette when the body is unchanged.
    void preview_animation(drivers::Renderer& renderer, GpuAssets& gpu, const CpuModel* model,
                           render::InstanceSet::Id instance);
    double clip_duration() const;
    std::vector<std::string> clip_names() const;
    std::string clip_label() const;
    void next_clip(int step);

    // Poses the animated model at `time_ms` (looping). Does not allocate.
    void update(drivers::Renderer& renderer, double time_ms);
    // Camera control from input.
    void focus_ground(float x, float y);
    void control(const drivers::InputFrame& input, float dt, bool simulating, Vec2 edge);
    void advance_sun(float dt); // time of day
    void apply_view_options(const ViewOptions& view);

    render::FrameParams frame(float aspect) const;
    // The instances in view of the camera, grouped by mesh.
    const render::DrawList& visible(float aspect);
    // The shadow work of this frame for a view `height` pixels high; null if shadows are off.
    const render::ShadowFrame* shadow_frame(float aspect, std::uint32_t height, double dt);
    const render::ShadowFrame& last_shadow_frame() const { return shadow_frame_; }

    void apply_camera_option(const ViewOptions& view);

  private:
    struct Clip {
        std::string name;
        const model::AnimationClip* skeletal = nullptr;
        std::vector<int> tracks;
        const model::MorphAnimation* morph = nullptr;
    };

    render::DrawList list_;
    render::ShadowFrame shadow_frame_;
    const CpuModel* animated_ = nullptr;
    std::vector<Clip> clips_;
    std::size_t current_ = 0;
    std::uint32_t palette_ = 0;    // first bone of the animated model's palette
    std::uint32_t morph_mesh_ = 0; // dynamic copy of the mesh for morph animation
    std::vector<Mat4> bind_local_, local_, world_;
    std::vector<std::uint8_t> pose_scratch_;
    std::vector<render::Vertex> vertices_;
    render::MorphScratch morph_scratch_;
};

// A model or prototype, loaded at once (on the calling thread).
Result<void> load_model_view(AssetLoader& loader, GpuAssets& gpu, drivers::Renderer& renderer,
                             const std::string& path, const ViewOptions& view, Scene& scene);
// The same for a prototype already loaded (or changed); `path` names it in messages.
Result<void> load_prototype_view(AssetLoader& loader, GpuAssets& gpu, drivers::Renderer& renderer,
                                 std::shared_ptr<const Prototype> proto, const std::string& path,
                                 const ViewOptions& view, Scene& scene);

// --lineup: every vehicle with blue lights of one or more prototype folders, side by side on an
// empty ground (to see many lights at once).
struct LineupItem {
    std::shared_ptr<const Prototype> prototype;
    Mat4 world;
    render::InstanceSet::Id first = 0;
};
// `folders`: vfs folders, separated by commas.
Result<std::vector<LineupItem>> load_lineup_view(AssetLoader& loader, GpuAssets& gpu, drivers::Renderer& renderer,
                                                 const std::string& folders, const ViewOptions& view, Scene& scene);

// --light-stress: `count` flashing vehicles of the reference set (docs/legacy/vehicle-lights.md)
// in a grid around the view's target, with firefighters among them. `worst`: only the five-corona
// one. No simulation: the caller switches their lights on.
struct LightStress {
    std::vector<LineupItem> items;
    Vec3 center{};
    Vec2 half{}; // half the grid's size
};
Result<LightStress> add_light_stress(AssetLoader& loader, GpuAssets& gpu, std::size_t count, bool worst,
                                     Scene& scene);

// A map. start() builds the terrain and asks the loader for every prototype,
// nearest to the starting view first; pump() places what has finished loading.
//
// If the models do not all fit ViewOptions::model_budget, those that matter most from where the camera
// is are kept (render/model_streaming.hpp) and pump() goes on loading and dropping them. Skinned and
// animated models always stay, and with ViewOptions::simulated all tracked objects: vehicles, persons,
// named ones, what fire can char, everything in the editor. A dropped object keeps its instances (parked)
// with all that was set on them.
class MapStream {
  public:
    Result<void> start(AssetLoader& loader, GpuAssets& gpu, drivers::Renderer& renderer,
                       const std::string& path, const ViewOptions& view, Scene& scene);
    // The same for a map already read; `path` names it (a "flat" map has plain ground).
    Result<void> start(AssetLoader& loader, GpuAssets& gpu, drivers::Renderer& renderer,
                       const model::Map& map, const std::string& path, const ViewOptions& view, Scene& scene,
                       const model::TerrainTexture* floor = nullptr); // else from the map's .eft
    // Before pump(): keeps the instances of every object in placed_objects() (the editor).
    void track_all();
    // Places prototypes that have finished loading, until `budget_ms` has passed
    // (0: no limit). Returns true once every object is placed.
    bool pump(Scene& scene, double budget_ms);
    // Everything that fits is placed. Stays true while a map that does not fit goes on streaming.
    bool done() const { return started_ && settled_; }
    // Nothing is on its way and nothing better fits where the camera was at the last pump().
    bool settled() const { return ready_next_ >= ready_.size() && streaming_.settled(); }
    // Every object is placed and none will be dropped.
    bool complete() const { return done() && streaming_.complete(); }
    struct StreamStats {
        std::size_t groups = 0, loaded = 0; // prototypes
        std::uint64_t loads = 0, drops = 0, bytes = 0, budget = 0;
        double worst_pump_ms = 0; // since the last call
    };
    StreamStats stream_stats();
    std::size_t objects() const { return objects_.size(); }
    std::size_t objects_placed() const { return placed_; }
    // Adds the placement summary to the scene's notes.
    void finish(Scene& scene) const;

    // Objects placed so far that the simulation view may move or hide, in the order
    // placed: vehicles and persons (always dynamic instances) and named objects
    // (scripts find objects by name; "Unnamed" is the editor's default).
    struct PlacedObject {
        std::uint32_t map_id = 0; // MapObject::id
        std::uint32_t index = 0;  // into the map's objects (not of spawned ones)
        bool mover = false;       // a vehicle or person
        Mat4 world;               // where the map put it
        std::vector<Scene::Part> parts;
        const Prototype* prototype = nullptr; // kept alive by the loader
        std::uint8_t burnt = 0;               // the models shown: 0 its own, 1 half burnt, 2 burnt out
    };
    const PlacedObject* placed_object(std::uint32_t id) const {
        const auto it = placed_index_.find(id);
        return it == placed_index_.end() ? nullptr : &tracked_[it->second];
    }
    // World sphere round everything drawn of a placed object, moving or not; nothing if unknown.
    std::optional<Vec4> object_sphere(const Scene& scene, std::uint32_t id) const;
    // A script animating an originally stationary object (doors, barriers).
    void pose_object(drivers::Renderer& renderer, Scene& scene, std::uint32_t id,
                     const std::string& animation, double elapsed);
    void pose_door(Scene& scene, std::uint32_t id, const std::string& channel, float phase);
    // Change the visibility of the attached meshes in place, including the picking mask.
    void switch_scenery_children(Scene& scene, std::uint32_t id, std::span<const std::int32_t> on,
                                 std::span<const std::int32_t> off,
                                 std::span<const sim::ChildTransform> transforms = {});
    void move_scenery(Scene& scene, std::uint32_t id, const Mat4& world);
    // Bends the bodywork of a placed vehicle; cheap when nothing changed.
    void dent_object(Scene& scene, std::uint32_t id, std::span<const render::Dent> dents);
    const std::vector<PlacedObject>& placed_objects() const { return tracked_; }
    GpuAssets* gpu() const { return gpu_; }
    // What is not drawn is never clicked: pick_scenery skips a hidden object, and the ceiling
    // of an open house while it is off.
    void set_hidden(std::uint32_t map_id, bool hidden) {
        hidden ? void(hidden_.insert(map_id)) : void(hidden_.erase(map_id));
    }
    void set_roof_off(std::uint32_t map_id, bool off) {
        off ? void(roofless_.insert(map_id)) : void(roofless_.erase(map_id));
    }
    // Shows one of placed_objects() with the models fire left of it (0, 1 or 2 as above). Called
    // with 0 while it only burns, this reads the burnt ones ahead on a loader thread.
    void show_burnt(const PlacedObject& object, std::uint8_t stage, Scene& scene);
    struct PickHit {
        float distance;
        std::uint32_t id;
        std::int32_t door = 0;
        bool operator<(const PickHit& other) const {
            return distance == other.distance ? id < other.id : distance < other.distance;
        }
    };
    void pick_scenery(Vec3 origin, Vec3 direction, std::vector<PickHit>& hits) const;
    // The boxes pick_scenery tests first (MapObject::id, world space), for the debug view.
    std::vector<std::pair<std::uint32_t, Aabb>> pick_boxes() const;
    // Placed map objects with lights that are not in placed_objects(): lamps, windows, signs.
    struct LitObject {
        const Prototype* prototype = nullptr; // kept alive by the loader
        Mat4 world;
        bool mover = false; // a parked vehicle, on a map without simulation
        render::InstanceSet::Id first = 0;
    };
    // An object stays here when its models are dropped: its light shows from further than itself.
    const std::vector<LitObject>& lit_objects() const { return lit_; }
    // Everything that stands or will stand on the map, by the bounds stored in it.
    const Aabb& extent() const { return extent_; }
    // Placed map objects that stand still and rise above the ground (buildings, scenery), for what is
    // made from them (the night windows). Their number only grows, while a map streams.
    struct StaticObject {
        std::uint32_t id = 0; // MapObject::id
        std::shared_ptr<const Prototype> prototype; // null while its models are dropped
        Mat4 world;
        bool open_house = false;
    };
    std::size_t static_count() const { return scenery_.size(); }
    StaticObject static_object(std::size_t index) const;
    // Objects with particles (their own or of a child), and which of Prototype::particles the map
    // or the prototype switches on. They stay here when their models are dropped.
    struct ParticleObject {
        std::vector<PrototypeParticles> particles; // copied: the prototype's models may be dropped
        std::vector<bool> on;
    };
    const std::unordered_map<std::uint32_t, ParticleObject>& particle_objects() const { return particles_; }
    // Also keeps the instances of these map objects (ids), like named ones, so that the
    // simulation view can char them (before pump() places them).
    void track(const std::vector<std::uint32_t>& ids);

    // Run-time objects (the simulation's traffic): placed as a dynamic mover once
    // the prototype has loaded (pump() places it), with map_id = id. A dropped
    // object's instances are hidden and reused for the next of its prototype;
    // its entry stays with map_id 0.
    void spawn(std::uint32_t id, const std::string& prototype, Scene& scene);
    void despawn(std::uint32_t id, Scene& scene);

    // Objects carried by others (equipment in a hand): the first part of `prototype` (or
    // a .v3o model path as scripts give it to PlaceObjectInRightHand: relative to
    // Models/Objects/ unless it starts with "mod:") as a dynamic instance, loaded on the
    // calling thread the first time (small models); none if it has no model. Given back
    // ones are hidden and reused.
    std::optional<Scene::Part> take_attachment(const std::string& prototype, Scene& scene);
    void give_back_attachment(const std::string& prototype, Scene::Part part, Scene& scene);
    std::shared_ptr<const Prototype> attachment_prototype(const std::string& path) const;

  private:
    struct Object {
        Mat3 rotation;
        Vec3 position;
        Aabb bounds; // as stored in the map, world space
        std::uint32_t id = 0;
        bool mover = false;   // a vehicle or person
        bool tracked = false; // a mover or a named object
        bool person = false;
        bool open_house = false;
        std::vector<std::uint32_t> children; // MapObject::children
        std::vector<std::int32_t> separate_controls;
        render::ModelStreaming::Id group = 0;
    };
    void place_spawn(std::uint32_t id, const Prototype& p, Scene& scene);
    using Group = render::ModelStreaming::Id; // the objects of one prototype
    void keep_groups();                       // pins those that are never dropped
    void stream(Scene& scene, bool whole);    // asks for and drops what the camera's place calls for
    bool upload(const Prototype& p, double budget_ms, std::chrono::steady_clock::time_point since);
    void place_object(std::uint32_t index, const std::shared_ptr<const Prototype>& loaded, Scene& scene,
                      const Prototype* lit);
    void return_object(std::uint32_t index, const Prototype& p, Scene& scene);
    void drop_group(Group group, Scene& scene);
    void pin_prototype(const std::string& key);
    struct Scenery {
        Aabb box; // around the shape, world space
        Mat4 world;
        const Prototype* prototype = nullptr; // kept alive by the loader; null while dropped
        std::uint32_t id = 0;
        std::vector<bool> hidden_parts; // per prototype part: not drawn, not picked; empty: none
        bool open_house = false; // its physics box covers only the floor: pick its triangles
        Aabb local{};
        std::size_t cell = 0;
        Group group = 0;
        std::vector<Mat4> posed{}; // local matrices when scripts move individual meshes
    };
    struct Stationary {
        Mat4 world;
        const Prototype* prototype = nullptr; // null while dropped
        std::optional<render::InstanceSet::Id> first;
        std::uint32_t parts = 0; // instances from `first` on
        std::optional<std::size_t> scenery, lamp;
        std::vector<bool> parent_off{};
    };
    std::unordered_map<std::uint32_t, Stationary> stationary_;
    render::PickGrid pick_grid_;
    std::vector<Scenery> scenery_;
    std::unordered_set<std::uint32_t> hidden_;   // objects not drawn, so not picked
    std::unordered_set<std::uint32_t> roofless_; // open houses whose ceiling is not drawn or picked
    std::vector<PlacedObject> tracked_;
    std::vector<LitObject> lit_;
    std::unordered_map<std::uint32_t, ParticleObject> particles_;
    void note_particles(std::uint32_t id, const Prototype& p, const std::vector<std::uint32_t>& children);
    std::unordered_map<std::string, std::shared_ptr<const Prototype>> movable_; // loaded vehicles and persons
    std::unordered_map<std::string, std::vector<std::uint32_t>> spawn_waiting_; // prototype key -> ids
    std::unordered_map<std::uint32_t, std::string> spawn_key_;                 // id -> prototype key
    std::unordered_map<std::uint32_t, std::size_t> placed_index_; // current map and spawn IDs
    std::vector<std::size_t> free_spawns_; // only runtime slots, never map placements
    std::unordered_map<std::string, std::vector<std::vector<Scene::Part>>> spawn_pool_; // hidden, reusable
    std::unordered_map<std::string, std::shared_ptr<const Prototype>> attachment_protos_; // key -> loaded (or null)
    std::unordered_map<std::string, std::vector<Scene::Part>> attachment_pool_;           // key -> hidden, reusable
    AssetLoader* loader_ = nullptr;
    GpuAssets* gpu_ = nullptr;
    drivers::Renderer* renderer_ = nullptr;
    std::unordered_set<std::string> burnt_requested_; // burnt model paths asked of the loader
    bool started_ = false;
    std::vector<Object> objects_;
    struct Source {
        std::string path;
        std::vector<std::uint32_t> objects;         // indices into objects_
        std::shared_ptr<const Prototype> prototype; // while loaded
        std::shared_ptr<const Prototype> lit;       // for lit_: its lights and the models' bounds alone
        bool placed = false;                        // before: its objects have their instances
    };
    // What each object got when it was first placed, by index: to park and to return it.
    struct Placement {
        render::InstanceSet::Id first = 0;
        std::uint32_t parts = 0;
        std::uint32_t scenery = 0xffffffffu;
    };
    std::vector<Source> sources_; // by group
    std::vector<Placement> placements_;
    std::unordered_map<std::string, Group> group_of_; // prototype key
    render::ModelStreaming streaming_;
    std::vector<Group> load_, drop_;
    Aabb extent_{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
    std::size_t uploaded_parts_ = 0; // of the prototype at ready_next_
    bool settled_ = false, groups_kept_ = false, simulated_ = false;
    double worst_pump_ms_ = 0;
    // What the simulation did to objects while they were not loaded.
    struct Late {
        std::optional<Mat4> world;
        std::vector<std::int32_t> on, off;
    };
    std::unordered_map<std::uint32_t, Late> late_;
    std::vector<std::shared_ptr<const Prototype>> ready_;
    std::size_t ready_next_ = 0;
    std::size_t placed_ = 0, placeholders_ = 0;
    std::size_t checked_ = 0, fits_rows_ = 0, fits_columns_ = 0;
};

} // namespace oe::viewer
