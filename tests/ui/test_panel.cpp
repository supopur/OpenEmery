#include "oe/codec/legacy/ui.hpp"
#include "oe/ui/panel.hpp"

#include <doctest/doctest.h>

#include <map>
#include <memory>
#include <string>

namespace {

using namespace oe;

// Pictures made up for the tests: "solid" 8x8 opaque, "half" 16x8 whose right half
// is transparent, "big" 64x64.
class TestResources final : public ui::UiResources {
  public:
    TestResources() {
        add("solid", 8, 8, 8, 1);
        add("half", 16, 8, 8, 2);
        add("big", 64, 64, 64, 3);
    }
    const ui::UiImage* image(const std::string& path) override {
        const auto it = images_.find(path);
        return it == images_.end() ? nullptr : &it->second;
    }
    const render::UiFont* font(const std::string&) override { return nullptr; }
    const model::StringTable& strings() override { return strings_; }

  private:
    void add(const char* name, int w, int h, int opaque_columns, std::uint32_t texture) {
        std::vector<std::uint8_t> rgba(static_cast<std::size_t>(w * h * 4), 255);
        for (int y = 0; y < h; ++y) {
            for (int x = opaque_columns; x < w; ++x) {
                rgba[static_cast<std::size_t>((y * w + x) * 4 + 3)] = 0;
            }
        }
        ui::UiImage img;
        img.set_alpha_from_rgba(rgba.data(), w, h);
        img.texture = texture;
        images_.emplace(name, std::move(img));
    }
    std::map<std::string, ui::UiImage, std::less<>> images_;
    model::StringTable strings_;
};

model::UiDialog read(const std::string& xml) {
    oe::Bytes bytes(xml.begin(), xml.end());
    auto d = codec::legacy::read_ui_dialog(bytes, {});
    REQUIRE(d.ok());
    return std::move(*d);
}

const char* kDialog = R"(<?xml version="1.0"?>
<dialog id="test" x="300" y="200" width="200" height="100">
  <button id="btn" x="10" y="10" width="20" height="20">
    <normal image="solid"/>
    <pressed image="big"/>
  </button>
  <togglebutton id="tgl" x="40" y="10" width="8" height="8">
    <normal image="solid"/>
    <true image="half"/>
  </togglebutton>
  <box id="box" x="100" y="50" width="50" height="40">
    <staticbitmap id="pic" x="0" y="0" image="half"/>
  </box>
  <staticbitmap id="bg" image="big" width="200" height="100"/>
</dialog>)";

} // namespace

TEST_CASE("ui panel: layout, drawing order and sizes from pictures") {
    TestResources res;
    ui::Panel p(read(kDialog), res);
    REQUIRE(!p.empty());
    // The root starts at the panel's origin, whatever the dialog's own position.
    CHECK(p.rect(0) == render::UiRect{0, 0, 200, 100});
    const int pic = p.find("box/pic");
    REQUIRE(pic >= 0);
    CHECK(p.find("pic") == pic);
    CHECK(p.rect(pic) == render::UiRect{100, 50, 116, 58}); // the picture's size
    CHECK(p.opaque_rect(pic) == render::UiRect{100, 50, 108, 58});
    CHECK(p.find("nothing") < 0);

    render::UiDrawList list;
    p.draw(list, {0, 0, 1}, {0, 0, 1000, 1000}, 0);
    // Back to front: the background (listed last) first, the button (listed first) last.
    REQUIRE(list.batches.size() >= 3);
    CHECK(list.batches.front().texture == 3);
    CHECK(list.batches.back().texture == 1);
    // The 64 x 64 background repeats over 200 x 100.
    CHECK(list.batches.front().repeat);
    CHECK(list.vertices[0].u == doctest::Approx(0));
    CHECK(list.vertices[2].u == doctest::Approx(200.0f / 64.0f));
}

TEST_CASE("ui panel: a moved panel still cuts its children at its edges") {
    TestResources res;
    ui::Panel moved;
    moved = ui::Panel(read(kDialog), res);
    render::UiDrawList list;
    moved.draw(list, {0, 0, 1}, {0, 0, 1000, 1000}, 0);
    for (const auto& v : list.vertices) {
        CHECK(v.x <= 200);
        CHECK(v.y <= 100);
    }
}

TEST_CASE("ui panel: picking goes front to back and skips transparent texels") {
    TestResources res;
    ui::Panel p(read(kDialog), res);
    const ui::UiPlacement at{1000, 500, 2}; // placed at (1000, 500), twice the size
    CHECK(p.id(p.pick(1000 + 15 * 2, 500 + 15 * 2, at).node) == "btn");
    // The box's picture: opaque on its left half only; the background is under it.
    CHECK(p.id(p.pick(1000 + 102 * 2, 500 + 52 * 2, at).node) == "pic");
    CHECK(p.id(p.pick(1000 + 112 * 2, 500 + 52 * 2, at).node) == "bg");
    // Outside the panel nothing.
    CHECK_FALSE(p.pick(10, 10, at));
    // Hidden elements are neither drawn nor picked.
    p.set_visible(p.find("btn"), false);
    CHECK(p.id(p.pick(1000 + 15 * 2, 500 + 15 * 2, at).node) == "bg");
}

TEST_CASE("ui panel: debug outlines follow clipped button hits without changing picking") {
    TestResources res;
    ui::Panel p(read(R"(<dialog width="160" height="90">
        <box x="10" y="5" width="30" height="40" canbepicked="false" useclipping="true">
            <togglebutton id="siren" x="10" y="10" width="25" height="20"/>
        </box>
        <button id="hidden" x="60" width="20" height="20"/>
        <button id="pass" x="90" width="20" height="20" canbepicked="false"/>
        <button id="disabled" x="120" width="20" height="20"/>
    </dialog>)"), res);
    p.node(p.find("hidden")).visible = false;
    p.node(p.find("disabled")).enabled = false;
    const ui::UiPlacement at{100, 40, 2};
    const render::UiRect screen{0, 0, 500, 300};
    render::UiDrawList list;
    p.draw(list, at, screen, 0);
    CHECK(list.empty());
    list.debug_buttons = true;
    p.draw(list, at, screen, 0);
    REQUIRE(list.vertices.size() == 16);
    for (const auto& v : list.vertices) {
        CHECK(v.x >= 140);
        CHECK(v.x <= 180);
        CHECK(v.y >= 70);
        CHECK(v.y <= 110);
    }
    CHECK(p.pick(141, 71, at).node == p.find("siren"));
    CHECK_FALSE(p.pick(181, 71, at));
}

TEST_CASE("ui panel: states pick their look") {
    TestResources res;
    ui::Panel p(read(kDialog), res);
    const int tgl = p.find("tgl");
    p.node(tgl).checked = true;
    p.set_visible(p.find("btn"), false);
    p.set_visible(p.find("bg"), false);
    p.set_visible(p.find("box"), false);
    render::UiDrawList list;
    p.draw(list, {0, 0, 1}, {0, 0, 1000, 1000}, 0);
    REQUIRE(list.batches.size() == 1);
    CHECK(list.batches[0].texture == 2); // the checked look

    // Pressed: held down with the pointer on it.
    p.set_visible(p.find("btn"), true);
    p.node(tgl).visible = false;
    const int btn = p.find("btn");
    p.set_hover({btn});
    p.set_held({btn});
    list.clear();
    p.draw(list, {0, 0, 1}, {0, 0, 1000, 1000}, 0);
    REQUIRE(list.batches.size() == 1);
    CHECK(list.batches[0].texture == 3);
}

TEST_CASE("ui panel: lists repeat their item template") {
    TestResources res;
    ui::Panel p(read(R"(<dialog width="100" height="300">
      <em3vehiclelist id="list" width="100" height="300" contentTopEdge="10" elementHeight="50" numDisplayElements="3">
        <element id="item">
          <button id="btnSelect" x="5" width="60" height="40"/>
        </element>
      </em3vehiclelist>
    </dialog>)"),
                res);
    const int list = p.find("list");
    REQUIRE(list >= 0);
    for (int i = 0; i < 5; ++i) {
        ui::UiListItem item;
        item.button_id = "btnSelect";
        item.button_images = {"solid", "half", "big", "solid"};
        p.node(list).items.push_back(item);
    }
    render::UiDrawList dl;
    p.draw(dl, {0, 0, 1}, {0, 0, 1000, 1000}, 0);
    CHECK(dl.vertices.size() == 3 * 4); // three rows shown
    const auto hit = p.pick(20, 10 + 50 + 20, {0, 0, 1});
    CHECK(hit.node == list);
    CHECK(hit.item == 1);
    p.node(list).first_item = 2;
    CHECK(p.pick(20, 10 + 50 + 20, {0, 0, 1}).item == 3);
    CHECK_FALSE(p.pick(20, 10 + 3 * 50 + 20, {0, 0, 1})); // below the shown rows
}

TEST_CASE("ui panel: image rotation keeps the centre and layout fixed") {
    TestResources res;
    ui::Panel p(read(R"(<dialog id="test" width="100" height="100">
        <staticbitmap id="pic" x="10" y="20" image="half"/>
    </dialog>)"), res);
    const int pic = p.find("pic");
    REQUIRE(pic >= 0);
    p.node(pic).image_rotation = 1.570796327f;
    render::UiDrawList list;
    p.draw(list, {0, 0, 1}, {0, 0, 100, 100}, 0);
    REQUIRE(list.vertices.size() == 4);
    CHECK(list.vertices[0].x == doctest::Approx(22));
    CHECK(list.vertices[0].y == doctest::Approx(16));
    CHECK(p.rect(pic) == render::UiRect{10, 20, 26, 28});
}

TEST_CASE("ui: line segments clip to the viewport") {
    render::UiDrawList list;
    list.line(-10, -10, 30, 30, 2, 0xffffffffu, {0, 0, 20, 20});
    list.line(-10, 0, -10, 20, 2, 0xffffffffu, {0, 0, 20, 20});
    REQUIRE(list.vertices.size() == 4);
    for (const auto& v : list.vertices) {
        CHECK(v.x >= 0);
        CHECK(v.y >= 0);
        CHECK(v.x <= 20);
        CHECK(v.y <= 20);
    }
}

TEST_CASE("ui draw list: a menu laid over the HUD keeps both lists' rectangles") {
    const render::UiRect screen{0, 0, 100, 100};
    render::UiDrawList hud, menu;
    hud.quad({0, 0, 10, 10}, {}, 1, 0xffffffffu, screen);
    menu.quad({20, 20, 30, 30}, {}, 2, 0xffffffffu, screen);
    menu.quad({40, 40, 50, 50}, {}, 3, 0xffffffffu, screen);
    const auto before = hud.vertices.size();
    hud.append(menu);
    REQUIRE(hud.batches.size() == 3);
    CHECK(hud.indices.size() == 18);
    CHECK(hud.batches[2].texture == 3);
    CHECK(hud.batches[1].first_index == 6);
    CHECK(hud.batches[2].first_index == 12);
    CHECK(hud.vertices[hud.indices[6]].x >= 20);
    CHECK(hud.vertices[hud.indices[12]].x >= 40);
    CHECK(hud.vertices.size() == before + menu.vertices.size());
}
