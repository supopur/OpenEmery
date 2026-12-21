// The freeplay calls on the first tab of the HUD's messages panel (oe/ui/hud.hpp), on a cut-down
// basewindow.xml with the original's boxes, columns and offsets.
#include "oe/codec/legacy/ui.hpp"
#include "oe/ui/hud.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace {

using namespace oe;
using Part = ui::Hud::Part;

constexpr std::uint32_t kFontTexture = 50, kCasualtyTexture = 7, kFireTexture = 8, kKnobTexture = 6;
constexpr float kAtlasHeight = 3000;

// Pictures made up for the tests, all opaque, and one font whose glyph for code point c sits at
// atlas row c * 20 (10 high), so a drawn glyph is known by its texture coordinates.
class TestResources final : public ui::UiResources {
  public:
    TestResources() {
        add("bg", 610, 512, 1);
        add("tab", 8, 8, 2);
        add("track", 16, 512, 5);
        add("knob", 8, 32, kKnobTexture);
        add("base:UI/Game/radar/injuries_on.dds", 32, 32, kCasualtyTexture);
        add("base:UI/Game/radar/fire_on.dds", 32, 32, kFireTexture);
        model::BitmapFont f;
        for (char32_t c = 32; c < 127; ++c) {
            model::Glyph g;
            g.codepoint = c;
            g.y = static_cast<std::uint32_t>(c) * 20;
            g.width = 10; // the panel's font is 6 pixels closer (charspaceh -60)
            g.height = 10;
            f.glyphs.push_back(g);
        }
        font_ = render::UiFont(std::move(f), kFontTexture, 16, static_cast<std::uint32_t>(kAtlasHeight));
    }
    const ui::UiImage* image(const std::string& path) override {
        const auto it = images_.find(path);
        return it == images_.end() ? nullptr : &it->second;
    }
    const render::UiFont* font(const std::string&) override { return &font_; }
    const model::StringTable& strings() override { return strings_; }

  private:
    void add(const char* name, int w, int h, std::uint32_t texture) {
        std::vector<std::uint8_t> rgba(static_cast<std::size_t>(w * h * 4), 255);
        ui::UiImage img;
        img.set_alpha_from_rgba(rgba.data(), w, h);
        img.texture = texture;
        images_.emplace(name, std::move(img));
    }
    std::map<std::string, ui::UiImage, std::less<>> images_;
    render::UiFont font_;
    model::StringTable strings_;
};

// The original's basewindow.xml without its other boxes (610 x 512, five tabs, the objectives'
// lines 20 pixels apart, the tips' scroll bar).
const char* kBaseWindow = R"(<?xml version="1.0"?>
<dialog version="1" id="basewindow" x="164" width="610" height="512">
  <define id="defFont" font="testfont" charspaceh="-60"/>
  <define id="dlgObj" x="20" width="330" height="500" singleLine="false" call="defFont" texthalign="left" textvalign="top" canbepicked="false"/>
  <define id="dlgscore" x="355" width="65" height="500" singleLine="false" call="defFont" texthalign="left" textvalign="top" canbepicked="false"/>
  <define id="dlgStatus" x="420" width="130" height="500" singleLine="false" call="defFont" texthalign="left" textvalign="top" canbepicked="false"/>
  <button id="btnOpen" x="255" y="499" width="95" height="13"><normal image="tab"/></button>
  <button id="btnClose" x="255" y="499" width="95" height="13"><normal image="tab"/></button>
  <togglebutton id="btn1" x="22" y="5" width="106" height="39"><normal image="tab"/></togglebutton>
  <togglebutton id="btn2" x="125" y="5" width="106" height="39"><normal image="tab"/></togglebutton>
  <togglebutton id="btn3" x="228" y="5" width="106" height="39"><normal image="tab"/></togglebutton>
  <togglebutton id="btn4" x="331" y="5" width="106" height="39"><normal image="tab"/></togglebutton>
  <togglebutton id="btn5" x="434" y="5" width="106" height="39"><normal image="tab"/></togglebutton>
  <box id="boxTipps" x="33" y="48" width="542" height="386">
    <em3scrolltext id="scrollTipps" x="0" y="0" width="542" height="386">
      <textwindow id="textwindow" x="0" y="13" width="527" height="363"/>
      <slider id="sliderInfo" x="529" y="24" width="8" height="352" orientation="vertical">
        <normal image="knob" imageheight="22"/>
      </slider>
    </em3scrolltext>
    <staticbitmap id="bmpScrollbar" x="528" y="12" image="track"/>
  </box>
  <box id="boxObjectives" x="33" y="48" width="542" height="386">
    <statictext id="ob_text0" y="0" call="dlgObj"/>
    <statictext id="ob_text1" y="20" call="dlgObj"/>
    <statictext id="ob_score0" y="0" call="dlgscore"/>
    <statictext id="ob_status0" y="0" call="dlgStatus"/>
  </box>
  <staticbitmap id="background" image="bg" x="0" y="0" width="610" height="512"/>
</dialog>)";

ui::Hud make_hud(TestResources& res) {
    const std::string xml = kBaseWindow;
    Bytes bytes(xml.begin(), xml.end());
    auto d = codec::legacy::read_ui_dialog(bytes, {});
    REQUIRE(d.ok());
    ui::HudDialogs dialogs;
    dialogs.basewindow = std::move(*d);
    return ui::Hud(std::move(dialogs), res, nullptr);
}

ui::HudData calls(int n) {
    ui::HudData data;
    for (int i = 1; i <= n; ++i) {
        data.callouts.push_back({static_cast<std::uint32_t>(i), "Call", 75, 0, 0, ui::CalloutColour::Orange});
    }
    return data;
}

// At 1024 x 768 the HUD is drawn at its own size: one layout pixel is one screen pixel.
ui::HudEvents frame(ui::Hud& hud, const ui::HudData& data, const ui::HudInput& in = {}) {
    return hud.update(in, data, 1024, 768);
}

ui::HudInput at(const render::UiRect& r) {
    ui::HudInput in;
    in.mouse_x = (r.x0 + r.x1) / 2;
    in.mouse_y = (r.y0 + r.y1) / 2;
    return in;
}

// Quads drawn with a texture.
int quads(const render::UiDrawList& list, std::uint32_t texture) {
    int n = 0;
    for (const render::UiBatch& b : list.batches) {
        n += b.texture == texture ? static_cast<int>(b.index_count / 6) : 0;
    }
    return n;
}

int vertices_coloured(const render::UiDrawList& list, std::uint32_t color) {
    int n = 0;
    for (const render::UiVertex& v : list.vertices) {
        n += v.color == color ? 1 : 0;
    }
    return n;
}

// Whether the glyph of `c` was drawn (its top texture row is not any other glyph's).
bool glyph_drawn(const render::UiDrawList& list, char32_t c) {
    const float v = static_cast<float>(static_cast<std::uint32_t>(c) * 20) / kAtlasHeight;
    for (const render::UiVertex& x : list.vertices) {
        if (std::abs(x.v - v) < 1e-6f) {
            return true;
        }
    }
    return false;
}

} // namespace

TEST_CASE("hud callouts: the messages panel's first tab holds the calls") {
    TestResources res;
    ui::Hud hud = make_hud(res);
    const ui::HudData data = calls(3);
    frame(hud, data);
    CHECK(hud.message_tab() == 0);
    CHECK(hud.collapsed(Part::Basewindow)); // the panel starts closed
    CHECK(hud.callout_rect(1).empty());

    hud.open_message_tab(0);
    frame(hud, data);
    CHECK_FALSE(hud.collapsed(Part::Basewindow));
    // On the objectives' lines: the box at (33, 48) of the panel, centred at the top (no minimap
    // here: (1024 - 610) / 2), one row every 20 pixels.
    const render::UiRect first = hud.callout_rect(1);
    CHECK(first.x0 == doctest::Approx(207 + 33));
    CHECK(first.y0 == doctest::Approx(48));
    CHECK(first.height() == doctest::Approx(20));
    CHECK(hud.callout_rect(2).y0 == doctest::Approx(first.y1));
    CHECK(hud.callout_rect(3).y0 == doctest::Approx(first.y1 + 20));
    CHECK(hud.callout_rect(4).empty());

    // The other tabs do not show them.
    hud.open_message_tab(1);
    frame(hud, data);
    CHECK(hud.message_tab() == 1);
    CHECK_FALSE(hud.collapsed(Part::Basewindow));
    CHECK(hud.callout_rect(1).empty());
    render::UiDrawList drawn;
    hud.draw(drawn, 0);
    CHECK_FALSE(glyph_drawn(drawn, U'C'));
}

TEST_CASE("hud callouts: Tab opens the panel on the calls and closes it there") {
    TestResources res;
    ui::Hud hud = make_hud(res);
    const ui::HudData data = calls(2);
    frame(hud, data);
    hud.toggle_callouts();
    frame(hud, data);
    CHECK_FALSE(hud.collapsed(Part::Basewindow));
    CHECK(hud.message_tab() == 0);
    CHECK_FALSE(hud.callout_rect(2).empty());

    hud.toggle_callouts();
    frame(hud, data);
    CHECK(hud.collapsed(Part::Basewindow));
    CHECK(hud.callout_rect(2).empty());

    // Open on another tab, Tab turns to the calls instead of closing.
    hud.open_message_tab(3);
    hud.toggle_callouts();
    frame(hud, data);
    CHECK_FALSE(hud.collapsed(Part::Basewindow));
    CHECK(hud.message_tab() == 0);
    hud.toggle_callouts();
    CHECK(hud.collapsed(Part::Basewindow));
}

TEST_CASE("hud callouts: names in the urgency colour, counts only above zero") {
    TestResources res;
    ui::Hud hud = make_hud(res);
    ui::HudData data;
    data.callouts.push_back({1, "Grey", 75, 0, 0, ui::CalloutColour::Grey});
    data.callouts.push_back({2, "Orange", 75, 0, 2, ui::CalloutColour::Orange});
    data.callouts.push_back({3, "Red", 75, 3, 0, ui::CalloutColour::Red});
    hud.open_message_tab(0);
    frame(hud, data);
    render::UiDrawList drawn;
    hud.draw(drawn, 0);

    // Each name's glyphs carry its colour: four letters at least, four corners each.
    for (const ui::CalloutColour c : {ui::CalloutColour::Grey, ui::CalloutColour::Orange, ui::CalloutColour::Red}) {
        CHECK(vertices_coloured(drawn, ui::callout_colour(c)) >= 3 * 4);
    }
    CHECK(ui::callout_colour(ui::CalloutColour::Grey) != ui::callout_colour(ui::CalloutColour::Orange));
    CHECK(ui::callout_colour(ui::CalloutColour::Orange) != ui::callout_colour(ui::CalloutColour::Red));
    // The time since the report (1:15) and the counts above zero.
    CHECK(glyph_drawn(drawn, U'1'));
    CHECK(glyph_drawn(drawn, U'2'));
    CHECK(glyph_drawn(drawn, U'3'));
    CHECK(quads(drawn, kFireTexture) == 1);     // the orange call's fires
    CHECK(quads(drawn, kCasualtyTexture) == 1); // the red call's casualties
    // No "0" anywhere: the zero counts are left out, with their icons.
    CHECK_FALSE(glyph_drawn(drawn, U'0'));
}

TEST_CASE("hud callouts: a click on a row answers with its call") {
    TestResources res;
    ui::Hud hud = make_hud(res);
    const ui::HudData data = calls(3);
    hud.open_message_tab(0);
    frame(hud, data);

    ui::HudInput in = at(hud.callout_rect(2));
    frame(hud, data, in);
    CHECK(hud.captures_mouse());
    CHECK(hud.tooltip() == "Show on map");
    in.left_down = in.left_pressed = true;
    CHECK_FALSE(frame(hud, data, in).show_callout);
    in.left_down = in.left_pressed = false;
    in.left_released = true;
    CHECK(frame(hud, data, in).show_callout == std::optional<std::uint32_t>(2));

    // Pressed on one call and let go over another: nothing.
    in = at(hud.callout_rect(1));
    in.left_down = in.left_pressed = true;
    frame(hud, data, in);
    in = at(hud.callout_rect(3));
    in.left_down = true;
    frame(hud, data, in);
    in.left_down = false;
    in.left_released = true;
    CHECK_FALSE(frame(hud, data, in).show_callout);

    // A tap: down and up within one frame.
    in = at(hud.callout_rect(3));
    in.left_pressed = in.left_released = true;
    CHECK(frame(hud, data, in).show_callout == std::optional<std::uint32_t>(3));

    // Below the rows the world keeps the pointer.
    in = {};
    in.mouse_x = 500;
    in.mouse_y = 700;
    frame(hud, data, in);
    CHECK_FALSE(hud.captures_mouse());
}

TEST_CASE("hud callouts: more calls than lines scroll with the wheel and show the scroll bar") {
    TestResources res;
    ui::Hud hud = make_hud(res);
    const ui::HudData data = calls(30); // 19 lines fit in the box (386 / 20)
    hud.open_message_tab(0);
    frame(hud, data);
    CHECK_FALSE(hud.callout_rect(19).empty());
    CHECK(hud.callout_rect(20).empty());
    // The rows stop where the scroll bar starts.
    CHECK(hud.callout_rect(1).x1 == doctest::Approx(207 + 33 + 528));
    render::UiDrawList drawn;
    hud.draw(drawn, 0);
    CHECK(quads(drawn, kKnobTexture) == 1);

    ui::HudInput in = at(hud.callout_rect(5));
    in.wheel = -1; // towards the player: further down the list
    for (int i = 0; i < 20; ++i) {
        frame(hud, data, in);
    }
    CHECK(hud.callout_rect(1).empty());
    CHECK_FALSE(hud.callout_rect(30).empty());
    in.wheel = 1;
    frame(hud, data, in);
    CHECK(hud.callout_rect(30).empty());

    // With few calls there is no scroll bar, and the rows take the box's width.
    const ui::HudData few = calls(2);
    frame(hud, few);
    CHECK_FALSE(hud.callout_rect(1).empty());
    CHECK(hud.callout_rect(1).x1 == doctest::Approx(207 + 33 + 542));
    drawn.clear();
    hud.draw(drawn, 0);
    CHECK(quads(drawn, kKnobTexture) == 0);
}

TEST_CASE("hud callouts: the first task opens the panel on the Tasks tab, before the calls") {
    TestResources res;
    ui::Hud hud = make_hud(res);
    ui::HudData data = calls(2);
    frame(hud, data);
    CHECK(hud.collapsed(Part::Basewindow));

    // Endless Game starts with the panel open and the first event in it (`090708`).
    data.tasks.push_back({7 * 3600 + 31 * 60, "Vehicle on fire!", 0, ui::TaskStatus::Open});
    frame(hud, data);
    CHECK_FALSE(hud.collapsed(Part::Basewindow));
    CHECK(hud.message_tab() == 0);
    const render::UiRect task = hud.task_rect(0);
    CHECK(task.x0 == doctest::Approx(207 + 33));
    CHECK(task.y0 == doctest::Approx(48));
    CHECK(hud.task_rect(1).empty());
    CHECK(hud.callout_rect(1).y0 == doctest::Approx(task.y1)); // the calls follow
    render::UiDrawList drawn;
    hud.draw(drawn, 0);
    CHECK(glyph_drawn(drawn, U'7')); // "07:31 Vehicle on fire!"
    CHECK(glyph_drawn(drawn, U'V'));
    CHECK(glyph_drawn(drawn, U'S')); // STILL OPEN
    // The whole row in the open colour: the label and the state, four corners a glyph.
    CHECK(vertices_coloured(drawn, ui::task_colour(ui::TaskStatus::Open)) >= 20 * 4);

    // A click on a task's row looks at the task, as on a call's (the maintainer, 2026-12-18).
    ui::HudInput in = at(task);
    CHECK_FALSE(frame(hud, data, in).show_task);
    CHECK(hud.captures_mouse());
    CHECK(hud.tooltip() == "Show on map");
    in.left_down = in.left_pressed = true;
    CHECK_FALSE(frame(hud, data, in).show_task);
    in.left_down = in.left_pressed = false;
    in.left_released = true;
    const ui::HudEvents clicked = frame(hud, data, in);
    CHECK(clicked.show_task == std::optional<int>(0));
    CHECK_FALSE(clicked.show_callout);
    // Pressed on the task and let go over a call: nothing.
    in = at(task);
    in.left_down = in.left_pressed = true;
    frame(hud, data, in);
    in = at(hud.callout_rect(1));
    in.left_released = true;
    const ui::HudEvents moved = frame(hud, data, in);
    CHECK_FALSE(moved.show_task);
    CHECK_FALSE(moved.show_callout);
    frame(hud, data); // the pointer away

    // Closed again, a later task leaves it closed.
    hud.toggle_callouts();
    data.tasks.push_back({8 * 3600, "Rioter!", 0, ui::TaskStatus::Open});
    frame(hud, data);
    CHECK(hud.collapsed(Part::Basewindow));

    // Done: its points and COMPLETE, in green (`090734`).
    hud.open_message_tab(0);
    data.tasks[0].status = ui::TaskStatus::Complete;
    data.tasks[0].points = 1500;
    frame(hud, data);
    drawn.clear();
    hud.draw(drawn, 0);
    CHECK(vertices_coloured(drawn, ui::task_colour(ui::TaskStatus::Complete)) >= 28 * 4);
    CHECK(ui::task_colour(ui::TaskStatus::Open) != ui::task_colour(ui::TaskStatus::Complete));
    CHECK(ui::task_colour(ui::TaskStatus::Complete) != ui::task_colour(ui::TaskStatus::Failed));
    CHECK(hud.callout_rect(1).y0 == doctest::Approx(hud.task_rect(1).y1));
}

TEST_CASE("hud: a tutorial objective waits for the player to open the panel") {
    TestResources res;
    ui::Hud hud = make_hud(res);
    ui::HudData data;
    data.tasks.push_back({-1, "Open mission window", 0, ui::TaskStatus::Open});
    frame(hud, data);
    CHECK(hud.collapsed(Part::Basewindow));
    hud.open_message_tab(0);
    frame(hud, data);
    CHECK_FALSE(hud.task_rect(0).empty());
}
