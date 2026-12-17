// The list of freeplay calls (oe/ui/callout_list.hpp).
#include "oe/ui/callout_list.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <optional>
#include <string>

namespace {

using namespace oe;

class NoResources final : public ui::UiResources {
  public:
    const ui::UiImage* image(const std::string&) override { return nullptr; }
    const render::UiFont* font(const std::string&) override { return nullptr; }
    const model::StringTable& strings() override { return strings_; }

  private:
    model::StringTable strings_;
};

std::optional<std::uint32_t> click(ui::CalloutList& list, const render::UiRect& at) {
    ui::HudInput in;
    in.mouse_x = (at.x0 + at.x1) / 2;
    in.mouse_y = (at.y0 + at.y1) / 2;
    in.left_down = in.left_pressed = true;
    list.update(in, 0, 2048, 1536, 2);
    CHECK(list.captures_mouse());
    in.left_down = in.left_pressed = false;
    in.left_released = true;
    return list.update(in, 0, 2048, 1536, 2);
}

} // namespace

TEST_CASE("callout list: the tab opens it and a name gives its call") {
    NoResources resources;
    ui::CalloutList list(resources);
    CHECK(list.tab_rect().x1 == 0); // no calls, nothing to show
    std::vector<ui::CalloutRow> rows;
    for (std::uint32_t i = 1; i <= 12; ++i) {
        rows.push_back({i, "Call " + std::to_string(i), 61.0, 1, 2, ui::CalloutColour::Red});
    }
    list.set_rows(rows);
    list.update(ui::HudInput{}, 0, 2048, 1536, 2); // the first frame gives it the screen
    CHECK_FALSE(list.open());
    CHECK(list.name_rect(1).x1 == 0);
    CHECK_FALSE(click(list, list.tab_rect()));
    CHECK(list.open());
    CHECK(click(list, list.name_rect(3)) == std::optional<std::uint32_t>(3));
    CHECK(list.name_rect(12).x1 == 0); // below the shown rows

    // The wheel over the list scrolls it.
    ui::HudInput in;
    const render::UiRect first = list.name_rect(1);
    in.mouse_x = first.x0 + 4;
    in.mouse_y = first.y0 + 4;
    for (int i = 0; i < 10; ++i) {
        list.update(in, -1, 2048, 1536, 2);
    }
    CHECK(list.name_rect(1).x1 == 0);
    CHECK(list.name_rect(12).x1 > 0);

    // Away from it, the pointer is the world's.
    in.mouse_x = 10;
    in.mouse_y = 1000;
    list.update(in, 0, 2048, 1536, 2);
    CHECK_FALSE(list.captures_mouse());
    render::UiDrawList drawn;
    list.draw(drawn);
    CHECK_FALSE(drawn.empty());
    list.toggle();
    CHECK_FALSE(list.open());
}
