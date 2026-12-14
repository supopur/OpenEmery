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
#include "oe/model/texture.hpp"

#include <array>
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

// Floor texture of the terrain: square tiles, assigned to the terrain's chunks.
struct TerrainTexture {
    std::uint32_t tiles_x = 0;
    std::uint32_t tiles_y = 0;
    // One entry per terrain chunk (16 x 16), as stored: an index into `tiles`.
    std::array<std::int32_t, 256> chunk_tiles{};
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
    std::vector<std::uint32_t> children; // ids of attached objects
    std::string animation;
    std::vector<std::string> commands;
    std::string path; // vehicles and persons: name of the path they follow
    PropertyNode extra;

    bool operator==(const MapObject&) const = default;
};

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

struct MapSpawnChoice {
    std::string prototype;
    float weight = 0;

    bool operator==(const MapSpawnChoice&) const = default;
};

// Any other map entity. Fields a kind does not have stay empty.
struct MapEntity {
    MapEntityKind kind = MapEntityKind::Liquid;
    std::uint32_t id = 0;
    std::string name;
    std::optional<Aabb> bounds;
    std::optional<MapPolygon> area; // ground polygon of areas, triggers, sounds
    std::vector<Vec3> points;       // Path, Street: the line's points
    // Liquid: material; VirtualObject: terrain type; FireObject: fire material;
    // Trigger: target name; Sound: sound file; StoppingPoint: target name.
    std::string reference;
    std::vector<MapSpawnChoice> spawns; // SpawnPoint
    // Decal, DetailPolygon: geometry, with the texture in materials[0].
    std::optional<Mesh> mesh;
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
    std::string preset;
    // 256 x 256 bytes, one per terrain cell block; meaning not established yet.
    std::vector<std::uint8_t> cell_grid;
    PropertyNode extra;

    bool operator==(const Map&) const = default;
};

} // namespace oe::model
