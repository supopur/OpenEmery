#pragma once
// The settings mods declare, with the values saved for this user (docs/sim.md "Mod settings").
// The server loads them when it creates a game, and they stay as they are while it runs; an
// options page (oe-viewer's, later the main menu) loads them, changes values and saves them
// before a game starts.

#include "oe/model/mod_config.hpp"
#include "oe/vfs/vfs.hpp"

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace oe::server {

using ConfigLog = std::function<void(const std::string&)>;

// Every mounted folder's oeconfig.toml, lowest layer first, with the values saved in `dir`
// (empty: defaults). Bad files and values are logged and left at their defaults.
std::vector<model::ConfigSetting> load_mod_config(const vfs::Vfs& vfs, const std::filesystem::path& dir,
                                                  const ConfigLog& log);

// Writes `<dir>/<mod>.toml` for every mod whose values differ from their defaults or whose file
// exists.
void save_mod_config(const std::filesystem::path& dir, const std::vector<model::ConfigSetting>& settings,
                     const ConfigLog& log);

} // namespace oe::server
