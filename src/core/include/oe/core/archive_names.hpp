#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace oe::text {
// Decode a set of non-ASCII archive paths only when they consistently show
// the same legacy German filename encoding. Empty means leave them alone.
std::vector<std::string> decode_german_archive_names(std::span<const std::string_view> names);
} // namespace oe::text
