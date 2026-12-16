#include "hud_view.hpp"
#include "system_font.hpp"

#include "oe/codec/legacy/fonts.hpp"
#include "oe/codec/legacy/ui.hpp"
#include "oe/codec/legacy/xml.hpp"
#include "oe/render/texture_decode.hpp"
#include "oe/script/legacy_interface.hpp"

#include <algorithm>
#include <chrono>
#include <initializer_list>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>

namespace oe::viewer {

// Pictures and fonts for the HUD, uploaded on first use (not sRGB: the HUD is
// drawn after tone mapping, in the colours the art was made in).
class HudResources final : public ui::UiResources {
  public:
    HudResources(AssetLoader& loader, drivers::Renderer& renderer) : loader_(loader), renderer_(renderer) {}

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
        model::Image img = render::decode_texture(*t->texture);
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

ui::RadarSymbol symbol_for(model::Service s, bool vehicle) {
    using R = ui::RadarSymbol;
    switch (s) {
    case model::Service::Fire:
        return vehicle ? R::FireVehicle : R::FirePerson;
    case model::Service::Police:
        return vehicle ? R::PoliceVehicle : R::PolicePerson;
    case model::Service::Ambulance:
        return vehicle ? R::AmbulanceVehicle : R::AmbulancePerson;
    default:
        return vehicle ? R::TechnicalVehicle : R::TechnicalPerson;
    }
}

} // namespace

HudView::HudView() = default;
HudView::~HudView() = default;

void HudView::load(AssetLoader& loader, drivers::Renderer& renderer, const std::string& map_path, Scene& scene,
                   SimView& sim) {
    const auto t0 = std::chrono::steady_clock::now();
    const codec::legacy::FileReader read = [&loader](const std::string& p) { return loader.read(p); };
    resources_ = std::make_unique<HudResources>(loader, renderer);
    std::vector<std::string> warnings;

    // Texts (US English: the only language of 911: First Responders).
    resources_->table() = codec::legacy::load_string_tables(read, "us", &warnings);
    auto script_strings = std::make_shared<model::StringTable>(resources_->table());
    sim.set_game_string([script_strings](std::string_view key) -> std::optional<std::string> {
        if (const std::string* s = script_strings->find(key)) {
            return *s;
        }
        return std::nullopt;
    });

    // Units that can be called, for the vehicle list and the portraits.
    catalog_ = std::make_unique<model::UnitCatalog>(codec::legacy::load_unit_catalog(loader.vfs().list(), read,
                                                                                   &warnings));
    std::vector<SimView::CallableUnit> callable;
    for (const auto& u : catalog_->units) {
        if (!u.prototype.empty()) {
            callable.push_back({u.prototype, u.service, u.vehicle});
        }
    }
    sim.set_callable(std::move(callable));
    renderer_ = &renderer;
    script::reset_navigator();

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
    dialogs.help_text = dialog("mod:UI/Game/HelpTextWindow/HelpTextWindow.xml");
    if (!dialogs.navigator && !dialogs.infobar && !dialogs.radar) {
        scene.notes.push_back("hud: no interface files; HUD off");
        resources_.reset();
        return;
    }

    // Free play settings: start money and the clock.
    if (auto bytes = loader.read("Specs/fp_params_endless.xml")) {
        if (auto doc = codec::legacy::read_legacy_xml(*bytes)) {
            if (const auto* params = doc->root.child("freeplayparameters")) {
                if (const auto* budget = params->child("StartBudget")) {
                    sim.set_start_money(budget->get_int("value").value_or(0));
                }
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
    for (const auto& w : warnings) {
        loader.warn("hud: " + w);
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    char note[200];
    std::snprintf(note, sizeof note, "hud: %zu texts, %zu units, %zu warnings, loaded in %.0f ms",
                  resources_->table().entries.size(), catalog_->units.size(), warnings.size(), ms);
    scene.notes.push_back(note);
}

int HudView::symbol_kind(const SimView& sim, sim::ObjectId id) {
    if (const auto it = symbol_kinds_.find(id.value); it != symbol_kinds_.end()) {
        return it->second;
    }
    int kind = -1;
    if (const SimView::UnitInfo* info = sim.unit(id)) {
        if (const model::UnitEntry* u = catalog_->for_prototype(info->prototype)) {
            kind = static_cast<int>(symbol_for(u->service, u->vehicle));
        }
    }
    symbol_kinds_.emplace(id.value, static_cast<std::int8_t>(kind));
    return kind;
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

bool HudView::command_visible(const std::string& icon) {
    const ui::UiImage* image = resources_->image("mod:UI/Game/Icons/Commands/" + icon + "_normal.dds");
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

void HudView::commands(SimView& sim) {
    ui::HudData& data = data_;
    // The bar, rebuilt when the simulation made a new one, the selection or the picked
    // command changed (copied from the simulation view only then: no allocations per frame).
    if (sim.command_bar_serial() != bar_serial_ || sim.current_command() != bar_current_ ||
        bar_units_ != sim.selection()) {
        const SimView::CommandBar bar = sim.command_bar();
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
                if (shown.size() >= (b.equipment ? 10u : 20u) || !command_visible(b.icon)) {
                    continue;
                }
                ui::HudData::Command c;
                c.images = command_images(b.icon);
                c.enabled = b.enabled;
                c.current = script::same_command_name(b.name, bar_current_);
                shown.push_back(std::move(c));
                buttons.push_back(b);
            }
        }
        status_command_ = -2;
    }
    // The status line: the unit, and the command under the pointer.
    if (data.selection) {
        const int hovered = hud_->hovered_command() >= 0 ? hud_->hovered_command()
                            : hud_->hovered_equipment() >= 0 ? 100 + hud_->hovered_equipment()
                            : hud_->hovered_equip_button()   ? 1000
                                                             : -1;
        if (hovered != status_command_) {
            status_command_ = hovered;
            const script::CommandButton* b =
                hovered >= 100 && static_cast<std::size_t>(hovered - 100) < equipment_buttons_.size()
                    ? &equipment_buttons_[static_cast<std::size_t>(hovered - 100)]
                : hovered >= 0 && static_cast<std::size_t>(hovered) < command_buttons_.size()
                    ? &command_buttons_[static_cast<std::size_t>(hovered)]
                    : nullptr;
            data.selection->name = unit_name_;
            static const std::string kEquip = "GetEquipment"; // "Equip" (Lang/*/command.xml)
            if (b || hovered == 1000) {
                const std::string& label = resources_->strings().text(b ? b->label : kEquip);
                data.selection->name += unit_name_.empty() ? label : " - " + label;
            }
        }
    }
    // The pointer over the world: the cursor of the command a right click would run.
    const SimView::Pointer p = sim.pointer();
    data.cursor = p.valid && !p.cursor.empty() && !sim.selection().empty() ? cursor_image(p.cursor) : std::string();
    // Money that cannot pay blinks.
    data.money_blink = money_blink_until_ > 0 && last_time_ < money_blink_until_;
    // The navigator as scripts set it.
    const script::NavigatorState st = script::navigator_state();
    data.navigator_hidden = st.hidden;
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
    for (const auto& [name, service] : kServices) {
        if (what == name) {
            hud_->open_service(service);
            return true;
        }
    }
    if (what == "messages") {
        hud_->set_collapsed(ui::Hud::Part::Basewindow, false);
        return true;
    }
    return false;
}

drivers::InputFrame HudView::frame(const drivers::InputFrame& input, SimView& sim, Scene& scene,
                                   std::uint32_t width, std::uint32_t height, double time) {
    last_time_ = time;
    if (!hud_) {
        return input;
    }
    const auto t0 = std::chrono::steady_clock::now();
    sim::SimRunner* runner = sim.runner();
    const auto view = runner ? runner->view() : sim::SimRunner::View{};

    // What to show. The same HudData every frame, so its storage is reused.
    ui::HudData& data = data_;
    data.symbols.clear();
    data.ticker.clear();
    data.injured = data.dead = 0;
    data.minimap_image = minimap_;
    const auto& b = sim.minimap_bounds();
    data.world_x0 = b[0];
    data.world_y0 = b[1];
    data.world_x1 = b[2];
    data.world_y1 = b[3];
    data.camera_x = scene.camera.target.x;
    data.camera_y = scene.camera.target.y;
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
                // Without a duration of its own a hint stays 5 seconds (**unknown**).
                hint_until_ = time + (m.duration >= 0 ? m.duration : 5.0f);
            } else {
                data.ticker.push_back(m.text);
            }
        }
        if (time >= hint_until_) {
            data.hint.clear();
        }
        data.money = snap.money;
        data.game_speed = snap.game_speed;
        data.time_of_day_seconds = snap.time_of_day;
        for (std::size_t g = 0; g < data.groups_used.size(); ++g) {
            data.groups_used[g] = !snap.groups[g].empty();
        }
        for (const auto& o : snap.objects) {
            if (o.flags & (sim::kHidden | sim::kInVehicle)) {
                continue;
            }
            if (o.flags & sim::kDead) {
                ++data.dead;
                continue;
            }
            if (o.flags & sim::kInjured) {
                ++data.injured;
                data.symbols.push_back({o.position.x, o.position.y, ui::RadarSymbol::Injured});
                continue;
            }
            if (const int kind = symbol_kind(sim, o.id); kind >= 0) {
                data.symbols.push_back({o.position.x, o.position.y, static_cast<ui::RadarSymbol>(kind)});
            }
        }
        for (const auto& f : snap.fire_emitters) {
            data.symbols.push_back({f.position.x, f.position.y, ui::RadarSymbol::Fire});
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
                    s.portrait = catalog_->portrait_image(info->prototype);
                    s.name = info->name;
                    if (const auto it = catalog_->portraits.find(model::unit_prototype_key(info->prototype));
                        it != catalog_->portraits.end() && !it->second.text.empty()) {
                        s.name = resources_->strings().text(it->second.text);
                    }
                }
                unit_name_ = s.name;
                status_command_ = -2;
                data.selection = std::move(s);
            }
            data.selection->health = o->health;
            data.selection->injured = (o->flags & sim::kInjured) != 0;
        }
    }

    // The casualty a selected paramedic or doctor is treating (or carrying), else the
    // one under the pointer.
    data.casualty.reset();
    data.real_time = time;
    if (view.latest) {
        const sim::ObjectState* h = view.latest->find(sim.hovered());
        if (const sim::ObjectState* me = sim.selection().empty() ? nullptr : view.latest->find(sim.selection().front());
            me && me->patient) {
            if (const sim::ObjectState* patient = view.latest->find(me->patient)) {
                h = patient;
            }
        }
        const SimView::UnitInfo* u = h ? sim.unit(h->id) : nullptr;
        if (h && (h->flags & (sim::kInjured | sim::kDead)) != 0) {
            data.casualty = ui::HudData::Casualty{h->health, (h->flags & sim::kDead) != 0, false};
        } else if (h && u && u->vehicle && h->health < 1) {
            data.casualty = ui::HudData::Casualty{h->health, false, true};
        }
    }

    commands(sim);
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
    left_was_down_ = input.left_button;
    right_was_down_ = input.right_button;
    const ui::HudEvents ev =
        hud_->update(in, data, static_cast<float>(width), static_cast<float>(height));

    // Keys: keypad 0-3 game speed, 1-6 groups.
    ui::HudEvents keys;
    constexpr drivers::Key kSpeedKeys[] = {drivers::Key::Keypad0, drivers::Key::Keypad1, drivers::Key::Keypad2,
                                           drivers::Key::Keypad3};
    constexpr float kSpeeds[] = {0, 1, 2, 4};
    for (int i = 0; i < 4; ++i) {
        if (input.was_pressed(kSpeedKeys[i])) {
            keys.set_speed = kSpeeds[i];
        }
    }
    for (int g = 1; g <= 6; ++g) {
        if (input.was_pressed(static_cast<drivers::Key>(static_cast<int>(drivers::Key::Num0) + g))) {
            (in.ctrl ? keys.assign_group : keys.select_group) = g;
        }
    }

    // Orders.
    for (const ui::HudEvents* e : std::initializer_list<const ui::HudEvents*>{&ev, &keys}) {
        if (runner && e->set_speed) {
            runner->submit(sim::cmd::SetGameSpeed{*e->set_speed});
        }
        if (runner && e->assign_group > 0) {
            runner->submit(sim::cmd::SetGroup{e->assign_group, sim.selection()});
        }
        if (e->select_group > 0 && view.latest) {
            sim.set_selection(view.latest->groups[static_cast<std::size_t>(e->select_group - 1)]);
        }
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
    if (ev.minimap_jump) {
        scene.camera.target.x = ev.minimap_jump->first;
        scene.camera.target.y = ev.minimap_jump->second;
    }
    if (ev.command >= 0 && static_cast<std::size_t>(ev.command) < command_buttons_.size()) {
        sim.press_command(command_buttons_[static_cast<std::size_t>(ev.command)]);
    }
    if (ev.equipment >= 0 && static_cast<std::size_t>(ev.equipment) < equipment_buttons_.size()) {
        sim.press_command(equipment_buttons_[static_cast<std::size_t>(ev.equipment)]);
    }
    if (!ev.call_unit.empty()) {
        for (const auto& u : catalog_->units) {
            if (u.service == hud_->open_service() && !u.prototype.empty() && u.id == ev.call_unit) {
                std::string name = u.id;
                std::vector<std::string> crew; // its default crew (unit.xml <personnel>)
                for (const auto& c : u.crew) {
                    const model::UnitEntry* person = catalog_->find(c.unit);
                    for (int i = 0; person && !person->prototype.empty() && i < c.count; ++i) {
                        crew.push_back(person->prototype);
                    }
                }
                if (!sim.call_unit(u.prototype, name, u.price, u.vehicle, std::move(crew))) {
                    money_blink_until_ = time + 2; // not enough money
                }
                if (u.service == model::Service::Fire) {
                    script::change_navigator([&](script::NavigatorState& st) { st.selected_vehicle = u.id; });
                }
                break;
            }
        }
    }
    // What scripts ask of the navigator, and what they may read back.
    {
        const bool open = !hud_->collapsed(ui::Hud::Part::Navigator) && !data.navigator_hidden;
        const bool fire = hud_->open_service() == model::Service::Fire;
        script::change_navigator([&](script::NavigatorState& st) {
            st.window_open = open;
            st.fire_window_open = fire;
        });
    }
    // The command's cursor replaces the system's over the world.
    if (renderer_) {
        renderer_->show_cursor(data.cursor.empty() || hud_->captures_mouse());
    }
    sim.set_pointer_over_world(!hud_->captures_mouse());

    list_.clear();
    hud_->draw(list_, time);
    last_ms_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();

    // The world gets the mouse only where the HUD is not.
    drivers::InputFrame world = input;
    if (hud_->captures_mouse()) {
        world.left_clicked = world.right_clicked = world.left_double_clicked = false;
        world.left_pressed = world.right_pressed = false;
        world.left_button = world.right_button = world.middle_button = false;
        world.mouse_dx = world.mouse_dy = 0;
        world.wheel = 0;
    }
    return world;
}

} // namespace oe::viewer
