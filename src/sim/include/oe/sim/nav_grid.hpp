#pragma once
// NavGrid: what kind of ground each spot of the map is, and paths across it.
//
// The map is covered by square cells (64 world units by default). Each cell has a
// terrain type, and each terrain type a speed factor per class of mover (see
// model::TerrainTypes; 0: may not enter). The types come from, in order:
//   1. the map's 256 x 256 area grid: outside the playable area, land, water
//      (docs/formats/e4m.md, "Area grid");
//   2. the map's virtual objects, areas that name a terrain type (barricades,
//      "No vehicles", deep water...), when the terrain types are known;
//   3. streets, which make their cells road (bridges cross water this way), except
//      streets mostly over water (waterways).
// People find their way across the grid with A* (8 neighbours) and shorten the
// result by line of sight. Buildings and solid props are added afterwards as obstacles
// (add_obstacle): their land cells keep the land's speeds for vehicles but stop people.
// The plan for a navigation mesh is in docs/sim.md.

#include "oe/core/math.hpp"
#include "oe/model/map.hpp"
#include "oe/model/terrain_types.hpp"

#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace oe::sim {

using model::MoverClass;

// A deck this far above the terrain leaves room for a person under it: two levels of ground
// there. A point this far below a deck is under it (docs/sim.md "Under bridges").
inline constexpr float kUnderBridge = 112;

// Reused buffers of a grid search; one per thread.
struct GridSearchScratch {
    std::vector<float> cost;
    std::vector<std::uint32_t> parent;
    std::vector<std::uint32_t> stamp;
    std::uint32_t generation = 0;
    std::vector<std::pair<float, std::uint32_t>> open; // heap of (estimate, cell)
    std::vector<std::uint32_t> cells;
};

class NavGrid {
  public:
    // Built-in terrain types, always present at these indices.
    static constexpr std::uint8_t kOutside = 0; // nothing may enter
    static constexpr std::uint8_t kLand = 1;    // every ground class
    static constexpr std::uint8_t kWater = 2;   // boats, divers, aircraft
    static constexpr std::uint8_t kRoad = 3;    // as land; replaced by the "Road" type if given

    struct Options {
        float cell_size = 64;
        const model::TerrainTypes* terrain_types = nullptr; // for virtual objects and "Road"
    };

    NavGrid() = default;
    static NavGrid build(const model::Map& map, const Options& options);
    static NavGrid build(const model::Map& map) { return build(map, Options{}); }

    std::uint32_t width() const { return width_; }
    std::uint32_t height() const { return height_; }
    float cell_size() const { return cell_; }
    Vec2 origin() const { return origin_; }
    bool empty() const { return types_.empty(); }

    // Cell (column, row) of a world position, or nullopt outside the grid.
    std::optional<std::uint32_t> cell_at(float x, float y) const;
    Vec3 cell_center(std::uint32_t cell) const; // z = 0
    std::uint8_t type_of_cell(std::uint32_t cell) const { return types_[cell]; }
    // Whether a box standing there has its middle or a corner in the area outside play: a
    // script stages vehicles on that edge, a few units inside with the body over it.
    bool reaches_outside(Vec3 at, float heading, float half_length, float half_width) const {
        const float c = std::cos(heading), s = std::sin(heading);
        const auto outside = [&](float along, float across) {
            const auto cell = cell_at(at.x + c * along - s * across, at.y + s * along + c * across);
            return cell && type_of_cell(*cell) == kOutside;
        };
        return outside(0, 0) || outside(half_length, half_width) || outside(half_length, -half_width) ||
               outside(-half_length, half_width) || outside(-half_length, -half_width);
    }
    // Ground under a virtual area, including any street crossing it.
    std::uint8_t open_type(std::uint32_t cell) const {
        return street_[cell] && ground_[cell] != kOutside ? kRoad : ground_[cell];
    }
    // What lies under a street's deck: what the area grid says where that is not land (water
    // under a bridge), else the cell's type. A street beneath a deck cannot be told from the
    // deck's, so ground there counts as road.
    std::uint8_t under_type(std::uint32_t cell) const {
        return types_[cell] == kRoad && ground_[cell] != kLand ? ground_[cell] : types_[cell];
    }
    // Water: boats may enter, cars may not (the area grid's water, "Deep Water" areas...).
    bool water_cell(std::uint32_t cell) const {
        const std::uint16_t mask = class_mask_[types_[cell]];
        return (mask & (1u << static_cast<unsigned>(MoverClass::Boat))) != 0 &&
               (mask & (1u << static_cast<unsigned>(MoverClass::Car))) == 0;
    }
    // Whether a street cell was laid over water (a bridge, however low above the bed).
    bool water_under_street(std::uint32_t cell) const {
        return cell < water_bridge_.size() && water_bridge_[cell];
    }
    // Bridges have two independently traversable layers. Keep the actual terrain below
    // the deck so a shallow-water passage can still exclude big ships.
    void set_water_clearance(std::uint32_t cell, bool clear) { water_clear_[cell] = clear; }
    // Speed factor of `c` at a world position (0 outside the grid).
    float speed(MoverClass c, float x, float y) const;
    bool passable(MoverClass c, float x, float y) const { return speed(c, x, y) > 0; }
    // Route workers use the stable terrain. A crossing is a temporary wait,
    // just like a red light, and does not change the path to the destination.
    bool terrain_passable(MoverClass c, float x, float y) const;
    void set_rail_gate(std::span<const Vec3> polygon, bool closed);
    bool rail_gate_blocks(MoverClass c, Vec3 point) const;
    const std::vector<model::TerrainType>& types() const { return table_; }

    // Height of the street surface in a road cell (bridges, ramps), or nullopt off the streets.
    std::optional<float> deck_height(float x, float y) const;
    // Lay a road surface across water and stamp its height on the affected cells.
    void install_bridge(Vec3 start, Vec3 end, float half_width);

    // Marks the land cells whose centre lies inside a rectangle (centre, half length along
    // `heading`, half width) as an obstacle for people (Civilian, Squad, Animal); vehicles,
    // roads, water and areas keep their types. Returns how many cells it marked.
    std::size_t add_obstacle(Vec3 centre, float half_length, float half_width, float heading);
    // Takes back one add_obstacle of the same rectangle; cells no other obstacle covers are land again.
    void remove_obstacle(Vec3 centre, float half_length, float half_width, float heading);
    // Gives the cells inside the polygon the named terrain type at run time (a mod's gate
    // or station lights). A type that restricts nobody puts back the ground and streets
    // under it. False for an unknown type.
    bool set_area_terrain(std::span<const Vec3> polygon, std::string_view type);
    // The terrain of an area made at run time: it lies over everything else and remove_layer
    // gives the cells back. `key` names the area; setting it again replaces it. Edits below a
    // layer (set_area_terrain, obstacles) show once it is gone. False for an unknown type.
    bool set_layer(std::uint32_t key, std::span<const Vec3> polygon, std::string_view type);
    void remove_layer(std::uint32_t key);
    // Whether road traffic must stop before this spot: an area a script closed to it, or
    // one of the map's that keeps out traffic but not cars ("TLRed").
    bool shut_to_traffic(float x, float y) const;
    // Share (0..1) of the cells whose centre lies inside such a rectangle that are road.
    float road_share(Vec3 centre, float half_length, float half_width, float heading) const;

    // True if a straight line from a to b crosses only cells `c` may enter.
    bool line_passable(MoverClass c, Vec3 a, Vec3 b, bool swim = false) const;

    // The passable cell centre nearest to `p` within `max_distance` (a ring search), or nullopt.
    std::optional<Vec3> nearest_passable(MoverClass c, Vec3 p, float max_distance) const;

    // A path for `c` from `from` to `to` as ground points (z = 0; callers set heights),
    // from the start (excluded) to `to` (included), shortened by line of sight. Empty
    // result: no path within `max_cells` expanded cells. Does not allocate once the
    // scratch buffers have grown.
    // `expanded`, when given, gets every expanded cell (debug view); `scratch.cells` then holds
    // the unshortened cell path of a search that found one.
    // A swimmer keeps its own walking class on land and can cross surface water and dive sites.
    // The complete route, including the bank crossing, is checked by one search.
    bool find_path(MoverClass c, Vec3 from, Vec3 to, GridSearchScratch& scratch, std::vector<Vec3>& out,
                   std::uint32_t max_cells = 200000,
                   std::vector<std::uint32_t>* expanded = nullptr, bool swim = false) const;

  private:
    struct Layer {
        std::uint32_t key = 0;
        std::uint8_t type = 0;
        std::vector<Vec3> polygon;
    };
    struct Covered {
        std::uint32_t cell = 0;
        std::uint8_t type = 0;
        bool closed = false;
    };
    // Takes the layers off (types_ and closed_ then hold what is under them) and puts them on.
    void lift();
    void lay();
    struct Lifted {
        NavGrid& grid;
        explicit Lifted(NavGrid& g) : grid(g) { grid.lift(); }
        ~Lifted() { grid.lay(); }
        Lifted(const Lifted&) = delete;
        Lifted& operator=(const Lifted&) = delete;
    };
    std::optional<std::size_t> type_index(std::string_view type) const;
    void paint(std::size_t cell, std::size_t index);
    std::vector<Layer> layers_;  // in the order they were set
    std::vector<Covered> under_; // what the covered cells have without layers

    std::uint32_t width_ = 0, height_ = 0;
    float cell_ = 64;
    Vec2 origin_; // world X, Y of the minimum corner
    // Live rail overlay, simulation thread only. Overlapping arms close independently.
    std::vector<std::uint32_t> rail_gates_;
    std::uint8_t barricade_ = 0;
    template <class Fn> void for_area_cells(std::span<const Vec3> polygon, Fn visit) const;
    std::vector<std::uint8_t> types_;         // per cell: index into table_
    std::vector<float> deck_;                 // per cell: street height, NaN off the streets
    std::vector<std::uint8_t> ground_;        // per cell: the area grid's type, under areas and streets
    std::vector<bool> street_;                // per cell: a street crosses it
    std::vector<std::uint8_t> water_bridge_;  // per cell: water terrain beneath a deck, or 0
    std::vector<bool> water_clear_;           // enough clearance for the hull
    std::uint8_t travel_type(MoverClass c, std::uint32_t cell) const {
        if ((c == MoverClass::Boat || c == MoverClass::Ship) && types_[cell] == kRoad &&
            water_clear_[cell]) return water_bridge_[cell];
        return types_[cell];
    }
    std::vector<std::uint16_t> built_;        // per cell: how many obstacles stand on it
    std::vector<bool> closed_;                // per cell: a script closed it to road traffic
    std::vector<model::TerrainType> table_;   // terrain types
    std::vector<std::uint16_t> class_mask_;   // per type: bit c set if MoverClass c may enter
    std::uint8_t obstacle_type_ = 0xff;       // the "Obstacle" type once add_obstacle made it

    template <typename Fn> void for_cells_in(Vec3 centre, float half_length, float half_width, float heading,
                                             Fn&& fn) const;
};

} // namespace oe::sim
