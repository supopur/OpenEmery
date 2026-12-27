#include "modal_input.hpp"

#include "keymap.hpp"
#include "ui_script.hpp"
#include "widgets.hpp"

#include "oe/render/math.hpp"

#include <array>

namespace oe::editor_app {
namespace {

using editor::Handle;
using editor::Tool;
using render::operator+;
using render::operator*;

constexpr std::pair<Handle, const char*> kMarked[] = {
    {Handle::X, "gizmo.x"}, {Handle::Y, "gizmo.y"}, {Handle::Z, "gizmo.z"}, {Handle::XY, "gizmo.xy"}};

} // namespace

float transform_pixels() {
    return 100 * ImGui::GetFontSize() / 16;
}

Mat3 transform_axes(const Mat3& rotation) {
    Mat3 axes;
    for (int a = 0; a < 3; ++a) {
        const Vec3 axis = editor::object_axis(rotation, a);
        const auto c = static_cast<std::size_t>(a);
        axes.m[0][c] = axis.x;
        axes.m[1][c] = axis.y;
        axes.m[2][c] = axis.z;
    }
    return axes;
}

bool transform_action(Action action, Tool& tool, bool& local) {
    switch (action) {
    case Action::ToolSelect:
        tool = Tool::Select;
        break;
    case Action::ToolMove:
        tool = Tool::Move;
        break;
    case Action::ToolRotate:
        tool = Tool::Rotate;
        break;
    case Action::ToolScale:
        tool = Tool::Scale;
        break;
    case Action::LocalSpace:
        local = !local;
        break;
    default:
        return false;
    }
    return true;
}

bool transform_shelf(Tool& selected, float size, bool active) {
    bool pressed = false;
    const auto tool = [&](const char* name, Icon icon, Tool t, const char* about) {
        if (icon_button(name, icon, active && selected == t, size)) {
            selected = t;
            pressed = true;
        }
        ui_mark(std::string("tool.") + name);
        tip(about);
    };
    tool("Select", Icon::Select, Tool::Select, "Select  Q");
    tool("Move", Icon::Move, Tool::Move, "Move  W, or G to grab at once");
    tool("Rotate", Icon::Rotate, Tool::Rotate, "Rotate  E, or R to rotate at once");
    tool("Scale", Icon::Scale, Tool::Scale, "Scale  S scales at once");
    return pressed;
}

void space_combo(bool& local) {
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6);
    int value = local ? 1 : 0;
    if (ImGui::Combo("##space", &value, "Global\0Local\0")) {
        local = value != 0;
    }
    ui_mark("tool.Local");
    tip("Axes of the world or of the object (Comma)");
}

void draw_world_line(ImDrawList& draw, Vec2 from, const editor::PickView& view, const std::vector<Vec3>& points,
              bool closed, ImU32 color, float width, std::vector<std::pair<Vec2, Vec2>>& segments) {
    editor::screen_segments(view, points, closed, segments);
    for (const auto& [a, b] : segments) {
        draw.AddLine(ImVec2(from.x + a.x, from.y + a.y), ImVec2(from.x + b.x, from.y + b.y), color, width);
    }
}

void draw_transform_gizmo(ImDrawList& draw, Vec2 from, const editor::PickView& view,
                          const editor::Gizmo& gizmo, editor::Tool tool, editor::Handle active) {
    const auto color = [&](Handle h, int alpha) -> ImU32 {
        if (h == active) {
            return IM_COL32(255, 230, 60, alpha);
        }
        switch (h) {
        case Handle::X:
        case Handle::YZ:
            return IM_COL32(235, 70, 70, alpha);
        case Handle::Y:
        case Handle::ZX:
            return IM_COL32(80, 210, 90, alpha);
        case Handle::Z:
        case Handle::XY:
            return IM_COL32(80, 130, 255, alpha);
        default:
            return IM_COL32(230, 230, 230, alpha);
        }
    };
    const auto point = [&](Vec2 p) { return ImVec2(from.x + p.x, from.y + p.y); };
    std::vector<std::pair<Vec2, Vec2>> segments;
    for (const editor::HandleShape& shape : editor::gizmo_shapes(gizmo, tool)) {
        // Scripted drags use the geometry already computed for drawing.
        for (const auto& [handle, name] : kMarked) {
            if (shape.handle == handle && !shape.points.empty()) {
                const auto& points = shape.points;
                const Vec3 at = !shape.closed      ? points.back()
                                : points.size() == 4 ? (points[0] + points[2]) * 0.5f
                                                     : points[points.size() / 8];
                if (const auto p = editor::project(view, at)) {
                    ui_mark_at(name, from.x + p->x, from.y + p->y);
                }
            }
        }
        if (shape.closed && shape.points.size() == 4) { // a plane: filled
            std::array<ImVec2, 4> corners;
            bool all = true;
            for (std::size_t i = 0; i < 4; ++i) {
                const auto p = editor::project(view, shape.points[i]);
                all = all && p;
                corners[i] = p ? point(*p) : ImVec2();
            }
            if (all) {
                draw.AddConvexPolyFilled(corners.data(), 4, color(shape.handle, 90));
            }
        }
        draw_world_line(draw, from, view, shape.points, shape.closed, color(shape.handle, 255),
                 shape.handle == active ? 4.0f : 2.5f, segments);
        if (!shape.closed) {
            if (const auto end = editor::project(view, shape.points.back())) {
                const float r = transform_pixels() / 16;
                if (tool == Tool::Scale) {
                    draw.AddRectFilled(ImVec2(point(*end).x - r, point(*end).y - r),
                                       ImVec2(point(*end).x + r, point(*end).y + r),
                                       color(shape.handle, 255));
                } else {
                    draw.AddCircleFilled(point(*end), r, color(shape.handle, 255));
                }
            }
        }
    }
}

} // namespace oe::editor_app
