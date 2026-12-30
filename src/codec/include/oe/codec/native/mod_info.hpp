#pragma once
// `mod.toml`, what a mod says of itself (docs/formats/native-mod.md), and where a mod keeps the
// pictures of its maps.

#include "oe/core/result.hpp"
#include "oe/model/asset.hpp"
#include "oe/model/map_picture.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace oe::codec::native {

inline constexpr std::string_view kModInfoFile = "mod.toml";
inline constexpr std::int64_t kModInfoSchema = 1;

// `schema`: the file's, which may be newer than ours. `warnings`: what was left out and why.
// Fails on bad TOML or a file of another kind.
Result<model::ModInfo> read_mod_info(std::string_view text, std::int64_t* schema = nullptr,
                                     std::vector<std::string>* warnings = nullptr);
std::string write_mod_info(const model::ModInfo& info);

// A legacy mod with a mod.toml too: what the toml says, the rest from the legacy file.
model::ModInfo merge_mod_info(model::ModInfo toml, const model::ModInfo& legacy);
// The mod.toml of a legacy mod: makes an id from its name.
model::ModInfo port_mod_info(model::ModInfo legacy, bool has_icon);

bool is_video(std::string_view path); // .mpg or .mpeg

// A file of one of the original's panels that the new interface does not show: UI/Game/Navigator, InfoBar,
// Radar, VehicleBrowser, BaseWindow or Supervisor, in any case.
bool is_panel_file(std::string_view path);
// Whether a mod brings such files. `files` is a vfs::Vfs with the base game as mount 0, which does not count.
template <typename Files> bool replaces_panels(const Files& files) {
    bool found = false;
    for (std::size_t i = 1; i < files.mount_count(); ++i) {
        files.mount(i).for_each([&found](const std::string& path) { found = found || is_panel_file(path); });
    }
    return found;
}

// The file that holds a map: itself, or "map.toml" in a native map's folder; empty if there is none.
template <typename Files> std::string map_file(const Files& files, const std::string& map) {
    constexpr std::string_view kEnd = ".oemap";
    if (map.empty() || files.exists(map)) {
        return map;
    }
    if (!map.ends_with(kEnd)) {
        return {};
    }
    std::string folder = map.substr(0, map.size() - kEnd.size()) + "/map.toml";
    return files.exists(folder) ? folder : std::string();
}

// The file of a mod that holds the picture: "OpenEmery/Screens/maps.freeplay01.top.jpg".
std::string map_picture_path(const model::MapPicture& picture);
// The same for a unit's picture: "OpenEmery/Units/vehicles.fire.hlf.png" for Prototypes/Vehicles/Fire/hlf.e4p.
std::string unit_picture_path(std::string_view prototype);

} // namespace oe::codec::native
