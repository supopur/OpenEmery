#pragma once
// A list of assets with their pictures: what the "New prototype" window and the model field of a
// prototype choose from.

#include "workspace.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace oe::editor_app {

// The rows of `list` (places in `index`) in the current window; `chosen` is a path, with or without
// its device. Each row is marked `mark` + its path; `note` adds to its second line. The place of the
// row clicked, or -1.
std::int64_t asset_rows(Thumbnails& thumbnails, const editor::AssetIndex& index,
                        const std::vector<std::uint32_t>& list, const std::string& chosen, const std::string& mark,
                        const std::function<const char*(std::uint32_t)>& note = {});
// One asset as such a row, with `name` and `line` beside its picture (`asset` out of range: none).
// True when clicked.
bool asset_row(Thumbnails& thumbnails, const editor::AssetIndex& index, std::size_t asset, const char* name,
               const std::string& line, bool selected);

} // namespace oe::editor_app
