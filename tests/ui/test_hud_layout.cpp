// Where the HUD's panels sit on screens of other shapes, the fourth counter (free play's score),
// the game-speed sign, a command's tooltip and the debug overlay (oe/ui/hud.hpp,
// docs/legacy/ui.md), on cut-down navigator and info bar dialogs.
#include "oe/codec/legacy/ui.hpp"
#include "oe/ui/hud.hpp"
#include "oe/ui/hud_minimap.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace {

using namespace oe;
using Part = ui::Hud::Part;

constexpr std::uint32_t kFontTexture = 50, kSpeedTexture = 9;
constexpr float kAtlasHeight = 3000;
const char* const kSpeed1 = "mod:UI/Game/GameSpeedWindow/speed1.dds";

// Opaque pictures made up for the tests, and one font whose glyph for code point c sits at atlas
// row c * 20, so a drawn glyph is known by its texture coordinates.
class TestResources final : public ui::UiResources {
  public:
    TestResources() {
        add("navbg", 629, 255, 1);
        std::vector<std::uint8_t> pixels(16 * 16 * 4);
        for (std::size_t y = 1; y < 11; ++y) {
            for (std::size_t x = 2; x < 12; ++x) {
                pixels[(y * 16 + x) * 4 + 3] = 255;
            }
        }
        images_["padded"].set_alpha_from_rgba(pixels.data(), 16, 16);
        images_["padded"].texture = 42;
        add("infobg", 395, 173, 2);
        add("wide", 20, 10, 43);
        add("tab", 8, 8, 3);
        add("base:UI/Game/radar/e3gui_radar_map_fleeing_nos3tc.tga", 8, 8, 44);
        add("mod:UI/Game/GameSpeedWindow/speed0.dds", 128, 64, kSpeedTexture);
        add(kSpeed1, 128, 64, kSpeedTexture);
        add("mod:UI/Game/GameSpeedWindow/speed2.dds", 128, 64, kSpeedTexture);
        model::BitmapFont f;
        for (char32_t c = 32; c < 127; ++c) {
            model::Glyph g;
            g.codepoint = c;
            g.y = static_cast<std::uint32_t>(c) * 20;
            g.width = 10;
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

// The navigator: its 629-wide picture at the dialog's bottom (y 200), the counters and one command
// button. The fourth counter is red in the file, as the original's.
const char* kNavigator = R"(<?xml version="1.0"?>
<dialog version="1" id="navigator" width="630" height="455">
  <button id="btnOpen" x="300" y="190" width="40" height="10"><normal image="tab"/></button>
  <button id="btnClose" x="300" y="190" width="40" height="10"><normal image="tab"/></button>
  <togglebutton id="button0" x="400" y="300" width="40" height="40"/>
  <em3blinktext id="budget" x="153" y="321" width="85" height="15" font="testfont" blinkcolor="ff0000:ff"/>
  <statictext id="timeofday" x="245" y="321" width="85" height="15" font="testfont"/>
  <statictext id="survivors" x="152" y="344" width="85" height="15" font="testfont"/>
  <button id="btnCountdown" x="245" y="344" width="85" height="15"/>
  <em3blinktext id="countdown" x="245" y="344" width="85" height="15" font="testfont" color="ff0000:ff" blinkcolor="ff0000:ff"/>
  <staticbitmap id="bg" image="navbg" y="200"/>
</dialog>)";

// The info bar: 594 wide, its picture the right 395.
const char* kInfobar = R"(<?xml version="1.0"?>
<dialog version="1" id="infobar" x="430" y="595" width="594" height="173">
  <staticbitmap id="bg" image="infobg" x="199" y="0"/>
</dialog>)";

const char* kGameSpeed = R"(<?xml version="1.0"?>
<dialog version="1" id="GameSpeedWindow" x="160" y="150" width="1024" height="768" canbepicked="false">
  <staticbitmap id="speedicon" width="1024" height="768" canbepicked="false"/>
</dialog>)";

// The minimap and the messages panel, as large as the original's, without contents.
const char* kRadar = R"(<?xml version="1.0"?>
<dialog version="1" id="radar" x="774" width="250" height="205"/>)";
const char* kBaseWindow = R"(<?xml version="1.0"?>
<dialog version="1" id="basewindow" x="164" width="610" height="512"/>)";

model::UiDialog read(const char* xml) {
    const std::string text = xml;
    Bytes bytes(text.begin(), text.end());
    auto d = codec::legacy::read_ui_dialog(bytes, {});
    REQUIRE(d.ok());
    return std::move(*d);
}

ui::Hud make_hud(TestResources& res) {
    ui::HudDialogs dialogs;
    dialogs.navigator = read(kNavigator);
    dialogs.infobar = read(kInfobar);
    dialogs.game_speed = read(kGameSpeed);
    return ui::Hud(std::move(dialogs), res, nullptr);
}

// The four panels of the screen's edges.
ui::Hud make_edges(TestResources& res) {
    ui::HudDialogs dialogs;
    dialogs.navigator = read(kNavigator);
    dialogs.infobar = read(kInfobar);
    dialogs.radar = read(kRadar);
    dialogs.basewindow = read(kBaseWindow);
    return ui::Hud(std::move(dialogs), res, nullptr);
}

// Whether the glyph of `c` was drawn.
bool glyph_drawn(const render::UiDrawList& list, char32_t c) {
    const float v = static_cast<float>(static_cast<std::uint32_t>(c) * 20) / kAtlasHeight;
    for (const render::UiVertex& x : list.vertices) {
        if (std::abs(x.v - v) < 1e-6f) {
            return true;
        }
    }
    return false;
}

int vertices_coloured(const render::UiDrawList& list, std::uint32_t color) {
    int n = 0;
    for (const render::UiVertex& v : list.vertices) {
        n += v.color == color ? 1 : 0;
    }
    return n;
}

constexpr std::uint32_t rgba(std::uint32_t r, std::uint32_t g, std::uint32_t b, std::uint32_t a = 255) {
    return r | (g << 8) | (b << 16) | (a << 24);
}

} // namespace

TEST_CASE("hud layout: one even scale, each bottom panel at its own corner") {
    TestResources res;
    ui::Hud hud = make_hud(res);
    ui::HudData data;

    // 1024 x 768: the two pictures fill the bottom edge, 629 + 395.
    hud.update({}, data, 1024, 768);
    render::UiRect nav = hud.screen_rect(Part::Navigator);
    render::UiRect info = hud.screen_rect(Part::Infobar);
    CHECK(hud.scale() == doctest::Approx(1));
    CHECK(nav.x0 == doctest::Approx(0));
    CHECK(nav.x1 == doctest::Approx(629));
    CHECK(nav.y1 == doctest::Approx(768));
    CHECK(info.x0 == doctest::Approx(629));
    CHECK(info.x1 == doctest::Approx(1024));
    CHECK(info.y1 == doctest::Approx(768));

    // 16:9: scaled by the height, not stretched; the info bar at the right edge, the world
    // between them.
    hud.update({}, data, 1920, 1080);
    const float k = 1080.0f / 768.0f;
    nav = hud.screen_rect(Part::Navigator);
    info = hud.screen_rect(Part::Infobar);
    CHECK(hud.scale() == doctest::Approx(k));
    CHECK(nav.x0 == doctest::Approx(0));
    CHECK(nav.width() == doctest::Approx(629 * k));
    CHECK(nav.height() == doctest::Approx(255 * k));
    CHECK(nav.y1 == doctest::Approx(1080));
    CHECK(info.x1 == doctest::Approx(1920));
    CHECK(info.width() == doctest::Approx(395 * k));
    CHECK(info.y1 == doctest::Approx(1080));
    CHECK(info.x0 > nav.x1);

    // Taller than 4:3: scaled by the width; the two still meet and never overlap.
    hud.update({}, data, 1280, 1024);
    nav = hud.screen_rect(Part::Navigator);
    info = hud.screen_rect(Part::Infobar);
    CHECK(hud.scale() == doctest::Approx(1.25));
    CHECK(info.x0 == doctest::Approx(nav.x1));
    CHECK(info.x1 == doctest::Approx(1280));
    CHECK(info.y1 == doctest::Approx(1024));

    // A panel the HUD does not own (the supervisor window) goes above the info bar, at the right.
    hud.update({}, data, 1920, 1080);
    const ui::UiPlacement at = hud.above_infobar({0, 0, 222, 161});
    CHECK(at.scale == doctest::Approx(k));
    CHECK(at.sx(222) == doctest::Approx(1920));
    CHECK(at.sy(161) == doctest::Approx(hud.screen_rect(Part::Infobar).y0));
}

TEST_CASE("hud layout: the messages panel at the top centre, never under the minimap") {
    TestResources res;
    ui::Hud hud = make_edges(res);
    ui::HudData data;
    hud.set_collapsed(Part::Basewindow, false);

    // 4:3: where the original has it, ending where the minimap begins.
    hud.update({}, data, 1024, 768);
    render::UiRect base = hud.screen_rect(Part::Basewindow);
    render::UiRect radar = hud.screen_rect(Part::Radar);
    CHECK(radar.x1 == doctest::Approx(1024));
    CHECK(base.x0 == doctest::Approx(164));
    CHECK(base.x1 == doctest::Approx(774));
    CHECK(base.y0 == doctest::Approx(0));

    // 16:9 and 21:9: centred, the room on both sides going to the world.
    for (const float w : {1920.0f, 2560.0f}) {
        hud.update({}, data, w, 1080);
        base = hud.screen_rect(Part::Basewindow);
        radar = hud.screen_rect(Part::Radar);
        const float k = 1080.0f / 768.0f;
        CAPTURE(w);
        CHECK(base.width() == doctest::Approx(610 * k));
        CHECK(base.x0 + base.x1 == doctest::Approx(w));
        CHECK(base.x1 <= radar.x0);
        CHECK(radar.x1 == doctest::Approx(w));
    }
}

TEST_CASE("hud layout: the player's UI scale multiplies the even scale") {
    TestResources res;
    ui::Hud hud = make_edges(res);
    ui::HudData data;
    CHECK(hud.ui_scale() == doctest::Approx(1));
    hud.set_ui_scale(1.25f);
    hud.update({}, data, 1920, 1080);
    const float k = 1080.0f / 768.0f * 1.25f;
    CHECK(hud.scale() == doctest::Approx(k));
    // The panels stay at their edges.
    CHECK(hud.screen_rect(Part::Navigator).x0 == doctest::Approx(0));
    CHECK(hud.screen_rect(Part::Navigator).y1 == doctest::Approx(1080));
    CHECK(hud.screen_rect(Part::Navigator).width() == doctest::Approx(629 * k));
    CHECK(hud.screen_rect(Part::Infobar).x1 == doctest::Approx(1920));
    CHECK(hud.screen_rect(Part::Radar).x1 == doctest::Approx(1920));
    // Kept within its range; nonsense means 1.
    hud.set_ui_scale(10);
    CHECK(hud.ui_scale() == doctest::Approx(ui::kMaxUiScale));
    hud.set_ui_scale(0.1f);
    CHECK(hud.ui_scale() == doctest::Approx(ui::kMinUiScale));
    hud.set_ui_scale(std::nanf(""));
    CHECK(hud.ui_scale() == doctest::Approx(1));
}

TEST_CASE("hud layout: free play's score in the fourth field blinks when it changes") {
    TestResources res;
    ui::Hud hud = make_hud(res);
    ui::HudData data;
    data.money = 75000;
    data.score = 100;
    data.real_time = 0;
    hud.update({}, data, 1024, 768);
    CHECK_FALSE(hud.score_flashing()); // the first value is no change
    CHECK_FALSE(hud.money_flashing());
    render::UiDrawList drawn;
    hud.draw(drawn, 0.75); // in the blink's second half: still white, as it does not blink
    CHECK(glyph_drawn(drawn, U'1'));
    // White: the file's red is only the blink colour.
    CHECK(vertices_coloured(drawn, rgba(255, 0, 0)) == 0);

    // A finished task: 100 -> 1600 (`090718` -> `090734`).
    data.score = 1600;
    data.real_time = 10;
    hud.update({}, data, 1024, 768);
    CHECK(hud.score_flashing());
    CHECK_FALSE(hud.money_flashing());
    drawn.clear();
    hud.draw(drawn, 0.75); // the blink's red half
    CHECK(vertices_coloured(drawn, rgba(255, 0, 0)) > 0);
    data.real_time = 10 + ui::kCounterFlashSeconds - 0.1;
    hud.update({}, data, 1024, 768);
    CHECK(hud.score_flashing());
    data.real_time = 10 + ui::kCounterFlashSeconds + 0.1;
    hud.update({}, data, 1024, 768);
    CHECK_FALSE(hud.score_flashing());

    // The money blinks the same way.
    data.money = 45000;
    data.real_time = 20;
    hud.update({}, data, 1024, 768);
    CHECK(hud.money_flashing());
    CHECK_FALSE(hud.score_flashing());

    // Before the game's state is known, values change without blinking.
    ui::Hud fresh = make_hud(res);
    ui::HudData early;
    early.state_known = false;
    early.score = 100;
    fresh.update({}, early, 1024, 768);
    early.score = 200;
    early.money = 75000;
    early.real_time = 1;
    fresh.update({}, early, 1024, 768);
    CHECK_FALSE(fresh.score_flashing());
    CHECK_FALSE(fresh.money_flashing());
    early.state_known = true;
    early.score = 300;
    early.real_time = 2;
    fresh.update({}, early, 1024, 768);
    CHECK(fresh.score_flashing());

    // A mission's countdown takes the field: no score, no blinking.
    data.countdown_seconds = 90;
    data.score = 5000;
    data.real_time = 40;
    hud.update({}, data, 1024, 768);
    CHECK_FALSE(hud.score_flashing());
}

TEST_CASE("hud layout: the game-speed sign shows for a while after the speed changed") {
    TestResources res;
    ui::Hud hud = make_hud(res);
    ui::HudData data;
    data.game_speed = 1;
    hud.update({}, data, 1024, 768);
    CHECK(hud.speed_sign_rect().empty()); // the speed the game starts with shows nothing

    data.game_speed = 2;
    data.real_time = 5;
    hud.update({}, data, 1024, 768);
    CHECK(hud.speed_sign_image() == kSpeed1);
    // Where GameSpeedWindow.xml puts it, its picture texel for pixel.
    const render::UiRect r = hud.speed_sign_rect();
    CHECK(r.x0 == doctest::Approx(160));
    CHECK(r.y0 == doctest::Approx(150));
    CHECK(r.width() == doctest::Approx(128));
    CHECK(r.height() == doctest::Approx(64));
    render::UiDrawList drawn;
    hud.draw(drawn, 5);
    bool sign = false;
    for (const render::UiBatch& b : drawn.batches) {
        sign = sign || b.texture == kSpeedTexture;
    }
    CHECK(sign);

    // Scaled with the HUD.
    hud.update({}, data, 2048, 1536);
    CHECK(hud.speed_sign_rect().x0 == doctest::Approx(320));

    data.real_time = 5 + ui::kSpeedSignSeconds + 0.1;
    hud.update({}, data, 1024, 768);
    CHECK(hud.speed_sign_rect().empty());

    // Paused: no sign.
    data.game_speed = 0;
    data.real_time = 20;
    hud.update({}, data, 1024, 768);
    CHECK(hud.speed_sign_rect().empty());
    data.game_speed = 4;
    data.real_time = 21;
    hud.update({}, data, 1024, 768);
    CHECK(hud.speed_sign_image() == "mod:UI/Game/GameSpeedWindow/speed2.dds");
    CHECK_FALSE(hud.speed_sign_rect().empty());
}

TEST_CASE("hud layout: a command button's tooltip is drawn near the pointer") {
    TestResources res;
    ui::Hud hud = make_hud(res);
    ui::HudData data;
    ui::HudData::Command move;
    move.tooltip = "Move";
    data.commands.push_back(move);
    hud.update({}, data, 1024, 768);
    const render::UiRect b = hud.command_rect(0);
    REQUIRE_FALSE(b.empty());

    ui::HudInput in;
    in.mouse_x = (b.x0 + b.x1) / 2;
    in.mouse_y = (b.y0 + b.y1) / 2;
    hud.update(in, data, 1024, 768);
    CHECK(hud.tooltip() == "Move");
    render::UiDrawList drawn;
    hud.draw(drawn, 0);
    // A dark box (four corners) and the name's glyphs.
    CHECK(vertices_coloured(drawn, rgba(24, 24, 24, 215)) == 4);
    CHECK(glyph_drawn(drawn, U'M'));

    // Away from the interface: no tooltip.
    in.mouse_x = 900;
    in.mouse_y = 100;
    hud.update(in, data, 1024, 768);
    CHECK(hud.tooltip().empty());
    drawn.clear();
    hud.draw(drawn, 0);
    CHECK(vertices_coloured(drawn, rgba(24, 24, 24, 215)) == 0);
}

TEST_CASE("hud layout: the debug overlay shows the frame rate and the newest log line") {
    TestResources res;
    ui::Hud hud = make_hud(res);
    ui::HudData data;
    hud.update({}, data, 1024, 768);
    render::UiDrawList drawn;
    hud.draw(drawn, 0);
    CHECK_FALSE(glyph_drawn(drawn, U'F')); // off by default
    CHECK_FALSE(glyph_drawn(drawn, U'E'));

    data.debug = ui::HudData::Debug{222.99f, 200, 22454, "Einsatzstop"};
    hud.update({}, data, 1024, 768);
    drawn.clear();
    hud.draw(drawn, 0);
    CHECK(glyph_drawn(drawn, U'F')); // FPS
    CHECK(glyph_drawn(drawn, U'P'));
    CHECK(glyph_drawn(drawn, U'k')); // ktris/s
    CHECK(glyph_drawn(drawn, U'E')); // the log line
    // The log line's glyphs lie at y 545 of 768, scaled with the HUD from the bottom edge.
    hud.update({}, data, 2048, 1536);
    drawn.clear();
    hud.draw(drawn, 0);
    const float v = static_cast<float>(static_cast<std::uint32_t>(U'E') * 20) / kAtlasHeight;
    float y = -1;
    for (const render::UiVertex& x : drawn.vertices) {
        if (std::abs(x.v - v) < 1e-6f) {
            y = y < 0 ? x.y : std::min(y, x.y);
        }
    }
    CHECK(y >= 545 * 2 - 1);
    CHECK(y < 545 * 2 + 26);
}

TEST_CASE("hud minimap shows scripted units outside the purchase catalogue") {
    using S = model::Service;
    using R = ui::RadarSymbol;
    using ui::unit_radar_symbol;
    CHECK(unit_radar_symbol(S::Count, true, true, 200) == R::FireVehicle);
    CHECK(unit_radar_symbol(S::Count, true, true, 17) == R::PoliceVehicle);
    CHECK(unit_radar_symbol(S::Count, true, true, 24) == R::AmbulanceVehicle);
    CHECK(unit_radar_symbol(S::Count, true, true, 101) == R::TechnicalVehicle);
    CHECK(unit_radar_symbol(S::Count, true, false, 1) == R::FirePerson);
    CHECK(unit_radar_symbol(S::Count, true, false, 2) == R::PolicePerson);
    CHECK(unit_radar_symbol(S::Count, true, false, 3) == R::AmbulancePerson);
    CHECK(unit_radar_symbol(S::Count, true, false, 4) == R::TechnicalPerson);
    CHECK(unit_radar_symbol(S::Ambulance, true, true, 200) == R::AmbulanceVehicle);
    CHECK_FALSE(unit_radar_symbol(S::Count, false, false, 0));
    CHECK_FALSE(unit_radar_symbol(S::Count, false, true, 200));
    CHECK_FALSE(unit_radar_symbol(S::Count, true, true, 25));
}

TEST_CASE("hud minimap draws uncatalogued units on the correct layers") {
    TestResources res;
    ui::HudDialogs dialogs;
    dialogs.radar = read(R"(<?xml version="1.0"?>
<dialog version="1" id="radar" width="250" height="205">
  <button id="radar_map" x="18" y="4" width="210" height="150"/>
  <firedeptvehicle image="tab"/>
  <policeperson image="tab"/>
</dialog>)");
    ui::Hud hud(std::move(dialogs), res, nullptr);
    ui::HudData data;
    data.world_x0 = data.world_y0 = -100;
    data.world_x1 = data.world_y1 = 100;
    const auto engine = ui::unit_radar_symbol(model::Service::Count, true, true, 9);
    const auto officer = ui::unit_radar_symbol(model::Service::Count, true, false, 2);
    REQUIRE(engine);
    REQUIRE(officer);
    data.symbols = {{-50, 0, *engine}, {50, 0, *officer}};
    hud.update({}, data, 1024, 768);
    render::UiDrawList both;
    hud.draw(both, 0);
    REQUIRE(both.vertices.size() == 8);
    hud.set_layer(ui::RadarLayer::Vehicles, false);
    render::UiDrawList people;
    hud.draw(people, 0);
    REQUIRE(people.vertices.size() == 4);
    CHECK(people.vertices.front().x == both.vertices[4].x);
    hud.set_layer(ui::RadarLayer::People, false);
    render::UiDrawList neither;
    hud.draw(neither, 0);
    CHECK(neither.vertices.empty());
}

TEST_CASE("hud minimaps draw the original suspect icon on the people layer") {
    TestResources res;
    ui::HudData data;
    data.symbols = {{0.5f, 0.5f, ui::RadarSymbol::Gangster}};
    render::UiDrawList list;
    SUBCASE("legacy radar with a missing style or a custom image") {
        ui::HudDialogs dialogs;
        dialogs.radar = read(R"(<dialog version="1" id="radar" width="250" height="205">
          <button id="radar_map" x="18" y="4" width="210" height="150"/>
        </dialog>)");
        unsigned texture = 44;
        SUBCASE("missing style") {}
        SUBCASE("mod style") {
            model::UiElement style;
            style.kind = model::UiKind::Style;
            style.type = "gangster";
            style.look.image = "tab";
            dialogs.radar->root.children.push_back(std::move(style));
            texture = 3;
        }
        ui::Hud hud(std::move(dialogs), res, nullptr);
        hud.update({}, data, 1024, 768);
        hud.draw(list, 0);
        REQUIRE(list.batches.size() == 1);
        CHECK(list.batches.front().texture == texture);
        hud.set_layer(ui::RadarLayer::People, false);
        list.clear();
        hud.draw(list, 0);
        CHECK(list.empty());
    }
    SUBCASE("new HUD") {
        ui::HudMinimap map;
        map.place(data, nullptr, 1024, 1.5f, 500, true, true);
        map.draw(list, data, res);
        REQUIRE(!list.batches.empty());
        CHECK(list.batches.back().texture == 44);
        REQUIRE(list.vertices.size() >= 4);
        CHECK(list.vertices.back().y - list.vertices[list.vertices.size() - 4].y == doctest::Approx(12));
        model::UiField layer;
        layer.integer = static_cast<int>(ui::RadarLayer::People);
        ui::HudEvents events;
        map.act("map_layer", {&layer, 1}, data, events);
        list.clear();
        map.draw(list, data, res);
        for (const auto& batch : list.batches) CHECK(batch.texture != 44);
    }
}

TEST_CASE("hud minimap uses solid terrain columns inside an asymmetric translucent grid") {
    ui::HudData data;
    data.world_x0 = data.world_y0 = -32768;
    data.world_x1 = data.world_y1 = 32768;
    ui::UiImage picture;
    std::vector<std::uint8_t> rgba(256 * 256 * 4);
    for (int y = 0; y < 150; ++y) {
        for (int x = 0; x < 210; ++x) {
            rgba[(y * 256 + x) * 4 + 3] = x >= 28 && x < 180 ? 255 : 187;
        }
    }
    picture.set_alpha_from_rgba(rgba.data(), 256, 256);
    const auto world = ui::map_picture(data, &picture).world;
    const auto x_pixel = [&](float x) { return 210 * (x - world.x0) / world.width(); };
    CHECK(x_pixel(-32768) == doctest::Approx(28));
    CHECK(x_pixel(0) == doctest::Approx(104));
    CHECK(x_pixel(32768) == doctest::Approx(180));
    CHECK(world.y0 == doctest::Approx(-32768));
    CHECK(world.y1 == doctest::Approx(32768));

    // A different map shape or a hole in the alpha mask: keep the normal aspect fit.
    data.world_x1 = 0;
    CHECK(ui::map_picture(data, &picture).world.width() == doctest::Approx(65536 * 1.4));
    data.world_x1 = 32768;
    rgba[100 * 4 + 3] = 187;
    picture.set_alpha_from_rgba(rgba.data(), 256, 256);
    CHECK(picture.map_inset.empty());
    CHECK(ui::map_picture(data, &picture).world.width() == doctest::Approx(65536 * 1.4));
}

TEST_CASE("hud minimap crops transparent margins and maps clicks across the visible picture") {
    TestResources res;
    ui::HudDialogs dialogs;
    dialogs.radar = read(R"(<?xml version="1.0"?>
<dialog version="1" id="radar" width="250" height="205">
  <button id="radar_map" x="18" y="4" width="210" height="150"/>
</dialog>)");
    ui::Hud hud(std::move(dialogs), res, nullptr);
    ui::HudData data;
    data.minimap_image = "padded";
    data.world_x0 = data.world_y0 = -100;
    data.world_x1 = data.world_y1 = 100;
    hud.update({}, data, 1024, 768);
    render::UiDrawList drawn;
    hud.draw(drawn, 0);
    REQUIRE(drawn.vertices.size() == 4);
    const auto& a = drawn.vertices[0];
    const auto& b = drawn.vertices[2];
    CHECK(a.u == doctest::Approx(2.0 / 16));
    CHECK(a.v == doctest::Approx(1.0 / 16));
    CHECK(b.u == doctest::Approx(12.0 / 16));
    CHECK(b.v == doctest::Approx(11.0 / 16));
    ui::HudInput input;
    input.mouse_x = a.x + (b.x - a.x) * 0.25f;
    input.mouse_y = a.y + (b.y - a.y) * 0.75f;
    input.left_down = input.left_pressed = true;
    const auto click = hud.update(input, data, 1024, 768);
    REQUIRE(click.minimap_jump.has_value());
    CHECK(click.minimap_jump->first == doctest::Approx(-50));
    CHECK(click.minimap_jump->second == doctest::Approx(-50));
    input.left_down = input.left_pressed = false;
    data.markers.push_back({-50, -50, {}, "Ramp", 0, 0});
    hud.update(input, data, 1024, 768);
    input.right_pressed = true;
    const auto order = hud.update(input, data, 1024, 768);
    REQUIRE(order.launch_area.has_value());
    CHECK(*order.launch_area == 0);
    CHECK_FALSE(order.minimap_jump.has_value());
    input.mouse_x += 40;
    CHECK_FALSE(hud.update(input, data, 1024, 768).launch_area.has_value());
}

TEST_CASE("hud minimap keeps the shape of a rectangular picture") {
    TestResources res;
    ui::HudDialogs dialogs;
    dialogs.radar = read(R"(<?xml version="1.0"?>
<dialog version="1" id="radar" width="250" height="205">
  <button id="radar_map" x="18" y="4" width="210" height="150"/>
</dialog>)");
    ui::Hud hud(std::move(dialogs), res, nullptr);
    ui::HudData data;
    data.minimap_image = "wide";
    data.world_x0 = data.world_y0 = -100;
    data.world_x1 = data.world_y1 = 100;
    hud.update({}, data, 1024, 768);
    render::UiDrawList drawn;
    hud.draw(drawn, 0);
    REQUIRE(drawn.vertices.size() == 4);
    const auto a = drawn.vertices[0];
    const auto b = drawn.vertices[2];
    CHECK((b.x - a.x) / (b.y - a.y) == doctest::Approx(2.0f));
    ui::HudInput input;
    input.mouse_x = a.x + (b.x - a.x) * 0.25f;
    input.mouse_y = a.y + (b.y - a.y) * 0.75f;
    input.left_down = input.left_pressed = true;
    const auto click = hud.update(input, data, 1024, 768);
    REQUIRE(click.minimap_jump.has_value());
    CHECK(click.minimap_jump->first == doctest::Approx(-50));
    CHECK(click.minimap_jump->second == doctest::Approx(-50));
}
