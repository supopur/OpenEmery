#include "view_nav.hpp"

#include "ui_script.hpp"
#include "widgets.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace oe::editor_app {
namespace {

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kTurnSeconds = 0.15f;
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

} // namespace

void ViewNav::turn_to(render::OrbitCamera& camera, editor::ViewAngles to) {
    from_ = {camera.yaw, camera.pitch};
    to_ = to;
    // The short way round.
    to_.yaw = from_.yaw + std::remainder(to.yaw - from_.yaw, 2 * kPi);
    last_ = from_;
    t_ = 0;
    turning_ = true;
}

void ViewNav::look_from(render::OrbitCamera& camera, Vec3 axis, bool vehicle) {
    if (!camera.narrow()) {
        camera.set_lens(render::OrbitCamera::kNarrowFov);
        auto_ortho_ = true;
    }
    turn_to(camera, editor::view_from(axis, vehicle));
    at_ = to_;
    message_ = "view: ";
    for (int i = 0; i < 6; ++i) {
        const auto side = static_cast<editor::ViewSide>(i);
        if (render::length(render::operator-(editor::side_axis(side, vehicle), axis)) < 0.1f) {
            static constexpr const char* kSides[] = {"front", "back", "right", "left", "top", "bottom"};
            message_ += kSides[i];
        }
    }
}

void ViewNav::look_opposite(render::OrbitCamera& camera, bool vehicle) {
    const auto now = editor::axis_of(turning_ ? to_ : editor::ViewAngles{camera.yaw, camera.pitch});
    using render::operator*;
    look_from(camera, now ? *now * -1.0f : editor::side_axis(editor::ViewSide::Front, vehicle), vehicle);
}

void ViewNav::orbit_step(render::OrbitCamera& camera, float yaw, float pitch) {
    if (auto_ortho_) {
        perspective(camera);
    }
    const editor::ViewAngles now = turning_ ? to_ : editor::ViewAngles{camera.yaw, camera.pitch};
    turn_to(camera, {now.yaw + yaw, std::clamp(now.pitch + pitch, -kPi / 2, kPi / 2)});
}

void ViewNav::toggle_ortho(render::OrbitCamera& camera) {
    camera.set_lens(camera.narrow() ? render::OrbitCamera::kDefaultFov : render::OrbitCamera::kNarrowFov);
    auto_ortho_ = false;
    message_ = camera.narrow() ? "view: orthographic" : "view: perspective";
}

void ViewNav::perspective(render::OrbitCamera& camera) {
    if (camera.narrow()) {
        message_ = "view: perspective";
    }
    camera.set_lens(render::OrbitCamera::kDefaultFov);
    auto_ortho_ = false;
}

void ViewNav::update(render::OrbitCamera& camera, float dt) {
    if (turning_) {
        if (camera.yaw != last_.yaw || camera.pitch != last_.pitch) {
            turning_ = false; // the user took over
        } else {
            t_ = std::min(1.0f, t_ + dt / kTurnSeconds);
            const float s = t_ * t_ * (3 - 2 * t_);
            camera.yaw = from_.yaw + (to_.yaw - from_.yaw) * s;
            camera.pitch = from_.pitch + (to_.pitch - from_.pitch) * s;
            if (t_ >= 1) {
                camera.yaw = to_.yaw;
                camera.pitch = to_.pitch;
                turning_ = false;
            }
            last_ = {camera.yaw, camera.pitch};
            return;
        }
    }
    if (auto_ortho_ &&
        (std::abs(camera.yaw - at_.yaw) > 1e-4f || std::abs(camera.pitch - at_.pitch) > 1e-4f)) {
        perspective(camera);
    }
}

std::array<ViewNav::Dot, 6> ViewNav::dots(const render::OrbitCamera& camera) const {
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

bool ViewNav::controls(render::OrbitCamera& camera, ImVec2 from, ImVec2 size, bool vehicle, float zoom_min,
                       float zoom_max) {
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
            turning_ = false;
            camera.drag_orbit(io.MouseDelta.x * 2, io.MouseDelta.y * 2);
        }
    } else if (ImGui::IsItemDeactivated() && !dragged_) {
        const Dot* best = nullptr;
        for (const Dot& d : dots(camera)) {
            const float reach = dot_ * 1.6f;
            if (length_sq(d.at, io.MousePos) <= reach * reach && (!best || d.depth < best->depth)) {
                static Dot chosen;
                chosen = d;
                best = &chosen;
            }
        }
        if (best) {
            using render::operator*;
            const auto now = editor::axis_of(turning_ ? to_ : editor::ViewAngles{camera.yaw, camera.pitch});
            const bool again = now && render::length(render::operator-(*now, best->axis)) < 1e-2f;
            look_from(camera, again ? best->axis * -1.0f : best->axis, vehicle);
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
        camera.zoom(-io.MouseDelta.y * 0.08f, zoom_min, zoom_max);
    }
    button("Pan", "nav.pan", "Drag");
    if (ImGui::IsItemActive()) {
        camera.drag_pan(io.MouseDelta.x, io.MouseDelta.y);
    }
    if (button(camera.narrow() ? "Ortho" : "Persp", "nav.ortho", "Perspective or orthographic (5)")) {
        toggle_ortho(camera);
    }
    const bool frame = button("Frame", "nav.frame", "Frame the selection (F or .)");
    ImGui::PopStyleColor();
    ImGui::SetCursorScreenPos(cursor);
    return frame;
}

void ViewNav::draw(ImDrawList& draw, const render::OrbitCamera& camera) const {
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
