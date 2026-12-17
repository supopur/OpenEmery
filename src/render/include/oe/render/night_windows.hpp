#pragma once
// Lit house windows at night (docs/graphics-plan.md stage 2, docs/presentation.md "Lights",
// "House windows"). Nothing here touches the GPU or knows a file format: it takes the windows that
// the facade finder found (assets/openings.hpp, the finder fire uses) as plain rectangles, decides
// which are lit at which time of day, and writes the quads and the ground light a renderer draws.
//
// One schedule for every building (the engine does not tell homes, offices and shops apart), with
// randomness: most windows come on around dusk, most go dark between 23:00 and 01:00, a few stay on
// all night and a few come on again before dawn. The randomness is seeded by the map's name, the
// building's id and the window's index in it, with integer arithmetic only, so every client and
// every run shows the same city. Doors stay dark. Graphics are client-only (D-093): the schedule
// is computed on the client from the map, never from the simulation.

#include "oe/core/math.hpp"
#include "oe/model/daylight.hpp"
#include "oe/render/graphics_settings.hpp"
#include "oe/render/lamps.hpp"
#include "oe/render/mesh.hpp"

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace oe::render {

// One window on a facade, in the world.
struct WindowRect {
    Vec3 center;                // on the facade
    Vec3 normal;                // out of the building, horizontal, unit
    float half_width = 0;       // along the facade
    float half_height = 0;
    float above_base = 0;       // of the centre over the building's lowest point
};

// An opening whose sill is at the building's foot and which is tall is a door, not a window:
// doors stay dark. `sill`: its lower edge over the building's lowest point.
inline constexpr float kDoorSill = 0.8f * 65;      // units; 65 units are a metre
inline constexpr float kDoorHeight = 1.2f * 65;    // taller than this (full height)
bool window_is_door(float sill, float full_height);

// ---- The schedule -------------------------------------------------------------------------------
// Times are seconds since noon (0 at 12:00, 43200 at midnight): a night is one unbroken stretch.

// The seed of a map's city: FNV-1a over the lower-cased file name without folders and extension, so
// "Maps/Freeplay.e4m" and "mod:Maps/freeplay.e4m" give the same.
std::uint64_t window_map_seed(std::string_view map_name);

// What the schedule decides for one window. A pure function of the map seed, the building's id,
// the window's index in the building and the map's dusk and dawn.
struct WindowPlan {
    float rank = 0;      // 0..1: the window can ever light only if this is below the density
    float on_from = 0;   // first lit time
    float off_at = 0;    // dark again
    float on_again = 0;  // before dawn; equal to off_again: not
    float off_again = 0;
    Vec3 color{1, 0.7f, 0.4f}; // linear, brightness included, each channel up to 1
};

// Dusk and dawn of a map for the schedule: from the day cycle, or a plain evening and morning when
// the cycle makes no sense (dawn before dusk).
model::DayCycle window_cycle(const model::DayCycle& cycle);

WindowPlan plan_window(std::uint64_t map_seed, std::uint32_t building, std::uint32_t index,
                       const model::DayCycle& cycle);
// How lit the window is at `seconds` after midnight, 0..1; not by density. Fades over a few minutes.
float window_level(const WindowPlan& plan, double seconds);
// False outside the stretch of the night in which any window can be lit (a quick day-time exit).
bool windows_may_be_lit(const model::DayCycle& cycle, double seconds);

// ---- The set of a map ---------------------------------------------------------------------------

class NightWindowSet {
  public:
    // Windows are drawn in cells of the map so that culling and uploads work on a part at a time.
    static constexpr float kCell = 8192;
    // The quad of a window: inset in the glass, a little off the wall.
    static constexpr float kInsetWidth = 0.84f, kInsetHeight = 0.80f, kLift = 1.0f;
    // Ground light: windows up to this high over the building's foot light the ground in front of
    // them (the lamp map), like a weak lamp; its state changes in steps of this many seconds.
    static constexpr float kGroundHeight = 6.0f * 65;
    static constexpr float kGroundRange = 5.0f * 65;
    static constexpr float kGroundStrength = 0.25f; // of a street lamp's
    static constexpr double kGroundStep = 600;

    struct Cell {
        Aabb bounds;
        std::vector<std::uint32_t> windows;  // indices into windows()
        std::vector<Vertex> vertices;        // four per window, in the order of `windows`
        std::vector<std::uint32_t> indices;  // six per window
        bool changed = false;                // vertices differ from what was last taken
    };
    struct Placed {
        WindowRect rect;
        std::uint32_t building = 0;
        std::uint32_t index = 0; // among the building's windows
        WindowPlan plan;
        std::uint32_t cell = 0, slot = 0; // set by build()
    };

    // A new map: forgets everything.
    void reset(std::string_view map_name, const model::DayCycle& cycle);
    // Adds the windows of one placed building, in the order the finder gave them (the schedule goes
    // by that index); doors are left out. Returns how many were kept.
    std::size_t add_building(std::uint32_t building, std::span<const WindowRect> windows);
    // Groups what was added into cells. Call once, before update().
    void build();
    bool built() const { return built_; }

    // The buildings whose windows follow their fire, not the schedule (sorted ids): dark here.
    void set_dark_buildings(std::vector<std::uint32_t> sorted);

    // Works out every window's light for `seconds` after midnight and rewrites the vertices that
    // changed (Cell::changed). Does little unless the time moved by a few seconds or the settings
    // changed; and nothing at all in daytime. Returns whether any vertex changed.
    bool update(double seconds, const NightWindowSettings& settings);
    // Marks every cell unchanged after the renderer took its vertices.
    void mark_taken();

    // Any window is lit now (the quads are worth drawing).
    bool lit() const { return lit_count_ > 0; }
    std::size_t lit_count() const { return lit_count_; }
    std::size_t window_count() const { return windows_.size(); }
    std::size_t door_count() const { return doors_; }
    const std::vector<Cell>& cells() const { return cells_; }
    const std::vector<Placed>& windows() const { return windows_; }

    // The light of lit windows near the ground, for the lamp map: the same list until the schedule
    // moves on by a step. `ground_revision` changes with it. Empty with ground_light off.
    const std::vector<LampGpu>& ground_lamps() const { return lamps_; }
    std::uint64_t ground_revision() const { return lamps_revision_; }
    // Where such lamps can be at all (every window low enough, lit or not): what the lamp map must
    // cover. An empty box if none.
    Aabb ground_reach() const { return reach_; }

  private:
    void update_ground(double seconds, const NightWindowSettings& settings, bool active, bool force);

    std::uint64_t seed_ = 0;
    model::DayCycle cycle_;
    std::vector<Placed> windows_;
    std::vector<Cell> cells_;
    std::vector<std::uint8_t> levels_; // 0..255, per window
    std::vector<std::uint32_t> dark_;
    std::size_t doors_ = 0, lit_count_ = 0;
    bool built_ = false;
    // What the last update was for.
    double last_seconds_ = -1e30;
    bool last_on_ = false;
    float last_density_ = -1, last_brightness_ = -1;
    bool dirty_ = true;
    // Ground light.
    std::vector<LampGpu> lamps_;
    std::uint64_t lamps_revision_ = 0;
    double ground_step_ = -1;
    bool last_ground_ = false;
    Aabb reach_{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
};

// The four vertices and six indices of a window's quad (indices relative to the first vertex).
// `color`: linear; `level` 0..255 goes to the vertex alpha.
void window_quad(const WindowRect& rect, Vec3 color, std::uint8_t level, Vertex out[4]);
inline constexpr std::uint32_t kWindowQuadIndices[6] = {0, 1, 2, 0, 2, 3};

// The little picture the quads are drawn with (RGBA, white with the alpha as the glow's shape: soft
// edge, light brighter in the middle and below the middle, a dim crossbar), `size` pixels square.
std::vector<std::uint8_t> window_glow_image(std::uint32_t size);

} // namespace oe::render
