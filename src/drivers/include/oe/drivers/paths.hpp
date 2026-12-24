#pragma once

#include <string>

namespace oe::drivers {

// Where the program's own files are installed, UTF-8 with a trailing separator: the executable's
// folder, or Contents/Resources in a macOS app bundle. Empty if the platform cannot say.
std::string base_path();

} // namespace oe::drivers
