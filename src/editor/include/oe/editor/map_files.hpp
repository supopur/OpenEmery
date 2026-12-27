#pragma once
// A native map's folder on the disk, as the editor reads and saves it.
//
// A save changes several files, so it is all or nothing: the new files are written beside the old
// ones, then a list of what to move and remove (.oesave), then it is done. A save cut short after
// the list is finished at the next read; one cut short before it leaves the old map.

#include "oe/codec/native/map.hpp"
#include "oe/editor/open_document.hpp"

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace oe::editor {

// Whether a path names a native map: its map.toml.
bool is_native_map(std::string_view path);

// --- A new map (docs/editor.md "Maps") ----------------------------------------------------------

// Sizes are in terrain chunks of 2048 units (32 cells of 64 units; 50 units = 1 m).
inline constexpr int kMinMapChunks = 1;
inline constexpr int kMaxMapChunks = 128; // what the native format holds
inline constexpr int kUsualMapChunks = 16;
inline constexpr float kMaxNewGround = 2000; // units up or down; the format's heights reach a little further

struct NewMapOptions {
    int width_chunks = kUsualMapChunks; // along X
    int depth_chunks = kUsualMapChunks; // along Y
    float ground_height = 0;            // units
    double start_time = 12 * 3600;      // seconds after midnight
    std::string time_gradient;          // the day's light texture; empty: none
};

struct MapChunks {
    int width = kUsualMapChunks, depth = kUsualMapChunks;

    bool operator==(const MapChunks&) const = default;
};

int clamp_map_chunks(int chunks);
float map_chunks_metres(int chunks);
// The size with `ratio` (width / depth) and about the area of `size`, in whole chunks within the limits.
MapChunks shape_map(MapChunks size, float ratio);
// Why `name` cannot be a map's folder under Maps/; nullptr if it can.
const char* map_name_problem(std::string_view name);
// `base`, `base_2`, `base_3`, ...: the first that is not taken.
std::string free_map_name(const std::function<bool(const std::string&)>& taken, const std::string& base = "new_map");

// A new empty map: flat ground, centred on the origin. Out of range options are clamped.
codec::native::NativeMap flat_native_map(const NewMapOptions& options = {});

// The map's files in `folder`; other files there are not looked at. An empty set if there is no
// map.toml. `finish`: first finishes a save that was cut short (only for who may write there).
Result<codec::native::FileSet> read_map_folder(const std::filesystem::path& folder, bool finish = true);

// Makes the folder's map files those of `files`: writes the ones that differ and removes the map
// files that are not among them. Returns how many were written or removed.
Result<std::size_t> save_map_folder(const std::filesystem::path& folder, const codec::native::FileSet& files);

// Finishes or forgets a save that was cut short.
Result<void> finish_map_save(const std::filesystem::path& folder);

// The files as one block of bytes: what a map document writes, for journals and autosaves.
Bytes pack_map_files(const codec::native::FileSet& files);
bool is_packed_map(ByteView data);
Result<codec::native::FileSet> unpack_map_files(ByteView data);

// The store of a map document's OpenDocument: it loads and saves the folder.
std::shared_ptr<DocumentStore> map_folder_store(std::filesystem::path folder);

} // namespace oe::editor
