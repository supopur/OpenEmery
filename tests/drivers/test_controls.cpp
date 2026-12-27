#include "oe/drivers/renderer.hpp"

#include <doctest/doctest.h>

using namespace oe;
using C = model::Control;
using K = drivers::Key;

TEST_CASE("controls: bound keys consume viewer shortcuts and preserve selection modifiers") {
    model::ControlMap map;
    map[K::F1] = map[K::Num1] = C::GroupOne;
    map[K::LCtrl] = C::ToggleRotate;
    map[K::W] = map[K::Up] = C::Up;
    drivers::InputFrame input;
    input.pressed[static_cast<int>(K::F1)] = true;
    input.held[static_cast<int>(K::LCtrl)] = true;
    input.held[static_cast<int>(K::W)] = true;
    input.bind_keys(map);
    CHECK(input.controls.was_pressed(C::GroupOne));
    CHECK_FALSE(input.was_pressed(K::F1));
    CHECK(input.controls.is_held(C::ToggleRotate));
    CHECK(input.is_held(K::LCtrl));
    CHECK(input.controls.is_held(C::Up));
    CHECK_FALSE(input.controls.was_pressed(C::Up));
    input.debug_ui_keyboard = true;
    input.bind_keys(map);
    CHECK_FALSE(input.controls.is_held(C::ToggleRotate));
}

TEST_CASE("controls: world button swap keeps drag origin and fractional wheel steps") {
    model::ControlMap map;
    map.left = C::RightClick;
    map.right = C::LeftClick;
    map.wheel_up = C::ScrollDown;
    drivers::InputFrame input;
    input.right_pressed = input.right_button = true;
    input.right_down_x = 95;
    input.left_clicked = true;
    input.wheel = 0.25f;
    input.bind_pointer(map);
    CHECK(input.left_pressed);
    CHECK(input.left_button);
    CHECK(input.left_down_x == 95);
    CHECK(input.right_clicked);
    CHECK_FALSE(input.right_pressed);
    CHECK_FALSE(input.left_clicked);
    CHECK(input.wheel == -0.25f);
    input = {};
    input.right_clicked = input.right_double_clicked = true;
    input.bind_pointer(map);
    CHECK(input.left_double_clicked);
    CHECK_FALSE(input.right_double_clicked);
}

TEST_CASE("controls: an inverted wheel direction scrolls the other way") {
    model::ControlMap map;
    map.wheel_up = C::ScrollUp;
    map.wheel_down = C::ScrollDown;
    const auto scrolled = [&](std::uint8_t inverted, float wheel) {
        drivers::InputFrame input;
        input.wheel = wheel;
        input.bind_pointer(model::with_inverted_wheel(map, inverted));
        return input.wheel;
    };
    CHECK(scrolled(0, 1) == 1);
    CHECK(scrolled(model::kInvertWheelUp, 1) == -1);
    CHECK(scrolled(model::kInvertWheelUp, -1) == -1);
    CHECK(scrolled(model::kInvertWheelAll, -0.5f) == 0.5f);
}

TEST_CASE("controls: a swipe begun with Alt turns the camera until it has run out") {
    constexpr std::uint64_t kMs = 1'000'000;
    drivers::ScrollTurn swipe;
    CHECK_FALSE(swipe.feed(false, 1000 * kMs));
    CHECK(swipe.feed(true, 1016 * kMs));  // the key pressed on the way
    CHECK(swipe.feed(false, 1032 * kMs)); // let go, the touchpad still scrolls
    CHECK(swipe.feed(false, 1120 * kMs));
    CHECK_FALSE(swipe.feed(false, 1300 * kMs)); // the next swipe zooms again
}
