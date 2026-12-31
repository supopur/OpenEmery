#pragma once
// The project file: TOML, written by the canonical writer.

#include "oe/core/result.hpp"
#include "oe/studio/project.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace oe::studio {

inline constexpr std::size_t kMaxProjectBytes = 4 * 1024 * 1024;

std::string write_project(const Project& project);

struct LoadedProject {
    Project project;
    std::vector<std::string> warnings; // unknown keys, values left out or limited
};
// Fails on bad TOML, an unknown format version or a file over the limit.
Result<LoadedProject> read_project(std::string_view text);

} // namespace oe::studio
