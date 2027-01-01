#include "photo_mode.hpp"

#include "oe/codec/native/look.hpp"
#include "oe/drivers/soft_window.hpp"
#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <system_error>

namespace oe::viewer {
namespace {

namespace km = ui::modern;
using render::operator+;
using render::operator-;
using render::operator*;
using km::UiRect;

constexpr float kPanelWidth = 420; // layout units of the Kit
constexpr float kRowHeight = 40;
constexpr float kRadians = std::numbers::pi_v<float> / 180.0f;
constexpr float kMoveSpeed = 600; // units a second; 62.5 are a metre
constexpr float kMaxPitch = 1.55f;
constexpr float kMinFocusMetres = 0.3f, kMaxFocusMetres = 500;
constexpr std::size_t kMaxLamps = 8;
constexpr std::size_t kMaxPresetBytes = 256 * 1024;
constexpr std::size_t kMaxPresets = 64;
constexpr float kStops[] = {1.2f, 1.4f, 1.6f, 1.8f, 2.0f, 2.2f, 2.5f, 2.8f, 3.2f, 3.5f, 4.0f, 4.5f, 5.0f,
                            5.6f, 6.3f, 7.1f, 8.0f, 9.0f, 10,   11,   13,   14,   16,   18,   20,   22};
constexpr int kShutterTimes[] = {0, 500, 250, 125, 60, 30, 15, 8}; // 1/n seconds; 0: off
constexpr float kAspects[] = {0, 1, 9.0f / 16.0f, 16.0f / 9.0f, 2.39f}; // 0: the window's
constexpr const char* kAspectNames[] = {"Window", "1:1", "9:16", "16:9", "2.39"};
constexpr const char* kSizeNames[] = {"Window", "4K", "8K"};
constexpr const char* kPagesTop[] = {"Camera", "Lens", "World"};
constexpr const char* kPagesBottom[] = {"Light", "Colour", "Frame"};

std::filesystem::path to_path(const std::string& utf8) {
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

std::string number(float value, const char* format) {
    char out[32]{};
    std::snprintf(out, sizeof out, format, static_cast<double>(value));
    return out;
}

std::string clock_time(float hour) {
    const int minutes = std::clamp(static_cast<int>(std::lround(hour * 60)), 0, 24 * 60 - 1);
    char out[16]{};
    std::snprintf(out, sizeof out, "%02d:%02d", minutes / 60, minutes % 60);
    return out;
}

std::uint32_t even(float value) {
    return static_cast<std::uint32_t>(std::max(1L, std::lround(value / 2))) * 2u;
}

// The part of a window that a picture of this shape takes; `aspect` 0: all of it.
UiRect framed(float width, float height, float aspect) {
    if (aspect <= 0 || width <= 0 || height <= 0) {
        return {0, 0, width, height};
    }
    const float w = aspect > width / height ? width : height * aspect;
    const float h = aspect > width / height ? width / aspect : height;
    return {(width - w) / 2, (height - h) / 2, (width + w) / 2, (height + h) / 2};
}

} // namespace

// Lines of the panel: a name on the left, its control on the right.
struct PhotoMode::Rows {
    km::Kit& kit;
    float x0, x1, y;

    UiRect line(float height = kRowHeight) {
        const UiRect r{x0, y, x1, y + height};
        y += height;
        return r;
    }
    void label(const UiRect& r, std::string_view text, bool strong = false) {
        kit.text({r.x0, r.y0, r.x0 + 112, r.y1}, text,
                 {.size = 18, .color = strong ? km::color::kInk : km::color::kInk2});
    }
    void heading(std::string_view text) {
        y += 8;
        const UiRect r = line(30);
        kit.text(r, text, {.size = 22, .face = km::Face::Title});
    }
    // `room`: kept free at the right end.
    bool slider(const char* name, float& value, float lo, float hi, const std::string& shown,
                float step = 0, float room = 0) {
        const UiRect r = line();
        label(r, name);
        kit.text({r.x1 - room - 64, r.y0, r.x1 - room, r.y1}, shown, {.size = 18, .h = km::HAlign::Right});
        return kit.slider(name, {r.x0 + 116, r.y0 + 4, r.x1 - room - 72, r.y1 - 4}, value, lo, hi, step);
    }
    bool log_slider(const char* name, float& value, float lo, float hi, const std::string& shown) {
        const float span = std::log(hi / lo);
        float t = std::clamp(std::log(std::max(value, lo) / lo) / span, 0.0f, 1.0f);
        if (!slider(name, t, 0, 1, shown)) {
            return false;
        }
        value = lo * std::exp(t * span);
        return true;
    }
    bool toggle(const char* name, bool& on) {
        const UiRect r = line();
        label(r, name);
        return kit.toggle(name, {r.x1 - 54, r.y0 + 6, r.x1, r.y1 - 6}, on);
    }
    bool stepper(const char* name, int& index, int count, const std::string& shown) {
        const UiRect r = line();
        label(r, name);
        const int by = kit.stepper(name, {r.x0 + 116, r.y0 + 3, r.x1, r.y1 - 3}, shown);
        if (by == 0) {
            return false;
        }
        index = std::clamp(index + by, 0, count - 1);
        return true;
    }
    bool button(const char* text, bool selected = false) {
        const UiRect r = line();
        return kit.button(text, {r.x0, r.y0 + 2, r.x1, r.y1 - 2},
                          selected ? km::Look::Main : km::Look::Plain);
    }
    // A world value: the game's until moved; "Game" gives it back. True when it was moved.
    bool world(const char* name, float& current, float lo, float hi, const std::string& shown, bool own,
               bool& back) {
        const float top = y;
        const bool moved = slider(name, current, lo, hi, shown, 0, 64);
        back = false;
        if (own) {
            kit.push_id(name);
            back = kit.button("Game", {x1 - 58, top + 5, x1, top + kRowHeight - 5});
            kit.pop_id();
        }
        return moved && !back;
    }
    bool value(const char* name, std::optional<float>& over, float base, float lo, float hi,
               const char* format) {
        float v = over.value_or(base);
        bool back = false;
        const bool moved = world(name, v, lo, hi, number(v, format), over.has_value(), back);
        if (moved) {
            over = v;
        }
        if (back) {
            over.reset();
        }
        return moved || back;
    }
};

void PhotoMode::enter(drivers::Renderer& renderer, AssetLoader&, const PhotoStart& start) {
    leave();
    gpu_ = &renderer;
    assets_.bind(renderer);
    start_ = start;
    camera_ = start.camera;
    camera_.from_axis = false;
    roll_ = 0;
    shot_ = {};
    preview_lens_.reset();
    shot_.camera = camera_;
    shot_.lens.focal_mm =
        std::clamp(render::focal_from_fov(camera_.fov), render::kMinFocalMm, render::kMaxFocalMm);
    shot_.lens.focus = std::clamp(camera_.distance, kMinFocusMetres * render::kShotUnitsPerMetre,
                                  kMaxFocusMetres * render::kShotUnitsPerMetre);
    overrides_ = {};
    page_ = Page::Camera;
    pick_ = Pick::None;
    locked_.reset();
    lamps_.clear();
    lamp_ = 0;
    look_ = start.look;
    preset_name_.clear();
    message_.clear();
    message_left_ = 0;
    time_ = 0;
    aspect_ = size_ = 0;
    thirds_ = centre_ = horizon_ = hidden_ = false;
    left_on_panel_ = right_on_panel_ = false;
    left_was_ = right_was_ = false;
    find_presets();
    open_ = true;
    compose();
}

void PhotoMode::leave() {
    if (!open_) {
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
    if (gpu_) {
        gpu_->set_text_input(false);
    }
    gpu_ = nullptr;
    open_ = false;
}

void PhotoMode::told(std::string message) {
    message_ = std::move(message);
    message_left_ = 4;
}

PhotoMode::Answer PhotoMode::frame(const drivers::InputFrame& input, std::uint32_t width,
                                   std::uint32_t height, float dt, const PhotoScene& scene) {
    using drivers::Key;
    Answer answer;
    if (!open_ || width == 0 || height == 0) {
        return answer;
    }
    const float step = std::clamp(dt, 0.0f, 0.1f);
    time_ += static_cast<double>(step);
    message_left_ = std::max(0.0f, message_left_ - step);
    if (preview_lens_) {
        shot_.lens = *preview_lens_;
        preview_lens_.reset();
    }
    const auto w = static_cast<float>(width), h = static_cast<float>(height);
    const bool typed_before = kit_.typing();
    const bool command = input.is_held(Key::Cmd) || input.is_held(Key::Ctrl);
    const auto struck = [&](Key k) { return input.struck[static_cast<std::size_t>(k)]; };

    // The Kit gets the pointer and the editing keys only: it has no keyboard focus to walk, so the
    // letters and Enter are photo mode's.
    km::Input in;
    if (!hidden_) {
        in.mouse_x = input.mouse_x;
        in.mouse_y = input.mouse_y;
        in.wheel = input.wheel;
        in.double_click = input.left_double_clicked;
        in.left_down = input.left_button;
        in.right_down = input.right_button;
        in.left_pressed = input.left_pressed;
        in.right_pressed = input.right_pressed;
        in.left_released = !input.left_button && (left_was_ || input.left_pressed);
        in.right_released = !input.right_button && (right_was_ || input.right_pressed);
        if (typed_before) {
            using In = km::Input;
            in.keys[In::Left] = struck(Key::Left);
            in.keys[In::Right] = struck(Key::Right);
            in.keys[In::Backspace] = struck(Key::Backspace);
            in.keys[In::Delete] = struck(Key::Delete);
            in.keys[In::Home] = struck(Key::Home);
            in.keys[In::End] = struck(Key::End);
            in.keys[In::Enter] = input.was_pressed(Key::Enter) || input.was_pressed(Key::KeypadEnter);
            in.keys[In::Escape] = input.was_pressed(Key::Escape);
            if (command) {
                in.keys[In::SelectAll] = struck(Key::A);
                in.keys[In::Copy] = struck(Key::C);
                in.keys[In::Cut] = struck(Key::X);
                in.keys[In::Paste] = struck(Key::V);
                if (in.keys[In::Paste]) {
                    in.clipboard = gpu_->clipboard();
                }
            } else {
                for (const auto& event : input.typed) {
                    if (event.kind == model::TextInputEvent::Kind::Text) {
                        in.text += event.text;
                    }
                }
            }
        }
    }
    left_was_ = input.left_button;
    right_was_ = input.right_button;
    kit_.begin(assets_, in, w, h, time_);

    const float panel_from = hidden_ ? w : w - kPanelWidth * kit_.scale();
    const bool on_panel = input.mouse_x >= panel_from;
    if (input.left_pressed) {
        left_on_panel_ = input.left_down_x >= panel_from;
    }
    if (input.right_pressed) {
        right_on_panel_ = input.right_down_x >= panel_from;
    }

    fly(input, h, step, !typed_before, on_panel);

    if (!typed_before) {
        if (input.was_pressed(Key::H)) {
            hidden_ = !hidden_;
            pick_ = Pick::None;
        }
        if (input.was_pressed(Key::Escape)) {
            if (pick_ != Pick::None) {
                pick_ = Pick::None;
            } else if (hidden_) {
                hidden_ = false;
            } else {
                answer.close = true;
            }
        }
        if (input.was_pressed(Key::F) || input.was_pressed(Key::Enter) ||
            input.was_pressed(Key::KeypadEnter)) {
            answer.take = true;
        }
    }

    if (pick_ != Pick::None && input.left_clicked && !on_panel && !left_on_panel_) {
        compose();
        if (pick_ == Pick::Focus) {
            const auto at = scene.distance ? scene.distance(input.mouse_x, input.mouse_y) : std::nullopt;
            if (at) {
                shot_.lens.focus = std::max(1.0f, *at);
                locked_.reset();
                pick_ = Pick::None;
            }
        } else {
            const auto unit = scene.unit_at ? scene.unit_at(input.mouse_x, input.mouse_y) : std::nullopt;
            if (unit) {
                locked_ = *unit;
                pick_ = Pick::None;
            }
        }
    }
    compose();
    if (locked_) {
        const auto at = scene.unit_position ? scene.unit_position(*locked_) : std::nullopt;
        if (at) {
            shot_.lens.focus = std::max(1.0f, shot_.camera.depth_of(*at));
        } else {
            locked_.reset();
        }
    }

    if (!hidden_) {
        draw_overlay(w, h);
        draw_panel(answer);
    }
    kit_.end();
    if (!kit_.copied().empty()) {
        gpu_->set_clipboard(kit_.copied());
    }
    gpu_->set_text_input(kit_.typing());
    compose(); // with what the panel changed

    if (answer.take) {
        const float window = w / h;
        const float aspect = kAspects[aspect_] > 0 ? kAspects[aspect_] : window;
        const UiRect area = framed(w, h, kAspects[aspect_]);
        if (size_ == 0) {
            answer.width = even(area.width());
            answer.height = even(area.height());
        } else {
            const float longer = size_ == 1 ? 3840.0f : 7680.0f;
            answer.width = even(aspect >= 1 ? longer : longer * aspect);
            answer.height = even(aspect >= 1 ? longer / aspect : longer);
        }
        // A picture wider than the window is the band between the bars: the same aperture behind a
        // longer lens. The next frame() takes it back.
        if (aspect > window) {
            const float k = aspect / window;
            render::Lens& lens = shot_.lens;
            preview_lens_ = lens;
            lens.focal_mm *= k;
            lens.f_stop *= k;
            lens.tilt_centre = (lens.tilt_centre - 0.5f) * k + 0.5f;
            lens.tilt_width *= k;
            render::apply_lens(shot_);
        }
    }
    return answer;
}

void PhotoMode::compose() {
    shot_.camera = camera_;
    if (roll_ != 0) {
        shot_.camera.orientation = render::unit(render::axis_angle(camera_.forward(), roll_ * kRadians) *
                                                camera_.orientation);
    }
    render::apply_lens(shot_);
    overrides_.lights.clear();
    for (const Lamp& lamp : lamps_) {
        render::StudioLight out;
        out.light.type = lamp.spot ? render::Light::Type::Spot : render::Light::Type::Point;
        out.light.position = lamp.position;
        out.light.direction = lamp.direction;
        out.light.color = {lamp.colour[0] * lamp.strength, lamp.colour[1] * lamp.strength,
                           lamp.colour[2] * lamp.strength};
        out.light.range = lamp.range;
        out.light.cone_cos = std::cos(lamp.cone * kRadians);
        out.on = lamp.on;
        overrides_.lights.push_back(out);
    }
}

void PhotoMode::look_by(float right, float down) {
    // Screen directions into those of the level camera.
    const float c = std::cos(roll_ * kRadians), s = std::sin(roll_ * kRadians);
    const float yaw = right * c - down * s;
    const float pitch = right * s + down * c;
    const float now = camera_.pitch();
    const bool orthographic = camera_.orthographic;
    camera_.turn(yaw, std::clamp(now + pitch, -kMaxPitch, kMaxPitch) - now);
    camera_.orthographic = orthographic;
}

void PhotoMode::fly(const drivers::InputFrame& input, float height, float dt, bool keys,
                    bool pointer_on_panel) {
    using drivers::Key;
    camera_.fov = render::fov_from_focal(shot_.lens.focal_mm);
    // A drag moves the picture about as far as the pointer goes.
    const float per_pixel = camera_.fov / height;
    const bool drag = (input.left_button && !left_on_panel_ && pick_ == Pick::None) ||
                      (input.right_button && !right_on_panel_);
    if (drag && (input.mouse_dx != 0 || input.mouse_dy != 0)) {
        look_by(input.mouse_dx * per_pixel, input.mouse_dy * per_pixel);
    }
    if (!pointer_on_panel) {
        if (input.scroll_turn_x != 0 || input.scroll_turn_y != 0) {
            const float k = camera_.fov * 0.05f;
            look_by(input.scroll_turn_x * k, -input.scroll_turn_y * k);
        }
        if (input.wheel != 0 || input.pinch != 1) {
            const float factor = std::pow(1.08f, input.wheel) * std::max(0.1f, input.pinch);
            shot_.lens.focal_mm =
                std::clamp(shot_.lens.focal_mm * factor, render::kMinFocalMm, render::kMaxFocalMm);
        }
    }
    if (!keys || input.is_held(Key::Cmd)) {
        return;
    }
    const auto axis = [&](Key plus, Key minus) {
        return (input.is_held(plus) ? 1.0f : 0.0f) - (input.is_held(minus) ? 1.0f : 0.0f);
    };
    const float boost = input.is_held(Key::Shift) ? 4.0f : 1.0f;
    const float fine = input.is_held(Key::Ctrl) ? 0.2f : 1.0f;
    const float speed = kMoveSpeed * dt * boost * fine;
    camera_.move(camera_.forward() * (axis(Key::W, Key::S) * speed) +
                 camera_.right() * (axis(Key::D, Key::A) * speed) +
                 Vec3{0, 0, axis(Key::E, Key::Q) * speed});
}

void PhotoMode::switch_orthographic(bool on) {
    // What is in focus keeps its size, and the eye of the lens stays where it was.
    if (on) {
        const Vec3 eye = camera_.pivot - camera_.forward() * camera_.distance;
        camera_.distance = std::max(1.0f, shot_.lens.focus);
        camera_.pivot = eye + camera_.forward() * camera_.distance;
    }
    camera_.set_orthographic(on);
}

void PhotoMode::draw_overlay(float width, float height) {
    const float s = kit_.scale();
    const auto units = [s](const UiRect& r) { return UiRect{r.x0 / s, r.y0 / s, r.x1 / s, r.y1 / s}; };
    const UiRect area = framed(width, height, kAspects[aspect_]);
    constexpr std::uint32_t black = km::rgb(0x000000);
    if (area.y0 > 0) {
        kit_.fill(units({0, 0, width, area.y0}), black, 0);
        kit_.fill(units({0, area.y1, width, height}), black, 0);
    }
    if (area.x0 > 0) {
        kit_.fill(units({0, 0, area.x0, height}), black, 0);
        kit_.fill(units({area.x1, 0, width, height}), black, 0);
    }
    constexpr std::uint32_t ink = km::rgb(0xffffff, 110);
    const float thick = std::max(1.0f, std::round(s));
    auto& list = kit_.list();
    const float cx = (area.x0 + area.x1) / 2, cy = (area.y0 + area.y1) / 2;
    if (thirds_) {
        for (int i = 1; i < 3; ++i) {
            const float t = static_cast<float>(i) / 3;
            const float x = area.x0 + area.width() * t, y = area.y0 + area.height() * t;
            list.line(x, area.y0, x, area.y1, thick, ink, area);
            list.line(area.x0, y, area.x1, y, thick, ink, area);
        }
    }
    if (centre_) {
        const float arm = 16 * s;
        list.line(cx - arm, cy, cx + arm, cy, thick, ink, area);
        list.line(cx, cy - arm, cx, cy + arm, thick, ink, area);
    }
    const render::Camera& camera = shot_.camera;
    const Vec3 f = camera.forward(), r = camera.right(), u = camera.up();
    if (horizon_ && !camera.orthographic && std::abs(u.z) > 0.01f) {
        // Where a level direction f + a * r + b * u comes out on the screen.
        const float t = std::tan(camera.fov / 2);
        const float a = width / height * t;
        const auto y_at = [&](float along) {
            return height / 2 + (f.z + along * r.z) / u.z * (height / 2) / t;
        };
        list.line(0, y_at(-a), width, y_at(a), thick, ink, area);
    }
}

void PhotoMode::draw_panel(Answer& answer) {
    const float x0 = kit_.width() - kPanelWidth, x1 = kit_.width(), bottom = kit_.height();
    kit_.fill({x0, 0, x1, bottom}, km::color::kPanel, 0);
    const float left = x0 + 16, right = x1 - 16;

    int top = static_cast<int>(page_) < 3 ? static_cast<int>(page_) : -1;
    int low = static_cast<int>(page_) >= 3 ? static_cast<int>(page_) - 3 : -1;
    if (kit_.segmented("pages-top", {left, 14, right, 54}, kPagesTop, top)) {
        page_ = static_cast<Page>(top);
    }
    if (kit_.segmented("pages-low", {left, 58, right, 98}, kPagesBottom, low)) {
        page_ = static_cast<Page>(low + 3);
    }

    const float foot = bottom - 112;
    const UiRect view{left, 110, right + 10, foot - 42};
    static constexpr const char* kScrolls[] = {"camera", "lens", "world", "light", "colour", "frame"};
    const char* id = kScrolls[static_cast<std::size_t>(page_)];
    const float offset = kit_.begin_scroll(id, view);
    kit_.push_id(id);
    Rows rows{kit_, left, right - 4, view.y0 + offset};
    switch (page_) {
    case Page::Camera: camera_page(rows); break;
    case Page::Lens: lens_page(rows); break;
    case Page::World: world_page(rows); break;
    case Page::Light: light_page(rows); break;
    case Page::Colour: colour_page(rows); break;
    case Page::Frame: frame_page(rows); break;
    }
    kit_.pop_id();
    kit_.end_scroll(rows.y);

    if (message_left_ > 0) {
        kit_.text({left, foot - 34, right - 120, foot - 6}, message_, {.size = 17, .color = km::color::kInk2});
    }
    if (kit_.button("Folder", {right - 112, foot - 36, right, foot - 6})) {
        const auto folder = drivers::pictures_folder();
        if (!folder || !drivers::open_folder(*folder)) {
            told("No folder");
        }
    }
    if (kit_.button("Take photo", {left, foot, right, foot + 48}, km::Look::Main)) {
        answer.take = true;
    }
    const int count = start_.can_step ? 3 : 2;
    const float wide = (right - left - 6 * static_cast<float>(count - 1)) / static_cast<float>(count);
    float x = left;
    const auto next = [&] {
        const UiRect r{x, foot + 56, x + wide, foot + 96};
        x += wide + 6;
        return r;
    };
    if (start_.can_step && kit_.button("Step", next())) {
        answer.step = true;
    }
    if (kit_.button("Hide", next())) {
        hidden_ = true;
        pick_ = Pick::None;
    }
    if (kit_.button("Close", next())) {
        answer.close = true;
    }
}

void PhotoMode::camera_page(Rows& rows) {
    render::Lens& lens = shot_.lens;
    rows.log_slider("Focal length", lens.focal_mm, render::kMinFocalMm, render::kMaxFocalMm,
                    number(lens.focal_mm, "%.0f mm"));
    rows.slider("Roll", roll_, -180, 180, number(roll_, "%.0f\xc2\xb0"), 1);
    if (rows.button("Level")) {
        roll_ = 0;
    }
    bool orthographic = camera_.orthographic;
    if (rows.toggle("Orthographic", orthographic)) {
        switch_orthographic(orthographic);
    }
}

void PhotoMode::lens_page(Rows& rows) {
    render::Lens& lens = shot_.lens;
    rows.toggle("Blur", lens.blur);
    constexpr int stops = static_cast<int>(std::size(kStops));
    int stop = 0;
    for (int i = 1; i < stops; ++i) {
        if (std::abs(kStops[i] - lens.f_stop) < std::abs(kStops[stop] - lens.f_stop)) {
            stop = i;
        }
    }
    float at = static_cast<float>(stop);
    if (rows.slider("Aperture", at, 0, static_cast<float>(stops - 1), number(lens.f_stop, "f/%.1f"), 1)) {
        lens.f_stop = kStops[std::clamp(static_cast<int>(std::lround(at)), 0, stops - 1)];
    }
    float metres = lens.focus / render::kShotUnitsPerMetre;
    if (rows.log_slider("Focus", metres, kMinFocusMetres, kMaxFocusMetres, number(metres, "%.1f m"))) {
        lens.focus = metres * render::kShotUnitsPerMetre;
        locked_.reset();
    }
    if (rows.button("Pick focus", pick_ == Pick::Focus)) {
        pick_ = pick_ == Pick::Focus ? Pick::None : Pick::Focus;
    }
    if (rows.button(locked_ ? "Unlock unit" : "Lock unit", pick_ == Pick::Unit || locked_.has_value())) {
        if (locked_) {
            locked_.reset();
        } else {
            pick_ = pick_ == Pick::Unit ? Pick::None : Pick::Unit;
        }
    }
    rows.toggle("Peaking", lens.peaking);

    rows.heading("Bokeh");
    int blades = lens.blades == 0 ? 0 : std::clamp(static_cast<int>(lens.blades) - 4, 1, 5);
    const std::string sides = blades == 0 ? std::string("Round") : std::to_string(blades + 4);
    if (rows.stepper("Blades", blades, 6, sides)) {
        lens.blades = static_cast<std::uint8_t>(blades == 0 ? 0 : blades + 4);
    }
    float turn = lens.blade_turn / kRadians;
    if (rows.slider("Blade turn", turn, 0, 360, number(turn, "%.0f\xc2\xb0"), 1)) {
        lens.blade_turn = turn * kRadians;
    }
    rows.slider("Anamorphic", lens.squeeze, 1, 2, number(lens.squeeze, "%.2f"));
    rows.slider("Cat eye", lens.cat_eye, 0, 1, number(lens.cat_eye, "%.2f"));

    rows.heading("Motion");
    constexpr int shutters = static_cast<int>(std::size(kShutterTimes));
    int shutter = 0;
    if (lens.shutter > 0) {
        for (int i = 1; i < shutters; ++i) {
            if (std::abs(1.0f / static_cast<float>(kShutterTimes[i]) - lens.shutter) < 1e-5f) {
                shutter = i;
            }
        }
    }
    const std::string shown = shutter == 0 ? std::string("Off")
                                           : "1/" + std::to_string(kShutterTimes[shutter]);
    if (rows.stepper("Shutter", shutter, shutters, shown)) {
        lens.shutter = shutter == 0 ? 0.0f : 1.0f / static_cast<float>(kShutterTimes[shutter]);
    }

    rows.heading("Effects");
    rows.slider("Tilt-shift", lens.tilt_shift, 0, 1, number(lens.tilt_shift, "%.2f"));
    rows.slider("Band centre", lens.tilt_centre, 0, 1, number(lens.tilt_centre, "%.2f"));
    rows.slider("Band width", lens.tilt_width, 0.02f, 1, number(lens.tilt_width, "%.2f"));
    rows.slider("Aberration", lens.aberration, 0, 1, number(lens.aberration, "%.2f"));
    rows.slider("Distortion", lens.distortion, -1, 1, number(lens.distortion, "%.2f"));
    rows.slider("Flare", lens.flare, 0, 1, number(lens.flare, "%.2f"));
}

void PhotoMode::world_page(Rows& rows) {
    float hour = overrides_.hour.value_or(start_.hour);
    bool back = false;
    if (rows.world("Hour", hour, 0, 24, clock_time(hour), overrides_.hour.has_value(), back)) {
        overrides_.hour = hour;
    }
    if (back) {
        overrides_.hour.reset();
    }
    rows.value("Sun direction", overrides_.sun_azimuth, start_.sun_azimuth, 0, 360, "%.0f\xc2\xb0");
    rows.value("Sun height", overrides_.sun_height, start_.sun_height, -10, 90, "%.0f\xc2\xb0");
    rows.value("Rain", overrides_.rain, start_.rain, 0, 1, "%.2f");
    rows.value("Snow", overrides_.snow, start_.snow, 0, 1, "%.2f");
    rows.value("Storm", overrides_.storm, start_.storm, 0, 1, "%.2f");
    rows.value("Fog", overrides_.fog, start_.fog, 0, 1, "%.2f");

    // Wind is kept as the two components; moving either row sets both. 0 degrees: towards +Y.
    const float x = overrides_.wind_x.value_or(start_.wind_x), y = overrides_.wind_y.value_or(start_.wind_y);
    float speed = std::hypot(x, y);
    float toward = std::atan2(x, y) / kRadians;
    if (toward < 0) {
        toward += 360;
    }
    const bool own = overrides_.wind_x.has_value();
    bool back_speed = false, back_toward = false;
    bool moved = rows.world("Wind", speed, 0, 30, number(speed, "%.0f m/s"), own, back_speed);
    moved |= rows.world("Wind angle", toward, 0, 360, number(toward, "%.0f\xc2\xb0"), own, back_toward);
    if (moved) {
        overrides_.wind_x = speed * std::sin(toward * kRadians);
        overrides_.wind_y = speed * std::cos(toward * kRadians);
    }
    if (back_speed || back_toward) {
        overrides_.wind_x.reset();
        overrides_.wind_y.reset();
    }
    // The game's own wet ground and snow differ from place to place: shown as 0.
    rows.value("Wetness", overrides_.wetness, 0, 0, 1, "%.2f");
    rows.value("Snow cover", overrides_.snow_cover, 0, 0, 1, "%.2f");
}

void PhotoMode::light_page(Rows& rows) {
    const Vec3 eye = camera_.pivot - camera_.forward() * camera_.distance;
    if (lamps_.size() < kMaxLamps) {
        const bool point = rows.button("Add point");
        const bool spot = rows.button("Add spot");
        if (point || spot) {
            Lamp lamp;
            lamp.spot = spot;
            lamp.position = eye;
            lamp.direction = camera_.forward();
            lamp_ = lamps_.size();
            lamps_.push_back(lamp);
        }
    }
    for (std::size_t i = 0; i < lamps_.size(); ++i) {
        const std::string name = std::string(lamps_[i].spot ? "Spot " : "Point ") + std::to_string(i + 1);
        if (rows.button(name.c_str(), i == lamp_)) {
            lamp_ = i;
        }
    }
    if (lamp_ >= lamps_.size()) {
        return;
    }
    Lamp& lamp = lamps_[lamp_];
    rows.kit.push_id(lamp_);
    rows.heading("Selected");
    rows.toggle("On", lamp.on);
    if (rows.button("Move here")) {
        lamp.position = eye;
        lamp.direction = camera_.forward();
    }
    static constexpr const char* kChannels[] = {"Red", "Green", "Blue"};
    for (std::size_t c = 0; c < 3; ++c) {
        rows.slider(kChannels[c], lamp.colour[c], 0, 1, number(lamp.colour[c], "%.2f"));
    }
    rows.log_slider("Strength", lamp.strength, 0.1f, 50, number(lamp.strength, "%.1f"));
    float metres = lamp.range / render::kShotUnitsPerMetre;
    if (rows.log_slider("Range", metres, 1, 200, number(metres, "%.0f m"))) {
        lamp.range = metres * render::kShotUnitsPerMetre;
    }
    if (lamp.spot) {
        rows.slider("Cone", lamp.cone, 5, 80, number(lamp.cone, "%.0f\xc2\xb0"), 1);
    }
    const bool remove = rows.button("Delete");
    rows.kit.pop_id();
    if (remove) {
        lamps_.erase(lamps_.begin() + static_cast<std::ptrdiff_t>(lamp_));
        lamp_ = lamp_ > 0 ? lamp_ - 1 : 0;
    }
}

void PhotoMode::colour_page(Rows& rows) {
    using model::LookParam;
    bool changed = false;
    const auto one = [&](const char* name, LookParam p) {
        const model::LookParamInfo& info = model::kLookParamInfo[static_cast<std::size_t>(p)];
        float v = look_.number(p);
        if (rows.slider(name, v, info.minimum, info.maximum, number(v, "%.2f"))) {
            look_.at(p) = {v, v, v};
            changed = true;
        }
    };
    const auto three = [&](const char* name, LookParam p) {
        const model::LookParamInfo& info = model::kLookParamInfo[static_cast<std::size_t>(p)];
        rows.heading(name);
        rows.kit.push_id(name);
        static constexpr const char* kChannels[] = {"Red", "Green", "Blue"};
        for (std::size_t c = 0; c < 3; ++c) {
            float v = look_.color(p)[c];
            if (rows.slider(kChannels[c], v, info.minimum, info.maximum, number(v, "%.2f"))) {
                look_.at(p)[c] = v;
                changed = true;
            }
        }
        rows.kit.pop_id();
    };
    if (rows.button("Reset")) {
        look_ = start_.look;
        overrides_.look.reset();
    }
    one("Exposure", LookParam::Exposure);
    one("Temperature", LookParam::Temperature);
    one("Tint", LookParam::Tint);
    one("Saturation", LookParam::Saturation);
    one("Vibrance", LookParam::Vibrance);
    one("Contrast", LookParam::Contrast);
    one("Vignette", LookParam::Vignette);
    one("Grain", LookParam::Grain);
    one("Sharpen", LookParam::Sharpen);
    one("Bloom", LookParam::Bloom);
    three("Lift", LookParam::Lift);
    three("Gamma", LookParam::Gamma);
    three("Gain", LookParam::Gain);
    three("Shadows", LookParam::ShadowTint);
    three("Highlights", LookParam::HighlightTint);
    if (changed) {
        overrides_.look = look_;
    }

    rows.heading("Presets");
    const UiRect r = rows.line();
    const bool entered =
        rows.kit.field("name", {r.x0, r.y0 + 2, r.x1 - 96, r.y1 - 2}, preset_name_, "Name", 40);
    if (rows.kit.button("Save", {r.x1 - 90, r.y0 + 2, r.x1, r.y1 - 2}) || entered) {
        save_preset();
    }
    rows.kit.push_id("presets");
    for (std::size_t i = 0; i < presets_.size(); ++i) {
        rows.kit.push_id(i);
        const bool load = rows.button(presets_[i].c_str());
        rows.kit.pop_id();
        if (load) {
            load_preset(presets_[i]);
        }
    }
    rows.kit.pop_id();
}

void PhotoMode::frame_page(Rows& rows) {
    rows.heading("Aspect");
    const UiRect aspect = rows.line();
    rows.kit.segmented("aspect", aspect, kAspectNames, aspect_);
    rows.heading("Guides");
    rows.toggle("Thirds", thirds_);
    rows.toggle("Centre", centre_);
    rows.toggle("Horizon", horizon_);
    rows.heading("Size");
    const UiRect size = rows.line();
    rows.kit.segmented("size", size, kSizeNames, size_);
}

void PhotoMode::find_presets() {
    presets_.clear();
    if (start_.presets_folder.empty()) {
        return;
    }
    std::error_code ec;
    for (std::filesystem::directory_iterator it(to_path(start_.presets_folder), ec), end;
         !ec && it != end && presets_.size() < kMaxPresets; it.increment(ec)) {
        if (it->path().extension() == ".toml") {
            const auto stem = it->path().stem().u8string();
            presets_.emplace_back(stem.begin(), stem.end());
        }
    }
    std::sort(presets_.begin(), presets_.end());
}

void PhotoMode::save_preset() {
    // Letters, digits, spaces, '-', '_' and anything beyond ASCII: a plain file name.
    std::string name;
    for (const char c : preset_name_) {
        const auto b = static_cast<unsigned char>(c);
        const bool letter = (b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z') || b >= 0x80;
        if (letter || (b >= '0' && b <= '9') || b == ' ' || b == '-' || b == '_') {
            name += c;
        }
    }
    while (!name.empty() && name.back() == ' ') {
        name.pop_back();
    }
    name.erase(0, name.find_first_not_of(' '));
    if (name.empty() || start_.presets_folder.empty()) {
        told("Name needed");
        return;
    }
    std::error_code ec;
    std::filesystem::create_directories(to_path(start_.presets_folder), ec);
    std::ofstream out(to_path(start_.presets_folder + name + ".toml"), std::ios::binary);
    out << codec::native::write_look(look_, {});
    out.close();
    told(out ? "Saved " + name : "Not saved");
    find_presets();
}

void PhotoMode::load_preset(const std::string& name) {
    std::ifstream file(to_path(start_.presets_folder + name + ".toml"), std::ios::binary);
    std::string text(kMaxPresetBytes + 1, '\0');
    file.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<std::size_t>(file.gcount()));
    if (text.empty() || text.size() > kMaxPresetBytes) {
        told("Cannot read");
        return;
    }
    const auto read = codec::native::read_look(text);
    if (!read) {
        told("Cannot read");
        return;
    }
    // A saved preset holds what differs from the defaults, the same at all hours.
    model::LookValues values;
    const model::Look& look = read->look;
    for (std::size_t i = 0; i < model::kLookParams; ++i) {
        if (!look.base[i].keys.empty()) {
            values.v[i] = look.base[i].keys.front().value;
        }
    }
    look_ = values;
    overrides_.look = look_;
}

} // namespace oe::viewer
