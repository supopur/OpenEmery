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
// The heights a map can have, in units (-245 m to 1065 m).
inline constexpr float kMinMapHeight = -12288, kMaxMapHeight = 53247;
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
    // The in-game map's picture as a PNG at its saved resolution (`minimap.png`); empty: the map has none.
    Bytes picture;
    // Keys this version does not know, of hand edits or a later one: written back where they were.
    std::map<std::uint64_t, Table> unknown;       // of an object or entity, by its id
    std::map<std::string, Table> unknown_of_file; // at the top of a file, by its path
};

// Heights are kept in 16 bits: z = (sample - zero) / scale. The original's maps have 32512 and 16.
struct HeightCode {
    std::int64_t zero = 32512, scale = 16;
    bool operator==(const HeightCode&) const = default;
};
// The finest code that holds all these heights: the original's for up to 2032 units down and 2063 up, else
// one of 8, 4, 2 or 1 steps a unit. None if they are out of range or not numbers.
std::optional<HeightCode> height_code(std::span<const float> heights);

// Whether `path` in a map folder is a file of the map: what a save may replace or remove. Anything
// else in the folder is left alone.
bool is_map_file(std::string_view path);

Result<FileSet> write_map(const NativeMap& map);
// Strict: a file that cannot be read whole is an error naming it, so that a save never drops what
// was not understood.
Result<NativeMap> read_map(const FileSet& files);

// --- The floor on its own: a folder `floor.toml` + `tile_NNN.dds` (docs/formats/native-map.md) ---

// A tile's file name in a floor folder: `tile_012.dds`.
std::string floor_tile_name(std::size_t i);
// Where a legacy map's native floor is looked for, from the path of its `.eft`: the same name with
// `.floor/` for the extension, so `mod:Maps/map.eft` gives `mod:Maps/map.floor/` (D-127).
std::string native_floor_folder(std::string_view eft_path);
// `floor.toml` alone: the grid and the chunk table, for `tiles.size()` tiles (their pixels are not read).
Result<Bytes> write_floor_toml(const model::TerrainTexture& floor);
// The files of a floor folder by name (`floor.toml`, `tile_000.dds`, ...).
Result<FileSet> write_floor(const model::TerrainTexture& floor);
// Reads a floor folder; `read(name)` gives one file of it by the names above. Strict, like
// `read_map`: the first thing wrong, naming its file, is the error.
Result<model::TerrainTexture> read_floor(const std::function<std::optional<Bytes>(const std::string&)>& read);

// The native floor beside a legacy map's `.eft` (`native_floor_folder`), if it has one: `read(path)` gives
// a file by the same kind of path as `eft_path`. Nothing there (no `floor.toml`) is an empty answer;
// a folder that is there but broken is an error naming the file, so the caller can say so and fall
// back to the `.eft`.
Result<std::optional<model::TerrainTexture>>
read_floor_beside(std::string_view eft_path, const std::function<std::optional<Bytes>(const std::string&)>& read);

// Calls `change` on every reference to another file (prototypes, textures, the sound of an area);
// what it returns, if anything, takes the reference's place. The number replaced.
std::size_t change_references(model::Map& map,
                              const std::function<std::optional<std::string>(const std::string&)>& change);

// Brings one parsed file of schema `from` up to the next, for each step of `chain`: chain[n] takes
// schema n + 1 to n + 2. A file newer than the chain reaches, or without a schema, is an error.
using Upgrade = void (*)(Table& file);
Result<void> upgrade_schema(Table& file, std::span<const Upgrade> chain);

} // namespace oe::codec::native
