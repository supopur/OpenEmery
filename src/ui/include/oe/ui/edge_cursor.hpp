#pragma once

#include "oe/core/math.hpp"

#include <array>
#include <cstddef>

namespace oe::ui {

// Screen order. The arrow tips are the hotspots in the original 32 by 32 images.
struct EdgeCursor {
    const char* path;
    int hot_x, hot_y;
};
inline constexpr std::array<EdgeCursor, 9> kEdgeCursors{{
    {"base:UI/Game/Icons/Cursor/cursor_direction_northwest01.dds", 1, 2},
    {"base:UI/Game/Icons/Cursor/cursor_direction_north01.dds", 13, 2},
    {"base:UI/Game/Icons/Cursor/cursor_direction_northeast01.dds", 22, 2},
    {"base:UI/Game/Icons/Cursor/cursor_direction_west01.dds", 2, 12},
    {nullptr, 0, 0},
    {"base:UI/Game/Icons/Cursor/cursor_direction_east01.dds", 25, 13},
    {"base:UI/Game/Icons/Cursor/cursor_direction_southwest01.dds", 3, 24},
    {"base:UI/Game/Icons/Cursor/cursor_direction_south01.dds", 13, 29},
    {"base:UI/Game/Icons/Cursor/cursor_direction_southeast01.dds", 20, 22},
}};

constexpr std::size_t edge_cursor_index(Vec2 direction) {
    const int row = direction.y > 0 ? 0 : direction.y < 0 ? 2 : 1;
    const int col = direction.x < 0 ? 0 : direction.x > 0 ? 2 : 1;
    return static_cast<std::size_t>(3 * row + col);
}

} // namespace oe::ui
