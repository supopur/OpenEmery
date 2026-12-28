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
constexpr const char* kBuses[]{"Effects", "Ambience", "Music", "Voice", "Interface"};
static_assert(std::size(kBuses) == audio::kBusCount);

constexpr int kSizes[][2] = {{800, 600},   {1024, 768},  {1280, 720},  {1280, 800},  {1440, 900},
                             {1600, 900},  {1920, 1080}, {2560, 1440}, {3440, 1440}, {3840, 2160}};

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
    toggle("audio", p.audio);
    toggle("original_fire", p.original_fire);
    toggle("traffic", p.traffic);
    toggle("unstuck_vehicles", p.unstuck_vehicles);
    toggle("blue_lights_full_response", p.blue_lights_full_response);
    toggle("squad_always_run", p.squad_always_run);
    toggle("hud", p.hud);
    slider("ui_scale", p.scale, 0.5f, 2);
    slider("master", p.master);
    slider("doppler", p.doppler, 0, 2);
    for (std::size_t i = 0; i < p.volume.size(); ++i)
        slider(kBuses[i], p.volume[i]);
    if (load) {
        p.width = static_cast<int>(std::clamp<std::int64_t>(table.get_int("width", 1280), 800, 7680));
        p.height = static_cast<int>(std::clamp<std::int64_t>(table.get_int("height", 720), 600, 4320));
        p.player = table.get_string("player", "Player");
    } else {
        table.set("width", p.width);
        table.set("height", p.height);
        table.set("player", p.player);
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
        option_slider("hud_scale", "Interface Scale", p.scale, 0.5f, 2.0f, "%.2fx");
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
                           "Player units always run instead of only when alerted or hurt. The host "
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
        Preferences fresh;
        if (tab == 0) {
            p.fullscreen = fresh.fullscreen;
            p.width = fresh.width;
            p.height = fresh.height;
            p.vsync = fresh.vsync;
            p.hud = fresh.hud;
            p.scale = fresh.scale;
            p.original_fire = fresh.original_fire;
            p.traffic = fresh.traffic;
            p.unstuck_vehicles = fresh.unstuck_vehicles;
            p.blue_lights_full_response = fresh.blue_lights_full_response;
            p.squad_always_run = fresh.squad_always_run;
            p.player = fresh.player;
        } else if (tab == 1) {
            p.graphics = fresh.graphics;
        } else if (tab == 2) {
            p.audio = fresh.audio;
            p.master = fresh.master;
            p.volume = fresh.volume;
            p.doppler = fresh.doppler;
        } else {
            for (auto& s : p.mod)
                s.value = s.def;
        }
    }

    if (back("Cancel")) {
        shader_trust.reset();
        previous();
        return;
    }
    if (!ok("OK"))
        return;

    if (auto saved = render::save_graphics_settings(game.graphics_file, p.graphics); !saved) {
        game.message = saved.error().message;
        return;
    }
    game.message.clear();
    server::save_mod_config(viewer::mod_settings_folder(), p.mod,
                            [&](const auto& msg) { game.message = msg; });
    if (!game.message.empty())
        return;
    bool resize =
        p.fullscreen != game.prefs.fullscreen || p.width != game.prefs.width || p.height != game.prefs.height;
    game.prefs = p;
    if (!game.save_preferences())
        return;
    if (resize)
        drivers::configure_window(*game.window, p.fullscreen, p.width, p.height);
    shader_trust.reset();
    previous();
}
} // namespace oe::game
