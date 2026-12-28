#pragma once
// Shared by the game's and the viewer's loading screens.

#include <imgui.h>

#include <utility>

namespace oe::viewer {

// The part of a `Loading/bg_*` texture to stretch over a window of this size. The scene is the
// top 1024 x 768 of a 1024 x 1024 texture; it keeps its proportions and the longer side is cut.
inline std::pair<ImVec2, ImVec2> loading_backdrop_uv(ImVec2 window) {
    constexpr float kHeight = 0.75f, kAspect = 4.0f / 3.0f;
    const float aspect = window.y > 0 ? window.x / window.y : kAspect;
    const float u = aspect < kAspect ? aspect / kAspect : 1.0f;
    const float v = aspect > kAspect ? kAspect / aspect : 1.0f;
    return {{(1 - u) * 0.5f, (1 - v) * 0.5f * kHeight}, {(1 + u) * 0.5f, (1 + v) * 0.5f * kHeight}};
}

} // namespace oe::viewer
