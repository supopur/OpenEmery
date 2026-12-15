// The original's HUD dialogs read, lay out and place as the base game shows them
// at 1024 x 768. Needs OE_GAME_DIR; skipped otherwise.

#include "oe/codec/image/dds.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/codec/legacy/ui.hpp"
#include "oe/render/texture_decode.hpp"
#include "oe/ui/hud.hpp"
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
