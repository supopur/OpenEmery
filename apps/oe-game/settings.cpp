#include "game.hpp"
#include "oe/codec/native/toml.hpp"
#include "oe/server/mod_config.hpp"
#include "sim_view.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <span>
#include <string>
#include <string_view>

namespace oe::game {
namespace {
static_assert(std::size(kBuses) == audio::kBusCount);

// One description for both directions of the game preferences file. Graphics and mod
// settings already have their own files which the editor and server also read.
void preferences(codec::native::Table& table, Preferences& p, bool load) {
    auto toggle = [&](const char* key, bool& flag) {
        if (!load)
            table.set(key, flag);
        else if (auto* v = table.find(key)) {
            if (auto* b = std::get_if<bool>(&v->data))
                flag = *b;
        }
    };
    auto slider = [&](const char* key, float& value, float lo = 0, float hi = 1) {
        if (!load)
            table.set(key, static_cast<double>(value));
        else if (auto* v = table.find(key)) {
            if (auto* n = std::get_if<double>(&v->data); n && std::isfinite(*n))
                value = std::clamp(static_cast<float>(*n), lo, hi);
        }
    };
    toggle("fullscreen", p.fullscreen);
    toggle("vsync", p.vsync);
    toggle("record", p.record);
    toggle("audio", p.audio);
    toggle("original_fire", p.original_fire);
    toggle("traffic", p.traffic);
    toggle("unstuck_vehicles", p.unstuck_vehicles);
    toggle("send_script_errors", p.send_script_errors);
    toggle("blue_lights_full_response", p.blue_lights_full_response);
    toggle("squad_always_run", p.squad_always_run);
    toggle("hud", p.hud);
    toggle("new_interface", p.new_interface);
    auto pictures = [&](const char* key, model::PictureSource& source) {
        if (load) {
            const std::string word = table.get_string(key);
            source = word == "rendered"   ? model::PictureSource::Rendered
                     : word == "original" ? model::PictureSource::Original
                                          : model::PictureSource::Unset;
        } else if (source != model::PictureSource::Unset) {
            table.set(key, source == model::PictureSource::Rendered ? "rendered" : "original");
        }
    };
    pictures("vehicle_pictures", p.vehicle_pictures);
    pictures("people_pictures", p.people_pictures);
    pictures("service_pictures", p.service_pictures);
    if (load) {
        if (const auto* v = table.find("mod_interface")) {
            if (const auto* choices = std::get_if<codec::native::Table>(&v->data)) {
                for (const auto& [key, value] : choices->entries) {
                    const auto* word = std::get_if<std::string>(&value.data);
                    if (word && (*word == "new" || *word == "legacy"))
                        p.mod_interface[key] = *word == "new";
                }
            }
        }
    } else if (!p.mod_interface.empty()) {
        codec::native::Table choices;
        for (const auto& [key, is_new] : p.mod_interface)
            choices.set(key, is_new ? "new" : "legacy");
        table.set("mod_interface", std::move(choices));
    }
    if (load) {
        if (const auto* v = table.find("keys")) {
            if (const auto* chosen = std::get_if<codec::native::Table>(&v->data)) {
                for (const auto& [id, value] : chosen->entries) {
                    const auto* action = model::find_key_action(id);
                    const auto* names = std::get_if<codec::native::Array>(&value.data);
                    if (!action || !names)
                        continue;
                    model::KeySlots slots{model::kNoKey, model::kNoKey};
                    for (std::size_t i = 0; i < slots.size() && i < names->size(); ++i) {
                        if (const auto* name = std::get_if<std::string>(&(*names)[i].data))
                            slots[i] = model::key_by_name(*name);
                    }
                    p.keys[action->control] = slots;
                }
            }
        }
    } else if (!p.keys.empty()) {
        codec::native::Table chosen;
        for (const auto& [control, slots] : p.keys) {
            if (const auto* action = model::find_key_action(control)) {
                codec::native::Array names;
                for (const model::InputKey key : slots)
                    names.emplace_back(std::string(model::key_name(key)));
                chosen.set(action->id, std::move(names));
            }
        }
        table.set("keys", std::move(chosen));
    }
    slider("ui_scale", p.scale, 0.5f, 2);
    slider("master", p.master);
    slider("doppler", p.doppler, 0, 2);
    for (std::size_t i = 0; i < p.volume.size(); ++i)
        slider(kBuses[i], p.volume[i]);
    if (load) {
        p.width = static_cast<int>(std::clamp<std::int64_t>(table.get_int("width", 1280), 800, 7680));
        p.height = static_cast<int>(std::clamp<std::int64_t>(table.get_int("height", 720), 600, 4320));
        p.edge_scroll = static_cast<int>(std::clamp<std::int64_t>(table.get_int("edge_scroll", 2), 0, 3));
        p.player = table.get_string("player", "Player");
        p.record_minutes = static_cast<int>(std::clamp<std::int64_t>(
            table.get_int("record_minutes", 10), kRecordMinutes[0],
            kRecordMinutes[std::size(kRecordMinutes) - 1]));
    } else {
        table.set("width", p.width);
        table.set("height", p.height);
        table.set("edge_scroll", p.edge_scroll);
        table.set("player", p.player);
        table.set("record_minutes", p.record_minutes);
    }
}

struct PdaGraphicsVisitor {
    Screen& ui;
    bool changed = false;
    const char* last_group = nullptr;

    void section(const render::GraphicsField& f) {
        if (!last_group || std::strcmp(last_group, f.group) != 0) {
            last_group = f.group;
            ui.option_section(render::graphics_group_title(f.group));
        }
    }

    template <class T> void flag(const render::GraphicsField& f, T& value) {
        section(f);
        std::string id = std::string(f.group) + "_" + f.key;
        if (ui.option_stepper(id.c_str(), f.label, value ? "On" : "Off", true, f.help) != 0) {
            value = !value;
            changed = true;
        }
    }

    template <class T> void real(const render::GraphicsField& f, T& value, float lo, float hi) {
        section(f);
        std::string id = std::string(f.group) + "_" + f.key;
        float x = value;
        if (ui.option_slider(id.c_str(), f.label, x, lo, hi, "%.2f", true, f.help)) {
            value = x;
            changed = true;
        }
    }

    template <class T> void whole(const render::GraphicsField& f, T& value, unsigned lo, unsigned hi) {
        section(f);
        std::string id = std::string(f.group) + "_" + f.key;
        int x = static_cast<int>(value);
        if (ui.option_int_slider(id.c_str(), f.label, x, static_cast<int>(lo), static_cast<int>(hi), true,
                                 f.help)) {
            value = static_cast<T>(x);
            changed = true;
        }
    }

    template <class T>
    void one_of(const render::GraphicsField& f, T& value, std::span<const std::uint32_t> allowed) {
        section(f);
        std::string id = std::string(f.group) + "_" + f.key;
        std::size_t idx = 0;
        for (std::size_t i = 0; i < allowed.size(); ++i)
            if (allowed[i] == value)
                idx = i;
        int d = ui.option_stepper(id.c_str(), f.label, std::to_string(value), true, f.help);
        if (d != 0 && !allowed.empty()) {
            idx = (idx + allowed.size() + static_cast<std::size_t>(d > 0 ? 1 : -1)) % allowed.size();
            value = static_cast<T>(allowed[idx]);
            changed = true;
        }
    }

    template <class E>
    void choice(const render::GraphicsField& f, E& value, std::span<const char* const> names) {
        section(f);
        std::string id = std::string(f.group) + "_" + f.key;
        std::size_t idx = static_cast<std::size_t>(value);
        const char* cur = idx < names.size() ? render::graphics_choice_title(names[idx]) : "";
        int d = ui.option_stepper(id.c_str(), f.label, cur, true, f.help);
        if (d != 0 && !names.empty()) {
            idx = (idx + names.size() + static_cast<std::size_t>(d > 0 ? 1 : -1)) % names.size();
            value = static_cast<E>(idx);
            changed = true;
        }
    }
};

void mod_settings(Screen& ui, Preferences& p) {
    if (p.mod.empty()) {
        ImGui::Spacing();
        ImGui::TextWrapped("The current game has no mod settings. Load a modification that declares "
                           "settings to configure it here.");
        return;
    }
    std::string mod;
    for (std::size_t i = 0; i < p.mod.size(); ++i) {
        auto& s = p.mod[i];
        if (s.mod != mod) {
            ui.option_section(s.title.c_str());
            mod = s.mod;
        }
        std::string id = "mod_" + std::to_string(i);
        auto& v = s.value;
        const char* tip = s.tooltip.empty() ? nullptr : s.tooltip.c_str();
        switch (s.type) {
        case model::ConfigType::Bool:
            if (ui.option_stepper(id.c_str(), s.label.c_str(), v.integer ? "On" : "Off", true, tip) != 0)
                v.integer = v.integer ? 0 : 1;
            break;
        case model::ConfigType::Choice:
            if (!s.choices.empty()) {
                std::size_t idx = std::clamp<std::size_t>(static_cast<std::size_t>(v.integer), 0,
                                                          s.choices.size() - 1);
                int d = ui.option_stepper(id.c_str(), s.label.c_str(), s.choices[idx], true, tip);
                if (d != 0)
                    v.integer = static_cast<int>(
                        (idx + s.choices.size() + static_cast<std::size_t>(d > 0 ? 1 : -1)) %
                        s.choices.size());
            }
            break;
        case model::ConfigType::Int:
            ui.option_int_slider(id.c_str(), s.label.c_str(), v.integer, s.min_int, s.max_int, true, tip);
            break;
        case model::ConfigType::Float:
            ui.option_slider(id.c_str(), s.label.c_str(), v.number, s.min_float, s.max_float, "%.3f", true,
                             tip);
            break;
        case model::ConfigType::String:
            ui.option_text(id.c_str(), s.label.c_str(), v.text, "", model::kMaxConfigText, true, tip);
            break;
        }
    }
}
} // namespace

std::string Game::mod_key(std::size_t index) const {
    if (index == 0 || index >= mods.size())
        return {};
    const Mod& mod = mods[index];
    return mod.info.id.empty() ? utf8(mod.path.filename()) : mod.info.id;
}

bool Game::uses_new_interface(const Preferences& p) const {
    if (const std::string key = mod_key(active); !key.empty()) {
        if (const auto chosen = p.mod_interface.find(key); chosen != p.mod_interface.end())
            return chosen->second;
        const auto use = mods[active].info.game_interface.use;
        if (use != model::InterfaceKind::Unset)
            return use == model::InterfaceKind::New;
    }
    return p.new_interface;
}

bool Game::asks_interface() const {
    if (show_interface_question)
        return true;
    const std::string key = mod_key(active);
    return !key.empty() && mod_replaces_panels && prefs.new_interface &&
           mods[active].info.game_interface.use == model::InterfaceKind::Unset &&
           !prefs.mod_interface.contains(key);
}

void Game::load_preferences() {
    if (auto dir = drivers::preferences_folder("graphics")) {
        graphics_file = path_of(*dir) / "graphics.toml";
        prefs.graphics = render::load_graphics_settings(graphics_file).settings;
    }
    if (auto dir = drivers::preferences_folder("oe-game")) {
        file = path_of(*dir) / "game.toml";
        std::ifstream in(file, std::ios::binary);
        if (!in)
            return;
        std::string content{std::istreambuf_iterator<char>(in), {}};
        if (auto parsed = codec::native::parse_toml(content)) {
            base = path_of(parsed->get_string("game"));
            preferences(*parsed, prefs, true);
            if (const auto* scores = parsed->find("campaign")) {
                if (const auto* table = std::get_if<codec::native::Table>(&scores->data)) {
                    for (const auto& [key, value] : table->entries) {
                        if (const auto* score = std::get_if<std::int64_t>(&value.data);
                            score && *score >= 0 && *score <= 100)
                            best_scores[key] = static_cast<int>(*score);
                    }
                }
            }
        }
    }
}

bool Game::save_preferences() {
    codec::native::Table table;
    table.set("game", utf8(base));
    preferences(table, prefs, false);
    if (!best_scores.empty()) {
        codec::native::Table campaign;
        for (const auto& [key, score] : best_scores)
            campaign.set(key, score);
        table.set("campaign", std::move(campaign));
    }
    if (file.empty()) {
        message = "No preferences folder available.";
        return false;
    }
    auto temp = file;
    temp += ".new";
    std::ofstream out(temp, std::ios::binary);
    out << codec::native::write_toml(table);
    out.close();
    std::error_code ec;
    if (out)
        fs::rename(temp, file, ec);
    if (!out || ec) {
        message = "Could not save game preferences.";
        return false;
    }
    return true;
}

void Menu::settings() {
    constexpr const char* tabs[] = {"Game", "Graphics", "Sound", "Mods"};
    if (tab < 0 || tab >= 4)
        tab = 0;

    // Original Options PDA artwork with the purple gears badge and chrome frame.
    panel("MainMenu/Options/multiplayer_background", "Options");

    // Clean PDA-blue viewport over the single baked row so scrollable option rows never clash.
    ImGui::GetWindowDrawList()->AddRectFilledMultiColor(
        point(236, 252), point(788, 486), IM_COL32(28, 128, 186, 255), IM_COL32(24, 118, 178, 255),
        IM_COL32(20, 108, 168, 255), IM_COL32(16, 98, 158, 255));

    // Four top tabs matching optionsmenu.xml (x = 385, 485, 585, 685; y = 189; 100 x 45).
    for (int i = 0; i < 4; ++i) {
        float x = 385.f + static_cast<float>(i) * 100.f;
        bool selected = (tab == i);
        std::string tid = "##opt_tab_" + std::to_string(i);
        if (sprite_button(tid.c_str(), "MainMenu/Options/selector", x, 189, 100, 45, true, selected))
            tab = i;
        bool over = ImGui::IsItemHovered();
        label(tabs[i], x, 191, 100, 20, 11.5f,
              (selected || over) ? IM_COL32_WHITE : IM_COL32(215, 236, 250, 215), 0);
    }

    at(242, 255);
    ImGui::BeginChild(tabs[tab], {542 * scale, 229 * scale});
    auto& p = draft;
    switch (tab) {
    case 0: {
        if (option_stepper("fullscreen", "Fullscreen", p.fullscreen ? "On" : "Off") != 0)
            p.fullscreen = !p.fullscreen;
        std::size_t size_idx = 2; // 1280 x 720
        for (std::size_t i = 0; i < std::size(kSizes); ++i)
            if (kSizes[i][0] == p.width && kSizes[i][1] == p.height)
                size_idx = i;
        int sd = option_stepper("res", "Screen Resolution",
                                std::to_string(p.width) + " x " + std::to_string(p.height), !p.fullscreen);
        if (sd != 0) {
            size_idx = (size_idx + std::size(kSizes) + static_cast<std::size_t>(sd > 0 ? 1 : -1)) %
                       std::size(kSizes);
            p.width = kSizes[size_idx][0];
            p.height = kSizes[size_idx][1];
        }
        if (option_stepper("vsync", "Vertical Sync", p.vsync ? "On" : "Off") != 0)
            p.vsync = !p.vsync;
        if (option_stepper("hud", "Game Interface", p.hud ? "On" : "Off") != 0)
            p.hud = !p.hud;
        if (option_stepper("new_interface", "In-game interface", p.new_interface ? "New" : "Legacy") != 0)
            p.new_interface = !p.new_interface;
        option_slider("hud_scale", "Interface Scale", p.scale, 0.5f, 2.0f, "%.2fx");
        if (const int step = option_stepper("edge_scroll", "Edge Scrolling", kEdgeScroll[p.edge_scroll],
                                            true, kEdgeScrollHelp))
            p.edge_scroll = (p.edge_scroll + step + 4) % 4;
        if (option_stepper("fire_rules", "Fire Simulation", p.original_fire ? "Original" : "Realistic",
                           true, "The host chooses fire rules and effects for everyone in multiplayer.") != 0)
            p.original_fire = !p.original_fire;
        if (option_stepper("traffic", "Civilian Traffic", p.traffic ? "On" : "Off") != 0)
            p.traffic = !p.traffic;
        if (option_stepper("unstuck", "Unstuck Vehicles", p.unstuck_vehicles ? "On" : "Off", true,
                           "Your jammed vehicle drives through vehicles and people after 15 s. The host "
                           "chooses for everyone in multiplayer.") != 0)
            p.unstuck_vehicles = !p.unstuck_vehicles;
        if (option_stepper("blue_lights_response", "Blue Lights Response",
                           p.blue_lights_full_response ? "Full" : "Lights Only", true,
                           "Blue lights in legacy mods also trigger siren driving (yielding, overtaking, "
                           "junction priority). The host chooses for everyone in multiplayer.") != 0)
            p.blue_lights_full_response = !p.blue_lights_full_response;
        if (option_stepper("walk_speed", "Walking Speed", p.squad_always_run ? "Run" : "Dynamic", true,
                           "Dynamic makes crews run to board, fetch gear or respond to danger. The host "
                           "chooses for everyone in multiplayer.") != 0)
            p.squad_always_run = !p.squad_always_run;
        option_text("player", "Player Name", p.player, "Your name", 64);
        break;
    }
    case 1: {
        static constexpr const char* kTierNames[] = {"Low", "Medium", "High", "Ultra"};
        std::string tier_label = kTierNames[static_cast<std::size_t>(p.graphics.tier)];
        if (p.graphics.is_custom())
            tier_label += " (Custom)";
        int td = option_stepper("tier", "Quality Preset", tier_label, true,
                                "Sets all graphics options to a preset tier.");
        if (td != 0) {
            std::size_t idx = static_cast<std::size_t>(p.graphics.tier);
            idx = (idx + render::kGraphicsTiers.size() + static_cast<std::size_t>(td > 0 ? 1 : -1)) %
                  render::kGraphicsTiers.size();
            p.graphics = p.graphics.with_tier(render::kGraphicsTiers[idx]);
        }
        PdaGraphicsVisitor visitor{*this};
        render::visit_graphics_fields(p.graphics, visitor);
        if (visitor.changed)
            p.graphics.sanitize();
        if (!shader_trust) {
            shader_trust = std::make_unique<drivers::ModShaderSession>(
                drivers::graphics_preferences_folder(), false);
            (void)shader_trust->load(game.files, false); // only lists the mods
        }
        if (!shader_trust->mods().empty()) {
            option_section("Mod shaders");
            for (std::size_t i = 0; i < shader_trust->mods().size(); ++i) {
                const std::string mod = shader_trust->mods()[i];
                const std::string id = "shader_mod_" + std::to_string(i);
                const bool trusted = shader_trust->trusted(mod);
                if (option_stepper(id.c_str(), mod.c_str(), trusted ? "Trusted" : "Not trusted", true,
                                   "Lets this mod run its own programs on your graphics card. "
                                   "Needs Allow mod shaders.") != 0) {
                    shader_trust->set_trusted(mod, !trusted); // saved at once
                }
            }
        }
        break;
    }
    case 2:
        if (option_stepper("audio_on", "Enable Audio", p.audio ? "On" : "Off") != 0)
            p.audio = !p.audio;
        option_slider("master", "Master Volume", p.master, 0.0f, 1.0f, "%.2f", p.audio);
        for (std::size_t i = 0; i < p.volume.size(); ++i)
            option_slider(kBuses[i], kBuses[i], p.volume[i], 0.0f, 1.0f, "%.2f", p.audio);
        option_slider("doppler", "Doppler Scale", p.doppler, 0.0f, 2.0f, "%.2fx", p.audio);
        break;
    case 3:
        mod_settings(*this, p);
        break;
    }
    ImGui::EndChild();

    if (pda_button("Reset", 462, 507, 100, 22)) {
        reset_page();
    }

    if (back("Cancel")) {
        shader_trust.reset();
        previous();
        return;
    }
    if (!ok("OK"))
        return;

    if (apply_settings())
        previous();
}
} // namespace oe::game
