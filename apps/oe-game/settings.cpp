#include "debug_panels/panels.hpp"
#include "game.hpp"
#include "oe/codec/native/toml.hpp"
#include "oe/server/mod_config.hpp"
#include "oe/vfs/path.hpp"
#include "sim_view.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <sstream>

namespace oe::game {
namespace {
constexpr const char* kBuses[]{"Effects", "Ambience", "Music", "Voice", "Interface"};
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
    toggle("audio", p.audio);
    toggle("traffic", p.traffic);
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

void mod_settings(Preferences& p) {
    if (p.mod.empty())
        ImGui::TextWrapped("The current game has no mod settings. Load a modification that declares settings "
                           "to see them here.");
    std::string mod;
    for (auto& s : p.mod) {
        if (s.mod != mod) {
            ImGui::SeparatorText(s.title.c_str());
            mod = s.mod;
        }
        ImGui::PushID(&s);
        auto& v = s.value;
        const auto* label = s.label.c_str();
        switch (s.type) {
        case model::ConfigType::Bool: {
            bool on = v.integer != 0;
            if (ImGui::Checkbox(label, &on))
                v.integer = on;
            break;
        }
        case model::ConfigType::Choice:
            if (ImGui::BeginCombo(label, s.choices[v.integer].c_str())) {
                for (std::size_t i = 0; i < s.choices.size(); ++i)
                    if (ImGui::Selectable(s.choices[i].c_str(), i == static_cast<std::size_t>(v.integer)))
                        v.integer = static_cast<int>(i);
                ImGui::EndCombo();
            }
            break;
        case model::ConfigType::Int:
            ImGui::DragInt(label, &v.integer, static_cast<float>(s.step_int), s.min_int, s.max_int, "%d",
                           ImGuiSliderFlags_AlwaysClamp);
            break;
        case model::ConfigType::Float:
            ImGui::DragFloat(label, &v.number, s.step_float, s.min_float, s.max_float, "%.3f",
                             ImGuiSliderFlags_AlwaysClamp);
            break;
        case model::ConfigType::String:
            input(label, v.text, "", model::kMaxConfigText);
            break;
        }
        if (!s.tooltip.empty() && ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", s.tooltip.c_str());
        ImGui::PopID();
    }
}

struct Option {
    const char* key;
    const char* name;
    const char* hint = nullptr; // absent: switch, leading |: choices, otherwise an argument
};
constexpr Option kAdvanced[] = {
    {"", "Simulation and HUD"},
    {"debug-hud", "Start with debug HUD (F12)"},
    {"debug-overlay", "Frame rate and script log"},
    {"debug-panel", "Open panel",
     "|Frame|Graphics|Render|LOD & Mipmaps|Camera|Lights|Light "
     "features|Sim|Net|Picking|Pathfinding|Selection|Script data|Audio|Weather|Fire|Callouts"},
    {"challenge", "Challenge mode"},
    {"roads", "Show roads"},
    {"squad", "Spawn test squad"},
    {"sim-speed", "Simulation speed", "Multiplier"},
    {"select", "Initial selection", "Unit name"},
    {"hud-open", "Open HUD panels", "fire, police, messages, callouts"},
    {"options", "Show legacy mod options first"},
    {"", "Camera and weather"},
    {"camera", "Orbit camera", "x,y,z,yaw,pitch,distance"},
    {"time-of-day", "Clock", "HH:MM or off"},
    {"sun", "Sun angles", "azimuth,elevation"},
    {"sun-speed", "Sun speed", "degrees / second"},
    {"wet", "Wetness", "0 to 1"},
    {"fog", "Fog", "Intensity"},
    {"snow-cover", "Snow cover", "0 to 1"},
    {"rain", "Rain", "0 to 1"},
    {"snow", "Snow", "0 to 1"},
    {"wind", "Wind", "m/s,degrees"},
    {"storm", "Storm without simulation", "0 to 1"},
    {"storm-flash", "Hold lightning flash"},
    {"", "Graphics overrides"},
    {"graphics", "Quality preset", "|low|medium|high|ultra|saved"},
    {"msaa", "MSAA samples", "|1|2|4|8"},
    {"smaa", "SMAA", "|off|low|high"},
    {"ssr", "Screen-space reflections", "|off|low|medium|high"},
    {"shadows", "Sun shadows", "|off|low|high"},
    {"water", "Water", "|off|low|high"},
    {"fire", "Fire and smoke", "|off|low|high"},
    {"bloom", "Bloom", "Amount, 0 disables"},
    {"beacons", "Rotating beacons", "|on|off"},
    {"light-shadows", "Local light shadows", "|on|off"},
    {"emergency-shadows", "Emergency light shadows", "|off|sidecar|all"},
    {"night-windows", "Lit windows", "|on|off"},
    {"window-light", "Light from windows", "|on|off"},
    {"window-density", "Lit window density", "0 to 1"},
    {"window-brightness", "Window brightness", "0 to 2"},
    {"splashes", "Rain splashes", "|on|off"},
    {"far-layers", "Distant precipitation layers", "|0|1|2|3|4|5|6|7|8"},
    {"", "Scene and lighting"},
    {"decals", "Decals", "|on|off"},
    {"depth-prepass", "Depth prepass", "|on|off"},
    {"shadow-debug", "Show shadow cache"},
    {"ssr-depth-only", "Reflections from depth only"},
    {"lights", "Forced lights", "blue,head,hazard,legacy,group:..."},
    {"light-parts", "Light components", "coronas,polygons,radiation"},
    {"lineup", "Line up a prototype folder"},
    {"clip", "Animation clip", "Name"},
    {"list-clips", "List clips and exit"},
    {"", "Fire, hoses and combat"},
    {"hose", "Hose geometry", "|auto|tube|flat"},
    {"hose-demo", "Hose demo with squad"},
    {"fire-demo", "Ignite objects", "Count"},
    {"fire-test", "Test fire", "|solid|plastic|liquid|gas|electrical|vegetation|metal|all"},
    {"fire-test-agent", "Extinguishing agent", "|jet|spray|foam|powder|co2"},
    {"fire-test-event", "Fire event", "|explosion|flareup|arc"},
    {"fight-demo", "Police fight demo"},
    {"fight-cop", "Police prototype", "Asset path"},
    {"combat-demo", "Combat effects demo"},
    {"", "Logs and automation"},
    {"log-orders", "Log orders"},
    {"log-stubs", "Report script stubs"},
    {"log-calls", "Log unusual script calls"},
    {"log-all-calls", "Log every script call"},
    {"input", "Input script", "File path"},
    {"screenshot", "Save screenshot", "Output PNG path"},
    {"show", "Show screenshot preparation"},
    {"size", "Output size", "1280x720"},
    {"time", "Animation time", "Milliseconds"},
    {"sim-time", "Simulate before capture", "Seconds"},
    {"command", "Press selected command", "Name"},
    {"pointer", "Pointer position", "x,y"},
    {"", "Performance and stress tests"},
    {"threads", "Loader threads", "Worker count"},
    {"benchmark", "Benchmark", "Seconds"},
    {"vsync", "Force VSync during benchmarks"},
    {"gpu-wait", "Wait for GPU"},
    {"offscreen", "Offscreen benchmark"},
    {"light-stress", "Flash test vehicles", "Count"},
    {"light-worst", "Use the five-corona vehicle"},
    {"light-compare", "Compare light passes"},
    {"hose-stress", "Moving test hoses", "Count"},
    {"measure-lights", "Measure lighting"},
    {"measure-graphics", "Measure graphics effects", "Frames per variant"},
    {"check-prototypes", "Check every prototype and exit"},
    {"", "LAN and direct connections"},
    {"lan-list", "List LAN games and exit"},
    {"lan-host", "Host LAN game"},
    {"port", "Host port", "42140"},
    {"no-discovery", "Disable LAN advertisement"},
    {"ban-ip", "Blocked IPs", "Comma-separated addresses"},
    {"join", "Join game", "host:port or auto"},
    {"pin", "Host fingerprint", "64 hex digits"},
    {"player", "Player name", "Name"}};

bool positive(std::string_view text, unsigned limit) {
    unsigned n = 0;
    auto end = text.data() + text.size();
    auto result = std::from_chars(text.data(), end, n);
    return result.ec == std::errc{} && result.ptr == end && n > 0 && n <= limit;
}

// Catch accidental large allocations before starting a session or closing the settings page.
std::string validate(const Preferences& p) {
    if (p.target.empty() && !p.overrides.contains("check-prototypes") && !p.overrides.contains("lan-list"))
        return "Select a target first.";
    for (const auto& [key, value] : p.overrides) {
        if (key == "threads" && !positive(value, 256))
            return "Choose between 1 and 256 loader threads.";
        if (key == "measure-graphics" && !positive(value, 1000000))
            return "Enter 1 to 1000000 frames per variant.";
        if ((key == "light-stress" || key == "hose-stress" || key == "fire-demo") && !positive(value, 10000))
            return "Enter a count of 1 to 10000 for --" + key + ".";
        if (key == "size") {
            std::string_view size = value;
            auto x = size.find('x');
            if (x == size.npos || !positive(size.substr(0, x), 8192) || !positive(size.substr(x + 1), 8192))
                return "Use width x height without spaces, up to 8192 per side.";
        }
    }
    return {};
}

void advanced(Menu& menu) {
    auto& p = menu.draft;
    ImGui::TextWrapped("Run starts a session with these overrides. They stay here until you clear them or "
                       "quit. Results and logs go to the console or the selected file.");
    ImGui::Spacing();
    input("Target", p.target, "Map, model, prototype, folder or flat");
    if (ImGui::BeginCombo("Browse assets", "Choose from mounted files")) {
        static std::string search;
        input("Filter", search);
        const auto key = vfs::fold_case(search);
        for (auto& name : menu.game.assets) {
            if (!key.empty() && vfs::fold_case(name).find(key) == std::string::npos)
                continue;
            if (ImGui::Selectable(name.c_str(), p.target == name))
                p.target = name;
        }
        ImGui::EndCombo();
    }
    ImGui::Checkbox("Run simulation", &p.simulate);
    ImGui::SameLine();
    if (ImGui::SmallButton("Clear overrides"))
        p.overrides.clear();
    input("Find option", menu.filter, "Search by name or flag");
    auto query = vfs::fold_case(menu.filter);
    bool show = false;
    for (auto& option : kAdvanced) {
        const std::string key = option.key;
        if (key.empty()) {
            show = !query.empty() || ImGui::CollapsingHeader(option.name);
            continue;
        }
        if (!show || vfs::fold_case(std::string(option.name) + " --" + key).find(query) == std::string::npos)
            continue;
        ImGui::PushID(option.key);
        // An empty argument means a switch is on. Absent keys inherit the normal launch.
        if (!option.hint) {
            bool on = p.overrides.contains(key);
            if (ImGui::Checkbox(option.name, &on)) {
                if (on)
                    p.overrides.try_emplace(key);
                else
                    p.overrides.erase(key);
            }
        } else {
            auto& value = p.overrides[key];
            if (*option.hint == '|') {
                if (ImGui::BeginCombo(option.name, value.empty() ? "Default" : value.c_str())) {
                    if (ImGui::Selectable("Default", value.empty()))
                        value.clear();
                    std::istringstream names(option.hint + 1);
                    for (std::string choice; std::getline(names, choice, '|');)
                        if (ImGui::Selectable(choice.c_str(), choice == value))
                            value = choice;
                    ImGui::EndCombo();
                }
            } else
                input(option.name, value, option.hint);
            if (value.empty())
                p.overrides.erase(key);
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("--%s", option.key);
        ImGui::PopID();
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
        }
    }
}

bool Game::save_preferences() {
    codec::native::Table table;
    table.set("game", utf8(base));
    preferences(table, prefs, false);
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
    constexpr const char* tabs[] = {"Game", "Graphics", "Audio", "Mods", "Advanced"};
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(point(101, 107), point(923, 647), IM_COL32(6, 23, 41, 253), 10 * scale);
    draw->AddRectFilled(point(101, 107), point(923, 165), IM_COL32(12, 65, 101, 255), 10 * scale,
                        ImDrawFlags_RoundCornersTop);
    draw->AddRect(point(101, 107), point(923, 647), IM_COL32(69, 163, 203, 255), 10 * scale);
    label("Settings", 127, 111, 200, 50, 25, IM_COL32_WHITE, true);
    label(game.mods[game.active].info.name, 343, 111, 550, 50, 16, IM_COL32(172, 221, 248, 255));
    for (int i = 0; i < 5; ++i) {
        at(117, 185 + static_cast<float>(i) * 44);
        if (ImGui::Selectable(tabs[i], tab == i, 0, {147 * scale, 38 * scale}))
            tab = i;
    }
    at(290, 182);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {9 * scale, 9 * scale});
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {8 * scale, 5 * scale});
    ImGui::BeginChild(tabs[tab], {611 * scale, 385 * scale});
    ImGui::PushItemWidth(289 * scale);
    auto& p = draft;
    switch (tab) {
    case 0:
        ImGui::SeparatorText("Display");
        ImGui::Checkbox("Fullscreen", &p.fullscreen);
        ImGui::BeginDisabled(p.fullscreen);
        if (ImGui::BeginCombo("Window size",
                              (std::to_string(p.width) + " x " + std::to_string(p.height)).c_str())) {
            constexpr int sizes[][2] = {{800, 600},  {1024, 768},  {1280, 720},  {1280, 800},  {1440, 900},
                                        {1600, 900}, {1920, 1080}, {2560, 1440}, {3440, 1440}, {3840, 2160}};
            for (auto& s : sizes)
                if (ImGui::Selectable((std::to_string(s[0]) + " x " + std::to_string(s[1])).c_str(),
                                      s[0] == p.width && s[1] == p.height)) {
                    p.width = s[0];
                    p.height = s[1];
                }
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
        ImGui::Checkbox("Vertical sync", &p.vsync);
        ImGui::SeparatorText("Gameplay");
        ImGui::Checkbox("Show game interface", &p.hud);
        ImGui::SliderFloat("Interface scale", &p.scale, 0.5f, 2, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
        ImGui::Checkbox("Civilian traffic and pedestrians", &p.traffic);
        input("Multiplayer name", p.player, "Your name", 64);
        break;
    case 1:
        viewer::graphics_controls(p.graphics);
        break;
    case 2:
        ImGui::Checkbox("Enable audio", &p.audio);
        ImGui::BeginDisabled(!p.audio);
        ImGui::SliderFloat("Master volume", &p.master, 0, 1, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SeparatorText("Mixer");
        for (std::size_t i = 0; i < p.volume.size(); ++i)
            ImGui::SliderFloat(kBuses[i], &p.volume[i], 0, 1, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SliderFloat("Doppler scale", &p.doppler, 0, 2, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
        ImGui::EndDisabled();
        break;
    case 3:
        mod_settings(p);
        break;
    case 4:
        advanced(*this);
        break;
    }
    ImGui::PopItemWidth();
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    at(123, 591);
    if (ImGui::Button("Reset page", {137 * scale, 36 * scale})) {
        Preferences fresh;
        if (tab == 0) {
            fresh.graphics = p.graphics;
            fresh.volume = p.volume;
            fresh.master = p.master;
            fresh.audio = p.audio;
            fresh.doppler = p.doppler;
            fresh.mod = p.mod;
            fresh.overrides = p.overrides;
            fresh.target = p.target;
            fresh.simulate = p.simulate;
            p = std::move(fresh);
        } else if (tab == 1)
            p.graphics = fresh.graphics;
        else if (tab == 2) {
            p.volume = fresh.volume;
            p.master = 1;
            p.audio = true;
            p.doppler = 1;
        } else if (tab == 3) {
            for (auto& s : p.mod)
                s.value = s.def;
        } else {
            p.overrides.clear();
            p.target.clear();
            p.simulate = true;
            filter.clear();
        }
    }
    at(607, 591);
    if (ImGui::Button("Cancel", {133 * scale, 36 * scale}))
        previous();
    at(751, 591);
    bool apply = ImGui::Button("Apply", {145 * scale, 36 * scale});
    bool run = false;
    if (tab == 4) {
        at(440, 591);
        run = ImGui::Button("Apply and run", {156 * scale, 36 * scale});
    }
    if (!apply && !run)
        return;
    if (run) {
        game.message = validate(p);
        if (!game.message.empty())
            return;
    }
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
    if (run)
        game.play(p.target, {}, true);
    else
        previous();
}
} // namespace oe::game
