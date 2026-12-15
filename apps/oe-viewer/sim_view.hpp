#pragma once
// The simulation in the viewer (--sim): runs the map's simulation on a thread of
// its own, moves the vehicles and persons the map stream placed, and gives orders
// with the mouse.
//
//   left click: select the vehicle or person under the cursor; on the selected unit
//               or on empty ground: deselect. Shift + left click: add or remove a unit.
//   right click: send the selection there (several units spread out around the point)
//   G: show the road network (centre lines, and the street edges as the map's
//      widths give them) and the route of the selection

#include "fire_debug.hpp"
#include "scene.hpp"

#include "oe/drivers/renderer.hpp"
#include "oe/sim/runner.hpp"

#include <memory>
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
    // Input, then the placed movers moved to the latest simulation state; traffic
    // the simulation spawned or removed is added to or dropped from the stream.
    void frame(const drivers::InputFrame& input, MapStream& stream, Scene& scene,
               drivers::Renderer& renderer, std::uint32_t width, std::uint32_t height);
    void show_roads(Scene& scene, bool show);
    // A short status for the window title.
    std::string status() const;
    bool running() const { return runner_ != nullptr; }

  private:
    struct Ray {
        Vec3 origin, direction;
    };
    Ray ray_at(const Scene& scene, float x, float y, std::uint32_t width, std::uint32_t height) const;
    std::optional<Vec3> ground_hit(const Ray& ray) const;
    void pick(const Ray& ray, const sim::Snapshot& snapshot, bool add);
    bool is_vehicle(sim::ObjectId id) const;
    void build_road_overlay(drivers::Renderer& renderer, Scene& scene);
    void update_route_overlay(drivers::Renderer& renderer, Scene& scene, const sim::Snapshot& snapshot);

    std::unique_ptr<sim::SimRunner> runner_;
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

    bool overlay_ = false;
    std::optional<render::InstanceSet::Id> roads_instance_, route_instance_;
    std::uint32_t route_mesh_ = 0;
    std::vector<render::Vertex> route_vertices_;
    FireDebug fire_debug_;
};

} // namespace oe::viewer
