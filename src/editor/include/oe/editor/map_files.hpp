#pragma once
// A native map's folder on the disk, as the editor reads and saves it.
//
// A save changes several files, so it is all or nothing: the new files are written beside the old
// ones, then a list of what to move and remove (.oesave), then it is done. A save cut short after
// the list is finished at the next read; one cut short before it leaves the old map.

#include "oe/codec/native/map.hpp"
#include "oe/editor/open_document.hpp"

#include <filesystem>
#include <memory>
#include <string_view>

namespace oe::editor {

// Whether a path names a native map: its map.toml.
bool is_native_map(std::string_view path);

// A new empty map: flat ground of the usual size, 32768 units each way, at noon.
codec::native::NativeMap flat_native_map();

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
