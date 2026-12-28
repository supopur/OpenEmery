#pragma once
// Draws maps for the menus with a hidden run of oe-game or oe-viewer: the game itself while it is
// played, and oe-tool and the editor when they bake a mod.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/map_picture.hpp"

#include <functional>
#include <string>
#include <vector>

namespace oe::drivers {

// oe-game or oe-viewer beside this program, or where a build puts it; empty: neither is there.
std::string find_picture_program();

// The command that writes `picture` as PNG to `out`. `folders`: the game's Data folder, then the mods.
std::vector<std::string> map_picture_command(const std::string& program,
                                             const std::vector<std::string>& folders,
                                             const model::MapPicture& picture, const std::string& out);

// Runs it and waits: the PNG. `keep_going` is asked several times a second; false stops it.
Result<Bytes> draw_map_picture(const std::string& program, const std::vector<std::string>& folders,
                               const model::MapPicture& picture, const std::function<bool()>& keep_going);

} // namespace oe::drivers
