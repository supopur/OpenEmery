// The original's HUD dialogs read, lay out and place as the base game shows them
// at 1024 x 768. Needs OE_GAME_DIR; skipped otherwise.

#include "oe/codec/image/dds.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/codec/legacy/ui.hpp"
#include "oe/render/texture_decode.hpp"
#include "oe/ui/edge_cursor.hpp"
#include "oe/ui/hud.hpp"
#include "oe/ui/supervisor.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>

namespace {

using namespace oe;

class VfsResources final : public ui::UiResources {
  public:
    explicit VfsResources(const vfs::Vfs& v) : vfs_(v) {}
    const ui::UiImage* image(const std::string& path) override {
        const std::string key = vfs::fold_case(path);
        if (auto it = images_.find(key); it != images_.end()) {
            return it->second.get();
        }
        std::unique_ptr<ui::UiImage> out;
        if (auto data = vfs_.read(path)) {
            model::Image img;
            if (auto dds = codec::image::read_dds(*data)) {
                img = render::decode_texture(*dds);
            } else if (auto other = codec::image::read_image(*data)) {
                img = std::move(*other);
            }
            if (img.valid()) {
                out = std::make_unique<ui::UiImage>();
                out->set_alpha_from_rgba(img.rgba.data(), static_cast<int>(img.width), static_cast<int>(img.height));
                out->texture = 1;
            }
        }
        return (images_[key] = std::move(out)).get();
    }
    const render::UiFont* font(const std::string&) override { return nullptr; }
    const model::StringTable& strings() override { return strings_; }

  private:
    const vfs::Vfs& vfs_;
    std::unordered_map<std::string, std::unique_ptr<ui::UiImage>> images_;
    model::StringTable strings_;
};

std::optional<model::UiDialog> dialog(const vfs::Vfs& v, const char* path) {
    auto data = v.read(path);
    REQUIRE(data.ok());
    const codec::legacy::FileReader read = [&v](const std::string& p) -> std::optional<Bytes> {
        auto d = v.read(p);
        return d ? std::optional<Bytes>(std::move(*d)) : std::nullopt;
    };
    auto d = codec::legacy::read_ui_dialog(*data, read);
    REQUIRE(d.ok());
    for (const auto& w : d->warnings) {
        MESSAGE(path << ": " << w);
    }
    return std::move(*d);
}

} // namespace

TEST_CASE("hud: the eight edge cursors use base art and point into the corresponding edge" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    const auto data = std::filesystem::path(std::getenv("OE_GAME_DIR")) / "Data";
    vfs::Vfs v;
    // Simulate a mod that supplies replacements under all the same names.
    for (const char* name : {"base", "mod"}) {
        auto mount = vfs::DirectoryMount::open(data);
        REQUIRE(mount.ok());
        v.add_mount(name, std::move(*mount));
    }
    CHECK(ui::kEdgeCursors[ui::edge_cursor_index({})].path == nullptr);
    for (float y : {1.f, 0.f, -1.f}) {
        for (float x : {-1.f, 0.f, 1.f}) {
            if (x == 0 && y == 0) continue;
            const auto& cursor = ui::kEdgeCursors[ui::edge_cursor_index({x, y})];
            REQUIRE(cursor.path != nullptr);
            const std::string vertical = y > 0 ? "north" : y < 0 ? "south" : "";
            const std::string horizontal = x > 0 ? "east" : x < 0 ? "west" : "";
            CHECK(std::string_view(cursor.path).ends_with("_" + vertical + horizontal + "01.dds"));
            vfs::ReadInfo info;
            const auto bytes = v.read(cursor.path, &info);
            REQUIRE(bytes.ok());
            CHECK(info.mount_name == "base");
            const auto texture = codec::image::read_dds(*bytes);
            REQUIRE(texture.ok());
            const auto image = render::decode_texture(*texture);
            REQUIRE(image.valid());
            CHECK(image.width == 32);
            CHECK(image.height == 32);
            CHECK(cursor.hot_x >= 0);
            CHECK(cursor.hot_x < 32);
            CHECK(cursor.hot_y >= 0);
            CHECK(cursor.hot_y < 32);
            CHECK(x * static_cast<float>(cursor.hot_x - 16) >= 0);
            CHECK(y * static_cast<float>(16 - cursor.hot_y) >= 0);
        }
    }
}

TEST_CASE("hud: the base game's panels sit where the original shows them" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto mount = vfs::DirectoryMount::open(std::filesystem::path(std::getenv("OE_GAME_DIR")) / "Data");
    REQUIRE(mount.ok());
    vfs::Vfs v;
    v.add_mount("base", std::move(*mount));
    VfsResources res(v);

    ui::HudDialogs d;
    d.navigator = dialog(v, "UI/Game/Navigator/navigator.xml");
    d.infobar = dialog(v, "UI/Game/InfoBar/infobar.xml");
    d.radar = dialog(v, "UI/Game/radar/radar.xml");
    d.basewindow = dialog(v, "UI/Game/BaseWindow/basewindow.xml");
    d.vehicle_browser = dialog(v, "UI/Game/VehicleBrowser/VehicleBrowser.xml");
    ui::Hud hud(std::move(d), res, nullptr);
    ui::HudData data;
    ui::HudInput in;
    hud.update(in, data, 1024, 768);
    CHECK(hud.scale() == doctest::Approx(1));

    using P = ui::Hud::Part;
    // Bottom bar: the navigator from the left edge, the selected unit's panel next
    // to it, together the screen's width (629 + 395 = 1024).
    const auto nav = hud.screen_rect(P::Navigator);
    CHECK(nav.x0 == doctest::Approx(0));
    CHECK(nav.y1 == doctest::Approx(768));
    CHECK(nav.width() == doctest::Approx(629));
    const auto info = hud.screen_rect(P::Infobar);
    CHECK(info.x0 == doctest::Approx(nav.x1));
    CHECK(info.x1 == doctest::Approx(1024));
    CHECK(info.y1 == doctest::Approx(768));
    // Minimap at the top right.
    const auto radar = hud.screen_rect(P::Radar);
    CHECK(radar.y0 == doctest::Approx(0));
    CHECK(radar.x1 <= 1024);
    CHECK(radar.x1 > 1014);

    // The pointer over the navigator belongs to the interface, over the middle of
    // the screen to the world.
    in.mouse_x = 100;
    in.mouse_y = 700;
    hud.update(in, data, 1024, 768);
    CHECK(hud.captures_mouse());
    in.mouse_x = 500;
    in.mouse_y = 400;
    hud.update(in, data, 1024, 768);
    CHECK_FALSE(hud.captures_mouse());

    // A click on the pause button asks for game speed 0.
    in.mouse_x = 155 + 16;
    in.mouse_y = nav.y0 + 84 + 10;
    in.left_pressed = in.left_down = true;
    hud.update(in, data, 1024, 768);
    in.left_pressed = in.left_down = false;
    in.left_released = true;
    const auto ev = hud.update(in, data, 1024, 768);
    REQUIRE(ev.set_speed.has_value());
    CHECK(*ev.set_speed == 0);

    // Collapsing the navigator leaves its tab at the bottom edge.
    hud.set_collapsed(P::Navigator, true);
    in = {};
    hud.update(in, data, 1024, 768);
    CHECK(hud.screen_rect(P::Navigator).y0 > 740);

    // Drawing makes rectangles; each panel stays inside its dialog's rectangle.
    render::UiDrawList list;
    hud.draw(list, 0);
    CHECK(!list.empty());
    hud.set_collapsed(P::Basewindow, true);
    hud.update(in, data, 1280, 720);
    list.clear();
    hud.draw(list, 0);
    float max_y_top = 0;
    for (const auto& vtx : list.vertices) {
        if (vtx.y < 300 && vtx.x > 400 && vtx.x < 1040) { // left of the minimap
            max_y_top = std::max(max_y_top, vtx.y);
        }
    }
    MESSAGE("basewindow collapsed bottom " << max_y_top);
    CHECK(max_y_top < 80);
}

TEST_CASE("supervisor window uses the stock dialog above the info bar on wide screens" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto mount = vfs::DirectoryMount::open(std::filesystem::path(std::getenv("OE_GAME_DIR")) / "Data");
    REQUIRE(mount.ok());
    vfs::Vfs v;
    v.add_mount("base", std::move(*mount));
    VfsResources res(v);
    ui::HudDialogs d;
    d.infobar = dialog(v, "UI/Game/InfoBar/infobar.xml");
    ui::Hud hud(std::move(d), res, nullptr);
    auto layout = dialog(v, "UI/Game/Supervisor/supervisor.xml");
    ui::SupervisorWindow window(std::move(*layout), res);
    window.show_picture("video", 160, 120); // layout only, no decoder
    using P = ui::Hud::Part;
    for (bool folded : {false, true}) {
        hud.set_collapsed(P::Infobar, folded);
        hud.update({}, {}, 1920, 1080);
        window.update({}, hud);
        const auto frame = window.frame_rect();
        const auto video = window.screen_rect();
        const auto tab = hud.element_rect(P::Infobar, folded ? "btnOpen" : "btnClose");
        CHECK(frame.x1 == doctest::Approx(1920));
        CHECK(frame.y1 <= hud.screen_rect(P::Infobar).y0 + 0.01f);
        if (!tab.empty()) {
            CHECK(frame.y1 <= tab.y0 + 0.01f);
        }
        CHECK(video.width() == doctest::Approx(160 * hud.scale()));
        CHECK(video.x0 >= 1920 - 222 * hud.scale());
        CHECK(video.y0 >= 0);
        CHECK(video.y1 <= frame.y1);

        // No video texture in VfsResources. The frame itself must draw, not just the tab.
        render::UiDrawList list;
        window.draw(list, 0);
        bool frame_drawn = false;
        for (const auto& vertex : list.vertices) {
            frame_drawn |= vertex.x >= video.x1;
        }
        CHECK(frame_drawn);
    }
}

TEST_CASE("hud: command buttons, script navigator state and the casualty box" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto mount = vfs::DirectoryMount::open(std::filesystem::path(std::getenv("OE_GAME_DIR")) / "Data");
    REQUIRE(mount.ok());
    vfs::Vfs v;
    v.add_mount("base", std::move(*mount));
    VfsResources res(v);
    ui::HudDialogs d;
    d.navigator = dialog(v, "UI/Game/Navigator/navigator.xml");
    d.infobar = dialog(v, "UI/Game/InfoBar/infobar.xml");
    d.radar = dialog(v, "UI/Game/radar/radar.xml");
    d.basewindow = dialog(v, "UI/Game/BaseWindow/basewindow.xml");
    d.vehicle_browser = dialog(v, "UI/Game/VehicleBrowser/VehicleBrowser.xml");
    ui::Hud hud(std::move(d), res, nullptr);
    using P = ui::Hud::Part;

    // Three commands: their buttons show, the rest of the grid stays empty.
    ui::HudData data;
    for (const char* icon : {"moveto", "entercar", "nonexistent"}) {
        ui::HudData::Command c;
        const std::string base = std::string("UI/Game/Icons/Commands/") + icon;
        c.images = {base + "_normal.dds", base + "_over.dds", base + "_mousedown.dds", base + "_disable.dds"};
        data.commands.push_back(c);
    }
    data.commands[1].enabled = false;
    ui::HudInput in;
    hud.update(in, data, 1024, 768);
    const auto b0 = hud.command_rect(0);
    REQUIRE(b0.width() > 0);
    CHECK(hud.command_rect(1).x0 > b0.x0); // five per row, left to right

    // The pointer over the first button: hovered (the status line names it).
    in.mouse_x = (b0.x0 + b0.x1) / 2;
    in.mouse_y = (b0.y0 + b0.y1) / 2;
    hud.update(in, data, 1024, 768);
    CHECK(hud.hovered_command() == 0);
    CHECK(hud.captures_mouse());
    // A click picks it.
    in.left_pressed = in.left_down = true;
    hud.update(in, data, 1024, 768);
    in.left_pressed = in.left_down = false;
    in.left_released = true;
    CHECK(hud.update(in, data, 1024, 768).command == 0);
    in.left_released = false;
    // A disabled command takes no click.
    const auto b1 = hud.command_rect(1);
    in.mouse_x = (b1.x0 + b1.x1) / 2;
    in.mouse_y = (b1.y0 + b1.y1) / 2;
    in.left_pressed = in.left_down = true;
    hud.update(in, data, 1024, 768);
    in.left_pressed = in.left_down = false;
    in.left_released = true;
    CHECK(hud.update(in, data, 1024, 768).command == -1);
    in.left_released = false;
    // An empty slot of the grid is not a button: no command.
    const auto b4 = hud.command_rect(4);
    in.mouse_x = (b4.x0 + b4.x1) / 2;
    in.mouse_y = (b4.y0 + b4.y1) / 2;
    hud.update(in, data, 1024, 768);
    CHECK(hud.hovered_command() == -1);

    // More commands than one row: each has its cell, row after row (KH's alarm desks show 15).
    {
        const auto three = data.commands;
        data.commands.assign(12, three[0]);
        hud.update(in, data, 1024, 768);
        const auto first = hud.command_rect(0), sixth = hud.command_rect(5), last = hud.command_rect(11);
        REQUIRE(last.width() > 0);
        CHECK(sixth.y0 > first.y0);
        CHECK(sixth.x0 == doctest::Approx(first.x0));
        CHECK(last.y0 > sixth.y0);
        in.mouse_x = (last.x0 + last.x1) / 2;
        in.mouse_y = (last.y0 + last.y1) / 2;
        hud.update(in, data, 1024, 768);
        hud.update(in, data, 1024, 768);
        CHECK(hud.hovered_command() == 11);
        data.commands = three;
        hud.update(in, data, 1024, 768);
    }

    // Equipment: cell 0 becomes the Equip button and the commands move one cell on;
    // Equip shows the equipment from the second cell (buttonEqu0) instead.
    {
        auto click = [&](const render::UiRect& r) {
            in.mouse_x = (r.x0 + r.x1) / 2;
            in.mouse_y = (r.y0 + r.y1) / 2;
            in.left_pressed = in.left_down = true;
            hud.update(in, data, 1024, 768);
            in.left_pressed = in.left_down = false;
            in.left_released = true;
            const ui::HudEvents ev = hud.update(in, data, 1024, 768);
            in.left_released = false;
            return ev;
        };
        ui::HudData::Command item;
        item.images = data.commands[0].images;
        data.equipment = {item, item};
        const std::string get = "UI/Game/Icons/Commands/get";
        data.equip_images = {get + "_normal.dds", get + "_over.dds", get + "_mousedown.dds", get + "_disable.dds"};
        data.selection_key = 7;
        hud.update(in, data, 1024, 768);
        CHECK(click(hud.command_rect(1)).command == 0); // the first command, one cell on
        CHECK_FALSE(hud.equipment_open());
        auto ev = click(hud.command_rect(0));           // Equip
        CHECK(ev.command == -1);
        CHECK(hud.equipment_open());
        CHECK(hud.equipment_rect(0).x0 == doctest::Approx(hud.command_rect(1).x0));
        CHECK(click(hud.equipment_rect(1)).equipment == 1);
        CHECK(click(hud.command_rect(2)).command == -1); // the commands are hidden meanwhile
        CHECK(hud.equipment_open());
        // Another unit selected: the commands again.
        data.selection_key = 8;
        hud.update(in, data, 1024, 768);
        CHECK_FALSE(hud.equipment_open());
        click(hud.command_rect(0));
        CHECK(hud.equipment_open());
        click(hud.command_rect(0)); // Equip again closes it
        CHECK_FALSE(hud.equipment_open());
        data.equipment.clear();
        hud.update(in, data, 1024, 768);
    }

    // Scripts: a disabled navigator takes no clicks; a hidden one is not there.
    data.navigator_disabled = true;
    in.mouse_x = (b0.x0 + b0.x1) / 2;
    in.mouse_y = (b0.y0 + b0.y1) / 2;
    in.left_pressed = in.left_down = true;
    hud.update(in, data, 1024, 768);
    in.left_pressed = in.left_down = false;
    in.left_released = true;
    CHECK(hud.update(in, data, 1024, 768).command == -1);
    in.left_released = false;
    data.navigator_disabled = false;
    data.navigator_hidden = true;
    hud.update(in, data, 1024, 768);
    CHECK(hud.screen_rect(P::Navigator).width() == 0);
    data.navigator_hidden = false;
    // OpenNavigator opens a collapsed navigator.
    hud.set_collapsed(P::Navigator, true);
    data.navigator_open_requests = 1;
    hud.update(in, data, 1024, 768);
    CHECK_FALSE(hud.collapsed(P::Navigator));

    // A command's cursor is drawn at the pointer over the world, not over the HUD.
    data.cursor = "mod:UI/Game/Icons/Cursor/sendto.dds";
    in.mouse_x = 500;
    in.mouse_y = 400;
    hud.update(in, data, 1024, 768);
    CHECK_FALSE(hud.captures_mouse());
    render::UiDrawList with, without;
    hud.draw(with, 0);
    data.cursor.clear();
    hud.update(in, data, 1024, 768);
    hud.draw(without, 0);
    REQUIRE(with.vertices.size() == without.vertices.size() + 4);
    const auto& tip = with.vertices[without.vertices.size()];
    CHECK(tip.x == in.mouse_x);
    CHECK(tip.y == in.mouse_y);

    // The casualty box: drawn only while there is a casualty.
    render::UiDrawList none, casualty;
    hud.draw(none, 0);
    data.casualty = ui::HudData::Casualty{0.4f, false, false};
    data.real_time = 1.25;
    hud.update(in, data, 1024, 768);
    hud.draw(casualty, 0);
    CHECK(casualty.vertices.size() > none.vertices.size());

    // The personnel carrier has six crew seats and four places for detainees.
    data.casualty.reset();
    data.selection.emplace();
    data.passengers.resize(6);
    data.transports.resize(4);
    auto& officer = data.passengers.front();
    officer.person = 17;
    officer.name = "Officer";
    officer.health = 0.5f;
    data.transports.front().person = 18;
    data.transports.front().name = "Suspect";
    hud.update(in, data, 1024, 768);
    render::UiDrawList occupied, empty;
    hud.draw(occupied, 0);
    const auto info = hud.screen_rect(P::Infobar);
    const auto click_seat = [&](float x) {
        in.mouse_x = info.x0 + x;
        in.mouse_y = info.y0 + 44;
        in.left_down = in.left_pressed = true;
        hud.update(in, data, 1024, 768);
        in.left_down = in.left_pressed = false;
        in.left_released = true;
        const auto ev = hud.update(in, data, 1024, 768);
        in.left_released = false;
        return ev.disembark;
    };
    CHECK(click_seat(158) == 17);
    CHECK(hud.tooltip() == "Officer");
    CHECK(click_seat(276) == 0);
    CHECK(hud.tooltip() == "Suspect");
    CHECK(click_seat(195) == 0);
    CHECK(hud.tooltip().empty());
    officer = {};
    data.transports.front() = {};
    hud.update(in, data, 1024, 768);
    hud.draw(empty, 0);
    CHECK(occupied.vertices.size() == empty.vertices.size() + 8); // two health bars
    data.passengers.clear();
    data.transports.clear();
    hud.update(in, data, 1024, 768);
    render::UiDrawList no_seats;
    hud.draw(no_seats, 0);
    CHECK(empty.vertices.size() == no_seats.vertices.size() + 40);
}

TEST_CASE("hud: the collapsed message window leaves the middle of a wide screen to the world" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    // Its picture (1024 x 512) is shorter than its element (768): the pointer below the
    // picture is not over it, as it is not drawn there.
    auto mount = vfs::DirectoryMount::open(std::filesystem::path(std::getenv("OE_GAME_DIR")) / "Data");
    REQUIRE(mount.ok());
    vfs::Vfs v;
    v.add_mount("base", std::move(*mount));
    VfsResources res(v);
    ui::HudDialogs d;
    d.navigator = dialog(v, "UI/Game/Navigator/navigator.xml");
    d.radar = dialog(v, "UI/Game/radar/radar.xml");
    d.basewindow = dialog(v, "UI/Game/BaseWindow/basewindow.xml");
    ui::Hud hud(std::move(d), res, nullptr);
    ui::HudData data;
    ui::HudInput in;
    for (float y = 200; y < 1300; y += 50) {
        in.mouse_x = 1323;
        in.mouse_y = y;
        hud.update(in, data, 2940, 1625);
        CHECK_MESSAGE(!hud.captures_mouse(), "y " << y);
    }
}

TEST_CASE("hud: every base game UI dialog, text table and unit reads" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto mount = vfs::DirectoryMount::open(std::filesystem::path(std::getenv("OE_GAME_DIR")) / "Data");
    REQUIRE(mount.ok());
    vfs::Vfs v;
    v.add_mount("base", std::move(*mount));
    const codec::legacy::FileReader read = [&v](const std::string& p) -> std::optional<Bytes> {
        auto d = v.read(p);
        return d ? std::optional<Bytes>(std::move(*d)) : std::nullopt;
    };
    std::size_t dialogs = 0, failed = 0;
    const auto files = v.list();
    for (const auto& rel : files) {
        const std::string folded = vfs::fold_case(rel);
        if (!folded.starts_with("ui/") || !folded.ends_with(".xml")) {
            continue;
        }
        auto data = v.read(rel);
        REQUIRE(data.ok());
        auto d = codec::legacy::read_ui_dialog(*data, read);
        if (!d) {
            // Style sheets and a few other files are not dialogs.
            if (d.error().message.find("no <dialog>") == std::string::npos) {
                ++failed;
                MESSAGE(rel << ": " << d.error().message);
            }
            continue;
        }
        ++dialogs;
    }
    MESSAGE(dialogs << " dialogs");
    CHECK(dialogs > 50);
    CHECK(failed == 0);

    std::vector<std::string> warnings;
    const auto strings = codec::legacy::load_string_tables(read, "us", &warnings);
    CHECK(strings.entries.size() > 1000);
    CHECK(strings.text("ID_TOOLTIP_PAUSE") != "ID_TOOLTIP_PAUSE");
    const auto units = codec::legacy::load_unit_catalog(files, read, &warnings);
    CHECK(units.units.size() > 30);
    for (const auto& w : warnings) {
        MESSAGE(w);
    }
}
