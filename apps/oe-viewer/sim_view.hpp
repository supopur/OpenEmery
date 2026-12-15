#pragma once
// The simulation in the viewer (--sim): runs the map's simulation on a thread of
// its own, moves the vehicles and persons the map stream placed, and gives orders
// with the mouse.
//
//   left click: select the vehicle or person under the cursor; on the selected unit
//               or on empty ground: deselect. Shift + left click: add or remove a unit.
//   right click: one unit: the game's own command scripts give the order (a person
//                on a vehicle gets in, a helicopter flies there, else MoveTo); several
//                units: they spread out around the point (a direct sim command)
//   1: the selected vehicles let everybody out (EmptyCar)
//   2: the selected units drive or walk to base and leave the map (GoHome)
//   3: the selected helicopters land at the cursor (FlyToLanding)
//   G: show the road network (centre lines, and the street edges as the map's
//      widths give them) and the route of the selection
//
// The command scripts are the game's or the mod's (Scripts/Game/Command/...); they run
// on the simulation thread. Their messages go to stderr.

#include "fire_debug.hpp"
#include "scene.hpp"

#include "oe/drivers/renderer.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/runner.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <optional>
#include <string>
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
    Result<void> start(AssetLoader& loader, drivers::Renderer& renderer, const std::string& map_path, Scene& scene,
                       bool traffic);
    // STOPGAP (docs/sim.md, "Temporary stopgaps"): remove once the freeplay mission
    // script runs. Hides every named vehicle, person and object. The mods' freeplay
    // scripts hide their callout assets (named objects) at the start; until scripts
    // run, this stands in for that.
    void hide_named(Scene& scene);
    // --squad: a test squad of the player's on the roads nearest to the camera: a fire
    // engine (TLF), an ambulance (RTW), a rescue helicopter (RHC), two firefighters and
    // two paramedics (base game prototypes).
    void spawn_squad(Scene& scene);
    // Input, then the placed movers moved to the latest simulation state; traffic
    // the simulation spawned or removed is added to or dropped from the stream.
    void frame(const drivers::InputFrame& input, MapStream& stream, Scene& scene,
               drivers::Renderer& renderer, std::uint32_t width, std::uint32_t height);
    void show_roads(Scene& scene, bool show);
    // A short status for the window title.
    std::string status() const;
    bool running() const { return runner_ != nullptr; }

    // For the interface (hud_view.hpp).
    sim::SimRunner* runner() const { return runner_.get(); }
    const std::vector<sim::ObjectId>& selection() const { return selected_; }
    void set_selection(std::vector<sim::ObjectId> selection) { selected_ = std::move(selection); }
    struct UnitInfo {
        std::string prototype, name;
        bool vehicle = false;
    };
    // Prototype and name of a vehicle or person the map placed or traffic spawned.
    const UnitInfo* unit(sim::ObjectId id) const;
    // Selects the first vehicle or person with this name (ASCII case ignored).
    bool select_by_name(const std::string& name);
    // Money at the start (before start()).
    void set_start_money(std::int32_t money) { start_money_ = money; }
    // The world rectangle (x0, y0, x1, y1) the map's minimap picture shows.
    const std::array<float, 4>& minimap_bounds() const { return minimap_bounds_; }

  private:
    struct Ray {
        Vec3 origin, direction;
    };
    Ray ray_at(const Scene& scene, float x, float y, std::uint32_t width, std::uint32_t height) const;
    std::optional<Vec3> ground_hit(const Ray& ray) const;
    void pick(const Ray& ray, const sim::Snapshot& snapshot, bool add);
    // The vehicle or person nearest to the ray, or kNoObject.
    sim::ObjectId object_at(const Ray& ray, const sim::Snapshot& snapshot) const;
    void load_command_scripts(const vfs::Vfs& vfs, Scene& scene);
    // Runs the command `object` of a loaded script for every selected unit on the
    // simulation thread: CheckPossible and CheckTarget, then PushActions.
    // `target`: the actor clicked on (kNoObject: the ground at `position`); `on_self`:
    // every unit is its own target (EmptyCar, GoHome).
    void order(const std::string& object, sim::ObjectId target, Vec3 position, bool on_self = false,
               bool push_if_refused = false);
    // A right click on `target` (or the ground at `position`) with one unit selected.
    void order_click(sim::ObjectId target, Vec3 position);
    void place_squad(const Scene& scene);
    std::optional<script::ScriptId> script_of(std::string_view object) const;
    bool is_vehicle(sim::ObjectId id) const;
    void build_road_overlay(drivers::Renderer& renderer, Scene& scene);
    void update_route_overlay(drivers::Renderer& renderer, Scene& scene, const sim::Snapshot& snapshot);

    // Declared before the runner: destroyed after it, once its thread has stopped.
    std::unique_ptr<script::LegacyScriptHost> scripts_;
    std::vector<std::pair<std::string, script::ScriptId>> commands_; // command object -> its script
    std::unique_ptr<sim::SimRunner> runner_;
    // Units spawned on the simulation thread (--squad), for the stream to place.
    bool squad_pending_ = false;
    std::mutex spawned_mutex_;
    std::vector<std::pair<std::uint32_t, std::string>> spawned_; // guarded by spawned_mutex_
    std::optional<model::TerrainTypes> terrain_types_;
    std::vector<std::uint32_t> named_ids_; // sorted: map ids of named objects
    bool hide_named_ = false;
    std::vector<std::uint32_t> shown_traffic_; // sorted: spawned objects given to the stream
    std::vector<std::uint32_t> traffic_now_;   // scratch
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
    std::array<float, 4> minimap_bounds_{-16384, -16384, 16384, 16384};

    bool overlay_ = false;
    std::optional<render::InstanceSet::Id> roads_instance_, route_instance_;
    std::uint32_t route_mesh_ = 0;
    std::vector<render::Vertex> route_vertices_;
    FireDebug fire_debug_;
};

} // namespace oe::viewer
