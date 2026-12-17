#include "view_nav.hpp"

#include "ui_script.hpp"
#include "widgets.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>
#include <optional>

namespace oe::editor_app {
namespace {

constexpr float kDragPixels = 4;

float length_sq(ImVec2 a, ImVec2 b) {
    return (a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y);
}

ImU32 axis_color(Vec3 axis, int alpha) {
    if (axis.x != 0) {
        return IM_COL32(230, 75, 75, alpha);
    }
    if (axis.y != 0) {
        return IM_COL32(110, 190, 60, alpha);
    }
    return IM_COL32(70, 130, 240, alpha);
}

// The side whose direction from the pivot to the eye is `axis`.
editor::ViewSide side_along(Vec3 axis, bool vehicle) {
    for (int i = 0; i < 6; ++i) {
        const auto side = static_cast<editor::ViewSide>(i);
        if (render::length(render::operator-(editor::side_axis(side, vehicle), axis)) < 0.1f) {
            return side;
        }
    }
    return editor::ViewSide::Front;
}

} // namespace

std::array<ViewNav::Dot, 6> ViewNav::dots(const render::Camera& camera) const {
    const Mat4 view = camera.view();
    std::array<Dot, 6> out;
    for (std::size_t i = 0; i < 6; ++i) {
        Vec3 axis{};
        const float sign = i < 3 ? 1.0f : -1.0f;
        (i % 3 == 0 ? axis.x : i % 3 == 1 ? axis.y : axis.z) = sign;
        const Vec3 seen = render::transform_direction(view, axis);
        out[i] = {axis, ImVec2(centre_.x + seen.x * arm_, centre_.y - seen.y * arm_), -seen.z};
    }
    return out;
}

bool ViewNav::controls(render::Camera& camera, editor::ViewportController& view,
                       const editor::ViewportWorld& world, ImVec2 from, ImVec2 size, bool vehicle) {
    const float em = ImGui::GetFontSize();
    arm_ = em * 2.1f;
    dot_ = em * 0.6f;
    const float half = arm_ + dot_ + em * 0.2f;
    // A tiny viewport has no room for them.
    shown_ = size.x > half * 5 && size.y > half * 2 + ImGui::GetFrameHeight() * 4.5f;
    if (!shown_) {
        return false;
    }
    const ImVec2 cursor = ImGui::GetCursorScreenPos();
    centre_ = ImVec2(from.x + size.x - half - em * 0.4f, from.y + half + em * 0.4f);
    const ImGuiIO& io = ImGui::GetIO();

    ImGui::SetCursorScreenPos(ImVec2(centre_.x - half, centre_.y - half));
    ImGui::InvisibleButton("nav.gizmo", ImVec2(half * 2, half * 2));
    hovered_ = ImGui::IsItemHovered() || ImGui::IsItemActive();
    tip("Click an axis to look from it (again: the other side); drag to orbit");
    if (ImGui::IsItemActivated()) {
        pressed_ = io.MousePos;
        dragged_ = false;
    }
    if (ImGui::IsItemActive()) {
        dragged_ = dragged_ || length_sq(io.MousePos, pressed_) > kDragPixels * kDragPixels;
        if (dragged_) {
            view.orbit(camera, {io.MouseDelta.x * 2, io.MouseDelta.y * 2}, world);
        }
    } else if (ImGui::IsItemDeactivated() && !dragged_) {
        std::optional<Dot> best;
        const float reach = dot_ * 1.6f;
        for (const Dot& d : dots(camera)) {
            if (length_sq(d.at, io.MousePos) <= reach * reach && (!best || d.depth < best->depth)) {
                best = d;
            }
        }
        if (best) {
            const editor::ViewSide side = side_along(best->axis, vehicle);
            const bool again = editor::side_of(view.goal(camera), vehicle) == side;
            view.look_from(camera, again ? editor::opposite(side) : side, vehicle);
        }
    }
    static constexpr const char* kNames[6] = {"nav.x", "nav.y", "nav.z", "nav.nx", "nav.ny", "nav.nz"};
    const auto at = dots(camera);
    for (std::size_t i = 0; i < 6; ++i) {
        ui_mark_at(kNames[i], at[i].at.x, at[i].at.y);
    }

    // Zoom and Pan are dragged, the others clicked.
    const float width = button_width("Persp");
    float y = centre_.y + half + ImGui::GetStyle().ItemSpacing.y;
    const auto button = [&](const char* label, const char* mark, const char* about) {
        ImGui::SetCursorScreenPos(ImVec2(from.x + size.x - width - em * 0.4f, y));
        y += ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.y;
        ImGui::PushID(mark);
        const bool pressed = ImGui::Button(label, ImVec2(width, 0));
        ui_mark(mark);
        tip(about);
        ImGui::PopID();
        return pressed;
    };
    ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(30, 30, 34, 170));
    button("Zoom", "nav.zoom", "Drag up or down");
    if (ImGui::IsItemActive()) {
        view.zoom(camera, -io.MouseDelta.y * 0.08f, world);
    }
    button("Pan", "nav.pan", "Drag");
    if (ImGui::IsItemActive()) {
        view.pan(camera, {io.MouseDelta.x, io.MouseDelta.y}, size.y);
    }
    if (button(camera.orthographic ? "Ortho" : "Persp", "nav.ortho", "Perspective or orthographic (5)")) {
        view.toggle_orthographic(camera);
    }
    const bool frame = button("Frame", "nav.frame", "Frame the selection (. or F)");
    ImGui::PopStyleColor();
    ImGui::SetCursorScreenPos(cursor);
    return frame;
}

void ViewNav::draw(ImDrawList& draw, const render::Camera& camera) const {
    if (!shown_) {
        return;
    }
    if (hovered_) {
        draw.AddCircleFilled(centre_, arm_ + dot_ + 2, IM_COL32(255, 255, 255, 30), 48);
    }
    auto at = dots(camera);
    std::sort(at.begin(), at.end(), [](const Dot& a, const Dot& b) { return a.depth > b.depth; });
    for (const Dot& d : at) { // far ones first
        const bool positive = d.axis.x + d.axis.y + d.axis.z > 0;
        const int alpha = d.depth > 0.3f ? 170 : 255;
        if (positive) {
            draw.AddLine(centre_, d.at, axis_color(d.axis, alpha), 2.5f);
            draw.AddCircleFilled(d.at, dot_, axis_color(d.axis, alpha));
            const char* name = d.axis.x != 0 ? "X" : d.axis.y != 0 ? "Y" : "Z";
            const ImVec2 text = ImGui::CalcTextSize(name);
            draw.AddText(ImVec2(d.at.x - text.x / 2, d.at.y - text.y / 2), IM_COL32(20, 20, 20, 255), name);
        } else {
            draw.AddCircleFilled(d.at, dot_ * 0.85f, axis_color(d.axis, alpha / 3));
            draw.AddCircle(d.at, dot_ * 0.85f, axis_color(d.axis, alpha), 0, 1.5f);
        }
    }
}

} // namespace oe::editor_app
