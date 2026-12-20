#pragma once
// The interface's text in the operating system's own fonts instead of the games' bitmap fonts,
// which lack most accented letters (Czech showed as "?"). The games' fonts are renderings of
// Arial, Arial Black and Tahoma, so the same faces look the same.

#include "oe/model/font.hpp"
#include "oe/model/image.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace oe::viewer {

// First available system sans face for the menus, or null if none is installed.
const std::vector<std::uint8_t>* menu_font();

// Atlas pixels per interface pixel, so text stays sharp when the HUD is scaled up.
inline constexpr std::uint32_t kSystemFontDensity = 2;

// The installed face whose widths are closest to `legacy`'s (drawn in `atlas`), with its
// capital height, baseline, line height and letter padding, times kSystemFontDensity; nothing if
// none of the faces is installed.
std::optional<model::BitmapFont> system_font(const model::BitmapFont& legacy, const model::Image& atlas);

} // namespace oe::viewer
