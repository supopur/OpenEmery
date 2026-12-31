#pragma once
// Map: terrain, placed objects and the other entities of a game map.
//
// Units are game units, Z up (as in mesh.hpp). Strings are UTF-8. References to
// other files (prototypes, textures, sounds) are kept unresolved, as the source
// wrote them.
//
// Each record has an `extra` node with the source values whose meaning is not
// established yet, so that nothing is lost: an editor can save a map it did not
// fully understand. Keys are chosen by the codec; see the format docs.

#include "oe/core/math.hpp"
#include "oe/model/mesh.hpp"
#include "oe/model/property_tree.hpp"
#include "oe/model/ground_paint.hpp"
#include "oe/model/road.hpp"
#include "oe/model/texture.hpp"

#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace oe::model {

// Regular grid of terrain heights.
struct Heightfield {
    std::uint32_t width = 0;  // samples along X
    std::uint32_t height = 0; // samples along Y
    float spacing = 0;        // distance between neighbouring samples
    Vec2 origin;              // world X, Y of sample (0, 0), the minimum corner
    // World Z of sample (column, row) at heights[row * width + column], the sample
    // at origin + (column, row) * spacing.
    std::vector<float> heights;

    bool operator==(const Heightfield&) const = default;
};

// Side of a terrain chunk in world units: what one floor tile covers.
inline constexpr float kTerrainChunkSize = 2048;

struct GridSize {
    std::uint32_t x = 0, y = 0;

    std::size_t count() const { return std::size_t{x} * y; }
    bool operator==(const GridSize&) const = default;
};

// The chunks a terrain is cut into: 16 x 16 for the original's size, more for larger maps. A terrain
// that does not divide into whole chunks (small test grounds) is cut into 16 x 16 as well.
inline GridSize terrain_chunks(const Heightfield& t) {
    const auto along = [&](std::uint32_t samples) -> std::uint32_t {
        if (samples < 2 || !(t.spacing > 0)) return 0;
        const float n = static_cast<float>(samples - 1) * t.spacing / kTerrainChunkSize;
        if (n < 1 || n > 4096 || n != std::floor(n)) return 0;
        const auto whole = static_cast<std::uint32_t>(n);
        return (samples - 1) % whole == 0 ? whole : 0;
    };
    const GridSize size{along(t.width), along(t.height)};
    return size.count() ? size : GridSize{16, 16};
}

// Floor texture of the terrain: square tiles, assigned to the terrain's chunks.
struct TerrainTexture {
    std::uint32_t tiles_x = 0;
    std::uint32_t tiles_y = 0;
    // One entry per terrain chunk, as stored: an index into `tiles`. Row 0 is at +Y, column 0 at -X.
    GridSize chunks{16, 16};
    std::vector<std::int32_t> chunk_tiles = std::vector<std::int32_t>(256);
    std::vector<Texture> tiles; // tiles_x * tiles_y tiles

    bool operator==(const TerrainTexture&) const = default;
};

struct MapPolygon {
    std::vector<Vec3> points;
    std::optional<Aabb> bounds;
    PropertyNode extra;

    bool operator==(const MapPolygon&) const = default;
};

enum class MapObjectKind : std::uint8_t { Object, House, Vehicle, Person, OpenHouse };

// An instance of a prototype placed on the map.
struct MapObject {
    MapObjectKind kind = MapObjectKind::Object;
    std::uint32_t id = 0; // unique within the map; other records refer to it
    std::string name;
    std::string category;  // editor category, e.g. "Street"
    std::string prototype; // e.g. "mod:Prototypes/Objects/tree.e4p"
    Aabb bounds;
    Vec3 position;
    Mat3 rotation; // as stored, row by row
    // The IDs of the prototype's "Children" list entries that are switched on for this object
    // (likely, docs/formats/e4m.md "Object children"); see child_on_at_start.
    std::vector<std::uint32_t> children;
    std::string animation;
    std::vector<std::string> commands;
    std::string path; // vehicles and persons: name of the path they follow
    std::uint32_t object_flags = 0;
    bool parked = false; // Vehicle placement state, independent of speed and path pause.
    std::string linked_object; // vehicles: e.g. the name of a trapped person
    PropertyNode extra;

    bool operator==(const MapObject&) const = default;
};

// Whether the prototype's child `child_id` (an entry of its "Children" list; `instantiate` its
// Instantiate field) is there when the map places `object`. Instantiate 1: always. Otherwise only
// if the object lists it in `children` (KH's closed hydrants leave their open lid off; a burning
// plane's fires come on later through a script). Persons list none. Keep their props
// except for squad members, whose optional equipment is switched on by scripts.
// Wheels, Doors and Superstructures are not in this list and always there.
inline bool child_on_at_start(MapObjectKind kind, const std::vector<std::uint32_t>& children,
                              std::uint32_t child_id, bool instantiate, bool squad_member = false) {
    if (instantiate || (kind == MapObjectKind::Person && !squad_member)) {
        return true;
    }
    for (const std::uint32_t id : children) {
        if (id == child_id) {
            return true;
        }
    }
    return false;
}
inline bool child_on_at_start(const MapObject& object, std::uint32_t child_id, bool instantiate) {
    return child_on_at_start(object.kind, object.children, child_id, instantiate);
}

enum class MapEntityKind : std::uint8_t {
    Liquid,
    VirtualObject,
    Path,
    FireObject,
    Trigger,
    Street,
    SpawnPoint,
    DetailPolygon,
    WaitingPoint,
    Sound,
    Volume,
    StoppingPoint,
    Decal,
};

// How a detail polygon lies on the ground: stored as a u32 at byte 12 of its "b20" record
// (docs/formats/e4m.md, "Detail polygons").
enum class DetailBlend : std::uint32_t {
    Blend = 0,    // a picture over the ground, by its alpha
    Detail = 1,   // multiplied, twice: mid grey changes nothing
    Modulate = 2, // multiplied, once: only darkens
};
inline constexpr std::size_t kDetailBlendAt = 12;
// Values no map is known to have are drawn as the usual mode.
constexpr DetailBlend detail_blend(std::uint32_t stored) {
    return stored <= 2 ? static_cast<DetailBlend>(stored) : DetailBlend::Detail;
}

struct MapSpawnChoice {
    std::string prototype;
    float weight = 0;

    bool operator==(const MapSpawnChoice&) const = default;
};

// What a SpawnPoint makes, and how often (docs/formats/e4m.md, "SpawnPoints").
struct MapSpawnSettings {
    std::uint32_t kind = 0; // 1: vehicles, 0: persons (likely)
    float interval = 0;     // likely: seconds between spawns (14 to 40 for traffic)
    float limit = 0;        // unknown: 5 in most; perhaps the most alive at once
    float speed = 0;        // likely: speed of what spawns (6 cars, 1.7 persons; unit unknown)
    // likely: 1 spawns from the start, 0 waits for a script (the base freeplay's
    // script-driven spawn points have 0; every mod traffic spawn point has 1).
    std::uint8_t active = 1;

    bool operator==(const MapSpawnSettings&) const = default;
};

// A waiting point read from its record (docs/formats/e4m.md, "WaitingPoints"). A read-only
// view: the record's bytes stay in MapEntity::extra and are what gets written back.
struct MapWaitingPoint {
    Vec3 direction;        // the way it faces (the arrow of the editor): towards the water for landing stages
    Vec3 centre;
    float radius = 0;
    // likely: 0 civil wait, 6 landing stage of the boat trailer (TFMB), 7 of the fire boat (FMB);
    // the names of base and mod waiting points agree (tfmb1, fmb2, LandingStage1, LandingPoint1).
    std::uint8_t type = 0;

    float click_radius = 0; // 0 uses radius on maps with no separate click range
    bool active = true;

    bool operator==(const MapWaitingPoint&) const = default;
};

// Any other map entity. Fields a kind does not have stay empty.
struct MapEntity {
    MapEntityKind kind = MapEntityKind::Liquid;
    std::uint32_t id = 0;
    std::string name;
    std::optional<Aabb> bounds;
    std::optional<MapPolygon> area; // ground polygon of areas, triggers, sounds
    std::vector<Vec3> points;       // Path, Street: the line's points; SpawnPoint: its position
    // The reader also gives a Decal and a FireObject their position here, and a FireObject and a
    // Volume their bounds, from bytes kept in `extra`: for looking at, never written back.
    // Street: one value per point as stored (one value if there are no points). Value i
    // is the width of the street from point i to point i + 1; the last one is unused
    // (usually 0). Whether it is the full or the half width: see docs/formats/e4m.md.
    // Path: optional distance from the line to the right-hand vehicle lane, per
    // segment in point order. A loop includes its closing segment. Zero is valid.
    std::vector<float> widths;
    // Path: how it is followed; likely the legacy PathType: 0 forward, 1 backward,
    // 2 loop (the last point joins the first), 3 ping-pong.
    std::uint32_t path_mode = 0;
    // Liquid: material; VirtualObject: terrain type; FireObject: fire material;
    // Trigger: target name; Sound: sound file; StoppingPoint: target name;
    // SpawnPoint: the path what it spawns follows.
    std::string reference;
    std::vector<MapSpawnChoice> spawns; // SpawnPoint
    MapSpawnSettings spawn;             // SpawnPoint
    // Decal, DetailPolygon: geometry, with the texture in materials[0].
    std::optional<Mesh> mesh;
    std::optional<MapWaitingPoint> waiting; // WaitingPoint
    std::optional<MapRoadRules> road; // Street, Path: made from Map::roads when the game loads; never saved
    PropertyNode extra;

    bool operator==(const MapEntity&) const = default;
};

struct MapGroup {
    std::string name;
    std::vector<std::string> members;

    bool operator==(const MapGroup&) const = default;
};

struct MapRegion {
    std::string name;
    Vec3 position;
    std::uint32_t id = 0;

    bool operator==(const MapRegion&) const = default;
};

// A place where units arrive on or leave the map (docs/formats/e4m.md, "Entry
// points"): records with a distance are entries (units appear here and move that far
// along `direction`), records without one are exits (likely).
struct MapEntryPoint {
    Vec3 position;
    Vec3 direction;
    float distance = 0;
    // Editor-preserved u32 at offset 0 (258 in legacy maps).
    std::uint32_t kind = 0;
    // Offset 4 (u32): 0 = entry, 1 = exit.
    bool exit = false;
    // Offset 8 (u32): 0 = land, 1 = water, 2 = air.
    std::uint32_t medium = 0;
    // Offset 40 (u32): legacy VehicleType (e.g. 8 = TLF, 24 = RTW), or 500 = any/default.
    std::uint32_t vehicle_type = 0;

    bool operator==(const MapEntryPoint&) const = default;
};

// What the editor manual lists under "Map properties" besides the light texture and the map time
// (which `Map` has). Except for the water current, these are native only. The original keeps most
// properties in a 125-byte environment block (docs/formats/e4m.md). Lengths in world units.
struct MapEnvironment {
    float fog_intensity = 0;
    Vec3 fog_colour{0.7f, 0.75f, 0.8f}; // 0..1 per channel
    float storm_intensity = 0, storm_speed = 0, storm_flashes = 0;
    float snow = 0, rain = 0;
    float lightning_flash = 0;
    float object_shadow = 1, terrain_shadow = 1; // 0..1, how dark
    bool bloom = false;
    std::uint32_t bloom_passes = 2;
    float bloom_bias = 0.5f, bloom_exponent = 2, bloom_scale = 1, bloom_offset = 0;
    float current_min = 0, current_max = 0; // factors against and along the water current
    Vec3 current_direction{}; // unset means no current

    bool operator==(const MapEnvironment&) const = default;
};

// The mission's scoring table and budget. The manual names the dialog but not its fields, so a row
// is a name and a number (**unknown** what the original lists); ours, native maps only.
struct MapScoreRow {
    std::string name;
    float points = 0;

    bool operator==(const MapScoreRow&) const = default;
};

struct MapScoring {
    float budget = 0;
    std::vector<MapScoreRow> rows;

    bool operator==(const MapScoring&) const = default;
};

// An end condition of the mission: a counter compared with a value, positive (the mission is won)
// or negative (lost), optionally shown as an objective (editor manual, "Mission conditions").
// `counter` is one of the names in docs/formats/native-map.md; `comparison` one of "==", "!=", "<",
// "<=", ">", ">=". Ours, native maps only; a node-graph mission editor reads them as they are.
struct MapCondition {
    bool positive = true;
    std::string counter;
    std::string comparison = ">=";
    float value = 0;
    bool objective = false;
    std::string text; // what the objective list says

    bool operator==(const MapCondition&) const = default;
};

struct LegacyScoreRow {
    std::int32_t min = 0;
    std::int32_t max = 0;
    std::int32_t factor = 0;

    bool operator==(const LegacyScoreRow&) const = default;
};

// Scoring table stored in legacy .e4m files: 7 criteria rows (min, max, factor),
// medal id and required score percentage.
struct LegacyMapScoring {
    LegacyScoreRow injuries;
    LegacyScoreRow deaths;
    LegacyScoreRow burnt_houses;
    LegacyScoreRow burnt_vehicles;
    LegacyScoreRow burnt_objects;
    LegacyScoreRow minutes;
    LegacyScoreRow budget;
    std::int32_t medal = 0;
    std::int32_t medal_score = 0;
    bool valid = false;

    bool operator==(const LegacyMapScoring&) const = default;
};

struct Map {
    Heightfield terrain;
    std::string floor_texture; // reference to the TerrainTexture file
    std::vector<MapPolygon> boundaries;
    std::vector<std::string> precache; // prototypes to load with the map
    std::vector<MapObject> objects;
    std::vector<MapEntity> entities;
    std::vector<MapGroup> groups;
    std::vector<MapRegion> regions;
    std::string time_gradient; // sky/light colour gradient texture
    std::optional<double> start_time; // seconds after midnight, if the map says
    std::string preset;
    MapEnvironment environment;
    MapScoring scoring;
    LegacyMapScoring legacy_scoring;
    std::vector<MapCondition> conditions;
    // The area grid, 16 cells along each side of a terrain chunk: 256 x 256 bytes for the original's
    // size (docs/formats/e4m.md "Area grid"). Row 0 lies at -Y. Its size: cell_grid_size().
    std::vector<std::uint8_t> cell_grid;
    RoadNetwork roads;                           // ours, native maps only
    GroundPaint paint;                           // ours, native maps only
    std::vector<MapRoadJunction> road_junctions; // made from `roads` when the game loads; never saved
    PropertyNode extra;

    bool operator==(const Map&) const = default;
};

// Columns and rows of the map's area grid; zero when it has none or one of the wrong size.
inline GridSize cell_grid_size(const Map& map) {
    const GridSize chunks = terrain_chunks(map.terrain);
    const GridSize size{chunks.x * 16, chunks.y * 16};
    if (map.cell_grid.size() == size.count()) return size;
    return map.cell_grid.size() == 256 * 256 ? GridSize{256, 256} : GridSize{};
}

} // namespace oe::model
