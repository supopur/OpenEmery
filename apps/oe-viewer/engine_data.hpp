#pragma once

#include "oe/assets/assets.hpp"
#include "oe/model/image.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace oe::viewer {

// The engine's own data folder (data/engine of the source tree: D-123), which holds what the base
// game lacks, such as the thunder recordings and the menus' fonts. OE_ENGINE_DATA names one; else the
// `engine` folder installed with the program (beside it, or in the app bundle's Resources); else, in
// a developer build, the source tree's. Empty if there is none.
std::filesystem::path engine_data_dir();

// A file of the engine's own interface ("OpenEmery/UI/..."), or empty.
std::vector<std::uint8_t> engine_file(const std::string& path);
// A picture of the interface, by its path without a device: the game's or a mod's, else the engine's own.
std::optional<model::Image> interface_picture(assets::AssetLoader& loader, const std::string& path);

} // namespace oe::viewer
