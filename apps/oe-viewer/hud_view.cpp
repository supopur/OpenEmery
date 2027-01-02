#include "hud_view.hpp"
#include "oe/ui/event_names.hpp"

#include "contamination_view.hpp"
#include "engine_data.hpp"
#include "page_view.hpp"
#include "supervisor_view.hpp"

#include "oe/render/math.hpp"
#include "system_font.hpp"

#include "oe/server/mod_config.hpp"

#include "oe/codec/legacy/fonts.hpp"
#include "oe/codec/legacy/prototype_source.hpp"
#include "oe/codec/legacy/ui.hpp"
#include "oe/codec/legacy/units.hpp"
#include "oe/codec/legacy/xml.hpp"
#include "oe/codec/native/mod_info.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/render/texture_decode.hpp"
#include "oe/ui/livery.hpp"

#include <algorithm>
#include <chrono>
#include <numbers>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace oe::viewer {

// Pictures and fonts for the HUD, uploaded on first use (not sRGB: the HUD is
// drawn after tone mapping, in the colours the art was made in).
class HudResources final : public ui::UiResources {
  public:
    HudResources(AssetLoader& loader, drivers::Renderer& renderer) : loader_(loader), renderer_(renderer) {}

    int squad_type(const std::string& prototype) {
        const codec::legacy::FileReader read = [this](const std::string& p) { return loader_.read(p); };
        const auto data = codec::legacy::prototype_data(read, prototype, {});
        return data.unit && data.unit->person ? data.unit->person->squad_type : 0;
    }

    // The strip a prototype names (kLiveryKey), else the one beside its picture; and ui::light_livery().
    std::pair<std::string, bool> livery(const std::string& prototype) {
        const codec::legacy::FileReader read = [this](const std::string& p) { return loader_.read(p); };
        std::string beside = codec::native::unit_picture_path(prototype);
        beside.insert(beside.size() - 4, "_livery");
        const auto tree = codec::legacy::read_prototype_tree(read, prototype);
        for (const std::string& path : {tree ? codec::legacy::prototype_livery(*tree) : std::string(), beside}) {
            if (const auto strip = path.empty() ? std::nullopt : interface_picture(loader_, path)) {
                return {"mod:" + path, ui::light_livery(*strip)};
            }
        }
        return {};
    }

    const ui::UiImage* image(const std::string& path) override {
        // Every frame asks for the same paths: found by the path as written, without
        // making strings; the folded key only on the first request.
        if (auto it = by_path_.find(std::string_view(path)); it != by_path_.end()) {
            return it->second;
        }
        const ui::UiImage* found = load_image(path);
        by_path_.emplace(path, found);
        return found;
    }

    const ui::UiImage* load_image(const std::string& path) {
        const std::string key = asset_key(path);
        if (auto it = images_.find(key); it != images_.end()) {
            return it->second.get();
        }
        std::unique_ptr<ui::UiImage> out;
        if (auto rgba = load_rgba(path)) {
            if (auto tex = renderer_.create_texture(*rgba, false)) {
                out = std::make_unique<ui::UiImage>();
                out->set_alpha_from_rgba(rgba->rgba.data(), static_cast<int>(rgba->width),
                                         static_cast<int>(rgba->height));
                out->texture = *tex;
            } else {
                loader_.warn("hud: " + path + ": " + tex.error().message);
            }
        }
        return (images_[key] = std::move(out)).get();
    }

    const render::UiFont* font(const std::string& path) override {
        if (auto it = fonts_by_path_.find(std::string_view(path)); it != fonts_by_path_.end()) {
            return it->second;
        }
        const render::UiFont* found = load_font(path);
        fonts_by_path_.emplace(path, found);
        return found;
    }

    const render::UiFont* load_font(const std::string& path) {
        const std::string key = asset_key(path);
        if (auto it = fonts_.find(key); it != fonts_.end()) {
            return it->second.get();
        }
        std::unique_ptr<render::UiFont> out;
        const auto def = loader_.read(path + ".def");
        auto font = def ? codec::legacy::read_def(*def) : Result<model::BitmapFont>(make_error("not found"));
        std::optional<model::BitmapFont> system;
        if (font) {
            if (const auto pixels = load_rgba(path + ".dds")) {
                system = system_font(*font, *pixels);
            }
            if (system && std::getenv("OE_VIEWER_VERBOSE")) {
                std::uint32_t h = 0, w = 0;
                if (const model::Glyph* g = system->find(U'H')) {
                    h = g->height, w = g->width;
                }
                std::fprintf(stderr, "font %s: H cell %u x %u, original %u x %u\n", path.c_str(), w / 2, h / 2,
                             font->find(U'H')->width, font->find(U'H')->height);
            }
        }
        if (!font) {
            loader_.warn("hud: font " + path + ": " + font.error().message);
        } else if (system && system->atlas) {
            if (auto tex = renderer_.create_texture(*system->atlas, false)) {
                const std::uint32_t w = system->atlas->width, h = system->atlas->height;
                system->atlas.reset(); // the GPU has the pixels now
                out = std::make_unique<render::UiFont>(std::move(*system), *tex, w, h,
                                                       static_cast<float>(kSystemFontDensity));
            } else {
                loader_.warn("hud: font " + path + ": " + tex.error().message);
            }
        } else if (const ui::UiImage* atlas = load_image(path + ".dds")) { // no system font
            out = std::make_unique<render::UiFont>(std::move(*font), atlas->texture,
                                                   static_cast<std::uint32_t>(atlas->width),
                                                   static_cast<std::uint32_t>(atlas->height));
        } else {
            loader_.warn("hud: font " + path + ": no .dds picture");
        }
        return (fonts_[key] = std::move(out)).get();
    }

    const model::StringTable& strings() override { return strings_; }
    model::StringTable& table() { return strings_; }

  private:
    std::optional<model::Image> load_rgba(const std::string& path) {
        const auto t = loader_.texture(path);
        if (!t || !t->ok()) {
            return std::nullopt;
        }
        if (t->image) {
            return *t->image;
        }
        model::Image img = t->picture();
        if (!img.valid()) {
            loader_.warn("hud: cannot decode " + path);
            return std::nullopt;
        }
        return img;
    }

    AssetLoader& loader_;
    drivers::Renderer& renderer_;
    std::unordered_map<std::string, std::unique_ptr<ui::UiImage>> images_;
    std::unordered_map<std::string, std::unique_ptr<render::UiFont>> fonts_;
    std::unordered_map<std::string, const ui::UiImage*, model::StringTable::Hash, std::equal_to<>> by_path_;
    std::unordered_map<std::string, const render::UiFont*, model::StringTable::Hash, std::equal_to<>> fonts_by_path_;
    model::StringTable strings_;
};

namespace {

std::string map_stem(const std::string& map_path) {
    std::string p = map_path;
    if (const auto colon = p.find(':'); colon != std::string::npos && colon < 6) {
        p = p.substr(colon + 1);
    }
    if (const auto dot = p.rfind('.'); dot != std::string::npos) {
        p = p.substr(0, dot);
    }
    return p;
}

// What free play's score shows at the start: Endless Game begins at 100 and adds each task's
// points (`090708`, `090734`); where the 100 comes from is **unknown** (no file has it).
constexpr std::int32_t kScoreStart = 100;

// The question or notice a mission puts over the screen: fractions of the screen, and colours.
constexpr float kNoticeLeft = .25f, kNoticeTop = .31f, kNoticeRight = .75f, kNoticeBottom = .69f;
constexpr float kNoticeInset = .02f;    // of the question from the box's sides
constexpr float kNoticeTextTop = .32f, kNoticeTextBottom = .56f;
constexpr float kNoticeButtonTop = .58f, kNoticeButtonBottom = .66f, kNoticeButtonWidth = .18f;
constexpr float kOkAloneLeft = .41f, kOkLeft = .30f, kCancelLeft = .52f;
constexpr std::uint32_t kNoticeShade = 0x88000000u, kNoticeColour = 0xff32251au;
constexpr std::uint32_t kNoticeButtonColour = 0xff644525u, kNoticeButtonOverColour = 0xffa47439u;

ui::TaskStatus task_status(sim::TaskState s) {
    switch (s) {
    case sim::TaskState::Open:
        return ui::TaskStatus::Open;
    case sim::TaskState::Complete:
        return ui::TaskStatus::Complete;
    case sim::TaskState::Failed:
        break;
    }
    return ui::TaskStatus::Failed;
}

} // namespace

namespace {

// The original's options menu, or nothing with a note.
std::unique_ptr<ui::OptionsMenu> load_options_menu(AssetLoader& loader, ui::UiResources& resources) {
    static constexpr const char* kPath = "mod:UI/Game/MainMenu/Options/optionsmenu.xml";
    const codec::legacy::FileReader read = [&loader](const std::string& p) { return loader.read(p); };
    const auto bytes = loader.read(kPath);
    if (!bytes) {
        loader.warn(std::string("options: ") + kPath + " not found");
        return nullptr;
    }
    auto dialog = codec::legacy::read_ui_dialog(*bytes, read);
    if (!dialog) {
        loader.warn(std::string("options: ") + kPath + ": " + dialog.error().message);
        return nullptr;
    }
    auto menu = std::make_unique<ui::OptionsMenu>(std::move(*dialog), resources);
    if (!menu->valid()) {
        loader.warn(std::string("options: ") + kPath + " lacks the pieces the menu is built from");
        return nullptr;
    }
    return menu;
}

} // namespace

bool run_options_screen(AssetLoader& loader, drivers::Renderer& renderer, const std::string& screenshot,
                        std::uint32_t width, std::uint32_t height, float pointer_x, float pointer_y) {
    HudResources resources(loader, renderer);
    const codec::legacy::FileReader read = [&loader](const std::string& p) { return loader.read(p); };
    std::vector<std::string> warnings;
    resources.table() = codec::legacy::load_string_tables(read, "us", &warnings);
    const std::unique_ptr<ui::OptionsMenu> menu = load_options_menu(loader, resources);
    if (!menu) {
        return true; // nothing to show: go on to the game
    }
    const auto log = [](const std::string& text) { std::fprintf(stderr, "options: %s\n", text.c_str()); };
    const std::filesystem::path folder = mod_settings_folder();
    menu->set_settings(server::load_mod_config(loader.vfs(), folder, log), false);

    render::UiDrawList ui_list;
    render::FrameParams frame;
    const render::DrawList nothing;
    ui::HudInput in;
    bool was_down = false;
    const auto draw_menu = [&](float w, float h) {
        ui_list.clear();
        menu->draw(ui_list, w, h, 0);
        frame.ui = &ui_list;
    };
    if (!screenshot.empty()) {
        in.mouse_x = pointer_x;
        in.mouse_y = pointer_y;
        menu->update(in, static_cast<float>(width), static_cast<float>(height));
        draw_menu(static_cast<float>(width), static_cast<float>(height));
        const auto image = renderer.draw_to_image(frame, nothing, width, height);
        if (!image) {
            std::fprintf(stderr, "options: %s\n", image.error().message.c_str());
            return false;
        }
        const auto png = codec::image::write_png(*image);
        std::ofstream out(std::filesystem::path(std::u8string(screenshot.begin(), screenshot.end())),
                          std::ios::binary);
        if (png) {
            out.write(reinterpret_cast<const char*>(png->data()), static_cast<std::streamsize>(png->size()));
        }
        std::fprintf(stderr, png && out ? "wrote %s\n" : "cannot write %s\n", screenshot.c_str());
        return true;
    }
    for (;;) {
        drivers::InputFrame input;
        renderer.poll_input(input);
        if (input.quit) {
            return false;
        }
        std::uint32_t w = 0, h = 0;
        renderer.drawable_size(w, h);
        in.mouse_x = input.mouse_x;
        in.mouse_y = input.mouse_y;
        in.left_down = input.left_button;
        in.left_pressed = input.left_pressed || (input.left_button && !was_down);
        in.left_released = !input.left_button && (was_down || input.left_pressed);
        was_down = input.left_button;
        const ui::OptionsMenu::Result result = menu->update(in, static_cast<float>(w), static_cast<float>(h));
        if (result == ui::OptionsMenu::Result::Ok) {
            server::save_mod_config(folder, menu->settings(), log);
            return true;
        }
        if (result == ui::OptionsMenu::Result::Cancel || input.was_pressed(drivers::Key::Escape)) {
            return true;
        }
        draw_menu(static_cast<float>(w), static_cast<float>(h));
        if (const auto drawn = renderer.draw(frame, nothing); !drawn) {
            std::fprintf(stderr, "options: %s\n", drawn.error().message.c_str());
            return false;
        }
    }
}

HudView::HudView() = default;
HudView::~HudView() = default;

void HudView::set_frame_stats(double frame_ms, std::uint64_t triangles) {
    last_frame_ms_ = frame_ms;
    triangles_ = triangles;
    // The frame rate over about half a second, so that its decimals can be read.
    fps_ms_ += frame_ms;
    ++fps_frames_;
    if (fps_ms_ >= 500) {
        fps_ = static_cast<float>(1000.0 * fps_frames_ / fps_ms_);
        fps_ms_ = 0;
        fps_frames_ = 0;
    }
}

bool HudView::load_exit_panel(AssetLoader& loader) {
    if (!hud_) {
        return false;
    }
    auto bytes = loader.read("base:UI/Game/Freeplay/FreeplayQuit.xml");
    if (!bytes) {
        return false;
    }
    auto dialog = codec::legacy::read_ui_dialog(*bytes, [&loader](const std::string& p) {
        return loader.read(p);
    });
    if (!dialog) {
        return false;
    }
    exit_panel_ = ui::Panel(std::move(*dialog), *resources_);
    auto& panel = exit_panel_;
    for (const char* id : {"btnFinishMPServer", "btnFinishMPClient", "bmpModalDialogBG"}) {
        panel.set_visible(panel.find(id), false);
    }
    panel.set_text(panel.find("btnFinish"), "Quit to Desktop");
    panel.set_text(panel.find("btnContinue"), "Continue");
    panel.set_text(panel.find("btnMainMenu"), "Main Menu");
    return panel.find("btnContinue") >= 0 && panel.find("btnMainMenu") >= 0;
}

HudView::Exit HudView::exit_panel(const drivers::InputFrame& input, float width, float height, double time) {
    const auto at = ui::OptionsMenu::placement(width, height);
    auto& panel = exit_panel_;
    const auto hit = panel.pick(input.mouse_x, input.mouse_y, at);
    panel.set_hover(hit);
    panel.set_held(input.left_button ? hit : ui::Panel::Hit{});
    const render::UiRect screen{0, 0, width, height};
    list_.quad(screen, {}, 0, 0x80000000u, screen);
    panel.draw(list_, at, screen, time);
    renderer_->show_cursor(true);
    if (input.left_clicked && hit) {
        const auto& id = panel.id(hit.node);
        if (id == "btnFinish") return Exit::Desktop;
        if (id == "btnMainMenu") return Exit::Menu;
        if (id == "btnContinue") return Exit::Continue;
    }
    return Exit::Open;
}

void HudView::set_audio(audio::Engine* engine) {
    audio_ = engine;
    if (pages_) {
        pages_->set_audio(engine);
    }
    if (supervisor_) {
        supervisor_->set_audio(engine);
    }
}

void HudView::load(AssetLoader& loader, GpuAssets& assets, drivers::Renderer& renderer, const std::string& map_path,
                   std::int32_t catalog_mission, Scene& scene, bool interactive) {
    const auto t0 = std::chrono::steady_clock::now();
    const codec::legacy::FileReader read = [&loader](const std::string& p) { return loader.read(p); };
    radar_info_.clear();
    liveries_.clear();
    resources_ = std::make_unique<HudResources>(loader, renderer);
    preview_ = std::make_unique<VehiclePreview>(loader, assets, renderer, interactive);
    std::vector<std::string> warnings;

    // Texts (US English: the only language of 911: First Responders).
    resources_->table() = codec::legacy::load_string_tables(read, "us", &warnings);
    // Units that can be called, for the vehicle list and the portraits.
    catalog_ = std::make_unique<model::UnitCatalog>(
        codec::legacy::load_unit_catalog(loader.vfs().list(), read, &warnings, catalog_mission));
    renderer_ = &renderer;

    // Dialogs; "mod:" so a mod's own copy wins.
    ui::HudDialogs dialogs;
    auto dialog = [&](const char* path) -> std::optional<model::UiDialog> {
        const auto bytes = loader.read(path);
        if (!bytes) {
            warnings.push_back(std::string(path) + ": not found");
            return std::nullopt;
        }
        auto d = codec::legacy::read_ui_dialog(*bytes, read);
        if (!d) {
            warnings.push_back(std::string(path) + ": " + d.error().message);
            return std::nullopt;
        }
        for (const auto& w : d->warnings) {
            warnings.push_back(std::string(path) + ": " + w);
        }
        return std::move(*d);
    };
    dialogs.navigator = dialog("mod:UI/Game/Navigator/navigator.xml");
    dialogs.infobar = dialog("mod:UI/Game/InfoBar/infobar.xml");
    dialogs.radar = dialog("mod:UI/Game/radar/radar.xml");
    dialogs.basewindow = dialog("mod:UI/Game/BaseWindow/basewindow.xml");
    dialogs.vehicle_browser = dialog("mod:UI/Game/VehicleBrowser/VehicleBrowser.xml");
    dialogs.vehicle_info = dialog("mod:UI/Game/VehicleBrowser/VehicleInfo.xml");
    dialogs.add_info = dialog("mod:UI/Game/VehicleBrowser/AddInfo.xml");
    dialogs.buy_sell = dialog("mod:UI/Game/Freeplay/FreeplayBuySell.xml");
    dialogs.help_text = dialog("mod:UI/Game/HelpTextWindow/HelpTextWindow.xml");
    dialogs.game_speed = dialog("mod:UI/Game/GameSpeedWindow/GameSpeedWindow.xml");
    if (!dialogs.navigator && !dialogs.infobar && !dialogs.radar) {
        scene.notes.push_back("hud: no interface files; HUD off");
        resources_.reset();
        return;
    }

    // Prepare the system cursors before play. No decoding or GPU uploads on edge entry.
    for (std::size_t i = 0; i < ui::kEdgeCursors.size(); ++i) {
        const auto& cursor = ui::kEdgeCursors[i];
        if (!cursor.path) continue;
        const auto texture = loader.texture(cursor.path);
        if (texture && texture->ok())
            edge_cursors_[i] = renderer.create_cursor(texture->picture(), cursor.hot_x, cursor.hot_y);
    }

    // Free play settings: the clock (the server reads the money).
    if (auto bytes = loader.read("Specs/fp_params_endless.xml")) {
        if (auto doc = codec::legacy::read_legacy_xml(*bytes)) {
            if (const auto* params = doc->root.child("freeplayparameters")) {
                if (const auto* start = params->child("starttime")) {
                    const std::string t = start->get_string("value").value_or("0:00");
                    int h = 0, m = 0;
                    if (std::sscanf(t.c_str(), "%d:%d", &h, &m) >= 1) {
                        // Free play starts at the mod's hour, other maps at their own.
                        if (!scene.day_forced && map_stem(map_path).find("freeplay") != std::string::npos) {
                            scene.day_seconds = std::clamp(h, 0, 23) * 3600.0 + std::clamp(m, 0, 59) * 60.0;
                        }
                    }
                }
            }
        }
    }

    minimap_ = "mod:" + map_stem(map_path) + ".dds";
    hud_ = std::make_unique<ui::Hud>(std::move(dialogs), *resources_, catalog_.get());
    script_ui_ = std::make_unique<ui::ScriptUi>(*resources_);
    script_ui_->set_dialog_loader([&loader, read](const std::string& path) -> std::optional<model::UiDialog> {
        const auto bytes = loader.read(path);
        if (!bytes) {
            return std::nullopt;
        }
        auto d = codec::legacy::read_ui_dialog(*bytes, read);
        return d ? std::optional(std::move(*d)) : std::nullopt;
    });
    pages_ = std::make_unique<PageView>(loader, renderer);
    pages_->set_audio(audio_);
    supervisor_ = std::make_unique<SupervisorView>(loader, renderer, *resources_, warnings);
    if (!supervisor_->loaded()) {
        supervisor_.reset();
    } else if (audio_) {
        supervisor_->set_audio(audio_);
    }
    options_ = load_options_menu(loader, *resources_);
    for (const auto& w : warnings) {
        loader.warn("hud: " + w);
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    char note[200];
    std::snprintf(note, sizeof note, "hud: %zu texts, %zu units, %zu warnings, loaded in %.0f ms",
                  resources_->table().entries.size(), catalog_->units.size(), warnings.size(), ms);
    scene.notes.push_back(note);
}

std::optional<ui::RadarSymbol> HudView::symbol_kind(const SimView& sim, const sim::ObjectState& object) {
    const auto* info = sim.unit(object.id);
    if (!info) return std::nullopt;

    // Scripts can replace the prototype and change a vehicle's role independently.
    const auto [it, fresh] = radar_info_.try_emplace(info->prototype);
    auto& radar = it->second;
    if (fresh) {
        if (const auto* entry = catalog_->for_prototype(info->prototype)) radar.service = entry->service;
    }
    const bool player = (object.flags & sim::kPlayerUnit) != 0;
    if (player && !info->vehicle && radar.service == model::Service::Count && radar.squad_type < 0) {
        radar.squad_type = resources_->squad_type(info->prototype);
    }
    return ui::unit_radar_symbol(radar.service, player, info->vehicle,
                                 info->vehicle ? object.vehicle_type : radar.squad_type);
}

const std::array<std::string, 4>& HudView::command_images(const std::string& icon) {
    if (const auto it = command_images_.find(icon); it != command_images_.end()) {
        return it->second;
    }
    // UI/Game/Icons/Commands/<icon>_normal|_over|_mousedown|_disable.dds; missing.dds
    // for an icon the game does not have.
    static constexpr const char* kStates[4] = {"_normal.dds", "_over.dds", "_mousedown.dds", "_disable.dds"};
    std::array<std::string, 4> images;
    const std::string base = "mod:UI/Game/Icons/Commands/" + icon;
    for (std::size_t i = 0; i < 4; ++i) {
        images[i] = base + kStates[i];
        if (!resources_->image(images[i])) {
            images[i] = i == 0 ? "mod:UI/Game/Icons/Commands/missing.dds" : std::string();
        }
    }
    return command_images_.emplace(icon, std::move(images)).first->second;
}

bool HudView::command_visible(const std::string& icon, bool greyed) {
    // The picture the button shows: a greyed one its disabled picture where the game has one
    // (KH's FOXA_1, whose CheckPossible is always false, has only FOXA_1_disable.dds).
    const std::string base = "mod:UI/Game/Icons/Commands/" + icon;
    const ui::UiImage* image = greyed ? resources_->image(base + "_disable.dds") : nullptr;
    if (!image) {
        image = resources_->image(base + "_normal.dds");
    }
    if (!image) {
        return false;
    }
    if (image->alpha.empty()) {
        return true; // no transparent texel at all
    }
    // A real button picture fills its plate; KH's blank one still has two faint texels.
    const auto seen = std::count_if(image->alpha.begin(), image->alpha.end(), [](auto a) { return a > 16; });
    return static_cast<std::size_t>(seen) * 100 > image->alpha.size();
}

const std::string& HudView::cursor_image(const std::string& cursor) {
    if (const auto it = cursor_images_.find(cursor); it != cursor_images_.end()) {
        return it->second;
    }
    std::string path = "mod:UI/Game/Icons/Cursor/" + cursor + ".dds";
    if (!resources_->image(path)) {
        path.clear();
    }
    return cursor_images_.emplace(cursor, std::move(path)).first->second;
}

void HudView::use_new_interface(AssetLoader& loader, const model::InterfaceOptions& chosen,
                                const std::vector<std::string>& folders, std::string program) {
    if (!hud_ || !resources_) {
        return;
    }
    if (const auto text = loader.read(std::string("mod:") + std::string(codec::native::kModInfoFile))) {
        std::vector<std::string> warnings;
        if (const auto info = codec::native::read_mod_info({reinterpret_cast<const char*>(text->data()), text->size()},
                                                           nullptr, &warnings)) {
            interface_ = info->game_interface;
        } else {
            loader.warn("mod.toml: " + info.error().message);
        }
        for (const std::string& w : warnings) {
            loader.warn("mod.toml: " + w);
        }
    }
    using model::PictureSource;
    const auto pick = [](PictureSource player, PictureSource& mod) {
        mod = player != PictureSource::Unset ? player : mod != PictureSource::Unset ? mod : PictureSource::Rendered;
    };
    pick(chosen.vehicles, interface_.vehicles);
    pick(chosen.people, interface_.people);
    pick(chosen.services, interface_.services);

    bar_ = std::make_unique<ui::HudPage>(resources_->strings());
    messages_ = std::make_unique<ui::HudMessagesPage>(resources_->strings());
    pictures_ = std::make_unique<UnitPictures>(loader, *catalog_, folders, std::move(program));
    buy_ = std::make_unique<ui::HudBuyPage>(
        resources_->strings(), *catalog_, [this](const std::string& prototype, bool vehicle) -> std::string_view {
            if ((vehicle ? interface_.vehicles : interface_.people) == model::PictureSource::Rendered) {
                return pictures_->find(prototype);
            }
            auto& old = original_pictures_[prototype];
            if (old.empty()) { // PageView cuts it out and gives it the shape of a rendered one
                old = (vehicle ? "old:v:" : "old:p:") + catalog_->portrait_image(prototype);
            }
            return old;
        });
    pages_->set_units(pictures_->folder());
    // The mod's colours, over those of the style sheet.
    constexpr std::array<const char*, model::kInterfaceColorCount> kNames{"dark",   "deep", "cell",   "ink",  "accent",
                                                                          "fire", "police", "medic", "tec"};
    std::string css;
    for (std::size_t i = 0; i < kNames.size(); ++i) {
        if (interface_.colors[i]) {
            char line[48];
            std::snprintf(line, sizeof line, "--%s: #%06x; ", kNames[i], *interface_.colors[i] & 0xffffffu);
            css += line;
        }
    }
    if (!css.empty()) {
        pages_->set_style("\n:root { " + css + "}\n");
    }
    data_.parts = interface_.parts;
    service_pictures();
}

std::pair<std::string, bool> HudView::unit_picture(const std::string& prototype, bool vehicle,
                                                   const std::string& original) {
    if (pictures_ && (vehicle ? interface_.vehicles : interface_.people) == model::PictureSource::Rendered) {
        if (const std::string& drawn = pictures_->find(prototype); !drawn.empty()) {
            return {drawn, true};
        }
        return {std::string(), true}; // still being drawn, or it has no model
    }
    return {original, false};
}

void HudView::service_pictures() {
    static constexpr const char* kOriginal[] = {"fw", "pol", "kkw", "thw"};
    static constexpr const char* kOwn[] = {"fire", "police", "ambulance", "technical"};
    data_.services_rendered = interface_.services == model::PictureSource::Rendered;
    for (std::size_t i = 0; i < model::kServiceCount; ++i) {
        std::string& picture = data_.service_pictures[i];
        if (!data_.services_rendered) {
            picture = std::string("mod:UI/Game/Navigator/fahrzeugbtn_") + kOriginal[i] + "_on.dds";
        } else if (std::string own = std::string("mod:OpenEmery/Units/service_") + kOwn[i] + ".png";
                   resources_->image(own)) {
            picture = std::move(own);
        } else { // its first vehicle
            const auto first = std::find_if(catalog_->units.begin(), catalog_->units.end(), [&](const auto& u) {
                return u.vehicle && !u.hidden && !u.prototype.empty() && static_cast<std::size_t>(u.service) == i;
            });
            picture = first == catalog_->units.end() ? std::string() : pictures_->find(first->prototype);
        }
    }
}

model::Service HudView::open_service() const { return buy_ ? buy_->service() : hud_->open_service(); }
void HudView::open_service(model::Service s) {
    if (buy_) {
        buy_->open(s);
    } else {
        hud_->open_service(s);
    }
}
const std::string& HudView::info_unit() const { return buy_ ? buy_->info_unit() : hud_->info_unit(); }
bool HudView::messages_open() const {
    return messages_ ? messages_->open() : !hud_->collapsed(ui::Hud::Part::Basewindow);
}
void HudView::open_messages(bool on) {
    if (!messages_) {
        if (on) {
            hud_->open_message_tab(0);
        } else {
            hud_->set_collapsed(ui::Hud::Part::Basewindow, true);
        }
    } else if (on) {
        messages_->open_tab(0);
    } else if (messages_->open()) {
        messages_->open_tab(0);
        messages_->toggle();
    }
}

model::Service HudView::service_of(const std::string& prototype) {
    const auto [it, fresh] = radar_info_.try_emplace(prototype);
    if (fresh) {
        if (const auto* entry = catalog_->for_prototype(prototype)) {
            it->second.service = entry->service;
        }
    }
    return it->second.service;
}

void HudView::unit_lists(const SimView& sim, const sim::Snapshot& snap) {
    ui::HudData& data = data_;
    const auto& selection = sim.selection();
    const bool units_changed = selection != listed_units_, again = !lists_complete_;
    lists_complete_ = true;
    for (std::size_t g = 0; g < data.groups.size(); ++g) {
        const auto& members = snap.groups[g];
        if (again || members != listed_groups_[g]) {
            listed_groups_[g] = members;
            data.groups[g] = {static_cast<int>(members.size()), {}, false};
            for (const sim::ObjectId id : members) {
                const SimView::UnitInfo* info = sim.unit(id);
                lists_complete_ = lists_complete_ && info;
                if (const auto s = info ? service_of(info->prototype) : model::Service::Count;
                    s != model::Service::Count) {
                    data.groups[g].services[static_cast<std::size_t>(s)] = true;
                }
            }
        }
        data.groups[g].selected = !members.empty() && members == selection;
    }
    if (!units_changed && !again) {
        return;
    }
    listed_units_ = selection;
    data.types.clear();
    type_prototypes_.clear();
    if (selection.size() < 2) {
        return;
    }
    std::unordered_map<std::string, int> counts;
    for (const sim::ObjectId id : selection) {
        const SimView::UnitInfo* info = sim.unit(id);
        lists_complete_ = lists_complete_ && info;
        if (info) {
            ++counts[info->prototype];
        }
    }
    std::vector<std::pair<std::string, int>> sorted(counts.begin(), counts.end());
    std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) {
        return a.second != b.second ? a.second > b.second : a.first < b.first;
    });
    for (auto& [prototype, count] : sorted) {
        const model::UnitEntry* entry = catalog_->for_prototype(prototype);
        const bool vehicle = entry && entry->vehicle;
        auto [picture, rendered] = unit_picture(prototype, vehicle, catalog_->seat_images(prototype)[0]);
        data.types.push_back({std::move(picture), count, rendered, vehicle});
        type_prototypes_.push_back(std::move(prototype));
    }
}

void HudView::show_page(float width, float height, float scale, bool covered) {
    using Part = ui::Hud::Part;
    using Page = ui::HudPage;
    ui::HudPage::State state;
    state.navigator_open = !hud_->collapsed(Part::Navigator);
    state.infobar_open = !hud_->collapsed(Part::Infobar);
    state.service = open_service();
    state.money_flash = hud_->money_flashing();
    state.score_flash = hud_->score_flashing();
    state.width = width / scale;
    const float left = data_.navigator_hidden ? 0 : Page::navigator_width(data_.parts, Page::tight(state.width));
    const float right = Page::shows_unit(data_) ? Page::kInfoWidth : 0;
    constexpr float kInfoTabHeight = 18; // bar.css .tab remains above the folded or open bar
    const auto top = [&](bool shown) { return height - (shown ? Page::kHeight * scale : 0); };
    map_panel_.place(data_, data_.minimap_image.empty() ? nullptr : resources_->image(data_.minimap_image), width, scale,
                     height / scale - Page::kHeight, !data_.radar_hidden && data_.parts.shown(model::InterfacePart::Minimap),
                     data_.parts.shown(model::InterfacePart::MinimapButtons));
    hud_->set_bar(ui::Hud::Bar{{0, top(left > 0 && state.navigator_open), left * scale, height},
                               {width - right * scale, top(right > 0 && state.infobar_open), width, height},
                               map_panel_.panel(), right > 0 ? kInfoTabHeight * scale : 0});
    page_rows_.begin();
    bar_->add_rows(page_rows_, data_, state);
    map_panel_.rows(page_rows_, data_);
    messages_->rows(page_rows_, data_);
    buy_->rows(page_rows_, data_);
    pages_->set_own(Page::kPath, page_rows_.finish(), !covered);
}

void HudView::take_page_clicks(SimView& sim, bool ctrl, ui::HudEvents& out) {
    using Part = ui::Hud::Part;
    ui::HudPage::Clicks clicks;
    for (const webui::PageAction& a : pages_->own_actions()) {
        if (!map_panel_.act(a.name, a.arguments, data_, out) && !messages_->act(a.name, a.arguments, data_, out) &&
            !buy_->act(a.name, a.arguments, data_, out)) {
            bar_->act(a.name, a.arguments, ctrl, data_, out, clicks);
        }
    }
    if (clicks.fold_navigator) {
        hud_->set_collapsed(Part::Navigator, !hud_->collapsed(Part::Navigator));
    }
    if (clicks.fold_infobar) {
        hud_->set_collapsed(Part::Infobar, !hud_->collapsed(Part::Infobar));
    }
    if (clicks.service) {
        open_service(open_service() == *clicks.service ? model::Service::Count : *clicks.service);
    }
    if (const auto t = static_cast<std::size_t>(clicks.pick_type); clicks.pick_type >= 0 && t < type_prototypes_.size()) {
        std::vector<sim::ObjectId> kept;
        for (const sim::ObjectId id : sim.selection()) {
            if (const auto* info = sim.unit(id); info && info->prototype == type_prototypes_[t]) {
                kept.push_back(id);
            }
        }
        sim.set_selection(std::move(kept));
    }
}

void HudView::commands(SimView& sim) {
    ui::HudData& data = data_;
    // The bar, rebuilt when the simulation made a new one, the selection or the picked
    // command changed (copied from the simulation view only then: no allocations per frame).
    if (sim.command_bar_serial() != bar_serial_ || sim.current_command() != bar_current_ ||
        bar_units_ != sim.selection()) {
        const auto& bar = sim.command_bar();
        const bool for_selection = bar.units == sim.selection();
        bar_serial_ = bar.serial;
        bar_units_ = sim.selection();
        bar_current_ = sim.current_command();
        command_buttons_.clear();
        equipment_buttons_.clear();
        data.commands.clear();
        data.equipment.clear();
        data.equip_images = command_images("get"); // GetEquipment's button
        data.selection_key = sim.selection().empty() ? 0 : sim.selection().front().value;
        if (for_selection && !sim.selection().empty()) {
            for (const auto& b : bar.buttons) {
                auto& buttons = b.equipment ? equipment_buttons_ : command_buttons_;
                auto& shown = b.equipment ? data.equipment : data.commands;
                if (shown.size() >= (b.equipment ? 10u : 20u) ||
                    !command_visible(b.icon, !b.enabled || !b.possible)) {
                    continue;
                }
                ui::HudData::Command c;
                c.images = command_images(b.icon);
                c.enabled = b.enabled;
                c.tooltip = b.label; // the command's name (Lang/*/command.xml), `092119`
                c.possible = b.possible;
                c.current = sim::same_command_name(b.name, bar_current_);
                shown.push_back(std::move(c));
                buttons.push_back(b);
            }
        }
        status_dirty_ = true;
    }
    // The status line: the unit, and the command a click on the world under the pointer runs (the
    // picked one, else the default action), as the original shows it: "Debug Leitstelle - Objekt
    // anzünden" over a tree, "... (HLF) - Fahrzeug alarmbereit machen" over the ground. A hovered
    // button names itself only in its tooltip; over the interface the last answer stays
    // (docs/legacy/ui.md "Command behaviour seen").
    if (data.selection) {
        const SimView::Pointer& p = sim.pointer();
        static const std::string kNoLabel;
        const std::string& key = p.valid && !sim.picking_call_target() ? p.label : kNoLabel;
        if (status_dirty_ || key != status_label_) {
            status_dirty_ = false;
            status_label_ = key;
            data.selection->name = data.selection->title = unit_name_;
            data.selection->action = key.empty() ? std::string() : resources_->strings().text(key);
            if (!key.empty()) {
                const std::string& label = resources_->strings().text(key);
                data.selection->name += unit_name_.empty() ? label : " - " + label;
            }
        }
    }
    // The pointer over the world: the cursor of the command a right click would run.
    const auto& pointer = sim.pointer();
    if (sim.picking_call_target()) {
        data.cursor = cursor_image("sendto");
    } else if (pointer.valid && !pointer.cursor.empty() && !sim.selection().empty()) {
        data.cursor = cursor_image(pointer.cursor);
    } else {
        data.cursor.clear();
    }
    // Money that cannot pay blinks.
    data.money_blink = money_blink_until_ > 0 && last_time_ < money_blink_until_;
    // The navigator as scripts set it.
    const auto& st = sim.navigator();
    data.action_hidden = st.action_hidden;
    const bool blink = st.blink_enabled || st.tutorial;
    data.objectives_locked = st.objectives_locked;
    data.keep_open = st.keep_open;
    data.objectives_blink = st.objectives_blink;
    data.open_close_blink = st.open_close_blink;
    data.crew_blink = st.crew_name;
    data.send_blink = st.send_blink;
    data.target_blink = st.target_blink;
    data.equip_blink = blink && sim::same_command_name(st.action_name, "GetEquipment");
    for (std::size_t i = 0; i < command_buttons_.size(); ++i) {
        data.commands[i].blink = blink && (st.action_index == static_cast<int>(i) ||
                                  sim::same_command_name(command_buttons_[i].name, st.action_name) ||
                                  sim::same_command_name(command_buttons_[i].name, st.popup_command));
        data.commands[i].enabled = command_buttons_[i].enabled || (st.unlocked_buttons & sim::action_button_bit(i));
    }
    for (std::size_t i = 0; i < equipment_buttons_.size(); ++i) {
        data.equipment[i].blink = blink && (st.equipment_index == static_cast<int>(i) ||
                                   sim::same_command_name(equipment_buttons_[i].name, st.equipment_name));
    }
    if (st.objectives_request != objectives_request_) {
        objectives_request_ = st.objectives_request;
        open_messages(st.show_objectives);
    }
    if (st.close_browsers != close_browsers_) {
        close_browsers_ = st.close_browsers;
        open_service(model::Service::Count);
    }
    if (st.open_info != open_info_) {
        open_info_ = st.open_info;
        hud_->set_collapsed(ui::Hud::Part::Infobar, false);
    }
    if (st.open_radar != open_radar_) {
        open_radar_ = st.open_radar;
        hud_->set_collapsed(ui::Hud::Part::Radar, false);
        map_panel_.set_open(true);
    }
    data.navigator_hidden = st.hidden;
    data.radar_hidden = st.radar_hidden;
    data.infobar_hidden = st.infobar_hidden;
    data.navigator_disabled = st.disabled;
    data.navigator_open_requests = st.open_requests;
    data.service_enabled = {st.fire_enabled, true, st.ambulance_enabled, true};
    data.service_blink = {st.fire_blink, false, st.ambulance_blink, false};
    if (data.blinking_units != st.blinking_vehicles) {
        data.blinking_units = st.blinking_vehicles;
    }
}

bool HudView::open(const std::string& what) {
    if (!hud_) {
        return false;
    }
    static const std::pair<const char*, model::Service> kServices[] = {{"fire", model::Service::Fire},
                                                                         {"police", model::Service::Police},
                                                                         {"ambulance", model::Service::Ambulance},
                                                                         {"technical", model::Service::Technical}};
    // "fire:RW": the list and the purchase panel of one of its units.
    const std::size_t colon = what.find(':');
    const std::string list = what.substr(0, colon);
    for (const auto& [name, service] : kServices) {
        if (list == name) {
            open_service(service);
            return colon == std::string::npos ||
                   (buy_ ? buy_->open_info(what.substr(colon + 1)) : hud_->open_info(what.substr(colon + 1)));
        }
    }
    if (what == "messages") {
        if (messages_) {
            open_messages(true);
        }
        hud_->set_collapsed(ui::Hud::Part::Basewindow, false);
        return true;
    }
    if (what == "callouts") { // the messages panel's first tab
        open_messages(true);
        return true;
    }
    return false;
}

const render::UiDrawList* HudView::draw_selection(const SimView& sim, float width, float height,
                                                   bool show_hud) {
    const auto& rect = sim.selection_rect();
    if (!rect) return show_hud ? &list_ : nullptr;
    if (!show_hud) list_.clear();
    const auto [x0, y0] = rect->min;
    const auto [x1, y1] = rect->max;
    const render::UiRect screen{0, 0, width, height};
    list_.quad({x0, y0, x1, y1}, {}, 0, 0x228aff80u, screen);
    constexpr auto kBorder = 0xff8aff80u;
    list_.line(x0, y0, x1, y0, 2, kBorder, screen);
    list_.line(x1, y0, x1, y1, 2, kBorder, screen);
    list_.line(x1, y1, x0, y1, 2, kBorder, screen);
    list_.line(x0, y1, x0, y0, 2, kBorder, screen);
    return &list_;
}

void HudView::draw_recording(bool recording, std::optional<std::string> message, double time, float width,
                             float height) {
    if (message) {
        recording_message_ = std::move(*message);
        recording_message_until_ = time + (recording_message_.size() > 20 ? 8 : 3);
    }
    if (!hud_) {
        return;
    }
    constexpr std::uint32_t kRed = 0xff2626e6u, kRim = 0xa0000000u, kInk = 0xffffffffu;
    const float s = std::max(1.0f, height / 1080);
    const float radius = 10 * s, y = 28 * s;
    float x = 18 * s;
    if (recording) {
        list_.disc(x + radius, y, radius + 2 * s, kRim);
        list_.disc(x + radius, y, radius, kRed);
        x += 2 * radius + 10 * s;
    }
    if (time >= recording_message_until_) {
        return;
    }
    render::UiTextStyle style;
    style.font = resources_->font("mod:Fonts/arial_8");
    if (!style.font) {
        return;
    }
    style.scale = 1.5f * s;
    style.char_spacing = style.font->natural_char_spacing(-6.0f);
    style.valign = model::UiVAlign::Center;
    const render::UiRect screen{0, 0, width, height};
    const float pad = 8 * s, half = 14 * s;
    const render::UiRect text{x + pad, y - half, x + pad + render::text_width(recording_message_, style), y + half};
    list_.quad({x, text.y0, text.x1 + pad, text.y1}, {}, 0, kRim, screen);
    style.color = kInk;
    render::draw_text(list_, recording_message_, text, style, screen);
}

void HudView::draw_markers(const SimView& sim, const Scene& scene, const MapStream& stream,
                           float width, float height) {
    if (suppress_markers_ || !hud_ || !sim.game()) return;
    const auto& game = *sim.game();
    using namespace render;
    if (width <= 0 || height <= 0) return;
    const auto& camera = scene.camera;
    const auto eye = camera.eye();
    const float focal = 0.5f * height / std::tan(camera.lens_fov() * 0.5f);
    const UiRect screen{0, 0, width, height};
    const auto project = [&](Vec3 p) -> std::optional<Vec3> {
        const Vec3 v = p - eye;
        const float z = dot(v, camera.forward());
        if (!(z > 1)) return {};
        const float x = width * 0.5f + focal * dot(v, camera.right()) / z;
        const float y = height * 0.5f - focal * dot(v, camera.up()) / z;
        if (!std::isfinite(x) || !std::isfinite(y)) return {};
        return Vec3{x, y, z};
    };
    // Project the same world-space disc that SimView picks. A dark rim keeps
    // the ring legible against white foam and light concrete at the bank.
    for (const auto& ramp : sim.launch_areas()) {
        const auto centre = project(ramp.centre);
        if (!centre) continue;
        constexpr int segments = 64;
        for (int pass = 0; pass < 2; ++pass) {
            auto last = project(ramp.centre + Vec3{ramp.radius, 0, 0});
            for (int i = 1; i <= segments; ++i) {
                const float a = 2 * std::numbers::pi_v<float> * static_cast<float>(i) / segments;
                const auto p = project(ramp.centre + Vec3{ramp.radius * std::cos(a), ramp.radius * std::sin(a), 0});
                if (last && p) {
                    list_.line(last->x, last->y, p->x, p->y, (pass ? 2 : 5) * hud_->scale(),
                               pass ? 0xfff1de57u : 0xcc43230cu, screen);
                }
                last = p;
            }
        }
        if (const auto* icon = resources_->image("mod:UI/Game/Icons/Commands/shipdropwater_normal.dds")) {
            const float r = 16 * hud_->scale();
            list_.quad({centre->x - r, centre->y - r, centre->x + r, centre->y + r},
                       {0, 0, 1, 1}, icon->texture, 0xffffffffu, screen);
        }
    }
    if (const auto snapshot = game.view().latest) {
        for (const auto& o : snapshot->objects) {
            if (!(o.flags & sim::kFleeingSuspect) || (o.flags & (sim::kHidden | sim::kInVehicle))) continue;
            const auto p = project(o.position + Vec3{0, 0, 235});
            if (!p || !screen.contains(p->x, p->y)) continue;
            if (const auto* icon = resources_->image("mod:Textures/escape_person.dds")) {
                // Project a 72-unit square at the suspect's depth, capped at the old close-up size.
                const float r = std::min(36.f * focal / p->z, 12.f * hud_->scale());
                list_.quad({p->x - r, p->y - r, p->x + r, p->y + r}, {0, 0, 1, 1}, icon->texture,
                           0xffffffffu, screen);
            }
        }
    }
    if (const auto snapshot = game.view().latest) {
        // Contaminated people carry their kind's icon; the vehicle that cleans them a bar with the
        // time still to go (maintainer, docs/legacy/behaviour.md "Contamination").
        for (const sim::ContaminationState& c : snapshot->contaminated) {
            const sim::ObjectState* o = snapshot->find(c.id);
            if (!o || (o->flags & (sim::kHidden | sim::kInVehicle))) continue;
            const bool lies = (o->flags & (sim::kInjured | sim::kDead)) != 0 && !(o->flags & sim::kCarried);
            const auto p = project(o->position + Vec3{0, 0, lies ? 90.0f : 235.0f});
            const char* path = contamination_icon(c.kinds);
            if (!p || !path || !screen.contains(p->x, p->y)) continue;
            if (const auto* icon = resources_->image(path)) {
                const float r = 9 * hud_->scale();
                list_.quad({p->x - r, p->y - r, p->x + r, p->y + r}, {0, 0, 1, 1}, icon->texture, 0xffffffffu,
                           screen);
            }
        }
        for (const sim::DecontaminationState& d : snapshot->decontaminating) {
            const sim::ObjectState* o = snapshot->find(d.vehicle);
            const auto p = o && !(o->flags & sim::kHidden) ? project(o->position + Vec3{0, 0, 330}) : std::nullopt;
            if (!p || !screen.contains(p->x, p->y)) continue;
            const float half = 32 * hud_->scale(), h = 4 * hud_->scale(), edge = std::max(1.0f, hud_->scale());
            const float x0 = p->x - half, x1 = p->x + half;
            list_.quad({x0 - edge, p->y - h - edge, x1 + edge, p->y + h + edge}, {}, 0, 0xd0101010u, screen);
            list_.quad({x0, p->y - h, x0 + (x1 - x0) * d.left, p->y + h}, {}, 0, 0xff30d8f0u, screen);
        }
    }
    std::vector<MapStream::PickHit> hits;
    for (const auto& peer : sim.camera_labels()) {
        const auto at = peer.position;
        const auto projected = project(at);
        if (!projected || !screen.contains(projected->x, projected->y)) continue;
        hits.clear();
        stream.pick_scenery(eye, normalize(at - eye), hits);
        const float distance = length(at - eye);
        if (std::any_of(hits.begin(), hits.end(), [&](auto hit) { return hit.distance < distance - 1; })) continue;
        UiTextStyle style;
        style.font = resources_->font("mod:Fonts/arial_8");
        if (!style.font) continue;
        style.scale = hud_->scale();
        style.char_spacing = style.font->natural_char_spacing(-6.0f);
        style.color = peer.colour;
        const float x = projected->x, y = projected->y - 145 * focal / projected->z - 4;
        const float half = text_width(peer.name, style) * 0.5f;
        const float top = y - style.font->line_height() * style.scale;
        list_.quad({x - half - 4, top - 2, x + half + 4, y + 2}, {}, 0, 0xcd101010u, screen);
        draw_text(list_, peer.name, {x - half, top, x + half + 1, y}, style, screen);
    }
}

drivers::InputFrame HudView::frame(const drivers::InputFrame& raw, SimView& sim, Scene& scene,
                                   std::uint32_t width, std::uint32_t height, double time) {
    last_time_ = time;
    const auto& input = sim.navigator().overlay && sim.navigator().notice.empty() ? drivers::InputFrame{} : raw;
    if (!hud_) {
        return raw;
    }
    const auto t0 = std::chrono::steady_clock::now();
    GameLink* game = sim.game();
    const auto view = game ? game->view() : GameLink::View{};

    const float w = static_cast<float>(width), screen_height = static_cast<float>(height);
    const render::UiRect screen_rect{0, 0, w, screen_height};
    const auto& nav = sim.navigator();
    const bool scene_running = view.latest && view.latest->script_camera.cutscene;
    const bool bars = view.latest && view.latest->mission.black_bars &&
                      (!view.latest->mission.cutscene || scene_running);
    auto letterbox = [&] {
        if (!bars) return;
        list_.quad({0, 0, w, screen_height * 0.12f}, {}, 0, 0xff000000u, screen_rect);
        list_.quad({0, screen_height * 0.88f, w, screen_height}, {}, 0, 0xff000000u, screen_rect);
    };

    const auto edge_cursor = [&](bool allow_scroll) {
        const auto direction = allow_scroll && !input.left_button
                                   ? drivers::edge_direction(input, width, height)
                                   : Vec2{};
        return edge_cursors_[ui::edge_cursor_index(direction)];
    };
    // Scripts can still ask for the mouse position while the HUD is hidden.
    const auto report_navigator = [&] {
        sim.report_navigator({!hud_->collapsed(ui::Hud::Part::Navigator),
                              open_service() == model::Service::Fire, info_unit(),
                              open_service() == model::Service::Ambulance, 0, false,
                              messages_open() && (messages_ ? messages_->tab() : hud_->message_tab()) == 0,
                              bar_ ? bar_->equipment_open() : hud_->equipment_open(), sim.picking_call_target(),
                              static_cast<int>((buy_ ? buy_->info_crew() : hud_->info_crew()).size()), hud_->ticker_open(),
                              nav.mouse_requested ? input.mouse_x : 0, nav.mouse_requested ? input.mouse_y : 0,
                              0, false, open_service() == model::Service::Police,
                              open_service() == model::Service::Technical});
    };

    // Pointer, in the window's pixels.
    ui::HudInput in;
    in.mouse_x = input.mouse_x;
    in.mouse_y = input.mouse_y;
    in.left_down = input.left_button;
    in.left_pressed = input.left_pressed;
    // A quick click (a trackpad tap) goes down and up within one frame.
    in.left_released = (left_was_down_ || input.left_pressed) && !input.left_button;
    in.right_down = input.right_button;
    in.right_pressed = input.right_pressed;
    in.right_released = (right_was_down_ || input.right_pressed) && !input.right_button;
    in.ctrl = input.is_held(drivers::Key::Ctrl);
    in.wheel = input.wheel;
    left_was_down_ = input.left_button;
    right_was_down_ = input.right_button;
    in.typed = input.typed;
    text_focused_ = false; // until the elements are updated below
    const auto update_script_ui = [&](bool close_menu) {
        script_ui_events_.clear();
        script_ui_->update(view.latest ? view.latest->script_ui : nullptr, in, in.wheel,
                           static_cast<float>(width), static_cast<float>(height), hud_->scale(), script_ui_events_);
        text_focused_ = script_ui_->text_focused();
        if (close_menu) { // closes a full-screen menu
            if (const auto closed = script_ui_->close_fullscreen()) {
                script_ui_events_.push_back(*closed);
            }
        }
        if (game) {
            for (const ui::ScriptUiEvent& e : script_ui_events_) {
                game->command(sim::cmd::UiInput{e.widget, e.kind, e.value, e.text});
            }
        }
    };

    // What to show. The same HudData every frame, so its storage is reused.
    ui::HudData& data = data_;
    data.symbols.clear();
    data.markers.clear();
    if (const auto* command = sim.launch_command()) {
        for (const auto& area : sim.launch_areas()) {
            data.markers.push_back({area.centre.x, area.centre.y,
                                    "mod:UI/Game/Icons/Commands/shipdropwater_normal.dds",
                                    command->label.empty() ? command->name : command->label, 0,
                                    data.markers.size()});
        }
    }
    data.ticker.clear();
    for (std::string& notice : notices_) {
        data.ticker.push_back(std::move(notice));
    }
    notices_.clear();
    data.injured = data.dead = 0;
    data.minimap_image = nav.radar_texture.empty() ? minimap_ : nav.radar_texture;
    data.ticker_speed = nav.ticker_speed;
    data.browser_hidden = nav.browser_hidden || sim.picking_call_target();
    data.browser_disabled = nav.browser_disabled;
    data.radar_disabled = nav.radar_disabled;
    data.info_disabled = nav.info_disabled;
    const auto& b = sim.minimap_bounds();
    data.world_x0 = b[0];
    data.world_y0 = b[1];
    data.world_x1 = b[2];
    data.world_y1 = b[3];
    const auto& padded = sim.padded_picture_bounds();
    data.padded_x0 = padded[0];
    data.padded_y0 = padded[1];
    data.padded_x1 = padded[2];
    data.padded_y1 = padded[3];
    data.camera_yaw = scene.camera.yaw();
    data.camera_x = scene.camera.pivot.x;
    data.camera_y = scene.camera.pivot.y;
    for (std::size_t i = 0; i < cameras_.size(); ++i) {
        data.camera_slots[i] = cameras_[i].has_value();
    }
    if (view.latest) {
        const sim::Snapshot& snap = *view.latest;
        for (const sim::TextMessage& m : snap.messages) {
            if (m.seq <= message_seq_) {
                continue;
            }
            message_seq_ = m.seq;
            if (m.kind == sim::MessageKind::HintWindow) {
                data.hint = m.text;
                // Zero-duration mission instructions stay until replaced or explicitly closed.
                hint_until_ = m.duration == 0 && !m.text.empty()
                                  ? std::numeric_limits<double>::infinity()
                                  : time + (m.duration >= 0 ? m.duration : 5.0f);
            } else if (m.kind == sim::MessageKind::Video) {
                if (supervisor_) supervisor_->play_movie(m.text);
            } else if (m.kind == sim::MessageKind::Supervisor) {
                if (supervisor_) {
                    supervisor_->push(m.text, m.duration);
                }
            } else {
                // A free play call whose dispatcher line the mod left out is announced by its name.
                data.ticker.push_back(ui::ticker_text(resources_->strings(), m.text, [&]() -> std::string {
                    if (snap.freeplay_tasks) {
                        for (auto t = snap.freeplay_tasks->rbegin(); t != snap.freeplay_tasks->rend(); ++t) {
                            if (t->key == m.text) return ui::event_title(resources_->strings(), t->type, t->key);
                        }
                    }
                    return {};
                }));
            }
        }
        if (time >= hint_until_ || (snap.mission.active &&
                                    snap.mission.result != sim::MissionResult::Running)) {
            data.hint.clear();
        }
        list_.clear();
        suppress_markers_ = true;
        const bool movie = supervisor_ && supervisor_->movie_frame(list_, w, screen_height, time);
        const bool modal = movie || scene_running || !nav.notice.empty();
        if (nav.interface_hidden && !modal && !nav.overlay) {
            // HideInterface removes the panels. The map still takes clicks, drags and camera controls.
            letterbox();
            sim.set_pointer_over_world(true);
            if (nav.mouse_requested) report_navigator();
            if (renderer_) renderer_->show_cursor(!nav.cursor_hidden, edge_cursor(!nav.cursor_hidden));
            drivers::InputFrame world = input;
            if (nav.cursor_hidden) world.pointer_active = false;
            return world;
        }
        if (modal || nav.interface_hidden) {
            sim.set_pointer_over_world(false);
            if (!movie) letterbox();
            const bool notice = !movie && !nav.notice.empty();
            // The camera is locked, but the mission can show instructions and
            // supply its own skip dialog. Keep world and normal HUD input blocked.
            const bool scene_ui = scene_running && !movie && !notice && !nav.interface_hidden;
            const bool controls = scene_ui && snap.script_ui && !snap.script_ui->widgets.empty();
            if (scene_ui && !data.hint.empty()) {
                const render::UiRect caption{w * 0.04f, screen_height * 0.88f, w * 0.96f, screen_height};
                if (!bars) list_.quad(caption, {}, 0, kNoticeShade, screen_rect);
                render::UiTextStyle style;
                style.font = resources_->font("mod:Fonts/arial_8");
                style.scale = std::max(0.75f, std::min(w / 960, screen_height / 600));
                style.halign = model::UiHAlign::Center;
                style.valign = model::UiVAlign::Center;
                style.single_line = false;
                if (style.font) {
                    style.char_spacing = style.font->natural_char_spacing(-6.0f);
                    render::draw_text(list_, data.hint, caption, style, caption);
                }
            }
            if (controls) {
                script_ui_->set_projector({});
                script_ui_->set_hud_rects({}, {});
                update_script_ui(false);
                script_ui_->draw(list_);
            }
            if (renderer_) renderer_->show_cursor(notice || controls);
            if (notice) {
                render::UiTextStyle style;
                style.font = resources_->font("mod:Fonts/arial_8");
                style.scale = std::max(1.0f, screen_height / 520);
                style.char_spacing = style.font ? style.font->natural_char_spacing(-6.0f) : -6.0f;
                style.halign = model::UiHAlign::Center;
                style.valign = model::UiVAlign::Center;
                style.single_line = false;
                const render::UiRect box{w * kNoticeLeft, screen_height * kNoticeTop, w * kNoticeRight,
                                         screen_height * kNoticeBottom};
                list_.quad(screen_rect, {}, 0, kNoticeShade, screen_rect);
                list_.quad(box, {}, 0, kNoticeColour, screen_rect);
                const render::UiRect question{w * (kNoticeLeft + kNoticeInset),
                                              screen_height * kNoticeTextTop,
                                              w * (kNoticeRight - kNoticeInset),
                                              screen_height * kNoticeTextBottom};
                if (style.font) render::draw_text(list_, nav.notice, question, style, question);
                const auto& strings = resources_->strings();
                const auto* training = strings.find("ID_TUTORIAL_QUESTION");
                const bool briefing = nav.notice == nav.mission_text;
                for (bool ok : {true, false}) {
                    if (briefing && !ok) break;
                    const float x = w * (briefing ? kOkAloneLeft : ok ? kOkLeft : kCancelLeft);
                    const render::UiRect button{x, screen_height * kNoticeButtonTop,
                                                x + w * kNoticeButtonWidth,
                                                screen_height * kNoticeButtonBottom};
                    const bool over = button.contains(input.mouse_x, input.mouse_y);
                    list_.quad(button, {}, 0, over ? kNoticeButtonOverColour : kNoticeButtonColour,
                               screen_rect);
                    const auto* label = training && nav.notice == *training
                                            ? strings.find(ok ? "ID_TUTORIAL_OK" : "ID_TUTORIAL_CANCEL")
                                            : nullptr;
                    if (style.font) {
                        const std::string_view caption = label ? label->c_str() : (ok ? "OK" : "Cancel");
                        render::draw_text(list_, caption, button, style, button);
                    }
                    if (over && input.left_clicked) {
                        sim.report_navigator({nav.window_open, nav.fire_window_open, nav.selected_vehicle,
                                              nav.ambulance_window_open, nav.notice_id, ok, nav.objectives_open,
                                              nav.equipment_open, nav.targeting, nav.crew_count, nav.ticker_open});
                    }
                }
            }
            drivers::InputFrame blocked{};
            blocked.quit = input.quit;
            blocked.mouse_x = w / 2;
            blocked.mouse_y = screen_height / 2;
            return blocked;
        }
        suppress_markers_ = bars;
        if (nav.show_tips) {
            for (const auto& obj : snap.mission_objectives) {
                if (!obj.accomplished && !obj.failed && !obj.hint.empty()) {
                    data.hint = resources_->strings().text(obj.hint);
                    break;
                }
            }
        }
        if (!nav.instruction.empty()) data.hint = nav.instruction;
        data.money = snap.money;
        data.game_speed = snap.game_speed;
        data.time_of_day_seconds = snap.time_of_day;
        // The fourth counter: a mission's countdown, else free play's score.
        data.countdown_seconds.reset();
        data.score.reset();
        if (snap.mission_countdown.active) {
            data.countdown_seconds = static_cast<double>(snap.mission_countdown.remaining_seconds);
        } else if (snap.freeplay) {
            data.score = kScoreStart + snap.freeplay_score;
        }
        // The tasks, made again only when the list changed.
        if (snap.mission.active) {
            data.tasks.clear();
            for (const auto& obj : snap.mission_objectives) {
                data.tasks.push_back({-1, obj.key, 0, obj.failed ? ui::TaskStatus::Failed
                    : obj.accomplished ? ui::TaskStatus::Complete : ui::TaskStatus::Open});
            }
        } else if (snap.freeplay_tasks != tasks_shown_) {
            tasks_shown_ = snap.freeplay_tasks;
            data.tasks.clear();
            for (std::size_t i = 0; tasks_shown_ && i < tasks_shown_->size(); ++i) {
                const sim::FreeplayTask& t = (*tasks_shown_)[i];
                data.tasks.push_back(
                    {t.started, ui::event_title(resources_->strings(), t.type, t.key), t.points, task_status(t.state)});
            }
        }
        for (std::size_t g = 0; g < data.groups_used.size(); ++g) {
            data.groups_used[g] = !snap.groups[g].empty();
        }
        for (const auto& o : snap.objects) {
            if (o.flags & (sim::kHidden | sim::kInVehicle)) {
                continue;
            }
            if (o.flags & sim::kDead) {
                if (!(o.flags & sim::kAnimalCasualty)) ++data.dead;
                continue;
            }
            if (o.flags & sim::kInjured) {
                if (!(o.flags & sim::kAnimalCasualty)) ++data.injured;
                data.symbols.push_back({o.position.x, o.position.y, ui::RadarSymbol::Injured});
                continue;
            }
            if (o.flags & (sim::kSuspectOnRadar | sim::kFleeingSuspect)) {
                data.symbols.push_back({o.position.x, o.position.y, ui::RadarSymbol::Gangster});
                continue;
            }
            if (o.flags & sim::kSmoking) {
                data.symbols.push_back({o.position.x, o.position.y, ui::RadarSymbol::MissionSpot});
                continue;
            }
            if (const auto kind = symbol_kind(sim, o)) {
                data.symbols.push_back({o.position.x, o.position.y, *kind});
            }
        }
        for (const auto& f : snap.fire_emitters) {
            if (f.intensity <= 0) continue;
            data.symbols.push_back({f.position.x, f.position.y, ui::RadarSymbol::Fire});
        }
        for (std::size_t i = 0; snap.script_ui && i < snap.script_ui->widgets.size(); ++i) {
            const model::Widget& widget = snap.script_ui->widgets[i];
            if (widget.kind != model::WidgetKind::MapMarker || !widget.visible) {
                continue;
            }
            float x = widget.at_x, y = widget.at_y;
            if (widget.target != 0) {
                const auto* o = snap.find(sim::ObjectId{widget.target});
                if (!o || (o->flags & sim::kHidden)) {
                    continue;
                }
                x = o->position.x;
                y = o->position.y;
            }
            std::string icon = widget.icon;
            if (!icon.empty() && icon.find(':') == std::string::npos) {
                icon = "mod:" + icon;
            }
            data.markers.push_back({x, y, std::move(icon), widget.tooltip, widget.color});
        }
        if (pictures_ && pictures_->update(time)) { // some were drawn: look everything up again
            selected_ = {};
            data.passengers.clear();
            data.transports.clear();
            lists_complete_ = false;
            service_pictures();
        }
        // The selected unit; its picture and name are looked up when it changes.
        const auto& sel = sim.selection();
        data.selected_count = static_cast<int>(sel.size());
        const sim::ObjectState* o = sel.empty() ? nullptr : snap.find(sel.front());
        if (!o) {
            data.selection.reset();
            selected_ = {};
        } else {
            if (!data.selection || selected_ != o->id) {
                selected_ = o->id;
                ui::HudData::Selection s;
                if (const SimView::UnitInfo* info = sim.unit(o->id)) {
                    std::tie(s.portrait, s.rendered) =
                        unit_picture(info->prototype, info->vehicle, catalog_->portrait_image(info->prototype));
                    s.vehicle = info->vehicle;
                    if (bar_) {
                        const auto [it, fresh] = liveries_.try_emplace(info->prototype);
                        if (fresh) {
                            it->second = resources_->livery(info->prototype);
                        }
                        std::tie(s.livery, s.livery_light) = it->second;
                    }
                    s.service = service_of(info->prototype);
                    s.name = info->name;
                    if (const auto* portrait = catalog_->portrait_of(info->prototype);
                        portrait) {
                        if (auto name = model::portrait_name(resources_->strings(), *portrait); !name.empty()) {
                            s.name = std::move(name);
                        }
                    }
                }
                unit_name_ = s.name;
                status_dirty_ = true;
                data.selection = std::move(s);
            }
            data.selection->health = o->health;
            data.selection->injured = (o->flags & sim::kInjured) != 0;
            const std::uint8_t kinds = contamination_of(snap, o->id);
            const char* icon = kinds ? contamination_icon(kinds) : nullptr;
            data.selection->contamination = icon ? icon : "";
        }
        const auto& bar = sim.command_bar();
        if (!o || bar.units != sel) {
            data.passengers.clear();
            data.transports.clear();
        } else {
            // Membership comes with the selection. Health follows the displayed snapshot.
            const auto update_seats = [&](const auto& ids, std::vector<ui::HudData::Seat>& seats) {
                seats.resize(std::min(ui::kSeatCells, ids.size()));
                for (std::size_t i = 0; i < seats.size(); ++i) {
                    const auto id = ids[i];
                    auto& seat = seats[i];
                    const auto* person = id ? snap.find(id) : nullptr;
                    if (!person || !(person->flags & sim::kInVehicle)) {
                        if (seat.person) seat = {};
                        continue;
                    }
                    if (seat.person != id.value) {
                        seat = {};
                        if (const auto* info = sim.unit(id)) {
                            seat.person = id.value;
                            seat.name = info->name;
                            if (const auto* unit = catalog_->for_prototype(info->prototype)) {
                                seat.images = catalog_->seat_images(info->prototype);
                                if (bar_) {
                                    std::tie(seat.images[0], seat.rendered) =
                                        unit_picture(info->prototype, false, seat.images[0]);
                                }
                                if (seat.name.empty()) seat.name = unit->id;
                            }
                            if (const auto* portrait = catalog_->portrait_of(info->prototype);
                                portrait) {
                                if (auto name = model::portrait_name(resources_->strings(), *portrait); !name.empty())
                                    seat.name = std::move(name);
                            }
                        }
                    }
                    seat.health = person->health;
                }
            };
            update_seats(bar.passengers, data.passengers);
            update_seats(bar.transports, data.transports);
        }
    }

    // The casualty a selected paramedic or doctor is treating (or carrying)
    data.casualty.reset();
    data.real_time = time;
    if (view.latest) {
        const sim::ObjectState* h = nullptr;
        if (const sim::ObjectState* me = sim.selection().empty() ? nullptr : view.latest->find(sim.selection().front());
            me && me->patient) {
            if (const sim::ObjectState* patient = view.latest->find(me->patient)) {
                h = patient;
            }
        }
        // Without a patient, a damaged vehicle under the pointer. Hovering a person shows nothing.
        if (!h) {
            const sim::ObjectState* under = view.latest->find(sim.hovered());
            const SimView::UnitInfo* info = under ? sim.unit(under->id) : nullptr;
            if (info && info->vehicle && under->health < 1) h = under;
        }
        const SimView::UnitInfo* u = h ? sim.unit(h->id) : nullptr;
        if (h && u && u->vehicle) {
            if (h->health < 1) data.casualty = ui::HudData::Casualty{h->health, false, true};
        } else if (h && (h->flags & (sim::kInjured | sim::kDead)) != 0) {
            const bool dead = (h->flags & sim::kDead) != 0;
            data.casualty = ui::HudData::Casualty{h->health, dead, false};
            // The helicopter takes any living casualty, the ambulance from 0.9 of max life
            // (docs/legacy/behaviour.md "Transport icons").
            data.casualty->dying = (h->flags & sim::kDying) != 0;
            data.casualty->by_helicopter = !dead && !data.casualty->dying;
            data.casualty->by_ambulance = !dead && !data.casualty->dying && h->health >= 0.9f;
        }
    }

    data.state_known = view.latest != nullptr;
    if (debug_overlay_) {
        ui::HudData::Debug& d = data.debug ? *data.debug : data.debug.emplace();
        d.fps = fps_;
        // The second number: the last frame in whole milliseconds, as a rate ((200), (333), (100)).
        const float whole_ms = std::max(1.0f, std::round(static_cast<float>(last_frame_ms_)));
        d.frame_fps = last_frame_ms_ > 0 ? 1000.0f / whole_ms : 0;
        d.triangles = triangles_;
        if (game && d.log != game->client().script_log()) {
            d.log = game->client().script_log();
        }
    } else {
        data.debug.reset();
    }
    commands(sim);
    // The purchase panel and the info panel: how many of their unit (by prototype) are in play.
    const auto in_play = [&](const std::string& unit) {
        if (unit.empty() || !view.latest) {
            return -1;
        }
        const model::UnitEntry* u = catalog_->find(unit);
        if (!u) {
            return -1;
        }
        const std::string key = model::unit_prototype_key(u->prototype);
        return static_cast<int>(
            std::count_if(view.latest->spawned.begin(), view.latest->spawned.end(),
                          [&key](const auto& s) { return model::unit_prototype_key(s.prototype) == key; }));
    };
    data.info_active = in_play(info_unit());
    data.add_info_active = in_play(buy_ ? buy_->add_info_unit() : hud_->add_info_unit());
    // Free play's fleet (docs/sim.md "Purchase"): converted when the server's changed.
    const std::shared_ptr<const sim::Fleet> fleet = view.latest ? view.latest->fleet : nullptr;
    if (fleet != fleet_from_) {
        fleet_from_ = fleet;
        fleet_shown_.reset();
        if (fleet) {
            auto shown = std::make_shared<ui::HudFleet>();
            shown->active = fleet->active;
            shown->parking = fleet->parking;
            shown->free_spaces = fleet->free_spaces();
            shown->unavailable = fleet->unavailable;
            shown->units.reserve(fleet->units.size());
            for (const sim::FleetUnit& u : fleet->units) {
                shown->units.push_back({u.unit, u.owned, u.deployed, u.buy_price, u.sell_price});
            }
            fleet_shown_ = std::move(shown);
        }
    }
    data.fleet = fleet_shown_;
    const auto leave_mouse = [&in] {
        in.mouse_x = in.mouse_y = -1;
        in.left_down = in.left_pressed = in.left_released = false;
        in.right_down = in.right_pressed = in.right_released = false;
        in.wheel = 0;
    };
    // The options menu covers everything. The game's settings are locked: it only shows them.
    if (options_ && input.was_pressed(drivers::Key::F10)) {
        options_open_ = !options_open_;
        options_shown_ = nullptr;
    }
    const bool over_options = options_open_;
    if (over_options) {
        const auto config = view.latest ? view.latest->config : nullptr;
        if (!options_shown_ || options_shown_ != config) {
            options_shown_ = config ? config : std::make_shared<const model::ConfigList>();
            options_->set_settings(options_shown_->settings, true);
        }
        if (input.was_pressed(drivers::Key::Escape) ||
            options_->update(in, static_cast<float>(width), static_cast<float>(height)) !=
                ui::OptionsMenu::Result::None) {
            options_open_ = false;
        }
        leave_mouse();
    }
    // The calls, on the messages panel's first tab; Tab opens it there or closes it.
    const auto calls = view.latest ? view.latest->callouts : nullptr;
    data.callouts.clear();
    for (std::size_t i = 0; calls && i < calls->size(); ++i) {
        const sim::CalloutInfo& c = (*calls)[i];
        data.callouts.push_back({c.id, c.title, view.latest->time - c.reported, c.casualties, c.fires,
                                 static_cast<ui::CalloutColour>(c.urgency)});
    }
    using C = model::Control;
    const bool shortcuts = !over_options && !script_ui_->fullscreen_open() && !nav.overlay;
    if (shortcuts && !data.navigator_hidden && !data.navigator_disabled && !nav.keep_open) {
        constexpr C services[] = {C::SwitchBaseFireDept, C::SwitchBasePolice,
                                  C::SwitchBaseAmbulance, C::SwitchBaseTHW};
        for (std::size_t i = 0; i < std::size(services); ++i) {
            if (data.service_enabled[i] && input.controls.was_pressed(services[i])) {
                const auto service = static_cast<model::Service>(i);
                open_service(open_service() == service ? model::Service::Count : service);
            }
        }
    }
    if (shortcuts && input.controls.was_pressed(C::SwitchObjectives) && !nav.objectives_locked &&
        (!nav.keep_open || !messages_open())) {
        if (messages_) {
            messages_->toggle();
        } else {
            hud_->toggle_callouts();
        }
    }
    // The panels scripts made are over the HUD: they take the pointer next.
    script_ui_->set_hud_rects(hud_->screen_rect(ui::Hud::Part::Navigator), hud_->screen_rect(ui::Hud::Part::Infobar));
    {
        const Mat4 view_projection = render::operator*(
            scene.camera.projection(static_cast<float>(width) / static_cast<float>(height)), scene.camera.view());
        const std::shared_ptr<const sim::Snapshot> latest = view.latest;
        script_ui_->set_projector([view_projection, latest, width, height](const model::Widget& widget, float& sx, float& sy) {
            if (!latest) {
                return false;
            }
            Vec3 at{widget.at_x, widget.at_y, widget.at_z};
            if (widget.target != 0) {
                const auto* o = latest->find(sim::ObjectId{widget.target});
                if (!o || (o->flags & (sim::kHidden | sim::kInVehicle))) {
                    return false;
                }
                at = Vec3{o->position.x + widget.at_x, o->position.y + widget.at_y, o->position.z + widget.at_z + 200.0f}; // above its head
            }
            const auto& m = view_projection.m;
            const float cw = m[3][0] * at.x + m[3][1] * at.y + m[3][2] * at.z + m[3][3];
            if (!std::isfinite(cw) || cw <= 0) {
                return false; // behind the camera
            }
            const float nx = (m[0][0] * at.x + m[0][1] * at.y + m[0][2] * at.z + m[0][3]) / cw;
            const float ny = (m[1][0] * at.x + m[1][1] * at.y + m[1][2] * at.z + m[1][3]) / cw;
            if (!std::isfinite(nx) || !std::isfinite(ny) || nx < -1.1f || nx > 1.1f || ny < -1.1f || ny > 1.1f) {
                return false;
            }
            sx = (nx + 1) * 0.5f * static_cast<float>(width);
            sy = (1 - ny) * 0.5f * static_cast<float>(height);
            return true;
        });
    }
    // Pages of mods are above everything but the options menu. A CSS pixel is a pixel at 1080 lines.
    float page_scale = hud_->scale() * 768.0f / 1080.0f;
    if (bar_) {
        data.parts = view.latest && view.latest->interface_parts ? *view.latest->interface_parts : interface_.parts;
        page_scale = std::min(page_scale, w / ui::HudPage::kMinWidth); // both halves of the bar fit
        if (view.latest) {
            unit_lists(sim, *view.latest);
        }
        show_page(w, screen_height, page_scale, script_ui_->fullscreen_open());
    }
    pages_->frame(view.latest ? view.latest->script_ui : nullptr, input, !over_options, static_cast<float>(width),
                  static_cast<float>(height), page_scale, sim.take_script_actions(), game);
    ui::HudEvents map_events;
    const bool over_map = bar_ && !pages_->captures_mouse() && map_panel_.update(in, data, map_events);
    const bool over_page = pages_->captures_mouse() || over_map;
    if (over_page) {
        leave_mouse();
    }
    if (pages_->text_focused()) {
        in.typed = {};
    }
    update_script_ui(!over_options && input.was_pressed(drivers::Key::Escape));
    text_focused_ = text_focused_ || pages_->text_focused();
    const bool over_panel = over_options || over_page || script_ui_->captures_mouse();
    if (over_panel) {
        leave_mouse();
    }
    const bool allow_scroll = shortcuts && !text_focused_ && !nav.cursor_hidden;
    const auto arrow = edge_cursor(allow_scroll);
    if (arrow) data.cursor.clear();
    ui::HudEvents ev = hud_->update(in, data, static_cast<float>(width), static_cast<float>(height));
    if (bar_) {
        take_page_clicks(sim, in.ctrl, ev);
        ev.minimap_jump = map_events.minimap_jump;
        ev.launch_area = map_events.launch_area;
        ev.camera_delete = map_events.camera_delete;
    }
    if (supervisor_) { // right of the panels, above the info bar: placed after the HUD
        supervisor_->frame(in, *hud_, time);
    }
    const bool over_supervisor = supervisor_ && supervisor_->captures_mouse();

    if (game && ev.disembark && selected_)
        game->client().send(net::Disembark{selected_, sim::ObjectId{ev.disembark}});
    if (game && ev.set_speed) game->command(sim::cmd::SetGameSpeed{*ev.set_speed});
    if (game && ev.assign_group > 0) game->command(sim::cmd::SetGroup{ev.assign_group, sim.selection()});
    if (ev.select_group > 0 && view.latest) {
        sim.set_selection(view.latest->groups[static_cast<std::size_t>(ev.select_group - 1)]);
    }
    if (ev.camera_save > 0) {
        cameras_[static_cast<std::size_t>(ev.camera_save - 1)] = scene.camera;
    }
    if (ev.camera_restore > 0 && cameras_[static_cast<std::size_t>(ev.camera_restore - 1)]) {
        scene.camera = *cameras_[static_cast<std::size_t>(ev.camera_restore - 1)];
    }
    if (ev.camera_delete > 0) {
        cameras_[static_cast<std::size_t>(ev.camera_delete - 1)].reset();
    }
    if (ev.show_callout && calls) { // a call's row: look at the call
        for (const sim::CalloutInfo& c : *calls) {
            if (c.id == *ev.show_callout) {
                scene.focus_ground(c.place.x, c.place.y);
            }
        }
    }
    // A task's row: look at its object where it is now (a casualty that is carried, a car that
    // drove on), else at the place the event began. data.tasks was made from tasks_shown_, one
    // row a task.
    if (ev.show_task && tasks_shown_ && static_cast<std::size_t>(*ev.show_task) < tasks_shown_->size()) {
        const sim::FreeplayTask& t = (*tasks_shown_)[static_cast<std::size_t>(*ev.show_task)];
        const sim::ObjectState* o = view.latest && t.target ? view.latest->find(t.target) : nullptr;
        const Vec3 place = o ? o->position : t.position;
        scene.focus_ground(place.x, place.y);
    }
    if (ev.launch_area) sim.launch_at(*ev.launch_area);
    if (ev.minimap_jump) {
        scene.focus_ground(ev.minimap_jump->first, ev.minimap_jump->second);
    }
    if (ev.command >= 0 && static_cast<std::size_t>(ev.command) < command_buttons_.size()) {
        sim.press_command(command_buttons_[static_cast<std::size_t>(ev.command)]);
    }
    if (ev.equipment >= 0 && static_cast<std::size_t>(ev.equipment) < equipment_buttons_.size()) {
        sim.press_command(equipment_buttons_[static_cast<std::size_t>(ev.equipment)]);
    }
    if (!ev.buy_unit.empty() || !ev.sell_unit.empty()) { // confirmed in the buy or sell dialog
        sim.trade_unit(ev.buy_unit.empty() ? ev.sell_unit : ev.buy_unit, ev.buy_unit.empty());
    }
    if (!ev.call_unit.empty()) {
        for (const auto& u : catalog_->units) {
            if (u.service == open_service() && !u.prototype.empty() && u.id == ev.call_unit) {
                // The purchase panel's send buttons: `call_count` of them, from the entry or to
                // the point clicked next, with the crew it seated.
                const std::vector<std::string>* crew = ev.call_crew_chosen ? &ev.call_crew : nullptr;
                const std::int64_t full_cost =
                    catalog_->deployment_cost(u, crew ? *crew : catalog_->default_crew(u));
                const auto cost = static_cast<std::int32_t>(
                    std::clamp<std::int64_t>(full_cost, 0, std::numeric_limits<std::int32_t>::max()));
                bool bought = false;
                if (ev.call_to_target) {
                    bought = sim.call_unit_to_target(u.id, u.service, cost, ev.call_count, crew);
                } else {
                    for (int n = 0; n < std::max(1, ev.call_count); ++n) {
                        bought = sim.call_unit(u.id, u.service, cost, false, crew) || bought;
                    }
                }
                if (bought && !nav.show_after_order) open_service(model::Service::Count);
                if (!bought) {
                    money_blink_until_ = time + 2; // not enough money
                }
                break;
            }
        }
    }
    if (nav.browser_autohide && nav.tutorial && input.left_clicked && !hud_->captures_mouse() &&
        !over_panel && !over_supervisor && open_service() != model::Service::Count) {
        open_service(model::Service::Count);
    }
    report_navigator();
    const bool captured = hud_->captures_mouse() || over_panel || over_supervisor;
    if (renderer_) renderer_->show_cursor(!nav.cursor_hidden && (data.cursor.empty() || captured), arrow);
    sim.set_pointer_over_world(!captured);

    list_.clear();
    if (bar_) { // under the page, which leaves an opening for it
        map_panel_.draw(list_, data, *resources_);
    } else {
        const auto* vehicle = hud_->preview_vehicle();
        const auto box = vehicle ? hud_->element_rect(ui::Hud::Part::VehicleInfo, "btnIcon") : render::UiRect{};
        const auto texture = box.empty() ? preview_->draw({}, 0, time)
                                         : preview_->draw(vehicle->prototype, box.width() / box.height(), time);
        hud_->set_vehicle_preview(texture);
    }
    hud_->draw(list_, time);
    if (supervisor_) {
        supervisor_->draw(list_, time);
    }
    script_ui_->draw(list_);
    pages_->draw(list_);
    if (options_open_) {
        options_->draw(list_, static_cast<float>(width), static_cast<float>(height), time);
    }
    last_ms_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();

    // The world gets the mouse only where the HUD is not.
    drivers::InputFrame world = input;
    if (!shortcuts) world.controls = {};
    // Allow scrolling across the bottom bar, but never while dragging a HUD control.
    if (!allow_scroll || ev.call_to_target ||
        (captured && (input.left_button || input.middle_button || input.right_button)))
        world.pointer_active = false;
    if (captured || ev.call_to_target) {
        world.left_clicked = world.right_clicked = world.left_double_clicked = world.right_double_clicked = false;
        world.left_pressed = world.right_pressed = false;
        world.left_button = world.right_button = world.middle_button = false;
        world.mouse_dx = world.mouse_dy = 0;
        world.wheel = world.scroll_turn_x = world.scroll_turn_y = 0;
    }
    if (nav.overlay == 1) list_.quad(screen_rect, {}, 0, 0x66000000u, screen_rect);
    if (nav.overlay) {
        world.mouse_x = w / 2;
        world.mouse_y = screen_height / 2;
    }
    letterbox();
    return world;
}

} // namespace oe::viewer
