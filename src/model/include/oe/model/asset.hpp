#pragma once
// What a mod project is made of, as the editor sees it, independent of file formats.

#include "oe/model/interface.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace oe::model {

enum class AssetKind : std::uint8_t { Prototype, Model, Texture, Sound, Map, Material };
inline constexpr std::size_t kAssetKinds = 6;

// What the menus of a mod show. Paths are game paths ("mod:UI/menu.jpg", "Maps/a.e4m").
struct ModMenu {
    std::string background; // a picture or an MPEG-1 video; empty: the game draws `map` itself
    std::string map;        // empty: the first free play map
    bool operator==(const ModMenu&) const = default;
};

// What its loading screen shows.
struct ModLoading {
    std::vector<std::string> images;   // one of them each time; empty: a vehicle turns in the dark
    std::vector<std::string> vehicles; // prototypes to pick from; empty: any emergency vehicle
    bool operator==(const ModLoading&) const = default;
};

// `mod.toml` (docs/formats/native-mod.md), or what a legacy mod says of itself.
struct ModInfo {
    std::string id;      // letters, digits and '_'
    std::string name;    // as shown
    std::string version; // major.minor.patch
    std::string author;
    std::string info;          // a description
    std::string icon{};        // a picture in the mod's folder
    std::string em4_version{}; // the version of Emergency 4 a legacy mod asked for ("1.3")
    ModMenu menu{};
    ModLoading loading{};
    InterfaceOptions game_interface{}; // `[interface]`; "interface" is a macro in Windows headers

    bool operator==(const ModInfo&) const = default;
};

} // namespace oe::model
