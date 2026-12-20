#pragma once

#include <filesystem>

namespace oe::windows {

// Data folder selected in setup, or an empty path if the game has moved.
std::filesystem::path installed_game();

} // namespace oe::windows
