#pragma once
// The native map: a folder of small text files that two people can edit and git can merge
// (docs/formats/native-map.md). Writing the same map twice gives the same bytes, and reading what
// was written gives the same map.
//
// Nothing here touches the disk: a map is a set of files by their path in the map's folder.

#include "oe/codec/native/toml.hpp"
#include "oe/core/bytes.hpp"
#include "oe/core/math.hpp"
#include "oe/core/result.hpp"
#include "oe/model/map.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace oe::codec::native {

inline constexpr std::int64_t kMapSchema = 1;
// A chunk is a square of this side; what lies in it is in its folder. In game units.
inline constexpr float kMapChunkSize = 2048;
inline constexpr const char* kMapFile = "map.toml";

using FileSet = std::map<std::string, Bytes, std::less<>>; // '/' between folders

// What the editor keeps about an object beyond what the game's maps have.
struct NativeObject {
    std::uint64_t id = 0; // for life, never 0; the order of the ids is the order of the map's list
    Vec3 scale{1, 1, 1};
    std::uint64_t group = 0; // 0: in none
    bool hidden = false, locked = false;

    bool operator==(const NativeObject&) const = default;
};

struct NativeMap {
    model::Map map;
    std::vector<NativeObject> objects;     // one for each of map.objects, ids ascending
    std::vector<std::uint64_t> entity_ids; // one for each of map.entities, ascending
    std::optional<model::TerrainTexture> floor;
    // The in-game map's picture as a PNG of 256 x 256 (`minimap.png`); empty: the map has none.
    Bytes picture;
    // Keys this version does not know, of hand edits or a later one: written back where they were.
    std::map<std::uint64_t, Table> unknown;       // of an object or entity, by its id
    std::map<std::string, Table> unknown_of_file; // at the top of a file, by its path
};

// Whether `path` in a map folder is a file of the map: what a save may replace or remove. Anything
// else in the folder is left alone.
bool is_map_file(std::string_view path);

Result<FileSet> write_map(const NativeMap& map);
// Strict: a file that cannot be read whole is an error naming it, so that a save never drops what
// was not understood.
Result<NativeMap> read_map(const FileSet& files);

// Calls `change` on every reference to another file (prototypes, textures, the sound of an area);
// what it returns, if anything, takes the reference's place. The number replaced.
std::size_t change_references(model::Map& map,
                              const std::function<std::optional<std::string>(const std::string&)>& change);

// Brings one parsed file of schema `from` up to the next, for each step of `chain`: chain[n] takes
// schema n + 1 to n + 2. A file newer than the chain reaches, or without a schema, is an error.
using Upgrade = void (*)(Table& file);
Result<void> upgrade_schema(Table& file, std::span<const Upgrade> chain);

} // namespace oe::codec::native
