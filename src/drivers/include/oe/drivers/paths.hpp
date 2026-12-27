#pragma once

#include <cstdint>
#include <string>

namespace oe::drivers {

// Where the program's own files are installed, UTF-8 with a trailing separator: the executable's
// folder, or Contents/Resources in a macOS app bundle. Empty if the platform cannot say.
std::string base_path();

// The computer's memory; 0 if the platform cannot say.
std::uint64_t system_memory_bytes();

} // namespace oe::drivers
