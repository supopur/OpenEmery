// The supervisor window (oe/ui/supervisor.hpp): which clip plays and which wait, where a clip's file is
// found, and the window's place, button and picture on a copy of the original's supervisor.xml.
#include "oe/codec/legacy/ui.hpp"
#include "oe/ui/supervisor.hpp"

#include <doctest/doctest.h>

#include <map>
#include <set>
#include <string>
#include <vector>

namespace {

using namespace oe;

constexpr std::uint32_t kVideoTexture = 9;

class TestResources final : public ui::UiResources {
  public:
    enum class Background { Normal, Oversized, Missing };
    explicit TestResources(Background background = Background::Normal) {
        add("tab", 13, 77, 2);
        add("video", 160, 120, kVideoTexture);
        if (background == Background::Missing) {
            return;
        }
        if (background == Background::Oversized) {
            add("bg", 512, 256, 1);
            return;
        }
        // The background: 256 x 256, of which the top left 222 x 161 is seen (as the original's).
        std::vector<std::uint8_t> rgba(256 * 256 * 4, 0);
        for (int y = 0; y < 161; ++y) {
            for (int x = 0; x < 222; ++x) {
                rgba[static_cast<std::size_t>(y * 256 + x) * 4 + 3] = 255;
            }
        }
        ui::UiImage bg;
        bg.set_alpha_from_rgba(rgba.data(), 256, 256);
        bg.texture = 1;
        images_.emplace("bg", std::move(bg));
    }
    const ui::UiImage* image(const std::string& path) override {
        const auto it = images_.find(path);
        return it == images_.end() ? nullptr : &it->second;
    }
    const render::UiFont* font(const std::string&) override { return nullptr; }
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
    model::StringTable strings_;
};

// UI/Game/Supervisor/supervisor.xml of the base game, with test pictures.
const char* kSupervisor = R"(<?xml version="1.0" ?>
<dialog version="1" id="supervisor" width="222" height="161" >
  <button id = "btnOpenClose" x="0" y="42" width="13" height="77">
    <normal image = "tab" />
  </button>
  <staticbitmap id="supervisor" image="base:Textures/Buffer/supervisor.dds" x="39" y="20" width="160" height="120" fullsize="false" roundscreencoordinates="true"/>
  <staticbitmap id="background" image="bg" width="1024" height="768"/>
</dialog>)";

ui::SupervisorWindow make_window(TestResources& res, int button_x = 0) {
    const std::string xml = kSupervisor;
    Bytes bytes(xml.begin(), xml.end());
    auto d = codec::legacy::read_ui_dialog(bytes, {});
    REQUIRE(d.ok());
    d->root.children.front().x = button_x;
    return ui::SupervisorWindow(std::move(*d), res);
}

ui::HudInput pointer(float x, float y) {
    ui::HudInput in;
    in.mouse_x = x;
    in.mouse_y = y;
    return in;
}

void click(ui::SupervisorWindow& w, float x, float y) {
    ui::HudInput in = pointer(x, y);
    in.left_down = in.left_pressed = true;
    w.update(in, 1, 1024, 600);
    in.left_down = in.left_pressed = false;
    in.left_released = true;
    w.update(in, 1, 1024, 600);
}

// Files of a made-up base game and a mod over it.
struct Files {
    std::set<std::string> base, mod;
    ui::SupervisorFileExists exists() const {
        return [this](const std::string& path) {
            if (path.rfind("base:", 0) == 0) {
                return base.count(path.substr(5)) > 0;
            }
            if (path.rfind("mod:", 0) == 0) {
                const std::string p = path.substr(4);
                return base.count(p) > 0 || mod.count(p) > 0;
            }
            return false;
        };
    }
};

} // namespace

TEST_CASE("supervisor clips wait for the one that plays") {
    ui::SupervisorQueue q;
    q.push({"A"});
    q.push({"B"});
    q.push({""}); // ignored
    CHECK(q.waiting() == 2);
    auto first = q.next(false);
    REQUIRE(first);
    CHECK(first->name == "A");
    CHECK(first->seconds == doctest::Approx(6)); // a picture's default
    CHECK_FALSE(q.next(false));                  // A still plays
    REQUIRE(q.current());
    CHECK(q.current()->name == "A");
    auto second = q.next(true);
    REQUIRE(second);
    CHECK(second->name == "B");
    CHECK_FALSE(q.next(true));
    CHECK(q.current() == nullptr);
    CHECK(q.waiting() == 0);
}

TEST_CASE("supervisor queue drops the oldest waiting clip beyond its limit") {
    ui::SupervisorSettings s;
    s.max_waiting = 2;
    ui::SupervisorQueue q(s);
    q.push({"A"});
    REQUIRE(q.next(false));
    q.push({"B"});
    q.push({"C", 2.5f});
    q.push({"D"});
    CHECK(q.waiting() == 2);
    auto next = q.next(true);
    REQUIRE(next);
    CHECK(next->name == "C");
    CHECK(next->seconds == doctest::Approx(2.5f)); // its own time is kept
    q.clear();
    CHECK(q.current() == nullptr);
    CHECK(q.waiting() == 0);
}

TEST_CASE("supervisor queue without waiting cuts the playing clip off") {
    ui::SupervisorSettings s;
    s.queue = false;
    ui::SupervisorQueue q(s);
    q.push({"A"});
    REQUIRE(q.next(false));
    q.push({"B"});
    q.push({"C"});
    auto next = q.next(false);
    REQUIRE(next);
    CHECK(next->name == "C"); // B never played
    CHECK_FALSE(q.next(false));
}

TEST_CASE("supervisor clip files: keys, paths, a mod's own language and pictures") {
    Files f;
    f.base = {"Lang/us/Supervisor/ID_SUPERV_EVENT09.mpg", "Lang/us/Supervisor/ID_SUPERV_EVENT21.mpg"};
    f.mod = {"Lang/de/Supervisor/ID_SUPERV_EVENT21.mpg", "Supervisor/ID_SUPERV_EVENT_D01.mpg",
             "Lang/de/Melder/EVENT_FEU1.mpg", "Pictures/pager.png", "Supervisor/MY_CALL.png"};
    const auto exists = f.exists();
    CHECK(ui::find_supervisor_file("ID_SUPERV_EVENT09", "us", exists) == "mod:Lang/us/Supervisor/ID_SUPERV_EVENT09.mpg");
    // KH's own German clip wins over the base game's English one of the same key.
    CHECK(ui::find_supervisor_file("ID_SUPERV_EVENT21", "us", exists) == "mod:Lang/de/Supervisor/ID_SUPERV_EVENT21.mpg");
    // BFERF keeps event clips in Supervisor/.
    CHECK(ui::find_supervisor_file("ID_SUPERV_EVENT_D01", "us", exists) == "mod:Supervisor/ID_SUPERV_EVENT_D01.mpg");
    // A path without its extension (Mission::PlayComment in KH).
    CHECK(ui::find_supervisor_file("mod:Lang/de/Melder/EVENT_FEU1", "us", exists) == "mod:Lang/de/Melder/EVENT_FEU1.mpg");
    CHECK(ui::find_supervisor_file("mod:Lang\\de\\Melder\\EVENT_FEU1.mpg", "us", exists) ==
          "mod:Lang/de/Melder/EVENT_FEU1.mpg");
    CHECK(ui::find_supervisor_file("lang:Supervisor/ID_SUPERV_EVENT09", "us", exists) ==
          "mod:Lang/us/Supervisor/ID_SUPERV_EVENT09.mpg");
    // Pictures (OEUI::ShowSupervisor), by path or by key.
    CHECK(ui::find_supervisor_file("Pictures/pager.png", "us", exists) == "mod:Pictures/pager.png");
    CHECK(ui::find_supervisor_file("MY_CALL", "us", exists) == "mod:Supervisor/MY_CALL.png");
    CHECK(ui::is_supervisor_picture("mod:Pictures/pager.PNG"));
    CHECK_FALSE(ui::is_supervisor_picture("mod:Supervisor/ID_SUPERV_EVENT09.mpg"));
    // Nothing found, an unknown device, nothing asked.
    CHECK(ui::find_supervisor_file("ID_SUPERV_NONE", "us", exists).empty());
    CHECK(ui::find_supervisor_file("mod:Pictures/missing.png", "us", exists).empty());
    CHECK(ui::find_supervisor_file("http://example/x.mpg", "us", exists).empty());
    CHECK(ui::find_supervisor_file("", "us", exists).empty());
}

TEST_CASE("supervisor window sits above the info bar at the right edge and collapses to its tab") {
    TestResources res;
    ui::SupervisorWindow w = make_window(res);
    REQUIRE_FALSE(w.empty());
    w.show_picture("video", 160, 120);
    w.update(pointer(-1, -1), 1, 1024, 600);
    CHECK(w.frame_rect() == render::UiRect{802, 439, 1024, 600});
    CHECK(w.button_rect() == render::UiRect{802, 481, 815, 558});
    CHECK_FALSE(w.captures_mouse());

    w.update(pointer(900, 500), 1, 1024, 600);
    CHECK(w.captures_mouse());

    click(w, 808, 520);
    CHECK(w.collapsed());
    CHECK(w.button_rect() == render::UiRect{1011, 481, 1024, 558}); // only the tab is on screen
    click(w, 1015, 520);
    CHECK_FALSE(w.collapsed());

    // Twice the size: the same place, scaled from the corner.
    w.update(pointer(-1, -1), 2, 2048, 1200);
    CHECK(w.frame_rect() == render::UiRect{1604, 878, 2048, 1200});
}

TEST_CASE("supervisor window anchors the clipped dialog even with oversized or missing artwork") {
    using Background = TestResources::Background;
    for (const auto background : {Background::Oversized, Background::Missing}) {
        TestResources res(background);
        // Pager layouts can put the button well inside the frame.
        ui::SupervisorWindow w = make_window(res, 90);
        w.show_picture("video", 160, 120);
        w.update(pointer(900, 500), 1, 1024, 600);
        CHECK(w.frame_rect() == render::UiRect{802, 439, 1024, 600});
        CHECK(w.screen_rect() == render::UiRect{841, 459, 1001, 579});
        CHECK(w.captures_mouse());
        w.update(pointer(900, 620), 1, 1024, 600);
        CHECK_FALSE(w.captures_mouse()); // the clipped background must not take the info bar's clicks
        click(w, 898, 520);
        REQUIRE(w.collapsed());
        const auto tab = w.button_rect();
        CHECK(tab == render::UiRect{1011, 481, 1024, 558});
        CHECK(w.frame_rect() == tab);
        CHECK(w.screen_rect().empty());
        w.update(pointer(970, 500), 1, 1024, 600);
        CHECK_FALSE(w.captures_mouse());
        render::UiDrawList list;
        w.draw(list, 0);
        REQUIRE_FALSE(list.empty());
        for (const auto& v : list.vertices) {
            CHECK(v.x >= tab.x0);
            CHECK(v.x <= tab.x1);
            CHECK(v.y >= tab.y0);
            CHECK(v.y <= tab.y1);
        }
        click(w, 1015, 520);
        CHECK_FALSE(w.collapsed());
        CHECK_FALSE(w.screen_rect().empty());
    }
}

TEST_CASE("supervisor window clears the page's info tab and fits the available right edge") {
    TestResources res;
    ui::Hud hud({}, res, nullptr);
    ui::SupervisorWindow w = make_window(res);
    w.set_collapsed(true);
    w.queue().push({"ID_SUPERV_EVENT09"});
    REQUIRE(w.next(false));
    w.show_picture("video", 160, 120);
    const auto place = [&](ui::Hud::Bar bar) {
        hud.set_bar(bar);
        hud.update({}, {}, 1920, 1080);
        w.update(pointer(-1, -1), hud);
        CHECK(w.frame_rect().x1 == doctest::Approx(1920));
    };

    place({{}, {1496, 872, 1920, 1080}, {}, 18});
    CHECK(w.frame_rect().y1 == doctest::Approx(854));
    CHECK(w.frame_rect().width() == doctest::Approx(222 * hud.scale()));
    place({{}, {1496, 1080, 1920, 1080}, {}, 18}); // folded, tab still visible
    CHECK(w.frame_rect().y1 == doctest::Approx(1062));
    place({}); // nothing selected
    CHECK(w.frame_rect().y1 == doctest::Approx(1080));

    hud.set_ui_scale(1.5f);
    place({{}, {1284, 768, 1920, 1080}, {1410, 0, 1920, 580}, 27});
    CHECK(w.frame_rect().y0 == doctest::Approx(580));
    CHECK(w.frame_rect().y1 == doctest::Approx(741));
    CHECK(w.frame_rect().width() == doctest::Approx(222));
    CHECK(w.screen_rect() == render::UiRect{1737, 600, 1897, 720});
    CHECK(w.button_rect().x0 == doctest::Approx(1698));

    // No free pixels between panels: do not cover either one or lose the playing clip.
    place({{}, {1284, 768, 1920, 1080}, {1410, 0, 1920, 741}, 27});
    w.update(pointer(1800, 670), hud);
    CHECK_FALSE(w.captures_mouse());
    render::UiDrawList list;
    w.draw(list, 0);
    CHECK(list.empty());
    place({});
    CHECK_FALSE(w.screen_rect().empty());
    CHECK(w.queue().current() != nullptr);
}

TEST_CASE("supervisor window shows a clip's picture over its screen and opens for it") {
    TestResources res;
    ui::SupervisorWindow w = make_window(res);
    const auto check_hidden = [&] {
        w.update(pointer(900, 500), 1, 1024, 600);
        CHECK_FALSE(w.captures_mouse());
        CHECK(w.frame_rect().empty());
        CHECK(w.button_rect().empty());
        CHECK(w.screen_rect().empty());
        render::UiDrawList idle;
        w.draw(idle, 0);
        CHECK(idle.empty());
    };
    check_hidden();
    w.set_collapsed(true);
    w.queue().push({"ID_SUPERV_EVENT09"});
    auto clip = w.next(false);
    REQUIRE(clip);
    CHECK_FALSE(w.collapsed()); // opened by itself

    check_hidden(); // still decoding the first picture, or no file for this clip
    w.show_picture("video", 160, 120);
    w.update(pointer(900, 500), 1, 1024, 600);
    CHECK(w.captures_mouse());
    CHECK(w.screen_rect() == render::UiRect{841, 459, 1001, 579});
    render::UiDrawList list;
    w.draw(list, 0);
    bool video = false;
    for (const auto& b : list.batches) {
        video |= b.texture == kVideoTexture;
    }
    CHECK(video);
    // The 1024 x 768 background is cut at the dialog's size: nothing drawn outside the window.
    for (const auto& v : list.vertices) {
        CHECK(v.x >= 802 - 0.01f);
        CHECK(v.y >= 439 - 0.01f);
        CHECK(v.x <= 1024 + 0.01f);
        CHECK(v.y <= 600 + 0.01f);
    }

    CHECK_FALSE(w.next(true));
    w.show_picture({}, 0, 0);
    CHECK_FALSE(w.captures_mouse());
    check_hidden();
}
