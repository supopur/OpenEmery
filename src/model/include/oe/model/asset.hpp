#pragma once
// What a mod project is made of, as the editor sees it, independent of file formats.

#include <cstdint>
#include <string>

namespace oe::model {

enum class AssetKind : std::uint8_t { Prototype, Model, Texture, Sound, Map };
inline constexpr std::size_t kAssetKinds = 5;

struct ModInfo {
    std::string id;      // letters, digits and '_'
    std::string name;    // as shown
    std::string version; // major.minor.patch
    std::string author;
    std::string info; // a description

    bool operator==(const ModInfo&) const = default;
};

} // namespace oe::model
