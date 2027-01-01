#pragma once

#include "imgui.h"
#include "oe/codec/legacy/e4mod.hpp"
#include "oe/drivers/mod_session.hpp"
#include "oe/drivers/online_process.hpp"
#include "oe/model/asset.hpp"
#include "oe/model/campaign.hpp"
#include "oe/model/key_settings.hpp"
#include "oe/model/mod_config.hpp"
#include "oe/model/ui.hpp"
#include "oe/render/graphics_settings.hpp"
#include "oe/vfs/vfs.hpp"
#include "session.hpp"

#include <array>
#include <chrono>
#include <filesystem>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace oe::game {
namespace fs = std::filesystem;
inline fs::path path_of(const std::string& s) {
    return std::u8string(s.begin(), s.end());
}
inline std::string utf8(const fs::path& path) {
    auto u = path.u8string();
    return {u.begin(), u.end()};
}

struct Mod {
    fs::path path;
    model::ModInfo info;
    Bytes icon;
    bool packed = false; // a .oemod file
};

inline constexpr const char* kEdgeScroll[] = {"Off", "Slow", "Medium", "Fast"};
inline constexpr const char* kEdgeScrollHelp =
    "Move the pointer to a screen edge to pan the camera. Hold Shift to scroll four times faster.";

struct Preferences {
    int edge_scroll = 2; // Medium
    bool original_fire = true;
    bool unstuck_vehicles = true;
    bool send_script_errors = false; // without asking each time
    bool squad_always_run = true;
    bool blue_lights_full_response = true;
    bool fullscreen = false, audio = true, traffic = true, hud = true, vsync = true;
    bool record = false; // every game, for Studio
    int record_minutes = 10;
    int width = 1280, height = 720;
    float scale = 1, master = 1, doppler = 1;
    std::array<float, audio::kBusCount> volume{1, 1, 0.5f, 1, 1};
    std::string player = "Player";
    render::GraphicsSettings graphics;
    std::vector<model::ConfigSetting> mod;
    model::KeyChoices keys; // where they differ from the game's or mod's
    // The in-game interface: for all mods, and for those the player chose it for (true: the new one).
    bool new_interface = true;
    std::map<std::string, bool> mod_interface; // by Game::mod_key
    // Unset: the mod's choice, else rendered.
    model::PictureSource vehicle_pictures = model::PictureSource::Unset,
                         people_pictures = model::PictureSource::Unset,
                         service_pictures = model::PictureSource::Unset;
};

enum class Page { Setup, Home, Mods, Campaign, Briefing, Debriefing, Freeplay, Credits, Settings, Network, Host, Direct, Bug, Studio, Quit };

struct Room {
    std::string id, name, map, mods, pin;
    int protocol = 0, players = 0;
    bool locked = false;
};
struct Internet {
    std::unique_ptr<drivers::OnlineProcess> helper;
    net::OnlineBridge bridge;
    std::string code, route;
    bool published = false, offline = false;
    // Declared after helper, so it is joined before the helper goes away. Reset it before
    // assigning a new Internet.
    std::jthread drain;
    Result<void> update();
    // Reads the helper's output while a match runs, so that it never blocks on a full pipe.
    void start_drain();
};
struct Game {
    Internet internet;
    fs::path file, graphics_file, base;
    std::shared_ptr<drivers::Window> window;
    vfs::Vfs files;
    std::vector<Mod> mods;
    std::size_t active = 0;
    std::vector<model::CampaignMission> missions;
    std::size_t operation = 0;
    viewer::CampaignReport report;
    std::vector<viewer::DeploymentOrder> deployment;
    std::map<std::string, int> best_scores; // base campaign by mission name
    model::StringTable strings;
    std::vector<std::string> maps, assets, freeplay;
    std::string credits;
    model::UiDialog home;
    Preferences prefs;
    std::string message, loading_map;
    std::string loading_title; // what the loading screen calls it
    fs::path program;          // this executable, for pictures rendered in the background
    bool legacy_ui = false;    // --legacy-ui: the original's look (Dear ImGui)
    Page page = Page::Setup;
    bool quit = false;
    std::vector<std::string> launch;
    std::string screenshot;
    int initial_tab = 0;
    bool show_loading = false, show_script_errors = false, show_bug = false, show_pause = false;

    // Where the mods installed from the menu go: the user's own folder, not the game's.
    static fs::path user_mods_folder();
    void discover(const fs::path& root);
    // A mod folder or a .oemod file; returns its index, or the active one if it cannot be added.
    std::size_t add_mod(const fs::path& folder_or_pack);
    bool mount(std::size_t index);
    void load_preferences();
    bool save_preferences();
    void play(std::string target, std::vector<std::string> extra = {});
    // Studio over a recording or a film made with the mods `used` (indices of `mods`).
    void play_replay(std::string target, const std::string& path, const std::vector<std::size_t>& used);

    bool mod_replaces_panels = false;     // of the mounted mod
    bool show_interface_question = false; // --page mod-interface
    // The keys of the mounted game or mod, before the player's own.
    model::ControlMap key_map() const;
    bool show_interface_settings = false; // --page settings:interface
    // What a mod is remembered by: its id, else its folder's name. Empty for the original game.
    std::string mod_key(std::size_t index) const;
    // With `p` and the mounted mod: the player's choice for it, else the mod's, else the player's for all.
    bool uses_new_interface(const Preferences& p) const;
    // Whether to warn that the mounted mod's panels will not show.
    bool asks_interface() const;
};

bool input(const char* label, std::string& text, const char* hint = "", std::size_t max = 512,
           bool secret = false);
void style();

// All coordinates are in the PDA artwork's 1024 x 768 space, with one uniform scale.
class Screen {
  public:
    Game& game;
    drivers::Renderer& gpu;
    float scale = 1;
    ImVec2 origin;
    ImFont* font = nullptr;
    Screen(Game& state, drivers::Renderer& renderer) : game(state), gpu(renderer) {}
    ~Screen();
    void begin();
    void loading(const std::string& title);
    void end();
    ImVec2 point(float x, float y) const { return {origin.x + x * scale, origin.y + y * scale}; }
    void at(float x, float y, float width = 0) const;
    void image(const std::string& file, float x = 0, float y = 0, float w = 1024, float h = 768,
               const Bytes* bytes = nullptr);
    // align: -1 left, 0 center, +1 right.
    void label(const std::string& text, float x, float y, float w, float h, float size = 12.5f,
               ImU32 color = IM_COL32_WHITE, int align = 0) const;
    bool main_button(const std::string& art, const std::string& title, float x, float y, bool enabled,
                     bool right_side);
    bool sprite_button(const char* id, const std::string& art, float x, float y, float w, float h,
                       bool enabled = true, bool selected = false, const char* on = "_on",
                       const char* ov = "_ov", const char* cl = "_cl", const char* dis = "_dis");
    bool ok(const std::string& title, bool enabled = true);
    bool back(const std::string& title = "Back");
    void panel(const std::string& background, const std::string& title = {});
    bool pda_button(const char* title, float x, float y, float w, float h, bool enabled = true) const;
    // Draws a row inside a scrollable PDA area (using current ImGui cursor Y).
    void option_row_label(const char* title, float x, float y, float w, float h,
                          const char* tooltip = nullptr) const;
    int option_stepper(const char* id, const char* title, const std::string& value, bool enabled = true,
                       const char* tooltip = nullptr);
    bool option_slider(const char* id, const char* title, float& value, float lo, float hi,
                       const char* fmt, bool enabled = true, const char* tooltip = nullptr);
    bool option_int_slider(const char* id, const char* title, int& value, int lo, int hi,
                           bool enabled = true, const char* tooltip = nullptr);
    bool option_text(const char* id, const char* title, std::string& text, const char* hint = "",
                     std::size_t max = 64, bool enabled = true, const char* tooltip = nullptr);
    void option_section(const char* title) const;

  private:
    struct Picture {
        std::uint64_t id = 0;
        float w = 0, h = 0;
    };
    std::map<std::string, Picture> images_;
};

// What the menus do, without how they look: both interfaces, the modern one and --legacy-ui, share it.
// Pages of the settings, as MenuLogic::tab.
inline constexpr int kControlsTab = 5;

struct MenuLogic {
    Game& game;
    drivers::Renderer& gpu;
    Preferences draft;
    int tab = 0;
    // Mods of the current game that ship shaders, found when the Graphics tab is first shown.
    std::unique_ptr<drivers::ModShaderSession> shader_trust;
    std::string folder_path, address, pin, port = "42140", bans;
    enum class Hosting { Lan, Direct, Public, Private };
    enum class Joining { Lan, Direct, Public, Code };
    Hosting hosting_mode = Hosting::Lan;
    Joining join_mode = Joining::Lan;
    bool challenge = false, relay = false;
    std::string server_name, password, code, selected_room;
    std::vector<Room> rooms;
    std::unique_ptr<drivers::OnlineProcess> pending;
    bool listing = false, listed = false;
    std::chrono::steady_clock::time_point deadline{};
    std::size_t chosen = 0, map = 0, mission = 0, network_map = 0;
    // The .e4mod being unpacked, if any, and what the last one did.
    std::future<Result<codec::legacy::E4modInstall>> installing;
    std::string install_note;
    std::future<Result<std::vector<net::LanListing>>> scan;
    std::vector<net::LanListing> hosts;
    // The deployment page: set while it is open.
    std::optional<model::UnitCatalog> deployment;
    std::vector<const model::UnitEntry*> deployment_choices; // into *deployment

    MenuLogic(Game& state, drivers::Renderer& renderer) : game(state), gpu(renderer) {}
    void request_online(drivers::OnlineProcess::Fields request);
    Result<void> read_online();
    void launch_network(std::string endpoint = {}, std::string fingerprint = {});
    bool internet() const; // the picked way to host or join needs oe-online
    void submit_network(); // the page's main button
    void poll_network();   // takes in the scan's and the helper's answers; may launch
    std::size_t find_map(const std::string& key) const;
    void default_network_map();
    void install_mod(const std::string& archive);
    void finish_install();
    void take_folder(const std::string& answer); // of the system's folder or file dialog
    void refresh();
    void previous();
    void reset_page();
    bool apply_settings(); // false: game.message says why
    void begin_mission();  // from the briefing: opens the deployment page or starts
};
inline constexpr int kRecordMinutes[] = {2, 5, 10, 15, 20, 30};
inline constexpr std::size_t kMaxDeployment = 64; // vehicles sent in at the start of a mission
inline constexpr const char* kBuses[]{"Effects", "Ambience", "Music", "Voice", "Interface"};
inline constexpr int kSizes[][2] = {{800, 600},   {1024, 768},  {1280, 720},  {1280, 800},  {1440, 900},
                                    {1600, 900},  {1920, 1080}, {2560, 1440}, {3440, 1440}, {3840, 2160}};

struct Menu : Screen, MenuLogic {
    using Screen::game;
    using Screen::gpu;
    Menu(Game& state, drivers::Renderer& renderer) : Screen(state, renderer), MenuLogic(state, renderer) {}
    void browser();
    void install_row();
    void run();
    void main_page();
    void settings();
    void network();
};

bool lobby(Game& game, drivers::Renderer& gpu, net::Lobby& client, net::Lan& lan);
bool wait_setup(Game& game, drivers::Renderer& gpu,
                const std::function<bool(viewer::SetupProgress&)>& poll);
bool confirm_mismatch(Game& game, drivers::Renderer& gpu, const std::string& reason);
} // namespace oe::game
