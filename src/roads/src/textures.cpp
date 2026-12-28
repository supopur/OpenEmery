#include "oe/roads/textures.hpp"

#include <array>
#include <cstdint>

namespace oe::roads {
namespace {

struct Plain {
    const char* name;
    std::array<std::uint8_t, 3> rgb;
};
constexpr std::array kPlain{
    Plain{kAsphalt, {88, 89, 92}},      Plain{kDarkAsphalt, {60, 61, 64}}, Plain{kConcrete, {150, 148, 142}},
    Plain{kCobble, {106, 102, 97}},     Plain{kGravel, {132, 125, 113}},   Plain{kDirt, {104, 84, 62}},
    Plain{kPaving, {142, 139, 133}},    Plain{kKerbStone, {170, 168, 162}}, Plain{kGrass, {72, 98, 44}},
    Plain{kBusLane, {122, 62, 54}},     Plain{kBikeLane, {70, 104, 78}},   Plain{kWhite, {226, 226, 222}},
};
constexpr auto kNames = [] {
    std::array<const char*, kPlain.size()> out{};
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i] = kPlain[i].name;
    }
    return out;
}();

} // namespace

std::span<const char* const> texture_names() { return kNames; }

std::vector<std::string> texture_files(std::string_view name) {
    if (!is_road_texture(name)) {
        return {};
    }
    const std::string stem = "Textures/Roads/" + std::string(name.substr(kTexturePrefix.size()));
    return {stem + ".dds", stem + ".png", stem + ".jpg"};
}

std::optional<model::Image> texture(std::string_view name) {
    for (const Plain& p : kPlain) {
        if (name != p.name) {
            continue;
        }
        model::Image out;
        out.width = out.height = 4;
        for (int i = 0; i < 16; ++i) {
            out.rgba.insert(out.rgba.end(), {p.rgb[0], p.rgb[1], p.rgb[2], 255});
        }
        return out;
    }
    return std::nullopt;
}

} // namespace oe::roads
