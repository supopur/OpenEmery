#pragma once
// The look of the panels OpenEmery adds over the original's HUD (script panels; the calls'
// urgency colours): colours, fonts and the two things every one of them draws.

#include "oe/render/ui.hpp"
#include "oe/ui/panel.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace oe::ui::style {

constexpr std::uint32_t rgba(int r, int g, int b, int a = 255) {
    return static_cast<std::uint32_t>(r) | (static_cast<std::uint32_t>(g) << 8) |
           (static_cast<std::uint32_t>(b) << 16) | (static_cast<std::uint32_t>(a) << 24);
}

inline constexpr std::uint32_t kPanel = rgba(16, 19, 24, 218);
inline constexpr std::uint32_t kBorder = rgba(130, 136, 148, 170);
inline constexpr std::uint32_t kTitle = rgba(44, 52, 68, 235);
inline constexpr std::uint32_t kText = rgba(232, 232, 232);
inline constexpr std::uint32_t kDim = rgba(130, 130, 134);
inline constexpr std::uint32_t kButton = rgba(50, 58, 72);
inline constexpr std::uint32_t kButtonOver = rgba(76, 86, 106);
inline constexpr std::uint32_t kButtonDown = rgba(30, 36, 48);
inline constexpr std::uint32_t kButtonOff = rgba(36, 40, 46);
inline constexpr std::uint32_t kList = rgba(0, 0, 0, 130);
inline constexpr std::uint32_t kRowOver = rgba(70, 76, 92, 190);
inline constexpr std::uint32_t kRowPicked = rgba(56, 92, 156, 220);
inline constexpr std::uint32_t kBarBack = rgba(0, 0, 0, 170);
inline constexpr std::uint32_t kBarFill = rgba(96, 170, 84);
inline constexpr std::uint32_t kTooltip = rgba(4, 6, 8, 240);

inline const char* const kFont = "mod:Fonts/arial_8_bold";
inline const char* const kTitleFont = "mod:Fonts/arial_10_bold";
inline constexpr float kSpacing = -6.0f;

inline render::UiTextStyle text_style(UiResources& resources, float scale, std::uint32_t color,
                                      bool title = false) {
    render::UiTextStyle s;
    s.font = resources.font(title ? kTitleFont : kFont);
    s.scale = scale;
    s.char_spacing = s.font ? s.font->natural_char_spacing(kSpacing) : kSpacing;
    s.color = color;
    s.valign = model::UiVAlign::Center;
    return s;
}

// A filled rectangle in screen pixels, with a frame one layout pixel wide.
inline void draw_box(render::UiDrawList& list, const render::UiRect& s, std::uint32_t color,
                     std::uint32_t border, float scale) {
    const render::UiRect screen{-1e6f, -1e6f, 1e6f, 1e6f};
    list.quad(s, {0, 0, 1, 1}, 0, color, screen);
    if (border != 0) {
        const float t = std::max(1.0f, std::round(scale));
        list.quad({s.x0, s.y0, s.x1, s.y0 + t}, {0, 0, 1, 1}, 0, border, screen);
        list.quad({s.x0, s.y1 - t, s.x1, s.y1}, {0, 0, 1, 1}, 0, border, screen);
        list.quad({s.x0, s.y0 + t, s.x0 + t, s.y1 - t}, {0, 0, 1, 1}, 0, border, screen);
        list.quad({s.x1 - t, s.y0 + t, s.x1, s.y1 - t}, {0, 0, 1, 1}, 0, border, screen);
    }
}

} // namespace oe::ui::style
