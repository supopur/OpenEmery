#include "studio_interface.hpp"
#include "studio_export.hpp"
#include "studio_keys.hpp"

#include "oe/drivers/soft_window.hpp"
#include "oe/drivers/video_writer.hpp"
#include "oe/render/math.hpp"
#include "oe/render/shot.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <iterator>

namespace oe::viewer {
namespace {

namespace km = ui::modern;
using render::operator+;
using render::operator-;
using render::operator*;
using km::UiRect;

// Layout units of the Kit.
constexpr float kTopHeight = 40, kHead = 30, kTransport = 48, kGap = 4;
constexpr float kMetre = render::kShotUnitsPerMetre;
constexpr float kMaxPitch = 1.55f;
constexpr double kMessageSeconds = 4;
constexpr float kRates[] = {0.25f, 0.5f, 1, 2};
constexpr const char* kRateNames[] = {"0.25x", "0.5x", "1x", "2x"};
constexpr std::uint32_t kSizes[][2] = {{1280, 720}, {1920, 1080}, {2560, 1440}, {3840, 2160}};
constexpr const char* kSizeNames[] = {"720p", "1080p", "1440p", "4K"};
constexpr std::uint32_t kFrameRates[] = {24, 25, 30, 60};
constexpr const char* kFrameRateNames[] = {"24", "25", "30", "60"};
constexpr drivers::Key kMoveKeys[] = {drivers::Key::W, drivers::Key::A, drivers::Key::S,
                                      drivers::Key::D, drivers::Key::Q, drivers::Key::E};

// The pointer and, while a text field has the keyboard, the editing keys.
km::Input kit_input(const drivers::InputFrame& input, bool typing, bool left_released, bool right_released,
                    drivers::Renderer& gpu) {
    using drivers::Key;
    km::Input in;
    in.mouse_x = input.mouse_x;
    in.mouse_y = input.mouse_y;
    in.wheel = input.wheel;
    in.double_click = input.left_double_clicked;
    in.left_down = input.left_button;
    in.right_down = input.right_button;
    in.left_pressed = input.left_pressed;
    in.right_pressed = input.right_pressed;
    in.left_released = left_released;
    in.right_released = right_released;
    if (!typing) {
        return in;
    }
    const auto struck = [&](Key k) { return input.struck[static_cast<std::size_t>(k)]; };
    using In = km::Input;
    in.keys[In::Left] = struck(Key::Left);
    in.keys[In::Right] = struck(Key::Right);
    in.keys[In::Backspace] = struck(Key::Backspace);
    in.keys[In::Delete] = struck(Key::Delete);
    in.keys[In::Home] = struck(Key::Home);
    in.keys[In::End] = struck(Key::End);
    in.keys[In::Enter] = input.was_pressed(Key::Enter) || input.was_pressed(Key::KeypadEnter);
    in.keys[In::Escape] = input.was_pressed(Key::Escape);
    if (input.is_held(Key::Cmd) || input.is_held(Key::Ctrl)) {
        in.keys[In::SelectAll] = struck(Key::A);
        in.keys[In::Copy] = struck(Key::C);
        in.keys[In::Cut] = struck(Key::X);
        in.keys[In::Paste] = struck(Key::V);
        if (in.keys[In::Paste]) {
            in.clipboard = gpu.clipboard();
        }
    } else {
        for (const auto& event : input.typed) {
            if (event.kind == model::TextInputEvent::Kind::Text) {
                in.text += event.text;
            }
        }
    }
    return in;
}

std::string duration_text(double seconds) {
    const int all = static_cast<int>(std::lround(std::clamp(seconds, 0.0, 359999.0)));
    char out[32]{};
    std::snprintf(out, sizeof out, "%d:%02d left", all / 60, all % 60);
    return out;
}

// A box in the middle of the screen; returns it.
UiRect dialog_box(km::Kit& kit, float width, float height) {
    const float x = (kit.width() - width) / 2, y = (kit.height() - height) / 2;
    const UiRect box{x, y, x + width, y + height};
    kit.fill(box, km::color::kPanel, 6);
    kit.frame(box, km::color::kLine, 2);
    return box;
}

void toast(km::Kit& kit, float middle, float y, const std::string& text) {
    const km::Text style{.size = 18, .h = km::HAlign::Center};
    const float half = std::min(kit.text_width(text, style) + 32, kit.width() - 40) / 2;
    const UiRect box{middle - half, y, middle + half, y + 34};
    kit.fill(box, km::color::kTip, 4);
    kit.text(box, text, style);
}

} // namespace

void StudioInterface::open(drivers::Renderer& renderer) {
    close();
    gpu_ = &renderer;
    assets_.bind(renderer);
    export_ = {};
    export_open_ = leave_asked_ = false;
    left_was_ = right_was_ = left_outside_ = right_outside_ = handles_held_ = false;
    message_seen_.clear();
    message_end_ = 0;
    time_ = 0;
    picture_ = {};
    velocity_ = {};
    look_ = {};
    dolly_ = {};
}

void StudioInterface::close() {
    if (!gpu_) {
        return;
    }
    // Two empty frames: a click takes the keyboard from a text field, the next one forgets that it typed.
    km::Input blank;
    blank.left_pressed = true;
    for (int i = 0; i < 2; ++i) {
        kit_.begin(assets_, blank, 1600, 900, 0);
        kit_.end();
        blank.left_pressed = false;
    }
    kit_.list().clear();
    assets_.release();
    gpu_->set_text_input(false);
    gpu_ = nullptr;
}

void StudioInterface::frame(const drivers::InputFrame& input, std::uint32_t width, std::uint32_t height,
                            float dt, StudioState& state, const StudioScene& given) {
    if (!gpu_ || width == 0 || height == 0) {
        return;
    }
    const float step = std::clamp(dt, 0.0f, 0.1f);
    time_ += static_cast<double>(step);
    const auto w = static_cast<float>(width), h = static_cast<float>(height);
    const bool typed_before = kit_.typing();
    const bool left_released = !input.left_button && (left_was_ || input.left_pressed);
    const bool right_released = !input.right_button && (right_was_ || input.right_pressed);
    const bool left_down = input.left_button || left_released;
    const bool right_down = input.right_button || right_released;
    left_was_ = input.left_button;
    right_was_ = input.right_button;

    const bool running = state.exporting.running;
    if (auto chosen = gpu_->take_chosen_folder()) {
        state.ask.add_sound = std::move(*chosen);
    }
    // Before the panels: the timeline takes its pinch and modifier from here.
    if (!typed_before && !running) {
        shortcuts(input, state);
    }
    const bool hidden = state.interface_hidden && !running;
    km::Input in;
    if (!hidden) {
        in = kit_input(input, typed_before, left_released, right_released, *gpu_);
    }
    kit_.begin(assets_, in, w, h, time_);
    const float s = kit_.scale();
    lay_out(state, hidden || running, w, h);
    StudioScene scene = given;
    scene.picture = picture_;
    if (input.left_pressed) {
        left_outside_ = picture_.contains(input.left_down_x, input.left_down_y);
        handles_held_ = false;
    }
    if (input.right_pressed) {
        right_outside_ = picture_.contains(input.right_down_x, input.right_down_y);
    }
    if ((input.left_pressed || input.right_pressed) && !hidden && !leave_asked_ && !export_open_ &&
        state.exporting.saved.empty()) {
        const float x = kit_.mouse_x(), y = kit_.mouse_y();
        for (const auto& [panel, area] : {std::pair{StudioPanel::Monitor, monitor_},
                                          std::pair{StudioPanel::Effects, effects_},
                                          std::pair{StudioPanel::Project, project_},
                                          std::pair{StudioPanel::Timeline, timeline_area_}}) {
            if (area.contains(x, y)) state.panel = panel;
        }
        if (!(left_outside_ && input.left_pressed) && !(right_outside_ && input.right_pressed)) {
            finish_flight(state); // the panels work on the film as it is
        }
    }

    if (state.message != message_seen_) {
        message_seen_ = state.message;
        message_end_ = time_ + kMessageSeconds;
    } else if (!message_seen_.empty() && time_ >= message_end_) {
        message_seen_.clear();
        state.message.clear();
        state.message_until = 0;
    }

    if (running) {
        export_open_ = leave_asked_ = false;
        state.ask.pick_unit = false;
        export_progress(state);
        kit_.end();
        gpu_->set_text_input(false);
        return;
    }
    if (state.shown.valid) {
        if (state.fade_texture != 0 && state.fade_opacity > 0) {
            const int alpha = static_cast<int>(std::lround(std::clamp(state.fade_opacity, 0.0f, 1.0f) * 255));
            kit_.list().quad(picture_, {0, 0, 1, 1}, state.fade_texture, km::rgb(0xffffff, alpha), picture_);
        }
        draw_titles(kit_.list(), assets_, state.project, state.shown.titles, state.shown.fade, picture_);
    }

    const bool modal = leave_asked_ || export_open_ || !state.exporting.saved.empty();
    bool taken = handles_held_;
    if (!hidden && !modal) {
        // A press that began on a panel is not the handles', nor is anything while a unit is picked.
        const bool panel_drag = (left_down && !left_outside_) || (right_down && !right_outside_);
        const bool picture_drag = (left_down && left_outside_) || (right_down && right_outside_);
        const bool muted =
            state.ask.pick_unit || panel_drag || (!picture_drag && !picture_.contains(input.mouse_x, input.mouse_y));
        drivers::InputFrame quiet;
        if (muted) {
            quiet = input;
            quiet.mouse_x = quiet.mouse_y = -1;
            quiet.mouse_dx = quiet.mouse_dy = quiet.wheel = 0;
            quiet.pinch = 1;
            quiet.left_button = quiet.right_button = false;
            quiet.left_pressed = quiet.right_pressed = false;
            quiet.left_clicked = quiet.right_clicked = false;
            quiet.left_double_clicked = quiet.right_double_clicked = false;
        }
        kit_.block(muted);
        const bool took = handles_.draw(kit_, state, muted ? quiet : input, picture_, scene);
        kit_.block(false);
        if (took && (input.left_pressed || input.right_pressed)) {
            handles_held_ = true;
        }
        taken = took || handles_held_;
    }

    if (!hidden) {
        kit_.block(modal);
        // Around the picture, which is a hole in the interface.
        const UiRect hole{picture_.x0 / s, picture_.y0 / s, picture_.x1 / s, picture_.y1 / s};
        kit_.fill({monitor_.x0, monitor_.y0, monitor_.x1, hole.y0}, km::color::kWell, 0);
        kit_.fill({monitor_.x0, hole.y1, monitor_.x1, monitor_.y1}, km::color::kWell, 0);
        kit_.fill({monitor_.x0, hole.y0, hole.x0, hole.y1}, km::color::kWell, 0);
        kit_.fill({hole.x1, hole.y0, monitor_.x1, hole.y1}, km::color::kWell, 0);
        const std::uint32_t gap = km::rgb(0x0e1214);
        kit_.fill({0, kTopHeight, kit_.width(), kTopHeight + kGap}, gap, 0);
        kit_.fill({0, effects_.y1, kit_.width(), effects_.y1 + kGap}, gap, 0);
        kit_.fill({effects_.x1, kTopHeight, monitor_.x0, effects_.y1}, gap, 0);
        kit_.fill({project_.x1, project_.y0, timeline_area_.x0, project_.y1}, gap, 0);
        // The gaps drag.
        const auto across = kit_.hit("split-x", {effects_.x1 - 3, kTopHeight, monitor_.x0 + 3, effects_.y1}, true, false);
        if (across.held) left_ = kit_.mouse_x();
        const auto down = kit_.hit("split-y", {0, effects_.y1 - 3, kit_.width(), effects_.y1 + kGap + 3}, true, false);
        if (down.held) lower_ = kit_.height() - kit_.mouse_y();
        if (across.over || across.held) kit_.fill({effects_.x1, kTopHeight, monitor_.x0, effects_.y1}, km::color::kSignal, 0);
        if (down.over || down.held) {
            kit_.fill({0, effects_.y1, kit_.width(), effects_.y1 + kGap}, km::color::kSignal, 0);
        }

        const auto head = [&](const UiRect& area, std::string_view name, StudioPanel panel) {
            kit_.fill({area.x0, area.y0, area.x1, area.y0 + kHead}, km::color::kPanel, 0);
            const km::Text style{.size = 17, .face = km::Face::Strong};
            kit_.text({area.x0 + 12, area.y0, area.x1 - 80, area.y0 + kHead}, name, style);
            if (state.panel == panel) {
                const float wide = std::min(kit_.text_width(name, style), area.width() - 92);
                kit_.fill({area.x0 + 12, area.y0 + kHead - 3, area.x0 + 12 + wide, area.y0 + kHead - 1},
                          km::color::kSignal, 0);
            }
        };
        timeline_.draw(kit_, state, timeline_area_);
        if (state.panel == StudioPanel::Timeline) {
            kit_.fill({timeline_area_.x0 + 12, timeline_area_.y0 + kHead - 3, timeline_area_.x0 + 74,
                       timeline_area_.y0 + kHead - 1},
                      km::color::kSignal, 0);
        }
        inspector_.draw(kit_, state, {effects_.x0, effects_.y0 + kHead, effects_.x1, effects_.y1}, scene);
        head(effects_, "Effect Controls", StudioPanel::Effects);
        head(monitor_, "Program: " + state.project.name, StudioPanel::Monitor);
        transport(state);
        project_panel(state, scene);
        head(project_, "Project", StudioPanel::Project);
        top_bar(state);
        kit_.block(false);

        const float middle = (monitor_.x0 + monitor_.x1) / 2;
        float line = monitor_.y0 + kHead + 10;
        if (state.ask.pick_unit) {
            toast(kit_, middle, line, "Click a unit");
            line += 40;
        }
        if (!message_seen_.empty()) {
            toast(kit_, middle, line, message_seen_);
        }
        if (leave_asked_) {
            leave_dialog(state);
        } else if (export_open_) {
            export_dialog(state);
        } else if (!state.exporting.saved.empty()) {
            saved_dialog(state);
        }
    }

    if (!leave_asked_ && !export_open_ && state.exporting.saved.empty()) {
        fly(input, step, !typed_before && !kit_.typing(), !taken && !state.ask.pick_unit, state, scene);
    }

    kit_.end();
    if (left_released) {
        handles_held_ = false;
    }
    if (left_released || (typed_before && !kit_.typing())) {
        state.history.seal(); // a drag or a text ended
    }
    if (!kit_.copied().empty()) {
        gpu_->set_clipboard(kit_.copied());
    }
    gpu_->set_text_input(kit_.typing());
}

void StudioInterface::shortcuts(const drivers::InputFrame& input, StudioState& state) {
    using drivers::Key;
    if (leave_asked_ || export_open_ || !state.exporting.saved.empty()) {
        if (input.was_pressed(Key::Escape)) {
            leave_asked_ = export_open_ = false;
            state.exporting.saved.clear();
        }
        return;
    }
    // In the monitor the movement keys are the camera's.
    const bool command = input.is_held(Key::Cmd) || input.is_held(Key::Ctrl);
    drivers::InputFrame rest = input;
    if (state.panel == StudioPanel::Monitor && !command) {
        for (const Key k : kMoveKeys) {
            const auto i = static_cast<std::size_t>(k);
            rest.held[i] = rest.pressed[i] = rest.struck[i] = false;
        }
    }
    bool any = false;
    for (const bool pressed : rest.pressed) any = any || pressed;
    if (any && !input.was_pressed(Key::Shift)) {
        finish_flight(state);
    }
    const bool used = timeline_.keys(rest, state);
    if (used) {
        return;
    }
    if (command) {
        if (input.was_pressed(Key::M) && !state.project.clips.empty()) {
            open_export(state);
        }
        if (input.was_pressed(Key::Y) || (input.was_pressed(Key::Z) && input.is_held(Key::Shift))) {
            state.ask.redo = true;
        } else if (input.was_pressed(Key::Z)) {
            state.ask.undo = true;
        }
    } else if (input.was_pressed(Key::Grave) || input.was_pressed(Key::H)) {
        state.interface_hidden = !state.interface_hidden;
        state.ask.pick_unit = false;
    }
    if (input.was_pressed(Key::Escape)) {
        if (state.ask.pick_unit) {
            state.ask.pick_unit = false;
        } else if (state.interface_hidden) {
            state.interface_hidden = false;
        } else {
            state.tool = StudioTool::Select;
            state.pick = {};
        }
    }
}

void StudioInterface::lay_out(const StudioState& state, bool whole, float w, float h) {
    const float width = kit_.width(), height = kit_.height(), s = kit_.scale();
    left_ = std::clamp(left_, 340.0f, std::max(340.0f, width * 0.5f));
    lower_ = std::clamp(lower_, 170.0f, std::max(170.0f, height * 0.6f));
    const float bottom = height - lower_, upper = kTopHeight + kGap;
    effects_ = {0, upper, left_, bottom - kGap};
    monitor_ = {left_ + kGap, upper, width, bottom - kGap};
    project_ = {0, bottom, 280, height};
    timeline_area_ = {280 + kGap, bottom, width, height};
    UiRect room{0, 0, w, h};
    if (!whole) {
        room = {monitor_.x0 * s, (monitor_.y0 + kHead) * s, w, (monitor_.y1 - kTransport) * s};
    }
    const float aspect = static_cast<float>(std::max(state.project.width, 1u)) /
                         static_cast<float>(std::max(state.project.height, 1u));
    const float wide = std::max(16.0f, std::min(room.width(), room.height() * aspect));
    const float x = std::round((room.x0 + room.x1 - wide) / 2), y = std::round((room.y0 + room.y1 - wide / aspect) / 2);
    picture_ = {x, y, x + std::round(wide), y + std::max(9.0f, std::round(wide / aspect))};
}

void StudioInterface::top_bar(StudioState& state) {
    const float width = kit_.width();
    kit_.fill({0, 0, width, kTopHeight}, km::color::kFront, 0);
    float x = 8;
    const auto next = [&](float wide) {
        const UiRect r{x, 4, x + wide, kTopHeight - 4};
        x += wide + 6;
        return r;
    };
    if (kit_.icon_button("Back", next(36), km::Icon::Back)) {
        if (state.dirty) {
            leave_asked_ = true;
            export_open_ = false;
        } else {
            state.ask.leave = true;
        }
    }
    x += 8;
    std::string name = state.project.name;
    kit_.field("film-name", next(300), name, "Film name", 80);
    if (name != state.project.name) {
        state.edit("Rename film", "film-name", [&name](studio::Project& p) { p.name = name; });
    }
    x += 8;
    if (kit_.icon_button("Save", next(36), km::Icon::Save, true, false)) {
        state.ask.save = true;
    }
    if (kit_.icon_button("Undo", next(36), km::Icon::Undo, state.history.can_undo())) {
        state.ask.undo = true;
    }
    if (kit_.icon_button("Redo", next(36), km::Icon::Redo, state.history.can_redo())) {
        state.ask.redo = true;
    }
    if (state.dirty) {
        kit_.text({x + 6, 4, x + 120, kTopHeight - 4}, "Unsaved", {.size = 15, .color = km::color::kDim});
    }
    if (kit_.button("Export", {width - 118, 4, width - 8, kTopHeight - 4}, km::Look::Main,
                    !state.project.clips.empty())) {
        open_export(state);
    }
}

// Under the picture: the cameras, the playback buttons, the keyframe button, the view's switches.
void StudioInterface::transport(StudioState& state) {
    const float y0 = monitor_.y1 - kTransport, y1 = monitor_.y1;
    kit_.fill({monitor_.x0, y0, monitor_.x1, y1}, km::color::kPanel, 0);
    kit_.push_id("transport");
    std::size_t clip = 0;
    std::uint32_t live = 0;
    double time = 0;
    if (camera_on_screen(state, clip, live, time)) {
        float x = monitor_.x0 + 10;
        kit_.icon({x, y0 + 14, x + 20, y1 - 14}, km::Icon::Camera, km::color::kInk2);
        x += 28;
        const auto& cameras = state.project.clips[clip].cameras;
        for (std::size_t i = 0; i < cameras.size() && i < 9; ++i) {
            const bool on = cameras[i].id == live;
            if (kit_.button(std::to_string(i + 1), {x, y0 + 8, x + 32, y1 - 8}, on ? km::Look::Main : km::Look::Plain)) {
                timeline_.switch_camera(state, i);
                break;
            }
            x += 36;
        }
        if (kit_.icon_button("Add camera", {x, y0 + 8, x + 32, y1 - 8}, km::Icon::Plus)) {
            add_camera(state);
        }
    }

    const float middle = (monitor_.x0 + monitor_.x1) / 2;
    using Go = StudioTimeline::Go;
    float x = middle - 104;
    const auto go = [&](const char* tip, km::Icon icon, Go where, float wide) {
        if (kit_.icon_button(tip, {x, y0 + 6, x + wide, y1 - 6}, icon)) {
            timeline_.go(state, where);
        }
        x += wide + 4;
    };
    go("Start", km::Icon::ToStart, Go::Start, 36);
    go("Frame back", km::Icon::StepBack, Go::Back, 36);
    go(state.playing ? "Pause" : "Play", state.playing ? km::Icon::Pause : km::Icon::Play, Go::Play, 48);
    go("Frame on", km::Icon::StepOn, Go::On, 36);
    go("End", km::Icon::ToEnd, Go::End, 36);
    x += 12;
    if (kit_.icon_button("Keyframe (F)", {x, y0 + 6, x + 40, y1 - 6}, km::Icon::Key)) {
        state.playing = false;
        write_view(state, true);
    }

    x = monitor_.x1 - 10;
    x -= 34;
    if (kit_.icon_button("Fullscreen (`)", {x, y0 + 8, x + 34, y1 - 8}, km::Icon::Expand)) {
        state.interface_hidden = true;
    }
    x -= 38;
    if (kit_.icon_button("Paths", {x, y0 + 8, x + 34, y1 - 8}, km::Icon::Path, true, state.show_paths)) {
        state.show_paths = !state.show_paths;
    }
    int rate = 2;
    for (int i = 0; i < static_cast<int>(std::size(kRates)); ++i) {
        if (std::abs(state.play_rate - kRates[i]) < 0.01f) {
            rate = i;
        }
    }
    x -= 120;
    const int by = kit_.stepper("rate", {x, y0 + 8, x + 116, y1 - 8}, kRateNames[rate]);
    if (by != 0) {
        state.play_rate = kRates[std::clamp(rate + by, 0, static_cast<int>(std::size(kRates)) - 1)];
    }
    kit_.pop_id();
}

// Another camera of the clip, standing where the picture is seen from now and shown from here on.
void StudioInterface::add_camera(StudioState& state) const {
    std::size_t index = 0;
    std::uint32_t live = 0;
    double time = 0;
    if (!camera_on_screen(state, index, live, time)) {
        return;
    }
    const std::uint32_t clip = state.project.clips[index].id;
    const Vec3 eye = state.free_camera.eye();
    const render::Quat q = state.free_camera.orientation;
    const float focal = state.free_lens.focal_mm;
    std::uint32_t added = 0;
    state.edit("Add camera", "", [&](studio::Project& p) {
        studio::CameraRig camera;
        camera.name = "Camera " + std::to_string(p.clips[index].cameras.size() + 1);
        added = studio::add_camera(p, clip, camera);
        if (added == 0) return;
        put_value(p, {clip, added, 0, "position"}, false, 0, {eye.x, eye.y, eye.z, 0});
        put_value(p, {clip, added, 0, "orientation"}, false, 0, {q.x, q.y, q.z, q.w});
        put_value(p, {clip, added, 0, "lens.focal"}, false, 0, {focal, 0, 0, 0});
        studio::set_cut(p, clip, time, added);
    });
    if (added != 0) {
        state.pick = {StudioPick::Kind::Camera, clip, added, 0, {}, 0};
    }
}

// The recordings of this map, to put into the film, and what else a film can hold.
void StudioInterface::project_panel(StudioState& state, const StudioScene& scene) {
    const UiRect& area = project_;
    kit_.fill(area, km::color::kPanel, 0);
    kit_.push_id("project");
    const UiRect list{area.x0 + 6, area.y0 + kHead + 4, area.x1 - 4, area.y1 - 46};
    const float offset = kit_.begin_scroll("recordings", list);
    float y = list.y0 + offset;
    for (std::size_t i = 0; i < state.replays.size(); ++i) {
        const UiRect r{list.x0, y, list.x1 - 16, y + 32};
        y += 34;
        kit_.push_id(i);
        const UiRect add{r.x1 - 30, r.y0 + 3, r.x1 - 4, r.y1 - 3};
        const km::Kit::Hit h = kit_.hit("recording", {r.x0, r.y0, add.x0 - 2, r.y1});
        if (h.over) kit_.fill(r, km::color::kRaise);
        kit_.icon({r.x0 + 6, r.y0 + 8, r.x0 + 24, r.y1 - 8}, km::Icon::Film, km::color::kInk2);
        kit_.text({r.x0 + 32, r.y0, add.x0 - 6, r.y1}, state.replays[i].name, {.size = 16});
        if (kit_.icon_button("Add clip", add, km::Icon::Plus) || (h.over && kit_.input().double_click)) {
            state.ask.add_replay = state.replays[i].path;
        }
        kit_.pop_id();
    }
    kit_.end_scroll(y - offset + 4);

    const float top = area.y1 - 40;
    float x = area.x0 + 8;
    const auto add = [&](const char* tip, km::Icon icon, bool enabled = true) {
        const UiRect r{x, top, x + 40, top + 32};
        x += 46;
        return kit_.icon_button(tip, r, icon, enabled);
    };
    if (add("Add title", km::Icon::Text)) {
        std::uint32_t id = 0;
        state.edit("Add title", "", [&](studio::Project& p) {
            studio::Title title;
            title.text = "Title";
            title.start = state.time;
            title.end = state.time + 3;
            id = studio::add_title(p, title);
        });
        state.pick = {StudioPick::Kind::Title, 0, 0, id, {}, 0};
    }
    if (add("Add sound", km::Icon::Note)) {
        gpu_->choose_file({}, "Sounds", "wav;ogg");
    }
    std::size_t clip = 0;
    std::uint32_t live = 0;
    double time = 0;
    const bool on_screen = camera_on_screen(state, clip, live, time);
    if (add("Add light", km::Icon::Light, on_screen) && on_screen) {
        studio::LightData light;
        light.position = scene.camera.eye();
        light.direction = scene.camera.forward();
        light.color = {3, 3, 3};
        light.range = 800;
        const std::uint32_t of = state.project.clips[clip].id;
        std::uint32_t id = 0;
        state.edit("Add light", "", [&](studio::Project& p) { id = studio::add_light(p, of, light); });
        state.pick = {StudioPick::Kind::Light, of, 0, id, {}, 0};
    }
    if (add("Add camera", km::Icon::Camera, on_screen)) {
        add_camera(state);
    }
    kit_.pop_id();
}

constexpr const char* kQualityNames[] = {"Draft", "Normal", "Best"};

void StudioInterface::open_export(const StudioState& state) {
    export_open_ = true;
    leave_asked_ = false;
    mp4_ok_ = drivers::video_backend_available(drivers::VideoBackend::System) ||
              drivers::video_backend_available(drivers::VideoBackend::Ffmpeg);
    if (!mp4_ok_) {
        export_.format = StudioExportSettings::Format::Pictures;
    }
    const studio::Project& project = state.project;
    upright_ = project.height > project.width;
    const std::uint32_t shorter = std::min(project.width, project.height);
    size_ = shorter <= 720 ? 0 : shorter <= 1080 ? 1 : shorter <= 1440 ? 2 : 3;
    fps_ = 2;
    for (int i = 0; i < static_cast<int>(std::size(kFrameRates)); ++i) {
        if (kFrameRates[i] == project.fps) {
            fps_ = i;
        }
    }
}

void StudioInterface::export_dialog(StudioState& state) {
    using Format = StudioExportSettings::Format;
    const UiRect box = dialog_box(kit_, 480, 420);
    const float left = box.x0 + 20, right = box.x1 - 20;
    float y = box.y0 + 16;
    kit_.text({left, y, right, y + 30}, "Export", {.size = 24, .face = km::Face::Title});
    y += 44;
    const auto label = [&](const char* text) {
        kit_.text({left, y, left + 100, y + 36}, text, {.size = 18, .color = km::color::kInk2});
    };
    const float control = left + 108;
    label("Format");
    if (kit_.button("MP4", {control, y, control + 90, y + 36},
                    export_.format == Format::Mp4 ? km::Look::Main : km::Look::Plain, mp4_ok_)) {
        export_.format = Format::Mp4;
    }
    if (kit_.button("PNG", {control + 96, y, control + 186, y + 36},
                    export_.format == Format::Pictures ? km::Look::Main : km::Look::Plain)) {
        export_.format = Format::Pictures;
    }
    if (!mp4_ok_) {
        kit_.text({control + 196, y, right, y + 36}, "No encoder", {.size = 16, .color = km::color::kDim});
    }
    y += 44;
    label("Size");
    kit_.segmented("size", {control, y, right, y + 36}, kSizeNames, size_);
    y += 44;
    const auto row = [&](const char* text, bool& on) {
        label(text);
        kit_.toggle(text, {control, y + 6, control + 54, y + 30}, on);
        y += 40;
    };
    row("Upright", upright_);
    label("FPS");
    kit_.segmented("fps", {control, y, right, y + 36}, kFrameRateNames, fps_);
    y += 44;
    row("Sound", export_.sound);
    label("Quality");
    int quality = static_cast<int>(export_.quality);
    if (kit_.segmented("quality", {control, y, right, y + 36}, kQualityNames, quality)) {
        export_.quality = static_cast<StudioExportSettings::Quality>(quality);
    }
    const float bottom = box.y1 - 16;
    if (kit_.button("Cancel", {left, bottom - 40, left + 140, bottom})) {
        export_open_ = false;
    }
    if (kit_.button("Start", {right - 200, bottom - 40, right, bottom}, km::Look::Main)) {
        const auto& size = kSizes[std::clamp(size_, 0, 3)];
        export_.width = size[upright_ ? 1 : 0];
        export_.height = size[upright_ ? 0 : 1];
        export_.fps = kFrameRates[std::clamp(fps_, 0, 3)];
        state.ask.start_export = export_;
        export_open_ = false;
    }
}

void StudioInterface::export_progress(StudioState& state) {
    const UiRect box = dialog_box(kit_, 520, 170);
    const float left = box.x0 + 20, right = box.x1 - 20;
    const float done = std::clamp(state.exporting.done, 0.0f, 1.0f);
    kit_.text({left, box.y0 + 14, right, box.y0 + 44}, "Exporting", {.size = 24, .face = km::Face::Title});
    char percent[8]{};
    std::snprintf(percent, sizeof percent, "%d%%", static_cast<int>(done * 100));
    kit_.text({left, box.y0 + 14, right, box.y0 + 44}, percent, {.size = 18, .h = km::HAlign::Right});
    kit_.fill({left, box.y0 + 60, right, box.y0 + 72}, km::color::kWell, 6);
    kit_.fill({left, box.y0 + 60, left + (right - left) * done, box.y0 + 72}, km::color::kSignal, 6);
    if (state.exporting.seconds_left >= 0) {
        kit_.text({left, box.y0 + 80, right, box.y0 + 104}, duration_text(state.exporting.seconds_left),
                  {.size = 17, .color = km::color::kInk2});
    }
    if (kit_.button("Cancel", {right - 140, box.y1 - 52, right, box.y1 - 14})) {
        state.ask.cancel_export = true;
    }
}

void StudioInterface::saved_dialog(StudioState& state) {
    const std::string path = state.exporting.saved;
    const auto cut = path.find_last_of("/\\");
    const std::string folder = cut == std::string::npos ? path : path.substr(0, cut);
    const bool pictures = !path.ends_with(".mp4");
    const UiRect box = dialog_box(kit_, 560, 170);
    const float left = box.x0 + 20, right = box.x1 - 20, y = box.y1 - 56;
    kit_.text({left, box.y0 + 14, right, box.y0 + 44}, "Saved", {.size = 24, .face = km::Face::Title});
    kit_.text({left, box.y0 + 50, right, box.y0 + 74}, path.substr(cut == std::string::npos ? 0 : cut + 1),
              {.size = 18});
    kit_.text({left, box.y0 + 76, right, box.y0 + 98}, folder, {.size = 16, .color = km::color::kInk2});
    kit_.push_id("saved");
    const auto open = [&](const std::string& what) {
        if (drivers::open_folder(what)) {
            state.exporting.saved.clear();
        } else {
            state.message = "Cannot open";
        }
    };
    if (kit_.button("Close", {left, y, left + 140, y + 40})) {
        state.exporting.saved.clear();
    }
    if (!pictures && kit_.button("Play", {right - 288, y, right - 148, y + 40})) {
        open(path);
    }
    if (kit_.button("Folder", {right - 140, y, right, y + 40}, km::Look::Main)) {
        open(pictures ? path : folder);
    }
    kit_.pop_id();
}

void StudioInterface::leave_dialog(StudioState& state) {
    const UiRect box = dialog_box(kit_, 440, 140);
    const float left = box.x0 + 20, y = box.y1 - 56;
    kit_.text({left, box.y0 + 18, box.x1 - 20, box.y0 + 52}, "Unsaved changes",
              {.size = 24, .face = km::Face::Title});
    kit_.push_id("leave");
    if (kit_.button("Save", {left, y, left + 128, y + 40}, km::Look::Main)) {
        state.ask.save = true;
        state.ask.leave = true;
        leave_asked_ = false;
    }
    if (kit_.button("Discard", {left + 136, y, left + 264, y + 40})) {
        state.ask.leave = true;
        leave_asked_ = false;
    }
    if (kit_.button("Cancel", {left + 272, y, left + 400, y + 40})) {
        leave_asked_ = false;
    }
    kit_.pop_id();
}

// The camera came to rest, or something else needs the film: where it is now goes into the film.
void StudioInterface::finish_flight(StudioState& state) {
    if (!state.flying) {
        return;
    }
    write_view(state, false);
    state.flying = false;
    velocity_ = {};
    look_ = {};
    dolly_ = {};
}

// Dragging in the monitor looks around, the right button shifts the view, the wheel and a pinch go to what
// is under the pointer, WASD, Q and E move. All of it starts and stops softly.
void StudioInterface::fly(const drivers::InputFrame& input, float dt, bool keys, bool pointer_free,
                          StudioState& state, const StudioScene& scene) {
    using drivers::Key;
    render::Camera& camera = state.free_camera;
    const auto axis = [&](Key plus, Key minus) {
        return (input.is_held(plus) ? 1.0f : 0.0f) - (input.is_held(minus) ? 1.0f : 0.0f);
    };
    float ahead = 0, right = 0, up = 0;
    if (keys && state.panel == StudioPanel::Monitor && !input.is_held(Key::Cmd)) {
        ahead = axis(Key::W, Key::S);
        right = axis(Key::D, Key::A);
        up = axis(Key::E, Key::Q);
    }
    const bool moved = input.mouse_dx != 0 || input.mouse_dy != 0;
    const bool look = pointer_free && input.left_button && left_outside_ && moved;
    const bool shift = pointer_free && input.right_button && right_outside_ && moved;
    const bool wheel = pointer_free && picture_.contains(input.mouse_x, input.mouse_y) &&
                       (input.wheel != 0 || input.pinch != 1);
    const bool wanted = ahead != 0 || right != 0 || up != 0 || look || shift || wheel;
    if (!state.flying) {
        if (!wanted) {
            return;
        }
        std::size_t clip = 0;
        std::uint32_t id = 0;
        double time = 0;
        if (!camera_on_screen(state, clip, id, time)) {
            return;
        }
        for (const studio::CameraRig& rig : state.project.clips[clip].cameras) {
            if (rig.id == id && rig.kind == studio::CameraKind::Cinematic) {
                state.message = "Cinematic camera";
                return;
            }
        }
        state.flying = true;
        state.playing = false;
        camera.set_orthographic(false);
        camera.from_axis = false;
        velocity_ = {};
        look_ = {};
        dolly_ = {};
    }
    camera.fov = render::fov_from_focal(state.free_lens.focal_mm);
    const float per_pixel = camera.fov / std::max(picture_.height(), 1.0f);
    const auto reach = [&](float x, float y) {
        const auto far = scene.distance ? scene.distance(x, y) : std::nullopt;
        return std::clamp(far.value_or(30 * kMetre), 3 * kMetre, 150 * kMetre);
    };
    if (look) {
        look_.x += input.mouse_dx * per_pixel;
        look_.y += input.mouse_dy * per_pixel;
    }
    if (shift) {
        if (input.right_pressed || grabbed_ <= 0) {
            grabbed_ = reach(input.right_down_x, input.right_down_y);
        }
        dolly_ = dolly_ + camera.right() * (-input.mouse_dx * per_pixel * grabbed_) +
                 camera.up() * (input.mouse_dy * per_pixel * grabbed_);
    } else if (!input.right_button) {
        grabbed_ = 0;
    }
    if (wheel) {
        const float far = reach(input.mouse_x, input.mouse_y);
        const float step = 1 - std::pow(0.9f, input.wheel) / std::clamp(input.pinch, 0.5f, 2.0f);
        const Vec2 size{picture_.width(), picture_.height()};
        const Vec3 to = camera.point_at({input.mouse_x - picture_.x0, input.mouse_y - picture_.y0}, size, 1000);
        dolly_ = dolly_ + render::normalize(to - camera.eye()) * (far * std::clamp(step, -1.0f, 0.6f));
    }

    const Vec3 eye = camera.eye();
    const float ground = scene.height ? scene.height(eye.x, eye.y) : 0.0f;
    const float speed = std::clamp((eye.z - ground) * 1.1f, 4 * kMetre, 60 * kMetre) *
                        (input.is_held(Key::Shift) ? 3.0f : 1.0f) * (input.is_held(Key::Ctrl) ? 0.2f : 1.0f);
    Vec3 aim = camera.forward() * ahead + camera.right() * right + Vec3{0, 0, up};
    const float length = render::length(aim);
    aim = length > 1 ? aim * (speed / length) : aim * speed;
    const auto part = [dt](float seconds) { return 1 - std::exp(-dt / seconds); };
    velocity_ = velocity_ + (aim - velocity_) * part(0.13f);
    const float turn = part(0.04f), go = part(0.09f);
    if (look_.x != 0 || look_.y != 0) {
        const float now = camera.pitch();
        camera.turn(look_.x * turn, std::clamp(now + look_.y * turn, -kMaxPitch, kMaxPitch) - now);
        look_ = {look_.x * (1 - turn), look_.y * (1 - turn)};
    }
    Vec3 by = velocity_ * dt + dolly_ * go;
    dolly_ = dolly_ * (1 - go);
    const float low = (scene.height ? scene.height(eye.x + by.x, eye.y + by.y) : 0.0f) + 0.3f * kMetre;
    by.z = std::max(by.z, std::min(low - eye.z, 0.0f)); // not into the ground
    camera.move(by);

    const bool held = (input.left_button && left_outside_ && pointer_free) || (input.right_button && right_outside_);
    if (!wanted && !held && render::length(velocity_) < 3 && render::length(dolly_) < 0.5f &&
        std::abs(look_.x) + std::abs(look_.y) < 2e-4f) {
        finish_flight(state);
    }
}

} // namespace oe::viewer
