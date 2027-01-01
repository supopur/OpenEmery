#include "oe/ui/modern/kit.hpp"

#include <doctest/doctest.h>

#include <functional>

using namespace oe::ui::modern;

namespace {

struct NoAssets : Assets {
    const oe::render::UiFont* font(Face, int) override { return nullptr; }
    std::uint32_t icons() override { return 1; }
    const oe::ui::UiImage* image(const std::string&) override { return nullptr; }
};

struct Bench {
    NoAssets assets;
    Kit kit;
    double time = 0;
    void frame(const Input& input, const std::function<void(Kit&)>& draw) {
        kit.begin(assets, input, 1600, 900, time += 0.016);
        draw(kit);
        kit.end();
    }
};

Input mouse(float x, float y, bool down = false, bool pressed = false, bool released = false) {
    Input in;
    in.mouse_x = x;
    in.mouse_y = y;
    in.left_down = down;
    in.left_pressed = pressed;
    in.left_released = released;
    return in;
}

Input key(Input::Key k) {
    Input in;
    in.mouse_x = in.mouse_y = -10;
    in.keys[k] = true;
    return in;
}

Input typed(std::string text) {
    Input in;
    in.mouse_x = in.mouse_y = -10;
    in.text = std::move(text);
    return in;
}

} // namespace

TEST_CASE("modern kit: a click is a press and a release on the same button") {
    Bench b;
    int first = 0, second = 0;
    const auto draw = [&](Kit& k) {
        first += k.button("First", {100, 100, 200, 140});
        second += k.button("Second", {300, 100, 400, 140});
    };
    b.frame(mouse(150, 120, true, true), draw);
    CHECK(first == 0);
    b.frame(mouse(150, 120, false, false, true), draw);
    CHECK(first == 1);
    b.frame(mouse(150, 120, true, true), draw);
    b.frame(mouse(350, 120, false, false, true), draw);
    CHECK(first == 1);
    CHECK(second == 0);
    b.frame(mouse(350, 120, false, true, true), draw); // down and up between two frames
    CHECK(second == 1);
}

TEST_CASE("modern kit: what lies behind a dialog or is switched off takes no clicks") {
    Bench b;
    int behind = 0, off = 0;
    const auto draw = [&](Kit& k) {
        k.block(true);
        behind += k.button("Behind", {100, 100, 200, 140});
        k.block(false);
        off += k.button("Off", {300, 100, 400, 140}, Look::Plain, false);
    };
    b.frame(mouse(150, 120, false, true, true), draw);
    b.frame(mouse(350, 120, false, true, true), draw);
    CHECK(behind == 0);
    CHECK(off == 0);
}

TEST_CASE("modern kit: a text field edits whole UTF-8 letters and keeps its limit") {
    Bench b;
    std::string value;
    bool entered = false;
    const auto draw = [&](Kit& k) { entered = k.field("name", {100, 100, 400, 142}, value, "Name", 6); };
    b.frame(typed("lost"), draw); // nobody has the keyboard yet
    CHECK(value.empty());
    b.frame(mouse(150, 120, true, true), draw);
    b.frame(mouse(150, 120, false, false, true), draw);
    CHECK(b.kit.typing());
    b.frame(typed("a\xc5\xa1"), draw); // "aš"
    CHECK(value == "a\xc5\xa1");
    b.frame(key(Input::Backspace), draw);
    CHECK(value == "a");
    b.frame(typed("bcdefgh"), draw);
    CHECK(value.size() <= 6);
    b.frame(key(Input::Enter), draw);
    CHECK(entered);
    b.frame(key(Input::SelectAll), draw);
    b.frame(typed("x"), draw);
    CHECK(value == "x");
}

TEST_CASE("modern kit: a text of several lines") {
    Bench b;
    std::string value;
    const auto draw = [&](Kit& k) { k.text_area("note", {100, 100, 400, 300}, value, "Note", 200); };
    b.frame(mouse(150, 120, true, true), draw);
    b.frame(mouse(150, 120, false, false, true), draw);
    CHECK(b.kit.typing());
    b.frame(typed("ab"), draw);
    b.frame(key(Input::Enter), draw);
    b.frame(typed("cd"), draw);
    CHECK(value == "ab\ncd");
    b.frame(key(Input::Up), draw);
    b.frame(key(Input::Home), draw);
    b.frame(typed("x"), draw);
    CHECK(value == "xab\ncd");
    b.frame(key(Input::Down), draw);
    b.frame(key(Input::End), draw);
    b.frame(typed("y"), draw);
    CHECK(value == "xab\ncdy");
    b.frame(key(Input::Escape), draw); // lets go of the keyboard first
    b.frame(typed("z"), draw);
    CHECK(value == "xab\ncdy");
}

TEST_CASE("modern kit: a list scrolls no further than its content") {
    Bench b;
    float at = 0;
    const auto draw = [&](Kit& k) {
        at = k.begin_scroll("list", {0, 0, 400, 300});
        k.end_scroll(1000);
    };
    const auto wheel = [](float by) {
        Input in = mouse(100, 100);
        in.wheel = by;
        return in;
    };
    b.frame(wheel(0), draw);
    CHECK(at == 0);
    for (int i = 0; i < 100; ++i) {
        b.frame(wheel(-3), draw);
    }
    CHECK(at == doctest::Approx(-700));
    for (int i = 0; i < 100; ++i) {
        b.frame(wheel(3), draw);
    }
    CHECK(at == 0);
}

TEST_CASE("modern kit: Tab and Enter work a page without the mouse") {
    Bench b;
    int first = 0, second = 0;
    const auto draw = [&](Kit& k) {
        first += k.button("First", {100, 100, 200, 140});
        second += k.button("Second", {300, 100, 400, 140});
    };
    b.frame({}, draw);
    b.frame(key(Input::Next), draw);
    b.frame(key(Input::Next), draw);
    b.frame(key(Input::Enter), draw);
    b.frame({}, draw);
    CHECK(first == 0);
    CHECK(second == 1);
}

TEST_CASE("modern kit: Escape answers one asker") {
    Bench b;
    b.frame(key(Input::Escape), [](Kit& k) {
        CHECK(k.escape());
        CHECK_FALSE(k.escape());
    });
}

TEST_CASE("modern kit: the arrows go to the neighbour on their side") {
    Bench b;
    std::string hit;
    float volume = 0.5f;
    const auto draw = [&](Kit& k) {
        const auto cell = [&](const char* name, UiRect r) {
            if (k.hit(name, r).focused) hit = name;
        };
        cell("tab", {0, 100, 100, 140});
        const float y = 100 + k.begin_scroll("list", {200, 100, 800, 200});
        cell("a1", {500, y, 600, y + 40});
        cell("a2", {620, y, 720, y + 40});
        if (k.slider("volume", {500, y + 54, 720, y + 94}, volume, 0, 1, 0.1f)) hit = "volume";
        cell("c1", {500, y + 108, 600, y + 148}); // scrolled out of sight at first
        cell("c2", {620, y + 108, 720, y + 148});
        k.end_scroll(y + 148);
        cell("done", {200, 300, 300, 340});
    };
    const auto press = [&](Input::Key k) {
        hit.clear();
        b.frame(key(k), draw);
        return hit;
    };
    b.frame({}, draw);
    CHECK(press(Input::Down) == "tab");
    CHECK(press(Input::Right) == "a1");
    CHECK(press(Input::Right) == "a2");
    CHECK(press(Input::Down) == ""); // the slider, which left and right change
    CHECK(press(Input::Left) == "volume");
    CHECK(volume == doctest::Approx(0.4f));
    CHECK(press(Input::Down) != "done"); // the list goes on below what is shown
    CHECK(press(Input::Down) == "done");
}
