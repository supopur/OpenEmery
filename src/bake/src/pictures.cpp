#include "pictures.hpp"

#include "oe/codec/legacy/campaign.hpp"
#include "oe/codec/native/mod_info.hpp"
#include "oe/vfs/path.hpp"

#include <algorithm>
#include <optional>
#include <string_view>

namespace oe::bake::detail {
namespace {
constexpr std::string_view kFolderEnd = "/map.toml", kMapEnd = ".oemap";

bool provides(const vfs::Mount& mod, const std::string& map) {
    std::string key = vfs::fold_case(vfs::parse(map).path);
    if (mod.find(key)) {
        return true;
    }
    if (!key.ends_with(kMapEnd)) {
        return false;
    }
    key.replace(key.size() - kMapEnd.size(), kMapEnd.size(), kFolderEnd); // a native map's folder
    return mod.find(key) != nullptr;
}

// A free play map as the menus name it (oe-game's Game::mount).
std::optional<std::string> free_play_map(std::string name) {
    std::string key = vfs::fold_case(name);
    if (!key.starts_with("maps/freeplay") && key != "maps/dfreeplay.e4m" &&
        key != "maps/dfreeplay.oemap" && key != "maps/dfreeplay/map.toml") {
        return std::nullopt;
    }
    if (key.ends_with(kFolderEnd)) {
        name.replace(name.size() - kFolderEnd.size(), kFolderEnd.size(), kMapEnd);
    } else if (!key.ends_with(".e4m") && !key.ends_with(kMapEnd)) {
        return std::nullopt;
    }
    return name;
}

} // namespace

std::vector<model::MapPicture> missing_pictures(const vfs::Vfs& files, const vfs::Mount& mod,
                                                const model::ModInfo& info) {
    std::vector<model::MapPicture> out;
    const auto want = [&](const std::string& map, model::MapView view) {
        model::MapPicture picture{map, view};
        const std::string path = codec::native::map_picture_path(picture);
        const bool listed = std::any_of(out.begin(), out.end(), [&](const auto& other) {
            return codec::native::map_picture_path(other) == path;
        });
        if (!listed && !files.exists(path)) {
            out.push_back(std::move(picture));
        }
    };
    std::vector<std::string> maps;
    for (auto& name : files.list()) {
        if (auto map = free_play_map(std::move(name))) {
            maps.push_back(std::move(*map));
        }
    }
    if (info.menu.background.empty() || !files.exists(info.menu.background)) {
        const std::string map = !codec::native::map_file(files, info.menu.map).empty() ? info.menu.map
                                : maps.empty()                                         ? std::string()
                                                                                       : maps.front();
        if (!map.empty()) {
            want(map, model::MapView::Night);
        }
    }
    for (const auto& map : maps) {
        if (provides(mod, map)) {
            want(map, model::MapView::Top);
        }
    }
    if (const auto data = files.read("Specs/campaign.xml")) {
        if (const auto campaign = codec::legacy::read_campaign(*data)) {
            for (const auto& mission : campaign->missions) {
                if (provides(mod, mission.map)) {
                    want(mission.map, model::MapView::Day);
                }
            }
        }
    }
    return out;
}

std::vector<std::string> check_mod_info(const vfs::Vfs& files, const model::ModInfo& info) {
    std::vector<std::string> out;
    const auto check = [&](const char* key, const std::string& path) {
        if (!path.empty() && codec::native::map_file(files, path).empty()) {
            out.push_back(std::string("mod.toml: ") + key + ": there is no " + path);
        }
    };
    check("icon", info.icon);
    check("menu.background", info.menu.background);
    check("menu.map", info.menu.map);
    for (const auto& path : info.loading.images) {
        check("loading.images", path);
    }
    for (const auto& path : info.loading.vehicles) {
        check("loading.vehicles", path);
    }
    return out;
}

} // namespace oe::bake::detail
