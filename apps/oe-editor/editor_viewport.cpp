#include "editor_app.hpp"
#include "ui_script.hpp"
#include "widgets.hpp"

#include "imgui.h"

#include <algorithm>
#include <cmath>

namespace oe::editor_app {

void EditorApp::viewport_panel(double time, float dt) {
    if (view_) {
        view_->pump(10, log_); // also while the panel is closed or covered
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    const bool visible = ImGui::Begin(window_name("Viewport").c_str(), nullptr,
                                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    const ImVec2 size = ImGui::GetContentRegionAvail();
    const ImVec2 scale = ImGui::GetIO().DisplayFramebufferScale;
    const auto width = static_cast<std::uint32_t>(std::max(0.0f, size.x * scale.x));
    const auto height = static_cast<std::uint32_t>(std::max(0.0f, size.y * scale.y));
    if (visible && view_ && width > 0 && height > 0) {
        viewer::Scene& scene = view_->scene();
        // The settings row above the picture.
        std::function<void()> add_marker;
        if (auto* d = marker_draft(); d && d->error.empty() && tools_) {
            add_marker = [this, d] {
                tools_->cancel();
                tools_->areas().cancel();
                tool_settings_.measuring = false;
                view_->document()->selection().clear();
                d->selected.clear();
                d->placing = d->visible = d->active = true;
            };
        }
        const bool map = view_->document() != nullptr;
        if (map || lights_) {
            ImGui::SetCursorPos(ImVec2(ImGui::GetCursorPosX() + 8, ImGui::GetCursorPosY() + 3));
            if (map) {
                ImGui::BeginDisabled(!tools_);
                if (tools_) {
                    tools_->header();
                    ImGui::SameLine();
                }
                ImGui::EndDisabled();
            } else {
                lights_->header();
                same_line_if_fits(ImGui::GetFrameHeight());
            }
            if (icon_button("Environment", Icon::Environment)) {
                ImGui::OpenPopup("environment");
            }
            ui_mark("tool.Environment");
            tip("Preview environment");
            environment_popup();
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 1);
        }
        const ImVec2 picture_size = ImGui::GetContentRegionAvail();
        const auto picture_width = static_cast<std::uint32_t>(std::max(1.0f, picture_size.x * scale.x));
        const auto picture_height = static_cast<std::uint32_t>(std::max(1.0f, picture_size.y * scale.y));
        const ImVec2 from = ImGui::GetCursorScreenPos();
        const ImVec2 to(from.x + picture_size.x, from.y + picture_size.y);
        // The navigation gizmo first: what is submitted first gets the pointer. Its buttons are
        // drawn on a layer above the picture.
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->ChannelsSplit(2);
        draw->ChannelsSetCurrent(1);
        controls_.options = {preferences_.orbit_trackball, preferences_.zoom_to_pointer,
                             preferences_.orbit_selection, preferences_.auto_depth,
                             preferences_.smooth_views};
        controls_.update(scene.camera, dt);
        const Vec2 at{from.x, from.y}, extent{picture_size.x, picture_size.y};
        picture_from_ = at;
        picture_extent_ = extent;
        const bool frame =
            nav_.controls(scene.camera, controls_, viewport_world(), from, picture_size, !view_->document());
        draw->ChannelsSetCurrent(0);
        // The tool column, on the picture's left; submitted first, so that it gets the pointer.
        if (map ? tools_ != nullptr : lights_ && lights_->vehicle()) {
            draw->ChannelsSetCurrent(1);
            const float side = ImGui::GetFrameHeight() * 1.6f;
            const ImVec2 back = ImGui::GetCursorScreenPos();
            ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(32, 33, 36, 225));
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 2));
            ImGui::SetCursorScreenPos(ImVec2(from.x + 8, from.y + 8));
            ImGui::BeginGroup();
            if (map) {
                const bool terrain = tools_->terrain_active(), road = tools_->roads().active();
                tools_->shelf(add_marker, side);
                if ((!terrain && tools_->terrain_active()) || (!road && tools_->roads().active())) { // its settings are there
                    preferences_.show_inspector = true;
                    sidebar_tab_ = SidebarTab::Object;
                }
            } else {
                lights_->shelf(side);
            }
            ImGui::EndGroup();
            if (map && tools_->roads().active()) { // a second column: its tools
                ImGui::SetCursorScreenPos(ImVec2(from.x + 8 + side + 6, from.y + 8));
                ImGui::BeginGroup();
                tools_->roads().shelf(side);
                ImGui::EndGroup();
            }
            ImGui::PopStyleVar();
            ImGui::PopStyleColor();
            if (map && tools_->roads().active()) {
                tools_->roads().palette(at, extent, 2 * (side + 8));
            }
            ImGui::SetCursorScreenPos(back);
            draw->ChannelsSetCurrent(0);
        }
        // A button over the whole picture keeps drags in the viewport (they would move the window).
        ImGui::InvisibleButton("view", ImVec2(std::max(1.0f, picture_size.x), std::max(1.0f, picture_size.y)),
                               ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                                   ImGuiButtonFlags_MouseButtonMiddle);
        ui_mark("viewport");
        // Flying has the pointer: its clicks only end it.
        const bool consumed = !controls_.flying() && marker_viewport(at, extent);
        if (!consumed && tools_ && !controls_.flying()) {
            tools_->viewport({from.x, from.y}, {picture_size.x, picture_size.y});
        }
        if (!consumed && lights_ && !controls_.flying()) {
            lights_->viewport({from.x, from.y}, {picture_size.x, picture_size.y});
        }
        control_camera(dt);
        if (frame) {
            run(Action::FrameSelection);
        }

        const float aspect = static_cast<float>(picture_width) / static_cast<float>(picture_height);
        scene.advance_sun(dt);
        scene.update(renderer_, lights_ && lights_->vehicle() ? lights_->animation_time(dt) : time * 1000);
        auto params = view_->frame_params(environment_, aspect, picture_height, time, dt, false);
        if (lights_) {
            lights_->light(params, aspect, picture_height, time, dt);
        }
        const auto* shadows = scene.shadow_frame(aspect, picture_height, dt);
        const auto picture =
            renderer_.draw_to_view(0, params, scene.visible(aspect), picture_width, picture_height, shadows);
        if (picture) {
            draw->AddImage(ImTextureRef(static_cast<ImTextureID>(*picture)), from, to);
        } else if (picture.error().message != view_error_) {
            view_error_ = picture.error().message;
            log_.add("viewport: " + view_error_);
        }
        view_->draw_overlay(*draw, {from.x, from.y}, {picture_size.x, picture_size.y});
        draw_markers(*draw, {from.x, from.y}, {picture_size.x, picture_size.y});
        if (tools_) {
            tools_->draw(*draw, {from.x, from.y}, {picture_size.x, picture_size.y});
        }
        if (lights_) {
            lights_->draw(*draw, {from.x, from.y}, {picture_size.x, picture_size.y}, time);
        }
        if (const std::string message = controls_.take_message(); !message.empty()) {
            log_.add(message);
        }
        draw->ChannelsSetCurrent(1);
        nav_.draw(*draw, scene.camera);
        draw->ChannelsSetCurrent(0);
        // What is going on, on dark plates: at the top what the tool wants, at the bottom what was said.
        const float pad = ImGui::GetStyle().ItemSpacing.x + ImGui::GetFrameHeight() * 1.6f * (tools_ && tools_->roads().active() ? 2.0f : 1.0f) + 14;
        float line = from.y + 8;
        const std::string state =
            !view_path_.empty() && !view_->loaded() ? "Loading " + view_path_ : std::string();
        if (!state.empty()) {
            line += plate_text(*draw, ImVec2(from.x + pad, line), IM_COL32(230, 230, 230, 255), state.c_str()) + 4;
        }
        if (const std::string hint = tools_    ? tools_->hint()
                                     : lights_ ? lights_->hint()
                                               : std::string();
            !hint.empty()) {
            line += plate_text(*draw, ImVec2(from.x + pad, line), IM_COL32(255, 230, 120, 255), platform_keys(hint).c_str()) + 4;
        }
        if (log_.says() != said_) {
            said_ = log_.says();
            said_at_ = ImGui::GetTime();
        }
        constexpr double kSaySeconds = 5;
        if (said_ != 0 && ImGui::GetTime() - said_at_ < kSaySeconds) {
            const std::string& last = log_.said();
            const std::string shown = last.size() > 160 ? last.substr(0, 157) + "..." : last;
            // The advanced road mode's tables cover the bottom: it stands under the hint there.
            const bool docked = tools_ && tools_->roads().active() && tools_->roads().advanced();
            plate_text(*draw, docked ? ImVec2(from.x + pad, line) : ImVec2(from.x + 8, to.y - ImGui::GetFrameHeight() - 8),
                       IM_COL32(230, 230, 230, 255), shown.c_str());
        }
        draw->ChannelsMerge();
    }
    ImGui::End();
}

editor::ViewportWorld EditorApp::viewport_world() {
    editor::ViewportWorld world;
    if (!view_) {
        return world;
    }
    world.min_distance = view_->scene().zoom_min;
    world.max_distance = view_->scene().zoom_max;
    world.selection = selected_position();
    if (const editor::MapDocument* d = view_->document(); d && d->selection().size() > 1) {
        Vec3 sum{};
        float n = 0;
        for (const editor::ElementId id : d->selection().ids()) {
            if (const editor::MapElement* e = d->find(id)) {
                sum = render::operator+(sum, e->position);
                n += 1;
            }
        }
        if (n > 0) {
            world.selection = render::operator*(sum, 1 / n);
        }
    }
    world.surface_at = [this](Vec2 at) { return view_->surface_at(at, picture_extent_, {}); };
    return world;
}

void EditorApp::gliding(const std::function<void()>& move) {
    if (!view_) {
        move();
        return;
    }
    render::Camera& camera = view_->scene().camera;
    const render::Camera before = camera;
    camera = controls_.goal(camera); // frame as seen where the view is heading
    move();
    controls_.glide(camera, before);
}

// The devices to the camera; what does what is oe/editor/viewport_controller.hpp's. The item just
// submitted is the picture's.
void EditorApp::control_camera(float dt) {
    const ImGuiIO& io = ImGui::GetIO();
    render::Camera& camera = view_->scene().camera;
    if (controls_.flying()) {
        fly(dt);
        return;
    }
    editor::ViewportInput in;
    in.pointer = {io.MousePos.x - picture_from_.x, io.MousePos.y - picture_from_.y};
    in.size = picture_extent_;
    // Alt with the left button stands for the middle one, unless a tool drags with it.
    const bool stands_in = io.KeyAlt && ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
                           !(tools_ && tools_->owns_left()) && !(lights_ && lights_->owns_left()) &&
                           io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Left] >= 16;
    in.middle = ImGui::IsItemActive() && (ImGui::IsMouseDown(ImGuiMouseButton_Middle) || stands_in);
    in.drag = {io.MouseDelta.x, io.MouseDelta.y};
    in.shift = io.KeyShift;
    in.command = io.KeyCtrl || io.KeySuper;
    in.time = ImGui::GetTime();
    if (ImGui::IsItemHovered()) { // the lists scroll themselves
        const float x = io.MouseWheelH, y = io.MouseWheel;
        const bool roads = tools_ && !lights_ && tools_->roads().active();
        if ((x != 0 || y != 0) && !(roads && tools_->roads().scroll(y != 0 ? y : x))) { // Shift turns it sideways
            in.scroll = {x, y};
            in.touchpad = preferences_.navigation == editor::Navigation::Touchpad ||
                          (preferences_.navigation == editor::Navigation::Auto &&
                           scroll_source_.touchpad(x, y, in.time));
        }
        in.pinch = pinch_;
    }
    controls_.input(camera, in, viewport_world());
}

void EditorApp::fly(float dt) {
    const ImGuiIO& io = ImGui::GetIO();
    const auto axis = [](ImGuiKey plus, ImGuiKey minus) {
        return (ImGui::IsKeyDown(plus) ? 1.0f : 0.0f) - (ImGui::IsKeyDown(minus) ? 1.0f : 0.0f);
    };
    render::Camera& camera = view_->scene().camera;
    editor::FlyInput in;
    // A captured pointer reports its own movement; a script moves ImGui's.
    in.look = motion_.x != 0 || motion_.y != 0 ? motion_ : Vec2{io.MouseDelta.x, io.MouseDelta.y};
    in.right = axis(ImGuiKey_D, ImGuiKey_A);
    in.forward = axis(ImGuiKey_W, ImGuiKey_S);
    in.up = axis(ImGuiKey_E, ImGuiKey_Q);
    in.fast = io.KeyShift;
    in.slow = io.KeyAlt;
    in.wheel = io.MouseWheel;
    in.dt = dt;
    controls_.fly(camera, in, viewport_world());
    // On release, so that the click does nothing else.
    const bool stay = ImGui::IsMouseReleased(ImGuiMouseButton_Left) ||
                      ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
                      ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);
    const bool back =
        ImGui::IsMouseReleased(ImGuiMouseButton_Right) || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    if (stay || back) {
        controls_.stop_flying(camera, stay);
        renderer_.capture_mouse(false);
    }
}

std::optional<EditorApp::CameraState> EditorApp::camera_state() const {
    if (!view_) {
        return std::nullopt;
    }
    const render::Camera& c = view_->scene().camera;
    return CameraState{c.yaw(), c.pitch(), c.distance, c.pivot};
}

} // namespace oe::editor_app
