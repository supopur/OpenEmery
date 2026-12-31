#include "oe/drivers/renderer.hpp"

#include <cmath>

namespace oe::drivers {

std::optional<Vec2> EdgeScroll::direction(const InputFrame& in, std::uint32_t width, std::uint32_t height) {
    const float w = static_cast<float>(width), h = static_cast<float>(height);
    if (!in.pointer_active || in.debug_ui_mouse || in.middle_button || in.right_button ||
        in.is_held(Key::LAlt) || in.is_held(Key::RAlt) || in.scroll_turn_x != 0 || in.scroll_turn_y != 0 ||
        width < 4 || height < 4 ||
        !(in.mouse_x >= 0 && in.mouse_x < w && in.mouse_y >= 0 && in.mouse_y < h)) {
        return std::nullopt;
    }
    constexpr float border = 2;
    const float right = in.mouse_x < border ? -1.f : in.mouse_x >= w - border ? 1.f : 0.f;
    const float forward = in.mouse_y < border ? 1.f : in.mouse_y >= h - border ? -1.f : 0.f;
    return Vec2{right, forward};
}

Vec2 EdgeScroll::step(const InputFrame& in, std::uint32_t width, std::uint32_t height, float dt, float speed) {
    const auto target = direction(in, width, height);
    if (!target || speed <= 0) {
        velocity_ = {};
        return {};
    }
    if (*target == Vec2{} && velocity_ == Vec2{}) return {};

    // Halve the gap to the requested velocity every tenth of a second.
    const float blend = 1 - std::exp2(-10 * dt);
    const auto smooth = [blend](float from, float to) {
        const float v = from + (to - from) * blend;
        return to == 0 && std::abs(v) < 0.001f ? 0.f : v;
    };
    velocity_.x = smooth(velocity_.x, target->x);
    velocity_.y = smooth(velocity_.y, target->y);
    const float travel = 0.3f * dt * speed * (in.is_held(Key::Shift) ? 4.f : 1.f);
    return {velocity_.x * travel, velocity_.y * travel};
}

bool ScrollTurn::feed(bool alt, std::uint64_t time_ns) {
    if (time_ns < last_ || time_ns - last_ > kPause) {
        turning_ = false;
    }
    last_ = time_ns;
    turning_ = turning_ || alt;
    return turning_;
}

// Resolve bindings before viewer shortcuts. Keep physical modifiers for selection and scripts.
void InputFrame::bind_keys(const model::ControlMap& map) {
    controls = {};
    for (std::size_t i = 0; i < map.keys.size(); ++i) {
        const auto action = map.keys[i];
        if (action == model::Control::None) continue;
        if (!debug_ui_keyboard) controls.add(action, held[i], pressed[i]);
        const auto k = static_cast<Key>(i);
        if (k != Key::Ctrl && k != Key::Shift && k != Key::Cmd && k != Key::LCtrl &&
            k != Key::RCtrl && k != Key::LShift && k != Key::RShift)
            held[i] = pressed[i] = false;
    }
    pressed[static_cast<int>(Key::Escape)] = controls.was_pressed(model::Control::SwitchMenu);
}

// The HUD uses physical buttons. Only translate pointer events it passed on to the world.
void InputFrame::bind_pointer(const model::ControlMap& map) {
    using C = model::Control;
    const auto raw = *this;
    left_button = left_pressed = left_clicked = left_double_clicked = false;
    right_button = right_pressed = right_clicked = right_double_clicked = false;
    wheel = 0;
    const auto route = [&](C action, bool held_now, bool down, bool click, float x, float y,
                           bool twice, float steps) {
        if (action == C::LeftClick) {
            left_button |= held_now;
            left_pressed |= down;
            left_clicked |= click;
            left_double_clicked |= twice;
            if (down || held_now || click) {
                left_down_x = x;
                left_down_y = y;
            }
        } else if (action == C::RightClick) {
            right_button |= held_now;
            right_pressed |= down;
            right_clicked |= click;
            right_double_clicked |= twice;
            if (down || held_now || click) {
                right_down_x = x;
                right_down_y = y;
            }
        } else if (action == C::ScrollUp || action == C::ScrollDown) {
            if (down) wheel += action == C::ScrollUp ? steps : -steps;
        } else {
            controls.add(action, held_now, down);
        }
    };
    for (auto c : {C::LeftClick, C::RightClick, C::ScrollUp, C::ScrollDown}) {
        route(c, controls.is_held(c), controls.was_pressed(c), controls.was_pressed(c),
              mouse_x, mouse_y, false, 1);
    }
    route(map.left, raw.left_button, raw.left_pressed, raw.left_clicked,
          raw.left_down_x, raw.left_down_y, raw.left_double_clicked, 1);
    route(map.right, raw.right_button, raw.right_pressed, raw.right_clicked,
          raw.right_down_x, raw.right_down_y, raw.right_double_clicked, 1);
    if (raw.wheel != 0)
        route(raw.wheel > 0 ? map.wheel_up : map.wheel_down, true, true, true, mouse_x, mouse_y,
              false, raw.wheel > 0 ? raw.wheel : -raw.wheel);
}

} // namespace oe::drivers
