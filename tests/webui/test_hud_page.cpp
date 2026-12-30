// The new interface's bottom bar (data/engine/OpenEmery/UI/Hud): HudData in, HudEvents out, through the page.

#include "oe/ui/hud_minimap.hpp"
#include "oe/ui/hud_page.hpp"
#include "oe/ui/livery.hpp"
#include "oe/webui/page_host.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>

using namespace oe;

namespace {

std::string engine_text(const std::string& path) {
    std::ifstream in(std::filesystem::path(OE_ENGINE_DATA_DIR) / path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

ui::HudData::Command command(const std::string& name) {
    ui::HudData::Command c;
    c.images = {"mod:c/" + name + "_n.dds", "mod:c/" + name + "_o.dds", "mod:c/" + name + "_d.dds", ""};
    c.tooltip = name;
    return c;
}

// The bar in a window of 1920 x 1080: its cells start at y 876, the commands at x 364.
struct Bar {
    model::StringTable strings;
    ui::HudPage page{strings};
    ui::HudData data;
    ui::HudPage::State state;
    ui::HudEvents events;
    ui::HudPage::Clicks clicks;
    webui::PageInput input;
    std::vector<webui::PageAction> actions;
    std::string log;
    std::vector<std::string> pictures; // asked for, in order
    std::uint32_t textures = 0;
    double seconds = 1;
    std::unique_ptr<webui::PageHost> host;

    Bar() {
        webui::PageServices s;
        s.read = [](const std::string& path) -> std::optional<std::string> {
            std::string text = engine_text(path);
            return text.empty() ? std::nullopt : std::optional(std::move(text));
        };
        s.picture = [this](const std::string& path) -> std::optional<model::Image> {
            pictures.push_back(path);
            model::Image image;
            image.width = image.height = 64;
            image.rgba.assign(64 * 64 * 4, 255);
            return image;
        };
        s.create_texture = [this](std::uint32_t, std::uint32_t, std::span<const std::uint8_t>) { return ++textures; };
        s.destroy_texture = [](std::uint32_t) {};
        s.log = [this](const std::string& line) { log += line + "\n"; };
        std::vector<webui::PageFont> fonts;
        for (const auto& [family, file, bold] :
             {std::tuple{"Sofia Sans", "SofiaSansSemiCondensed-Regular.ttf", false},
              std::tuple{"Sofia Sans", "SofiaSansSemiCondensed-SemiBold.ttf", true},
              std::tuple{"Sofia Sans Condensed", "SofiaSansExtraCondensed-Bold.ttf", true}}) {
            const std::string font = engine_text(std::string("OpenEmery/UI/Fonts/") + file);
            fonts.push_back({family, bold, {font.begin(), font.end()}});
        }
        host = std::make_unique<webui::PageHost>(std::move(s), std::move(fonts));
        REQUIRE(host->ok());
        input.mouse_x = input.mouse_y = 5;
    }
    void frame(bool visible = true) {
        seconds += 0.016;
        host->set_own_page(ui::HudPage::kPath, page.rows(data, state), visible);
        actions.clear();
        host->update(nullptr, input, 1920, 1080, 1, seconds, actions);
        for (const webui::PageAction& a : actions) {
            CHECK(a.document == webui::PageHost::kOwnPage);
            page.act(a.name, a.arguments, input.ctrl, data, events, clicks);
        }
    }
    void click(float x, float y) {
        events = {};
        clicks = {};
        input.mouse_x = x;
        input.mouse_y = y;
        frame();
        input.left_down = true;
        frame();
        input.left_down = false;
        frame();
    }
    void select_one() {
        data.selection.emplace();
        data.selection->title = "Water tender";
        data.selection->portrait = "mod:u/big.dds";
        data.selection->service = model::Service::Fire;
        data.selected_count = 1;
        data.selection_key = 7;
        data.commands = {command("move"), command("water"), command("stop")};
    }
    // 200 units: `types` kinds selected, six groups.
    void select_many(int types) {
        data.selection.emplace();
        data.selected_count = 200;
        data.selection_key = 7;
        data.types.clear();
        for (int i = 0; i < types; ++i) {
            data.types.push_back({"mod:u/" + std::to_string(i) + ".dds", 200 / types});
        }
        for (auto& g : data.groups) {
            g = {33, {true, true, true, true}, false};
        }
        data.commands.clear();
        for (int i = 0; i < 20; ++i) {
            data.commands.push_back(command("c" + std::to_string(i)));
        }
    }
};

} // namespace

TEST_CASE("hud page: the bar shows without complaints and leaves the world its mouse") {
    Bar b;
    b.frame();
    render::UiDrawList list;
    b.host->draw(list);
    CHECK_FALSE(list.empty());
    CHECK_MESSAGE(b.log.empty(), b.log);
    b.input.mouse_x = 960; // between the halves
    b.input.mouse_y = 1000;
    b.frame();
    CHECK_FALSE(b.host->captures_mouse());
    b.input.mouse_x = 300;
    b.frame();
    CHECK(b.host->captures_mouse());
    b.select_one();
    b.data.passengers = {{11, 0.5f, {"mod:p.dds", "", ""}, "Fire-fighter"}, {}};
    b.data.casualty = ui::HudData::Casualty{0.4f, false, false, true, true, false};
    b.frame();
    b.select_many(30);
    b.frame();
    CHECK_MESSAGE(b.log.empty(), b.log);
    b.frame(false); // a full-screen menu
    b.frame(false);
    list.clear();
    b.host->draw(list);
    CHECK(list.empty());
}

TEST_CASE("hud page: clicks become the original interface's events") {
    Bar b;
    b.select_one();
    b.click(392 + 60, 899);
    CHECK(b.events.command == 1);
    b.click(392 + 60 * 4, 899); // no such command
    CHECK(b.events.command == -1);
    b.click(60, 899);
    REQUIRE(b.clicks.service.has_value());
    CHECK(*b.clicks.service == model::Service::Fire);
    b.data.groups[1].count = 3;
    b.click(243, 899);
    CHECK(b.events.select_group == 2);
    b.input.ctrl = true;
    b.data.groups[1].count = 0; // an empty group can still be set
    b.click(243, 899);
    CHECK(b.events.assign_group == 2);
    b.input.ctrl = false;
    b.click(330, 1001);
    REQUIRE(b.events.set_speed.has_value());
    CHECK(*b.events.set_speed == 4);
    b.click(632, 863);
    CHECK(b.clicks.fold_navigator);
    CHECK_FALSE(b.clicks.fold_infobar);
    CHECK_MESSAGE(b.log.empty(), b.log);
}

TEST_CASE("hud page: an impossible command can be clicked, a disabled one cannot") {
    Bar b;
    b.select_one();
    b.data.commands[0].possible = false;
    b.data.commands[1].enabled = false;
    b.click(392, 899);
    CHECK(b.events.command == 0);
    b.click(452, 899);
    CHECK(b.events.command == -1);
}

TEST_CASE("hud page: the equip button switches the grid to the equipment") {
    Bar b;
    b.select_one();
    b.data.equipment = {command("axe"), command("hose")};
    b.data.equip_images = {"mod:c/get.dds", "", "", ""};
    b.click(452, 899);
    CHECK(b.events.command == 0); // the commands follow the button
    b.click(392, 899);
    CHECK(b.page.equipment_open());
    CHECK(b.events.command == -1);
    b.click(512, 899);
    CHECK(b.events.equipment == 1);
    b.data.selection_key = 8;
    b.frame();
    CHECK_FALSE(b.page.equipment_open());
}

TEST_CASE("hud page: a seat lets its person out, a type keeps only its units") {
    Bar b;
    b.select_one();
    b.data.passengers = {{}, {11, 1, {"mod:p.dds", "", ""}, "Fire-fighter"}};
    b.click(1888, 1080 - 157 + 4 + 23 + 51); // the second of a column of three
    CHECK(b.events.disembark == 11);
    b.select_many(3);
    b.click(1500 + 4 + 28 + 59, 1080 - 157 + 4 + 23);
    CHECK(b.clicks.pick_type == 1);
}

TEST_CASE("hud page: a drag that began in the world keeps the mouse over the bar") {
    Bar b;
    b.frame();
    b.input.mouse_x = 960;
    b.input.mouse_y = 400;
    b.input.left_down = true;
    b.frame();
    b.input.mouse_x = 300;
    b.input.mouse_y = 1000;
    b.frame();
    CHECK_FALSE(b.host->captures_mouse());
    b.input.left_down = false;
    b.frame();
    CHECK(b.host->captures_mouse());
}

// Run it in a Release build: oe_tests_webui --no-skip --test-case="hud page: cost*"
TEST_CASE("hud page: cost with 200 units" * doctest::skip()) {
    using Clock = std::chrono::steady_clock;
    Bar b;
    const auto measure = [&](const char* what, int frames, const auto& each) {
        std::vector<double> all;
        double rows = 0, page = 0, draw = 0;
        const auto ms = [](Clock::time_point from) {
            return std::chrono::duration<double, std::milli>(Clock::now() - from).count();
        };
        for (int i = 0; i < frames; ++i) {
            each(i);
            b.seconds += 0.016;
            const auto start = Clock::now();
            const auto& made = b.page.rows(b.data, b.state);
            const double r = ms(start);
            b.host->set_own_page(ui::HudPage::kPath, made, true);
            b.actions.clear();
            b.host->update(nullptr, b.input, 1920, 1080, 1, b.seconds, b.actions);
            const double u = ms(start);
            render::UiDrawList list;
            b.host->draw(list);
            const double total = ms(start);
            rows += r;
            page += u - r;
            draw += total - u;
            all.push_back(total);
        }
        std::sort(all.begin(), all.end());
        MESSAGE(what << ": mean " << (rows + page + draw) / frames << " ms (rows " << rows / frames << ", page "
                     << page / frames << ", draw " << draw / frames << "), 99% " << all[all.size() * 99 / 100]
                     << ", worst " << all.back());
    };
    measure("load", 1, [](int) {});
    b.select_many(20);
    measure("select 200 units", 1, [](int) {});
    measure("200 selected, nothing changes", 1000, [](int) {});
    measure("money changes every frame", 500, [&](int i) { b.data.money = i; });
    measure("200 selected, everything changes every frame", 500, [&](int i) {
        b.data.money = i;
        b.data.time_of_day_seconds = i * 60;
        b.data.injured = i % 50;
        b.data.score = i;
        for (auto& g : b.data.groups) {
            g.count = 1 + i % 40;
            g.services[static_cast<std::size_t>(i % 4)] = i % 8 < 4;
        }
        for (auto& t : b.data.types) {
            t.count = 1 + i % 30;
        }
        for (auto& c : b.data.commands) {
            c.current = i % 2 == 0;
        }
    });
    measure("another selection every frame", 200, [&](int i) {
        i % 2 == 0 ? b.select_one() : b.select_many(20);
    });
    b.select_one();
    b.data.passengers.assign(9, {11, 1, {"mod:p.dds", "", ""}, "Fire-fighter"});
    measure("one vehicle with nine seats, health changes every frame", 500, [&](int i) {
        b.data.selection->health = static_cast<float>(i % 100) / 100;
        for (auto& p : b.data.passengers) {
            p.health = static_cast<float>(i % 90) / 100;
        }
    });
}

TEST_CASE("hud page: what a mod hides is gone and the rest fills the room") {
    Bar b;
    b.select_one();
    b.frame();
    auto& parts = b.data.parts;
    parts.show(model::InterfacePart::Police, false);
    parts.show(model::InterfacePart::Ambulance, false);
    parts.show(model::InterfacePart::Technical, false);
    parts.show(model::InterfacePart::Stats, false);
    parts.groups = 3;
    b.frame();
    b.frame();
    CHECK_MESSAGE(b.log.empty(), b.log);
    b.click(50, 1060); // where Technical was: Fire is the whole column now
    CHECK(b.clicks.service == model::Service::Fire);
    parts.show(model::InterfacePart::Commands, false);
    parts.show(model::InterfacePart::Speed, false);
    parts.show(model::InterfacePart::Fire, false);
    parts.show(model::InterfacePart::Unit, false);
    parts.show(model::InterfacePart::Messages, false);
    parts.groups = 0;
    b.frame();
    b.frame();
    CHECK_MESSAGE(b.log.empty(), b.log);
    for (const float x : {50.0f, 300.0f, 500.0f, 1800.0f}) {
        b.input.mouse_x = x;
        b.input.mouse_y = 1000;
        b.frame();
        CHECK_FALSE(b.host->captures_mouse());
    }
}

TEST_CASE("hud minimap: takes the shape of the map, answers clicks and forgets cameras") {
    ui::HudMinimap map;
    ui::HudData data;
    const auto shape = [&](int w, int h, float room = 800) {
        ui::UiImage picture;
        picture.width = w;
        picture.height = h;
        map.place(data, &picture, 1920, 1, room, true, true);
        return map.map();
    };
    const auto wide = shape(2048, 1024);
    CHECK(wide.width() / wide.height() == doctest::Approx(2).epsilon(0.02));
    const auto tall = shape(1024, 2048);
    CHECK(tall.height() <= ui::HudMinimap::kMaxHeight + 1);
    CHECK(tall.height() / tall.width() == doctest::Approx(2).epsilon(0.02));
    CHECK(map.panel().x1 <= 1920);
    CHECK(shape(1024, 1024, 200).height() < 200); // a low window
    // The original's: 210 x 150 with grid margins beside a square map, which is what shows, and not stretched.
    data.world_x0 = data.world_y0 = -900;
    data.world_x1 = data.world_y1 = 900;
    data.padded_x0 = data.padded_y0 = -1000;
    data.padded_x1 = data.padded_y1 = 1000;
    ui::UiImage padded;
    padded.width = padded.height = 256;
    padded.opaque_x1 = 210;
    padded.opaque_y1 = 150;
    const auto part = ui::map_picture(data, &padded);
    CHECK(part.padded);
    CHECK(part.world.x1 == doctest::Approx(1400));
    CHECK(part.world.y1 == doctest::Approx(1000));
    map.place(data, &padded, 1920, 1, 800, true, true);
    CHECK(map.map().width() == doctest::Approx(map.map().height()).epsilon(0.01));
    padded.width = 210; // no margins: just the playable rectangle
    padded.height = 150;
    CHECK(ui::map_picture(data, &padded).world.x1 == doctest::Approx(900));
    std::vector<std::uint8_t> black(256 * 256 * 4, 0); // margins saved without alpha
    for (std::size_t i = 0; i < 256 * 256; ++i) {
        black[i * 4] = i % 256 < 210 && i / 256 < 150 ? 90 : 0;
        black[i * 4 + 3] = 255;
    }
    ui::UiImage saved;
    saved.set_alpha_from_rgba(black.data(), 256, 256);
    CHECK(ui::map_picture(data, &saved).pixels.x1 == doctest::Approx(210));
    const auto at = shape(1024, 1024);
    ui::HudInput in;
    ui::HudEvents out;
    in.mouse_x = 900;
    in.mouse_y = 500;
    CHECK_FALSE(map.update(in, data, out));
    in.mouse_x = (at.x0 + at.x1) / 2;
    in.mouse_y = (at.y0 + at.y1) / 2;
    CHECK(map.update(in, data, out));
    map.set_open(false);
    CHECK(map.act("map_fold", {}, data, out));
    CHECK(map.open());
    CHECK_FALSE(map.act("buyselect", {}, data, out));
}

TEST_CASE("hud page: with nothing selected the right half is gone") {
    Bar b;
    b.input.mouse_x = 1800;
    b.input.mouse_y = 1000;
    b.frame();
    b.frame();
    CHECK_FALSE(b.host->captures_mouse());
    b.select_one();
    b.frame();
    b.frame();
    CHECK(b.host->captures_mouse());
    b.data.selection.reset();
    b.data.selected_count = 0;
    b.frame();
    b.frame();
    CHECK_FALSE(b.host->captures_mouse());
}

TEST_CASE("hud page: a tip is as wide as its text, not as its button") {
    Bar b;
    b.select_one();
    b.data.commands[0].tooltip = "Loeschzug gross mit allen Fahrzeugen der Wache";
    b.input.mouse_x = 390;
    b.input.mouse_y = 900;
    b.frame();
    b.frame();
    render::UiDrawList list;
    b.host->draw(list);
    float left = 1920, right = 0; // of what is drawn in the tip's own colour above the bar
    for (const render::UiVertex& v : list.vertices) {
        if (v.color == model::UiColor{0xf3, 0xf1, 0xea, 0xff}.packed() && v.y < 876 && v.x > 300) {
            left = std::min(left, v.x);
            right = std::max(right, v.x);
        }
    }
    CHECK(left == doctest::Approx(364).epsilon(0.02));
    CHECK(right - left > 250);
    CHECK(right - left < 450);
}

TEST_CASE("hud page: a light livery turns the unit's name dark") {
    model::Image strip;
    strip.width = 848, strip.height = 102;
    strip.rgba.assign(std::size_t{848} * 102 * 4, 255);
    CHECK(ui::light_livery(strip));
    for (std::size_t i = 3; i < strip.rgba.size(); i += 4) strip.rgba[i] = 0; // seen through: the dark band
    CHECK_FALSE(ui::light_livery(strip));
    CHECK_FALSE(ui::light_livery({}));

    model::StringTable strings;
    ui::HudPage page(strings);
    ui::HudData data;
    data.selection.emplace();
    const auto dark = [&](model::Service service, const char* livery, bool light) {
        data.selection->service = service;
        data.selection->livery = livery;
        data.selection->livery_light = light;
        for (const auto& row : page.rows(data, {})) {
            for (const auto& field : row.fields) {
                if (field.name == "dark_title") return field.integer != 0;
            }
        }
        FAIL("no dark_title");
        return false;
    };
    CHECK(dark(model::Service::Ambulance, "", false));
    CHECK_FALSE(dark(model::Service::Ambulance, "mod:x.png", false));
    CHECK(dark(model::Service::Fire, "mod:x.png", true));
    CHECK_FALSE(dark(model::Service::Fire, "", false));
}
