#pragma once
// The simulation in the viewer (--sim): runs the map's simulation on a thread of
// its own, moves the vehicles and persons the map stream placed, and gives orders
// with the mouse.
//
//   left click: select the vehicle or person under the cursor; on the selected unit
//               or on empty ground: deselect. Shift + left click: add or remove a unit.
//               With a picked command that wants it (SetActivationByLeftClick): run it.
//   double click on a unit: select it and run its default action on itself.
//   right click: the picked command (from the command bar) runs on the target for every
//                selected unit; without one, each unit's default action (EnterCar on a
//                vehicle, EmptyCar on itself, MoveTo on the ground...). On the ground,
//                several units spread out around the point.
//   Escape: drop the picked command.
//   F1 / F2: blue lights / headlights of the selected vehicles on or off; F3: their
//      blinkers (off, left, right, both). Brake lights and blinkers also come on by
//      themselves while driving (docs/sim.md).
//   G: show the road network (centre lines, and the street edges as the map's
//      widths give them) and the route of the selection
//
// The command scripts are the game's or the mod's (Scripts/Game/Command/...); they run
// on the simulation thread (oe/script/legacy_command_dispatch.hpp). Their messages go
// to stderr.

#include "fire_debug.hpp"
#include "hose_view.hpp"
#include "order_log.hpp"
#include "sim_fire.hpp"
#include "scene.hpp"
#include "view_lights.hpp"

#include "oe/drivers/renderer.hpp"
#include "oe/model/ui.hpp"
#include "oe/script/legacy_command_dispatch.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/runner.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace oe::viewer {

class SimView {
  public:
    SimView() = default;
    ~SimView();
    SimView(const SimView&) = delete;
    SimView& operator=(const SimView&) = delete;

    // Reads the map and the terrain types, builds the simulation and starts it.
    // `traffic`: the map's spawn points make NPC vehicles and persons.
    // `stream` keeps the instances of objects that can burn (for char).
    Result<void> start(AssetLoader& loader, drivers::Renderer& renderer, const std::string& map_path, Scene& scene,
                       bool traffic, MapStream& stream);
    // STOPGAP (docs/sim.md, "Temporary stopgaps"): remove once the freeplay mission
    // script runs. Hides every named vehicle, person and object. The mods' freeplay
    // scripts hide their callout assets (named objects) at the start; until scripts
    // run, this stands in for that.
    void hide_named(Scene& scene);
    // --squad: a test squad of the player's on the roads nearest to the camera: a fire
    // engine (TLF), an ambulance (RTW), a rescue helicopter (RHC), two firefighters and
    // two paramedics (base game prototypes).
    void spawn_squad(Scene& scene);
    // --hose-demo (with --squad): the first firefighter lays a hose from the engine.
    void demo_hose() { hose_demo_ = true; }
    // --chase-demo: a getaway car near the camera with three police cars after it; the camera
    // follows the getaway until it is moved.
    void demo_chase(std::string getaway, std::string police) {
        chase_getaway_ = std::move(getaway);
        chase_police_ = std::move(police);
    }
    // --log-orders: orders, buttons and hose water marks on stderr (order_log.hpp).
    void log_orders() { order_log_ = std::make_shared<OrderLog>(); }
    // Input, then the placed movers moved to the latest simulation state; traffic
    // the simulation spawned or removed is added to or dropped from the stream.
    void frame(const drivers::InputFrame& input, MapStream& stream, Scene& scene,
               drivers::Renderer& renderer, std::uint32_t width, std::uint32_t height);
    void show_roads(Scene& scene, bool show);
    bool roads_shown() const { return overlay_; }
    void show_route(bool show) { route_overlay_ = show; }
    bool route_shown() const { return route_overlay_; }
    // The simulation's fire for the effects and sounds (SimFire), as of the last frame().
    const model::FireFrame& fire_frame() const { return fire_.frame(); }
    // --fire-demo <n>: sets the n burnable houses nearest to `centre` on fire.
    void ignite_near(Vec3 centre, std::uint32_t n);
    // The lights of the vehicles and objects as of the last frame(), or null.
    const render::LightFrame* lights() const { return lights_.frame(); }
    // --lights: groups shown switched on on every vehicle (ViewLights).
    void force_lights(std::uint16_t groups) { lights_.forced_groups = groups; }
    ViewLights& view_lights() { return lights_; }
    HoseView& hoses() { return hose_view_; }
    const ViewLights& view_lights() const { return lights_; }
  private:
    std::vector<std::uint32_t> hidden_lamps_; // map ids of hidden objects (sorted), this frame
    std::vector<render::Searchlight> searchlights_; // those on, this frame

  public:
    void light_shadows(bool on) { lights_.shadows = on; }
    const render::HeroFrame* heroes(render::InstanceSet& instances, Vec3 focus, double dt, bool all) {
        return lights_.heroes(instances, searchlights_, focus, dt, all);
    }
    void enhance_lights(bool on) { lights_.enhanced = on; }
    const render::LampFrame* lamps(AssetLoader& loader, const MapStream& stream, render::InstanceSet& instances,
                                   bool night, double dt, bool all) {
        return lights_.lamps(loader, stream, instances, night, dt, all, hidden_lamps_);
    }
    // A short status for the window title.
    std::string status() const;
    bool running() const { return runner_ != nullptr; }
    FireDebug& fire_debug() { return fire_debug_; }
    const FireDebug& fire_debug() const { return fire_debug_; }

    // For the interface (hud_view.hpp).
    sim::SimRunner* runner() const { return runner_.get(); }
    const std::vector<sim::ObjectId>& selection() const { return selected_; }
    // The object under the pointer in the world at the last frame(), or none.
    sim::ObjectId hovered() const { return hovered_; }
    void set_selection(std::vector<sim::ObjectId> selection) { selected_ = std::move(selection); }
    struct UnitInfo {
        std::string prototype, name;
        bool vehicle = false;
    };
    // Prototype and name of a vehicle or person the map placed or traffic spawned.
    const UnitInfo* unit(sim::ObjectId id) const;
    // Selects the first vehicle or person with this name (ASCII case ignored).
    bool select_by_name(const std::string& name);
    // The first vehicle or person with this name (ASCII case ignored), or none.
    sim::ObjectId find_by_name(const std::string& name) const;
    // The name of the unit call_unit() bought last, or empty.
    const std::string& last_called() const { return last_called_; }
    // Money at the start (before start()).
    void set_start_money(std::int32_t money) { start_money_ = money; }
    // Text table lookup for scripts (Game::GetGameString), set before start().
    void set_game_string(std::function<std::optional<std::string>(std::string_view)> fn) {
        game_string_ = std::move(fn);
    }
    // The units the player can call (before start()): the simulation needs their unit
    // data (commands, seats); --squad picks its units from them.
    struct CallableUnit {
        std::string prototype;
        model::Service service = model::Service::Fire;
        bool vehicle = true;
    };
    void set_callable(std::vector<CallableUnit> units) { callable_ = std::move(units); }
    const std::vector<CallableUnit>& callable() const { return callable_; }
    // The world rectangle (x0, y0, x1, y1) the map's minimap picture shows.
    const std::array<float, 4>& minimap_bounds() const { return minimap_bounds_; }

    // Commands (the HUD's command bar). The bar of the selection, made on the
    // simulation thread when the selection changes and a few times a second; `serial`
    // grows with every new bar.
    struct CommandBar {
        std::vector<script::CommandButton> buttons;
        std::vector<sim::ObjectId> units; // the selection it was made for
        std::uint64_t serial = 0;
    };
    CommandBar command_bar() const;
    // The serial of the latest bar: copy it with command_bar() only when this changed.
    std::uint64_t command_bar_serial() const;
    // A command button was pressed: a self-executing command runs on the selected units
    // at once; any other becomes the picked command (pressed again: dropped).
    void press_command(const script::CommandButton& button);
    const std::string& current_command() const { return current_; }
    void drop_current_command();
    // The pointer over the world: the cursor of the command a right click would run
    // there ("" for the normal pointer), and whether the target is valid for it.
    struct Pointer {
        std::string cursor;
        bool valid = false;
    };
    Pointer pointer() const;
    // Whether the pointer is over the world (not over the interface): the viewer tells.
    void set_pointer_over_world(bool over) { pointer_over_world_ = over; }
    // Buys a unit from the vehicle list: spends `price` and brings it in at the map's
    // entry point, driving in, with `crew` (person prototypes) in its seats. Refused
    // (returns false) without enough money.
    bool call_unit(const std::string& prototype, const std::string& name, std::int32_t price, bool vehicle,
                   std::vector<std::string> crew = {});
    // Where called units arrive and leave (the map's entry points); for docs and tests.
    std::optional<Vec3> entry_point() const { return entry_; }

    // Developer debug HUD (Sim/Selection): read-only snapshots of World / Mover / PersonState /
    // UnitPrototype fetched asynchronously from the simulation thread via runner_->post().
    struct ObjectSummary {
        sim::ObjectId id;
        sim::ObjectKind kind = sim::ObjectKind::Object;
        std::string name;
        std::string prototype;
        std::uint32_t flags = 0;
    };
    void request_object_directory(bool force = false);
    std::vector<ObjectSummary> object_directory() const;

    struct ObjectDetails {
        sim::ObjectId id;
        bool exists = false;
        sim::ObjectKind kind = sim::ObjectKind::Object;
        std::string name;
        std::string prototype;
        Vec3 position;
        Mat3 rotation;
        std::uint32_t flags = 0;
        sim::PlayerId owner = sim::kNoPlayer;
        int user_data = 0;
        std::vector<sim::ObjectCommand> raw_commands;

        bool has_mover = false;
        float heading = 0;
        float speed = 0;
        float max_speed = 0;
        sim::Response response = sim::Response::None;
        std::vector<sim::Action> actions;
        std::uint32_t route_next = 0;
        std::uint32_t route_size = 0;
        std::uint32_t equipment = 0;
        sim::ObjectId vehicle;
        sim::ObjectId house;
        sim::ObjectId linked;
        sim::ObjectId pulling;
        sim::ObjectId loaded_on;
        sim::ObjectId enclosed_person;
        std::vector<sim::ObjectId> passengers;
        std::uint32_t max_passengers = 0;
        std::vector<sim::ObjectId> transports;
        std::uint32_t max_transports = 0;
        std::vector<sim::ObjectId> carried_objects;
        std::vector<sim::ObjectId> waggons;

        bool has_person = false;
        sim::PersonState person;

        float energy = 0;
        float max_energy = 0;

        bool has_unit_proto = false;
        std::int32_t unit_type = 0;
        std::int32_t proto_passengers = -1;
        std::int32_t proto_transports = -1;
        std::uint32_t door_count = 0;
        std::uint32_t equip_doors = 0;
        std::uint32_t person_doors = 0;
        std::uint32_t special_doors = 0;
        std::uint32_t connector_count = 0;
        std::uint32_t carries = 0;
        bool hydrant = false;
    };
    void request_selection_details(double now);
    std::vector<ObjectDetails> selection_details() const;

  private:
    struct Ray {
        Vec3 origin, direction;
    };
    Ray ray_at(const Scene& scene, float x, float y, std::uint32_t width, std::uint32_t height) const;
    std::optional<Vec3> ground_hit(const Ray& ray) const;
    void pick(const Ray& ray, const sim::Snapshot& snapshot, bool add);
    // The vehicle or person nearest to the ray, or kNoObject.
    sim::ObjectId object_at(const Ray& ray, const sim::Snapshot& snapshot) const; // a unit
    // What an order or the pointer aims at: a unit, else flames, else a map object
    // (`scenery`: one that counts as the ground where no command accepts it).
    struct Aim {
        sim::ObjectId id;
        bool scenery = false;
        Vec3 point, floor; // the point aimed at, and the ground behind it
    };
    Aim aim_at(const Ray& ray, const sim::Snapshot& snapshot, const MapStream& stream) const;
    void load_command_scripts(const vfs::Vfs& vfs, Scene& scene);
    void start_free_play(const vfs::Vfs& vfs, Scene& scene);
    void choose_entry(const model::Map& map, sim::SimSetup& setup);
    // Runs `command` (empty: each unit's default action) for `units` on the simulation
    // thread, on `target` (kNoObject: the ground at `position`; several units then
    // spread out around it); `on_self`: every unit is its own target.
    void order(std::vector<sim::ObjectId> units, const std::string& command, sim::ObjectId target, Vec3 position,
               bool on_self = false, const Vec3* floor = nullptr); // floor: the target is scenery
    void request_bar(double now);
    void toggle_lights(const drivers::InputFrame& input, const sim::Snapshot& snapshot);
    void request_pointer(sim::ObjectId target, Vec3 position, double now, const Vec3* floor = nullptr);
    void sync_spawned(const sim::Snapshot& latest, MapStream& stream, Scene& scene);
    // Scripts select and deselect units (GameObject::Select); the player's choice goes back
    // the same way, so IsSelected answers for it.
    void sync_selection(const sim::Snapshot& latest);
    // A script's Camera::Set moves the view; the simulation learns where the view is.
    void sync_camera(const sim::Snapshot& latest, Scene& scene);
    std::uint32_t camera_jumps_ = 0;
    Vec3 told_eye_{}, told_forward_{};
    std::vector<sim::ObjectId> script_selected_, told_selected_; // last seen / last sent
    void place_squad(const Scene& scene);
    bool is_vehicle(sim::ObjectId id) const;
    void build_road_overlay(drivers::Renderer& renderer, Scene& scene);
    void update_route_overlay(drivers::Renderer& renderer, Scene& scene, const sim::Snapshot& snapshot);
    // Person animation (render/person_pose.hpp): a skinned part gets its own bone palette
    // and plays the clip that fits what the person does.
    // Returns the model-space transform of the right hand (bone hand_r) as posed, if any.
    std::optional<Mat4> animate_part(drivers::Renderer& renderer, Scene& scene, const Scene::Part& part,
                                     const sim::ObjectState& state, const sim::Snapshot& snapshot, double dt_ms);
    // Held equipment drawn at the hand (render::equipment_prototype); `hand` in world space.
    void hold(MapStream& stream, Scene& scene, sim::ObjectId person, std::string_view prototype, const Mat4& hand);
    struct Held {
        std::string prototype;
        Scene::Part part;
        bool seen = false; // this frame
    };
    std::unordered_map<std::uint32_t, Held> held_; // person id -> what its hand shows
    HoseView hose_view_;
    bool hose_demo_ = false;
    std::string chase_getaway_, chase_police_;
    bool chase_camera_ = false;                  // following the getaway car
    std::optional<std::pair<float, float>> chase_aim_; // where the camera was put last frame
    std::shared_ptr<OrderLog> order_log_; // used on the simulation thread only
    std::unordered_map<std::uint32_t, Vec3> hose_hands_; // this frame's hands, by person id

    struct ClipRef {
        const model::AnimationClip* clip = nullptr;
        std::vector<int> tracks;
        double duration_ms = 0;
    };
    struct ModelClips {
        std::unordered_map<std::string, ClipRef> by_name; // folded name; most specific set wins
        std::vector<Mat4> bind_local;
        int hand_r = -1; // bone index
    };
    struct PartAnim {
        std::uint32_t palette = 0;
        const ClipRef* clip = nullptr;
        double time_ms = 0;
    };
    std::unordered_map<const CpuModel*, ModelClips> model_clips_;
    std::unordered_map<render::InstanceSet::Id, PartAnim> part_anims_;
    std::vector<Mat4> anim_local_, anim_world_;
    std::vector<std::uint8_t> anim_scratch_;
    double last_frame_s_ = -1;

    // Declared before the runner: destroyed after it, once its thread has stopped.
    std::shared_ptr<std::size_t> preprocessed_ = std::make_shared<std::size_t>(0); // scripts the original had preprocessed
    std::unique_ptr<script::LegacyScriptHost> scripts_;
    std::unique_ptr<sim::SimRunner> runner_;
    // Units spawned on the simulation thread (--squad), for the stream to place.
    bool squad_pending_ = false;
    std::mutex spawned_mutex_;
    struct Spawned {
        std::uint32_t id;
        std::string prototype, name;
        bool vehicle;
        std::string label; // --squad: the name to find it by, if not its own
    };
    std::vector<Spawned> spawned_; // guarded by spawned_mutex_
    std::optional<model::TerrainTypes> terrain_types_;
    std::vector<std::uint32_t> named_ids_; // sorted: map ids of named objects
    bool hide_named_ = false;
    bool free_play_started_ = false; // the mod's fp_freeplay.script ran
    // Units made while the game runs that the stream has, by id, with their prototype.
    std::map<std::uint32_t, std::string> shown_spawned_;
    std::vector<std::uint32_t> spawned_now_; // scratch, sorted
    std::size_t hidden_upto_ = 0; // placed objects checked for hiding
    std::vector<sim::ObjectId> selected_;
    struct StartMover {
        sim::ObjectId id;
        Vec3 position;
        bool vehicle = false;
        bool named = false;
    };
    std::vector<StartMover> movers_at_start_;
    std::vector<std::uint32_t> vehicle_ids_;                       // sorted: map ids of vehicles
    std::unordered_map<std::uint32_t, UnitInfo> units_;
    std::int32_t start_money_ = 0;
    std::function<std::optional<std::string>(std::string_view)> game_string_;
    std::vector<CallableUnit> callable_;
    std::vector<std::string> mod_crew_; // Squad<n> of mod:Strings/Command_childs.xml
    // --squad's prototypes: the mod's own units when it has them (choose_squad).
    struct SquadPrototypes {
        std::string engine, ambulance, helicopter, firefighter, paramedic;
    };
    SquadPrototypes squad_;
    void choose_squad(const AssetLoader& loader, const sim::SimSetup& setup);
    // --select / input-script names of the squad (its crew carry their vehicle's name).
    std::unordered_map<std::string, std::uint32_t> labels_;
    std::array<float, 4> minimap_bounds_{-16384, -16384, 16384, 16384};
    std::optional<Vec3> entry_;                // where called units arrive
    Vec3 entry_direction_{1, 0, 0};
    float entry_distance_ = 0;                 // how far they drive in

    // Commands: results of the simulation thread for the main thread.
    mutable std::mutex ui_mutex_;
    CommandBar bar_;                             // guarded by ui_mutex_
    Pointer pointer_;                            // guarded by ui_mutex_
    sim::ObjectId hovered_;
    std::string last_called_;
    std::uint64_t messages_shown_ = 0; // seq of the last script message printed
    std::vector<sim::ObjectId> to_deselect_;     // guarded by ui_mutex_: units an order deselected
    bool drop_current_ = false;                  // guarded by ui_mutex_: the order used up the picked command
    std::atomic<bool> bar_pending_{false}, pointer_pending_{false};
    std::atomic<bool> directory_pending_{false}, details_pending_{false};
    std::vector<sim::ObjectId> bar_selection_;  // the selection of the last bar request
    double bar_requested_ = -1, pointer_requested_ = -1;
    std::vector<ObjectSummary> directory_;       // guarded by ui_mutex_
    bool directory_loaded_ = false;
    std::vector<ObjectDetails> details_;         // guarded by ui_mutex_
    std::vector<sim::ObjectId> details_selection_;
    double details_requested_ = -1;
    sim::ObjectId pointer_target_;
    std::string pointer_command_;
    std::string current_;                        // the picked command ("" for none)
    bool current_left_click_ = false;            // it runs on a left click (SetActivationByLeftClick)
    bool pointer_over_world_ = true;

    bool overlay_ = false;
    bool route_overlay_ = true;
    std::optional<render::InstanceSet::Id> roads_instance_, route_instance_;
    std::uint32_t route_mesh_ = 0;
    std::vector<render::Vertex> route_vertices_;
    FireDebug fire_debug_;
    SimFire fire_;
    ViewLights lights_;
    AssetLoader* loader_ = nullptr;
};

} // namespace oe::viewer
