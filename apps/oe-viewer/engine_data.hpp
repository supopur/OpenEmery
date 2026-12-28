#pragma once

#include <filesystem>

namespace oe::viewer {

// The engine's own data folder (data/engine of the source tree: D-123), which holds what the base
// game lacks, such as the thunder recordings and the menus' fonts. OE_ENGINE_DATA names one; else the
// `engine` folder installed with the program (beside it, or in the app bundle's Resources); else, in
// a developer build, the source tree's. Empty if there is none.
std::filesystem::path engine_data_dir();

} // namespace oe::viewer
