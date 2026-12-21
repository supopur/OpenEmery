#pragma once
// Lit house windows at night in the viewer (docs/presentation.md "Lights", "House windows",
// docs/graphics-plan.md stage 2). Once a map is placed, finds the windows of every building with the
// finder fire uses (assets/openings.hpp, once per prototype, a few milliseconds a frame), hands them
// to render::NightWindowSet (the schedule, which windows are lit when) and draws them as one overlay
// mesh of glowing quads per map cell. Their light on the ground goes through the lamp map
// (ViewLights::set_window_lamps). Client-only (D-093): nothing here reads or changes the simulation.
//
// By day or with the setting off it costs nothing: no draw, no update. At night a frame costs one
// overlay draw per cell in view and, a few times a minute, an upload of the quads whose light changed.

#include "assets.hpp"
#include "scene.hpp"
#include "view_lights.hpp"

#include "oe/assets/openings.hpp"
#include "oe/drivers/renderer.hpp"
#include "oe/render/graphics_settings.hpp"
#include "oe/render/night_windows.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace oe::viewer {

class NightWindows {
  public:
    // Once per frame, before the scene is culled and the lamp map is prepared. `map_name`: the
    // seed of the city. `burnt`: objects fire has touched (their windows follow the fire); may be
    // null. `lights`: where the windows' light on the ground goes; null without the better look.
    // `budget_ms`: how long a frame may spend finding windows (0: all at once, for screenshots).
    void update(AssetLoader& loader, drivers::Renderer& renderer, Scene& scene, const MapStream& stream,
                const std::string& map_name, const render::NightWindowSettings& settings,
                const std::unordered_set<std::uint32_t>* burnt, ViewLights* lights, double budget_ms);

    // For the debug HUD and the load summary.
    struct Stats {
        bool ready = false;
        std::size_t prototypes = 0, prototypes_done = 0; // with windows to look for, looked at
        std::size_t buildings = 0;                       // placed objects with windows
        std::size_t windows = 0, doors = 0, lit = 0, ground_lamps = 0;
        std::size_t cells = 0;
        double find_ms = 0; // finding the windows, all frames
    };
    const Stats& stats() const { return stats_; }

  private:
    enum class State : std::uint8_t { Waiting, Finding, Ready };
    struct Found {
        std::vector<assets::Opening> list;
        Vec3 lo{0, 0, 0}; // the lowest point of the prototype, for the height over the ground
    };
    void begin(const MapStream& stream);
    bool find(double budget_ms);
    void build(AssetLoader& loader, drivers::Renderer& renderer, Scene& scene, const std::string& map_name);

    State state_ = State::Waiting;
    assets::OpeningFinder finder_;
    std::vector<MapStream::StaticObject> objects_;
    std::vector<const Prototype*> todo_;
    std::size_t next_ = 0;
    std::unordered_map<const Prototype*, Found> found_;
    render::NightWindowSet set_;
    struct CellDraw {
        std::uint32_t mesh = 0;
        render::InstanceSet::Id instance = 0;
        bool ok = false; // the mesh could be made
    };
    std::vector<CellDraw> draws_; // one per cell of set_
    bool shown_ = false;
    std::vector<std::uint32_t> burnt_seen_;
    Stats stats_;
};

} // namespace oe::viewer
