// The options menu with the mods' settings (oe/ui/options_menu.hpp), over a stand-in for the
// original dialog: the same pieces at the same places, without pictures.
#include "oe/ui/options_menu.hpp"

#include <doctest/doctest.h>

#include <memory>
#include <string>
#include <vector>

namespace {

using namespace oe;
using ui::OptionsMenu;

class NoResources final : public ui::UiResources {
  public:
    const ui::UiImage* image(const std::string&) override { return nullptr; }
    const render::UiFont* font(const std::string&) override { return nullptr; }
    const model::StringTable& strings() override { return strings_; }

  private:
    model::StringTable strings_;
};

model::UiElement element(model::UiKind kind, const char* id, int x, int y, int w, int h) {
    model::UiElement e;
    e.kind = kind;
    e.id = id;
    e.x = x;
    e.y = y;
    e.width = w;
    e.height = h;
    return e;
}

model::UiDialog original() {
    using K = model::UiKind;
    model::UiDialog d;
    d.root = element(K::Dialog, "optionsmenu", 0, 0, 1024, 768);
    model::UiElement box = element(K::Box, "boxGameOptions", 0, 0, 1024, 768);
    box.children = {element(K::Text, "textTooltipsTitle", 240, 296, 170, 16),
                    element(K::Text, "textTooltips", 568, 296, 100, 16),
                    element(K::Button, "btnTooltipsLeft", 493, 295, 65, 20),
                    element(K::Button, "btnTooltipsRight", 680, 295, 65, 20),
                    element(K::Bitmap, "bmpPdaBackground", 0, 0, 1024, 768)};
    d.root.children = {element(K::ToggleButton, "btnSelectGameOptions", 385, 189, 100, 45),
                       element(K::Button, "btnCancel", 649, 502, 145, 35),
                       element(K::Button, "btnOk", 234, 502, 145, 35), box};
    return d;
}

std::vector<model::ConfigSetting> settings() {
    std::vector<model::ConfigSetting> out;
    const auto add = [&out](const std::string& key, model::ConfigType type, const char* mod) -> model::ConfigSetting& {
        model::ConfigSetting s;
        s.key = key;
        s.label = key;
        s.type = type;
        s.mod = mod;
        s.title = std::string("Mod ") + mod;
        out.push_back(s);
        return out.back();
    };
    add("on", model::ConfigType::Bool, "a");
    auto& count = add("count", model::ConfigType::Int, "a");
    count.min_int = 0;
    count.max_int = 3;
    count.step_int = 2;
    auto& speed = add("speed", model::ConfigType::Float, "a");
    speed.max_float = 1;
    speed.step_float = 0.4f;
    speed.value.number = 0.8f;
    auto& level = add("level", model::ConfigType::Choice, "a");
    level.choices = {"x", "y", "z"};
    add("name", model::ConfigType::String, "a").value.text = "Station";
    add("six", model::ConfigType::Bool, "a");
    add("seven", model::ConfigType::Bool, "a"); // the second page
    add("other", model::ConfigType::Bool, "b");
    return out;
}

// A click in the middle of a row's arrow; row 0 chooses the mod.
OptionsMenu::Result click(OptionsMenu& menu, float x, float y) {
    ui::HudInput in;
    in.mouse_x = x;
    in.mouse_y = y;
    in.left_down = in.left_pressed = true;
    menu.update(in, 1024, 768);
    in.left_down = in.left_pressed = false;
    in.left_released = true;
    return menu.update(in, 1024, 768);
}
constexpr float kLeft = 525, kRight = 712;
float row_y(int row) {
    static const float y[] = {276, 305, 334, 363, 393, 422, 451};
    return y[row];
}

} // namespace

TEST_CASE("options menu: the mods' settings are stepped with the arrows") {
    NoResources resources;
    OptionsMenu menu(original(), resources);
    REQUIRE(menu.valid());
    menu.set_settings(settings(), false);
    CHECK(menu.pages() == 3); // two of mod a, one of mod b

    click(menu, kRight, row_y(1));
    CHECK(menu.settings()[0].value.integer == 1);
    click(menu, kLeft, row_y(1));
    CHECK(menu.settings()[0].value.integer == 0);
    click(menu, kRight, row_y(2));
    click(menu, kRight, row_y(2)); // 2, then clamped to 3
    CHECK(menu.settings()[1].value.integer == 3);
    click(menu, kRight, row_y(3));
    CHECK(menu.settings()[2].value.number == doctest::Approx(1.0f));
    click(menu, kLeft, row_y(4)); // a choice goes around
    CHECK(menu.settings()[3].value.integer == 2);
    click(menu, kRight, row_y(5)); // a string is shown only
    CHECK(menu.settings()[4].value.text == "Station");

    click(menu, kRight, row_y(0));
    CHECK(menu.page() == 1);
    click(menu, kRight, row_y(1));
    CHECK(menu.settings()[6].value.integer == 1);
    click(menu, kLeft, row_y(0));
    click(menu, kLeft, row_y(0));
    CHECK(menu.page() == 2);

    CHECK(click(menu, 300, 519) == OptionsMenu::Result::Ok);
    CHECK(click(menu, 720, 519) == OptionsMenu::Result::Cancel);
}

TEST_CASE("options menu: locked, it only shows") {
    NoResources resources;
    OptionsMenu menu(original(), resources);
    menu.set_settings(settings(), true);
    click(menu, kRight, row_y(1));
    CHECK(menu.settings()[0].value.integer == 0);
    CHECK(click(menu, 720, 519) == OptionsMenu::Result::None); // no Cancel
    click(menu, kRight, row_y(0)); // the other mods can still be looked at
    CHECK(menu.page() == 1);
    CHECK(click(menu, 300, 519) == OptionsMenu::Result::Ok);
}

TEST_CASE("options menu: without the original's pieces there is no menu") {
    NoResources resources;
    model::UiDialog d = original();
    d.root.children.pop_back();
    OptionsMenu menu(std::move(d), resources);
    CHECK_FALSE(menu.valid());
    menu.set_settings(settings(), false);
    CHECK(click(menu, 300, 519) == OptionsMenu::Result::None);
}
