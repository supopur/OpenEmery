#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace oe::bake {

struct Report {
    std::size_t written = 0, unchanged = 0, reused_blocks = 0;
    std::vector<std::string> errors, warnings;
};

// Read saved inputs only. The first lower folder is the game's Data directory.
Report project(const std::filesystem::path& root, const std::vector<std::filesystem::path>& below = {});

} // namespace oe::bake
