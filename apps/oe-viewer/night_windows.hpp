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

#include <atomic>
#include <cstdint>
#include <memory>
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
    // `at_once`: finds the windows of a new map in this call (screenshots, benchmarks), not on a loader
    // thread while the game goes on.
    void update(AssetLoader& loader, drivers::Renderer& renderer, Scene& scene, const MapStream& stream,
                const std::string& map_name, const render::NightWindowSettings& settings,
                const std::unordered_set<std::uint32_t>* burnt, ViewLights* lights, bool at_once);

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
    enum class State : std::uint8_t { Waiting, Finding };
    struct Found {
        std::vector<assets::Opening> list;
        Vec3 lo{0, 0, 0}; // the lowest point of the prototype, for the height over the ground
    };
    // Houses that came since the last batch; false if too few to be worth one.
    bool begin(const MapStream& stream);
    void build(AssetLoader& loader, drivers::Renderer& renderer, Scene& scene, const std::string& map_name);

    State state_ = State::Waiting;
    // Finding the windows of some houses: on any thread, it holds all it reads.
    struct Search {
        std::vector<MapStream::StaticObject> objects;
        std::vector<const Prototype*> todo;
        std::unordered_map<const Prototype*, Found> found;
        double ms = 0;
        std::atomic<std::size_t> looked{0}; // of `todo`
        std::atomic<bool> done{false};
        void run();
    };
    std::shared_ptr<Search> search_;
    std::size_t seen_ = 0;             // of MapStream::static_count()
    std::vector<std::size_t> missed_;  // seen while their models were dropped
    std::uint32_t wait_ = 0;           // frames until the next look for new houses
    struct CellDraw {
        std::uint32_t mesh = 0;
        render::InstanceSet::Id instance = 0;
        bool ok = false; // the mesh could be made
    };
    // The houses of a map, or of a streamed map those that came together. Their windows stay when the
    // houses' models are dropped: lights in the distance.
    struct Batch {
        render::NightWindowSet set;
        std::vector<CellDraw> draws; // one per cell of `set`
        bool shown = false;
    };
    std::vector<std::unique_ptr<Batch>> batches_;
    std::uint32_t glow_ = render::kNoTexture;
    std::vector<render::LampGpu> ground_; // of all batches, if there are several
    std::uint64_t ground_revision_ = 0;   // the sum of theirs
    std::vector<std::uint32_t> burnt_seen_, dark_;
    Stats stats_;
};

} // namespace oe::viewer
