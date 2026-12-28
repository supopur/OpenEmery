#pragma once
// Shared by the game's and the viewer's loading screens.

#include <imgui.h>

#include <algorithm>

namespace oe::viewer {

// Draws a `Loading/bg_*` picture. Its scene is the top 1024 x 768 of a 1024 x 1024 texture, with a
// black hole that the PDA covers, so it goes where the PDA's layout is (`min`, `max`). What the
// window has beyond that is the scene mirrored outward, from no further in than the hole starts,
// fading to dark at the sides.
inline void draw_loading_backdrop(ImDrawList& draw, ImTextureID texture, ImVec2 window, ImVec2 min,
                                  ImVec2 max) {
    constexpr float kEdge = 150.0f / 1024.0f, kBottom = 0.75f;
    const float width = max.x - min.x, height = max.y - min.y;
    if (width <= 0 || height <= 0) {
        return;
    }
    const float left = std::max(min.x, 0.0f), top = std::max(min.y, 0.0f);
    const float right = std::max(window.x - max.x, 0.0f), bottom = std::max(window.y - max.y, 0.0f);
    const float u = std::min(left / width, kEdge), u2 = std::min(right / width, kEdge);
    const float v = std::min(top / height * kBottom, kEdge);
    const float v2 = std::min(bottom / height * kBottom, kEdge);
    const float xs[4] = {min.x - left, min.x, max.x, max.x + right};
    const float ys[4] = {min.y - top, min.y, max.y, max.y + bottom};
    const float us[3][2] = {{u, 0}, {0, 1}, {1, 1 - u2}};
    const float vs[3][2] = {{v, 0}, {0, kBottom}, {kBottom, kBottom - v2}};
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) {
            if (xs[column + 1] > xs[column] && ys[row + 1] > ys[row]) {
                draw.AddImage(texture, {xs[column], ys[row]}, {xs[column + 1], ys[row + 1]},
                              {us[column][0], vs[row][0]}, {us[column][1], vs[row][1]});
            }
        }
    }
    // Fade the sides into the dark, so the mirroring does not show.
    constexpr ImU32 kClear = IM_COL32(3, 8, 16, 0), kDark = IM_COL32(3, 8, 16, 255);
    if (left > 0) {
        draw.AddRectFilledMultiColor({0, 0}, {min.x, window.y}, kDark, kClear, kClear, kDark);
    }
    if (right > 0) {
        draw.AddRectFilledMultiColor({max.x, 0}, {window.x, window.y}, kClear, kDark, kDark, kClear);
    }
}

} // namespace oe::viewer
