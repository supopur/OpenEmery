#pragma once
// The simulation in the viewer (--sim): a client of the game (docs/multiplayer.md). It
// starts the integrated server, which runs the map's simulation and scripts on a thread
// of its own, connects to it, moves the vehicles and persons the map stream placed by the
// replicated state, and sends the player's orders.
//
//   left click: select one, clear on ground. Shift: visible peers. Ctrl / Cmd: toggle.
//   left drag: select a rectangle. Ctrl / Cmd adds to the selection.
//               With a picked command that wants it (SetActivationByLeftClick): run it.
//   double click on a unit: select it and run its default action on itself.
//   right click: the picked command (from the command bar) runs on the target for every
//                selected unit; without one, each unit's default action (EnterCar on a
//                vehicle, EmptyCar on itself, MoveTo on the ground...). On the ground,
//                several units spread out around the point.
//   Escape: drop the picked command.
//   While a picked command waits for its target, what it could be used on near the view pulses
//   blue (the target highlight, D-131; the graphics settings' target_highlight switches it).
//   G: show the road network (centre lines, and the street edges as the map's
//      widths give them) and the route of the selection
//
// The command scripts are the game's or the mod's (Scripts/Game/Command/...); they run
// on the server. Their messages go to stderr.

#include "combat_view.hpp"
#include "crane_view.hpp"
#include "debris_view.hpp"
#include "wheel_view.hpp"
#include "fire_debug.hpp"
#include "game_link.hpp"
#include "oe/net/replay.hpp"
#include "hose_view.hpp"
#include "scene.hpp"
#include "roof_view.hpp"
#include "scene_parts.hpp"
#include "sim_fire.hpp"
#include "view_lights.hpp"

#include "oe/drivers/renderer.hpp"
#include "oe/model/key_settings.hpp"
#include "oe/model/ui.hpp"
#include "oe/net/click_selection.hpp"
#include "oe/net/lan.hpp"
#include "oe/net/lobby.hpp"
#include "oe/net/target_requests.hpp"
#include "oe/render/person_pose.hpp"
#include "oe/render/script_camera.hpp"
#include "oe/render/slush_map.hpp"
#include "oe/render/target_highlight.hpp"
#include "oe/server/server.hpp"
#include "oe/studio/project.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace oe::viewer {

class Recording; // recording.hpp
class LoadingHost;

// Where this user's mod settings are saved (OEConfig); empty if there is no such folder.
std::filesystem::path mod_settings_folder();

struct Session;
struct SetupProgress;
struct LanOptions {
    bool original_fire = true;
    bool unstuck_vehicles = true;
    bool squad_always_run = true;
    bool blue_lights_full_response = true;
    bool host = false, advertise = true, online = false;
    bool challenge = false;
    bool allow_mismatch = false;
    int lobby_players = 0;
    std::uint16_t port = net::kLanPort;
    std::string player = "player";
    std::string endpoint, pin;
    std::vector<std::string> bans;
};

class SimView {
  public:
    SimView() = default;
    ~SimView();
    SimView(const SimView&) = delete;
    SimView& operator=(const SimView&) = delete;

    // Reserve multiplayer seats before any map or simulation loading. False on cancel.
    Result<bool> prepare_lobby(AssetLoader& loader, drivers::Renderer& renderer, const std::string& map_path,
                               const LanOptions& lan, bool window, Session& session);

    // Starts the integrated server for the map, connects to it and reads the map for the
    // view's own picking. `traffic`: the map's spawn points make NPC vehicles and persons.
    // `stream` keeps the instances of objects that can burn (for char).
    Result<void> start(AssetLoader& loader, drivers::Renderer& renderer, const std::string& map_path,
                       Scene& scene, bool traffic, MapStream& stream, const LanOptions& lan,
                       std::unique_ptr<server::GameServer> continuing = {});
    // Release only an integrated server that requested another mission map.
    std::unique_ptr<server::GameServer> take_map_change();
    // The player left the multiplayer loading screen: start() failed for no other reason.
    bool load_cancelled() const { return load_cancelled_; }
    // Before start(): the screen to keep moving meanwhile.
    void set_loading(LoadingHost* host) { loading_ = host; }
    net::Lan* lan() const { return lan_.get(); }
    bool disconnected() const { return lost_; }
    bool online() const { return online_; }
    // --squad: a test squad of the player's on the roads nearest to the camera: a fire
    // engine (TLF), an ambulance (RTW), a rescue helicopter (RHC), two firefighters and
    // two paramedics.
    void spawn_squad() { squad_pending_ = true; }
    // The mod's callouts (KH's call manager lists them in its script); empty without one.
    using Callout = net::Callout;
    const std::vector<Callout>& callouts() const;
    void start_callout(int id); // through the mod's own FOXCMInsertCall command
    // --hose-demo (with --squad): the first firefighter lays a hose from the engine.
    void demo_hose() { hose_demo_ = true; }
    void demo_fight(std::string cop) { // --fight-demo [--fight-cop <prototype>]
        fight_demo_ = true;
        fight_cop_ = std::move(cop);
    }
    // --log-orders (before start()): orders, buttons and hose water marks on stderr.
    void log_orders() { log_orders_ = true; }
    // --script-event (before start()): OEEvents the server raises one second after the start.
    void raise_script_events(std::vector<server::ScriptEventRequest> events) {
        script_events_ = std::move(events);
    }
    // --log-stubs (before start()).
    void report_scripts(std::string path) { script_report_ = std::move(path); }
    void log_calls(std::string path, bool all) {
        script_calls_ = std::move(path);
        script_calls_all_ = all;
    }
    // --challenge (before start()): free play as a challenge.
    void challenge() { challenge_ = true; }
    // (before start()) The campaign mission whose unit catalogue the server uses; 0: the general one.
    void set_catalog_mission(std::int32_t index) { catalog_mission_ = index; }
    // Input, then the placed movers moved to the latest simulation state; traffic
    // the simulation spawned or removed is added to or dropped from the stream.
    // `before_draw`: runs after the player's camera is synced and reported, before
    // culling, animation and lights read `scene.camera` (the cinematic camera).
    void frame(const drivers::InputFrame& input, MapStream& stream, Scene& scene, drivers::Renderer& renderer,
               std::uint32_t width, std::uint32_t height, const std::function<void()>& before_draw = {});
    // Studio: a recording in place of a server. Before start(): what to join; afterwards: another
    // one of the same map, shown from its beginning once its first state is there.
    void play(std::shared_ptr<const net::Replay> replay);
    net::ReplayConnection* replay() const { return replay_; } // its clock; null: a real game
    // Records the game's messages; before start(), alive as long as this.
    void set_recording(Recording* recording) { recording_ = recording; }
    // The player's own keys, over those of the game or mod. Before start().
    void set_key_choices(model::KeyChoices choices) { key_choices_ = std::move(choices); }
    // After a jump in time (Studio's seeks and cuts): effects with a memory (fire, smoke, blood, debris,
    // tracks) forget it and begin anew from the state shown.
    void restart_effects(Scene& scene);
    // What has arrived from the server since the last frame: objects, answers. frame() does it too.
    void take_in();
    // Photo mode (docs/studio-plan.md): this player's picture stands still while the connection
    // goes on (net::GameClient::hold). While held, frame() sends no orders, selection, camera or
    // question of the server's, and leaves the camera alone; pass it an empty InputFrame.
    void hold(bool on);
    bool held() const { return link_ && link_->client().held(); }
    // The held picture one received tick on; false if none has arrived.
    bool step_held() { return link_ && link_->client().step_held(); }
    // The clock the effects run on, in seconds, advanced by the main loop each frame; it stands
    // still in photo mode. Never called: the steady clock.
    void set_presentation_time(double seconds);
    struct CameraLabel {
        std::string name;
        Vec3 position;
        std::uint32_t colour;
    };
    const std::vector<CameraLabel>& camera_labels() const { return camera_labels_; }
    void show_roads(Scene& scene, bool show);
    bool roads_shown() const { return overlay_; }
    void show_route(bool show) { route_overlay_ = show; }
    bool route_shown() const { return route_overlay_; }
    // The simulation's fire for the effects and sounds (SimFire), as of the last frame().
    const model::FireFrame& fire_frame() const { return fire_.frame(); }
    // Combat (docs/presentation.md "Combat"): blood, hit effects, muzzle flashes and their sounds, as
    // of the last frame(). Its apply() goes after the fire's; its cues() to ViewerAudio::combat.
    CombatView& combat() { return combat_; }
    const CombatView& combat() const { return combat_; }
    // Objects fire has touched: their windows show the fire, not the night schedule.
    const std::unordered_set<std::uint32_t>& burnt_objects() const { return fire_.burnt_objects(); }
    // --fire-demo <n>: sets the n burnable houses nearest to `centre` on fire.
    void ignite_near(Vec3 centre, std::uint32_t n);
    // The lights of the vehicles and objects as of the last frame(), or null.
    const render::LightFrame* lights() const { return lights_.frame(); }
    // --lights: groups shown switched on on every vehicle (ViewLights).
    // Studio: units shown otherwise than recorded (hidden, blue lights on or off). Empty: none.
    void set_unit_looks(const std::vector<studio::UnitLook>& looks) { unit_looks_ = looks; }
    void force_lights(std::uint16_t groups) { lights_.forced_groups = groups; }
    ViewLights& view_lights() { return lights_; }
    // The light sidecars of the selected units as of the last frame(), and the clock their
    // patterns ran on (debug HUD).
    const std::vector<std::pair<sim::ObjectId, const model::LightSetup*>>& selected_light_setups() const {
        return selected_setups_;
    }
    double light_time() const { return light_time_; }
    HoseView& hoses() { return hose_view_; }
    const ViewLights& view_lights() const { return lights_; }

  private:
    Result<void> update_client(); // GameClient::update() on the right clock
    std::shared_ptr<const net::Replay> replay_data_; // before start()
    net::ReplayConnection* replay_ = nullptr;        // owned by the client
    Recording* recording_ = nullptr;
    std::vector<std::uint32_t> hidden_lamps_;       // map ids of hidden objects (sorted), this frame
    std::vector<render::Searchlight> searchlights_; // those on, this frame
    std::vector<std::pair<sim::ObjectId, const model::LightSetup*>> selected_setups_;
    double light_time_ = 0;
    std::optional<double> presentation_offset_; // of the effects' clock from the caller's

  public:
    void light_shadows(bool on) { lights_.shadows = on; }
    const render::HeroFrame* heroes(render::InstanceSet& instances, Vec3 focus, double dt, bool all) {
        return lights_.heroes(instances, searchlights_, focus, dt, all);
    }
    void enhance_lights(bool on) { lights_.enhanced = on; }
    const render::LampFrame* lamps(AssetLoader& loader, const MapStream& stream,
                                   render::InstanceSet& instances, bool night, double dt, bool all) {
        return lights_.lamps(loader, stream, instances, night, dt, all, hidden_lamps_);
    }
    // Weather on surfaces (docs/presentation.md "Weather"): whether vehicles show the snow on their
    // roofs and leave slush tracks (render::GroundWeatherSettings; set every frame).
    void set_ground_weather(bool vehicle_snow, bool slush, float snow_override) {
        vehicle_snow_on_ = vehicle_snow;
        slush_on_ = slush;
        snow_override_ = snow_override;
    }
    // Where traffic drove in snow, over the weather grids' rectangle; empty before the first grids.
    const render::SlushMap& slush() const { return slush_; }
    // A short status for the window title.
    std::string status() const;
    // The mod's bindings with the player's own keys, and with the wheel as scripts left it (System::Execute "invertcontrol").
    model::ControlMap bindings() const { return model::with_inverted_wheel(bindings_, inverted_wheel_); }
    // The keys scripts bound (OEInput): sends the pressed actions and takes those keys from the
    // game. Before InputFrame::bind_keys.
    void script_keys(drivers::InputFrame& input);
    void script_input(const drivers::InputFrame& input);
    // The actions pressed since the last call, for the pages of mods.
    std::vector<std::string> take_script_actions() { return std::exchange(script_actions_, {}); }
    bool running() const { return link_ != nullptr; }
    FireDebug& fire_debug() { return fire_debug_; }
    const FireDebug& fire_debug() const { return fire_debug_; }

    // For the interface (hud_view.hpp).
    // The connection to the game, or null without --sim.
    GameLink* game() const { return link_.get(); }
    // How the integrated server's tick loop is doing (docs/multiplayer.md "Smooth movement"); empty without --sim.
    server::LoopStats server_loop_stats() const { return server_ ? server_->loop_stats() : server::LoopStats{}; }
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
    // Whether a left click may select the object: a player unit or a downed person.
    bool selectable(const sim::ObjectState* object) const;
    // Selects the first vehicle or person with this name (ASCII case ignored).
    bool select_by_name(const std::string& name);
    // Seats a person in a vehicle at once (--board); false while either is not there yet.
    bool board_by_name(const std::string& person, const std::string& vehicle);
    // The first vehicle or person with this name (ASCII case ignored), or none.
    sim::ObjectId find_by_name(const std::string& name) const;
    // The name of the unit call_unit() bought last, or empty.
    const std::string& last_called() const { return last_called_; }
    // The world rectangle (x0, y0, x1, y1) the map's minimap picture shows.
    const std::array<float, 4>& minimap_bounds() const { return minimap_bounds_; }
    // The same for a map picture with margins (server::padded_picture_bounds).
    const std::array<float, 4>& padded_picture_bounds() const { return padded_bounds_; }

    // Commands (the HUD's command bar). The bar of the selection, asked of the server when
    // the selection changes and a few times a second; `serial` grows with every new bar.
    struct CommandBar {
        std::vector<sim::CommandButton> buttons;
        std::vector<sim::ObjectId> units; // the selection it was made for
        std::vector<sim::ObjectId> passengers, transports;
        std::uint64_t serial = 0;
    };
    const sim::CommandButton* launch_command() const;
    std::span<const net::LaunchArea> launch_areas() const;
    void launch_at(std::size_t index);
    const CommandBar& command_bar() const { return bar_; }
    // The serial of the latest bar: copy it with command_bar() only when this changed.
    std::uint64_t command_bar_serial() const { return bar_.serial; }
    // A command button was pressed: a self-executing command runs on the selected units
    // at once; any other becomes the picked command (pressed again: dropped).
    void press_command(const sim::CommandButton& button);
    const std::string& current_command() const { return current_; }
    void drop_current_command();
    // The pointer over the world: the cursor of the command a right click would run
    // there ("" for the normal pointer), and whether the target is valid for it.
    struct Pointer {
        std::string cursor;
        bool valid = false;
        std::string label; // the command's text key, for the status line
    };
    const Pointer& pointer() const { return pointer_; }
    bool original_fire() const { return fire_.original; }
    void set_vehicle_mesh_picking(bool on) { vehicle_mesh_picking_ = on; }
    // The target highlight (D-131, docs/presentation.md "Target highlight"). While on and a picked
    // command waits for a target, frame() asks the server which objects near the view it could be
    // used on (net::TargetRequestPacer says when); off, nothing is asked or drawn. Set every frame.
    void set_target_highlight(bool on) { highlight_on_ = on; }
    // The objects of the last answer, sorted by id (debug HUD).
    const std::vector<sim::ObjectId>& targets() const { return targets_; }
    // This frame's highlight for FrameParams::targets (after frame()), or null when there is none.
    // `strength` scales the tint (the settings' target_highlight.strength).
    const render::TargetHighlightFrame* target_frame(const Scene& scene, float aspect, float strength);
    // Whether the pointer is over the world (not over the interface): the viewer tells.
    void set_pointer_over_world(bool over) { pointer_over_world_ = over; }
    // Sends a unit of the vehicle list in: the server spends its deployment costs (`price`: its
    // own and its crew's) and brings it in at the map's entry point with its crew (`crew`: the
    // persons the purchase panel seated, person unit ids; null: its default crew). `id` is the
    // unit's id in the catalogue. Refused (returns false) without enough money; in free play the
    // server also wants one owned and at the base (docs/sim.md "Purchase").
    // `free`: for nothing (the debug panel, the host only).
    bool call_unit(const std::string& id, model::Service service, std::int32_t price, bool free = false,
                   const std::vector<std::string>* crew = nullptr);
    // The purchase panel's "send to target": `count` of the unit wait for a destination.
    // Right-clicking the ground dispatches them. Escape cancels.
    // Refused (false) without enough money for one.
    bool call_unit_to_target(const std::string& id, model::Service service, std::int32_t price, int count,
                             const std::vector<std::string>* crew = nullptr);
    // Buys one vehicle for free play's fleet, or sells one at the base (sim::cmd::BuyUnit, SellUnit).
    void trade_unit(const std::string& id, bool sell);
    // A "send to target" waits for its click.
    bool picking_call_target() const { return pending_call_.has_value(); }
    // The units of the catalogue that can be called (the debug panel's list).
    struct CallableUnit {
        std::string id, prototype;
        model::Service service = model::Service::Fire;
        bool vehicle = true;
        std::int32_t price = 0;
    };
    const std::vector<CallableUnit>& callable() const { return callable_; }

    // The navigator as scripts set it, and what the interface tells them about it.
    const sim::NavigatorState& navigator() const;
    void finish_screen(std::uint32_t request);
    void report_navigator(net::NavigatorReport report);

    // Developer debug HUD (Sim/Selection): the replicated objects, and details of the
    // selected ones asked of the server.
    struct ObjectSummary {
        sim::ObjectId id;
        sim::ObjectKind kind = sim::ObjectKind::Object;
        std::string name;
        std::string prototype;
        std::uint32_t flags = 0;
    };
    void request_object_directory(bool force = false);
    const std::vector<ObjectSummary>& object_directory() const { return directory_; }

    using ObjectDetails = net::ObjectDetails;
    const std::optional<net::SelectionRect>& selection_rect() const { return selection_rect_; }
    // Drawn model bounds in the unit's frame, including the animated pose.
    struct PickBox {
        model::CollisionShape shape;
        Vec3 position;
        Mat3 rotation;
        std::uint64_t interval = 0;
    };
    const PickBox* pick_box(sim::ObjectId id) const;
    struct Hovered {
        sim::ObjectId id;
        bool scenery = false;
        net::PointerHits hits{};
    };
    Hovered hovered(const Scene& scene, const MapStream& stream, float x, float y, std::uint32_t width,
                    std::uint32_t height) const;
    void request_selection_details(double now);
    const std::vector<ObjectDetails>& selection_details() const;

  private:
    struct Ray {
        Vec3 origin, direction;
        Vec3 forward, right, up;
        Vec2 cursor, centre;
        float focal;

        std::optional<Vec2> project(Vec3 point) const;
        struct ProjectedBox {
            std::array<Vec2, 8> corners;
            net::SelectionRect bounds;
        };
        std::optional<ProjectedBox> project_box(const PickBox& box) const;
    };
    Ray ray_at(const Scene& scene, float x, float y, std::uint32_t width, std::uint32_t height) const;
    std::optional<Vec3> ground_hit(const Ray& ray) const;
    std::optional<Vec2> selection_start_;
    std::optional<net::SelectionRect> selection_rect_;
    void pick(sim::ObjectId hit, const sim::Snapshot& snapshot, net::SelectClick mode, const Ray& ray,
              const MapStream& stream, const net::SelectionRect* drag = nullptr);
    using PickHits = std::vector<MapStream::PickHit>;
    sim::ObjectId unit_hits(const Ray& ray, const sim::Snapshot& snapshot, const Scene& scene,
                            const MapStream& stream, PickHits& hits) const;
    // Contextual candidates ranked by ray depth, with the ground as the fallback.
    struct Aim {
        sim::ObjectId id;
        bool scenery = false;
        Vec3 point, floor; // the point aimed at, and the ground behind it
        std::vector<sim::ObjectId> behind; // further objects under the pointer
        sim::ObjectId unit{}; // left-click selection candidate
        bool has_ground = false;
        std::int32_t door = 0;
    };
    bool vehicle_mesh_picking_ = true;
    std::unordered_map<std::uint32_t, PickBox> pick_boxes_;
    Aim aim_at(const Ray& ray, const sim::Snapshot& snapshot, const Scene& scene,
               const MapStream& stream) const;
    // Sends the order: `command` (empty: each unit's default action) for `units` on
    // `target` (kNoObject: the ground at `position`); `on_self`: every unit is its own
    // target; `floor`: the target is scenery, with this ground behind it and the map objects
    // `behind` it under the pointer.
    void order(const std::vector<sim::ObjectId>& units, const std::string& command, sim::ObjectId target,
               Vec3 position, bool on_self = false, const Vec3* floor = nullptr,
               const std::vector<sim::ObjectId>& behind = {}, std::int32_t door = 0);
    void request_bar(double now);
    // With OE_VIEWER_VERBOSE: once a second, the server's loop and the client's playout clock on stderr.
    void log_net_stats();
    double net_log_s_ = 0;
    void update_object(sim::ObjectId id);
    // Hides what the game hid or removed of the map's standing objects, and shows again.
    void apply_hidden(MapStream& stream, Scene& scene);
    const studio::UnitLook* look_of(sim::ObjectId id) const;
    std::vector<studio::UnitLook> unit_looks_; // a few
    void request_pointer(sim::ObjectId target, Vec3 position, double now, const Vec3* floor = nullptr,
                         const std::vector<sim::ObjectId>& behind = {}, std::int32_t door = 0,
                         const sim::CommandButton* launch = nullptr);
    // The target highlight: asks for the picked command's targets around the view when due, and
    // gathers the instances of those the last answer named.
    void request_targets(const Scene& scene, std::uint32_t width, std::uint32_t height, double now);
    void gather_target_parts(const MapStream& stream);
    void clear_targets();
    void sync_spawned(const sim::Snapshot& latest, MapStream& stream, Scene& scene);
    // Scripts select and deselect units (GameObject::Select); the player's choice goes back
    // the same way, so IsSelected answers for it.
    void sync_selection(const sim::Snapshot& latest);
    // A script's Camera::Set moves the view; the simulation learns where the view is.
    // `time`: the simulation's, also between ticks; `where` interpolates an object's place.
    void sync_camera(const sim::Snapshot& latest, double time,
                     const std::function<std::optional<Vec3>(std::uint32_t)>& where, Scene& scene);
    render::ScriptCameraDriver camera_driver_; // what scripts ask of the camera
    std::uint32_t camera_jumps_ = 0;
    Vec3 told_eye_{}, told_forward_{}, told_up_{};
    std::vector<sim::ObjectId> script_selected_, told_selected_; // last seen / last sent
    bool is_vehicle(sim::ObjectId id) const;
    void build_road_overlay(drivers::Renderer& renderer, Scene& scene);
    void update_route_overlay(drivers::Renderer& renderer, Scene& scene, const sim::Snapshot& snapshot);
    // Person animation (render/person_pose.hpp): a skinned part gets its own bone palette
    // and plays the clip that fits what the person does.
    // Returns the model-space transform of the right hand (bone hand_r) as posed, if any.
    struct PersonContext {
        float speed = 0;   // to walk at: its own, or for a held person its officer's
        float aim_yaw = 0; // radians the upper body turns to face its target (0: none known)
        const sim::SceneActor* acting = nullptr; // in a joint scene: its clip, by the simulation's clock
        double time = 0;                         // simulated seconds this frame shows
    };
    std::optional<Mat4> animate_part(drivers::Renderer& renderer, Scene& scene, const Scene::Part& part,
                                     const sim::ObjectState& state, const sim::Snapshot& snapshot,
                                     double dt_ms, const PersonContext& context, const Mat4& local,
                                     float seen_px, Aabb* pick_bounds);
    // A held (arrested or linked) person is drawn straight ahead of its officer, from the officer's
    // drawn place, and moves there over render::kLeadBlendSeconds when taken hold of (D-135).
    // Returns the transform to draw it with; `speed` becomes the officer's while held.
    Mat4 place_held(sim::ObjectId id, const sim::ObjectState& state, const sim::Snapshot& latest,
                    const sim::Snapshot& previous, float alpha, const Mat4& own, float dt, float& speed);
    struct LeadState {
        Mat4 drawn;            // the transform drawn last frame
        float held_for = -1;   // seconds held (-1: not held)
        bool seen = false;     // this frame
    };
    std::unordered_map<std::uint32_t, LeadState> lead_; // persons by id
    // Held equipment drawn at the hand (render::equipment_prototype); `hand` in world space.
    void hold(drivers::Renderer& renderer, MapStream& stream, Scene& scene, const sim::ObjectState& person,
              std::string_view prototype, const Mat4& hand, const Mat4& world);
    struct Held {
        std::string prototype;
        Scene::Part part;
        double phase_start_ms = 0;
        std::uint8_t phase = 0;
        bool seen = false; // this frame
    };
    std::unordered_map<std::uint32_t, Held> held_; // person id -> what its hand shows
    HoseView hose_view_;
    CraneCables crane_cables_;
    bool hose_demo_ = false;
    bool fight_demo_ = false;
    std::string fight_cop_;
    std::vector<render::Dent> dents_; // of the vehicle being drawn
    PartRemovals removals_;           // the same, the parts taken off it
    RoofCuts roofs_;                  // and the roofs cut off vehicles
    std::unordered_map<std::uint32_t, Vec3> hose_hands_; // this frame's hands, by person id
    // Wheels of driving vehicles, by id: where the vehicle was last frame, how far it has rolled
    // and how sharply it turns (docs/presentation.md "Wheels").
    struct WheelState {
        Vec3 position{};
        float yaw = 0, bend = 0; // bend: turn per unit driven (+ left), eased
        Mat4 last_world{};
        bool on_snow = false;
        double rolled = 0;
        float base = 0; // front axle to the middle of the others
        bool seen = false;
    };
    std::unordered_map<std::uint32_t, WheelState> wheels_;

    struct ClipRef {
        const model::AnimationClip* clip = nullptr;
        std::vector<int> tracks;
        double duration_ms = 0;
    };
    struct ModelClips {
        std::unordered_map<std::string, ClipRef> by_name; // folded name; most specific set wins
        std::vector<Mat4> bind_local;
        std::vector<std::uint8_t> upper_mask; // render::upper_body_mask
        int hand_r = -1; // bone index
    };
    struct PartAnim {
        std::uint32_t palette = 0;
        sim::ObjectId owner; // a pooled part can be assigned to a different person
        render::PersonAnimator animator; // base clip, one-shots, fades
        double posed_ms = -1;            // anim_clock_ms_ of the pose on the GPU; -1: none yet
        std::optional<Mat4> hand;        // of that pose
        // The last joint scene clip and the one it fades in from (start -1: not in a scene).
        std::string scene_clip, scene_from;
        double scene_ms = 0, scene_from_ms = 0, scene_start = -1;
    };
    struct ClipLookup; // render::ClipSource over a ModelClips
    std::unordered_map<std::string, model::ClipPlayback> clip_playback_;
    std::unordered_map<const CpuModel*, ModelClips> model_clips_;
    std::unordered_map<render::InstanceSet::Id, PartAnim> part_anims_;
    std::vector<Mat4> anim_local_, anim_world_, anim_fade_, anim_upper_; // scratch, one per bone
    std::vector<std::uint8_t> anim_scratch_;
    double anim_clock_ms_ = -1; // time of the displayed snapshot pair, including interpolation
    render::ViewCut cut_;      // this frame's view: what is not seen is not animated
    bool vehicle_snow_on_ = true, slush_on_ = true;
    render::SlushMap slush_;
    float snow_override_ = -1;
    std::shared_ptr<const sim::WeatherGrids> track_grid_;
    bool grid_has_snow_ = false;

    // A prototype's attached children (folded name, ID), read once.
    const std::vector<std::pair<std::string, std::int32_t>>& child_ids(const std::string& prototype);
    std::unordered_map<std::string, std::vector<std::pair<std::string, std::int32_t>>> child_ids_;
    // Keeps events pumped and the loading screen drawn while poll() returns true. False: the
    // player cancelled or closed the window.
    Result<bool> wait_loading(drivers::Renderer& renderer, const vfs::Vfs& files,
                              const std::function<bool(SetupProgress&)>& poll);
    LoadingHost* loading_ = nullptr;
    Session* session_ = nullptr; // set by prepare_lobby; outlives the view
    bool load_window_ = false, load_cancelled_ = false;
    std::int32_t catalog_mission_ = 0;
    // Declared before the link: the client leaves first, then the server stops.
    std::unique_ptr<server::GameServer> server_;
    std::unique_ptr<net::Lobby> lobby_;
    std::unique_ptr<net::Lan> lan_;
    std::unique_ptr<GameLink> link_;
    bool squad_pending_ = false; // asked for at the first frame, where the camera is
    bool log_orders_ = false;
    std::vector<server::ScriptEventRequest> script_events_;
    std::string script_report_;
    std::string script_calls_;
    bool script_calls_all_ = false;
    bool challenge_ = false;
    // Units made while the game runs that the stream has, by id, with their prototype.
    sim::SnapshotList<sim::Snapshot::Spawned> shown_spawned_;
    // The map's standing objects the game has hidden or removed, and what is drawn so.
    std::unordered_set<std::uint32_t> hidden_objects_, hidden_drawn_;
    std::unordered_set<std::uint32_t> roofless_, roofless_drawn_; // open houses drawn without ceiling
    std::unordered_set<std::uint32_t> static_ids_, animated_scenery_;
    bool lamps_dirty_ = false;
    void scenery_visibility(std::uint32_t id, bool hidden, bool roof_off);
    std::size_t standing_upto_ = 0;
    std::vector<std::uint32_t> hidden_changed_;
    std::vector<sim::ObjectId> selected_;
    std::vector<std::uint32_t> vehicle_ids_; // sorted: map ids of vehicles
    std::unordered_map<std::uint32_t, UnitInfo> units_;
    // --select / input-script names of the squad (its crew carry their vehicle's name).
    std::unordered_map<std::string, std::uint32_t> labels_;
    std::vector<CallableUnit> callable_;
    std::array<float, 4> minimap_bounds_{-16384, -16384, 16384, 16384};
    std::array<float, 4> padded_bounds_ = minimap_bounds_;

    // Answers of the server.
    CommandBar bar_;
    std::vector<net::LaunchArea> launch_areas_;
    Pointer pointer_;
    sim::ObjectId hovered_;
    std::string last_called_;
    struct PendingCall {
        std::string id;
        model::Service service = model::Service::Fire;
        std::int32_t price = 0;
        int count = 1;
        std::optional<std::vector<std::string>> crew; // as chosen on the purchase panel
    };
    void dispatch_at(Vec3 target);
    std::optional<PendingCall> pending_call_;
    Vec3 dispatch_point_{};
    double dispatch_marker_until_ = 0;
    // The click's marker waits for the server to send the unit: a refused call shows none.
    std::string dispatch_prototype_; // model::unit_prototype_key of the unit called
    double dispatch_wait_until_ = 0;
    std::uint64_t messages_shown_ = 0;                      // seq of the last script message printed
    std::uint64_t bar_answered_ = 0, pointer_answered_ = 0; // the client's serials seen
    bool bar_pending_ = false, pointer_pending_ = false;
    std::vector<sim::ObjectId> bar_selection_; // the selection of the last bar request
    std::uint8_t bar_keys_ = 0;                // and the keys held then
    double bar_requested_ = -1, pointer_requested_ = -1;
    std::vector<ObjectSummary> directory_;
    bool directory_loaded_ = false;
    std::vector<sim::ObjectId> details_selection_;
    double details_requested_ = -1;
    net::RequestPointer pointer_request_;
    bool pointer_matches(const Aim& aim) const;
    sim::ObjectId pointer_target_; // last answer for pointer_request_, retained across identical refreshes
    Hovered effective_hover(const Aim& aim, const sim::Snapshot& snapshot) const;
    std::string current_;             // the picked command ("" for none)
    bool current_left_click_ = false; // it runs on a left click (SetActivationByLeftClick)
    bool pointer_over_world_ = true;
    // The target highlight (D-131).
    bool highlight_on_ = true;
    net::TargetRequestPacer target_pacer_;
    std::uint64_t targets_answered_ = 0;                  // the client's serial seen
    std::vector<sim::ObjectId> targets_;                  // of the last answer, sorted
    std::vector<render::InstanceSet::Id> target_parts_;   // their instances, this frame
    render::TargetHighlight target_highlight_;
    double target_since_ = 0; // when the current command was picked: its pulse starts there
    std::uint8_t keys_ = 0;        // net::kLeftShift and the rest, held now
    net::NavigatorReport reported_; // what the server was last told of the navigator
    bool reported_any_ = false;
    bool lost_ = false, online_ = false;
    std::string lan_player_;
    std::chrono::steady_clock::time_point retry_at_{}, retry_until_{};

    void update_cameras(drivers::Renderer& renderer, Scene& scene, const GameLink::View& view);
    std::unordered_map<std::uint32_t, render::InstanceSet::Id> camera_instances_;
    std::vector<CameraLabel> camera_labels_;
    bool show_players_ = true;
    bool overlay_ = false;
    bool route_overlay_ = false;
    std::optional<render::InstanceSet::Id> roads_instance_, route_instance_;
    std::uint32_t route_mesh_ = 0;
    std::vector<render::Vertex> route_vertices_;
    FireDebug fire_debug_;
    SimFire fire_;
    CombatView combat_;
    DebrisView debris_view_;
    LooseWheels loose_wheels_;
    ViewLights lights_;
    std::vector<std::string> script_actions_; // take_script_actions()
    model::ControlMap bindings_;
    model::KeyChoices key_choices_;
    std::uint8_t inverted_wheel_ = 0; // model::kInvertWheel... bits from the last snapshot
    Vec3 entry_{};
    float start_pitch_ = 0;
    float resume_speed_ = 1;
    void shortcuts(const drivers::InputFrame& input, const sim::Snapshot& latest, Scene& scene);

    AssetLoader* loader_ = nullptr;
};

} // namespace oe::viewer
