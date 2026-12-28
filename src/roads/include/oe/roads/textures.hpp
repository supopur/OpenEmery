#pragma once
// The surfaces of roads by name. Built in they are plain colours: mod authors supply the pictures,
// as Textures/Roads/<name>.dds, .png or .jpg (docs/modding/roads.md).

#include "oe/model/image.hpp"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace oe::roads {

inline constexpr std::string_view kTexturePrefix = "oe:road/";

inline constexpr const char* kAsphalt = "oe:road/asphalt";
inline constexpr const char* kDarkAsphalt = "oe:road/asphalt_dark";
inline constexpr const char* kConcrete = "oe:road/concrete";
inline constexpr const char* kCobble = "oe:road/cobble";
inline constexpr const char* kGravel = "oe:road/gravel";
inline constexpr const char* kDirt = "oe:road/dirt";
inline constexpr const char* kPaving = "oe:road/paving";
inline constexpr const char* kKerbStone = "oe:road/kerb";
inline constexpr const char* kGrass = "oe:road/grass";
inline constexpr const char* kBusLane = "oe:road/bus";
inline constexpr const char* kBikeLane = "oe:road/bike";
inline constexpr const char* kWhite = "oe:road/marking";

inline bool is_road_texture(std::string_view name) { return name.starts_with(kTexturePrefix); }
std::span<const char* const> texture_names();
// Where a mod puts its own, best first: Textures/Roads/asphalt.dds, .png, .jpg.
std::vector<std::string> texture_files(std::string_view name);
// The plain colour, as a small picture; nothing if there is no surface by that name.
std::optional<model::Image> texture(std::string_view name);

} // namespace oe::roads
