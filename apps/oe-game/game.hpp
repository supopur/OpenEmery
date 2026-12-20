#pragma once

#include "imgui.h"
#include "oe/model/asset.hpp"
#include "oe/model/campaign.hpp"
#include "oe/model/mod_config.hpp"
#include "oe/model/ui.hpp"
#include "oe/render/graphics_settings.hpp"
#include "oe/vfs/vfs.hpp"
#include "session.hpp"

#include <array>
#include <filesystem>
#include <future>
#include <map>
#include <memory>
#include <string>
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
};

struct Preferences {
    bool fullscreen = false, audio = true, traffic = true, hud = true, vsync = true;
    int width = 1280, height = 720;
    float scale = 1, master = 1, doppler = 1;
    std::array<float, audio::kBusCount> volume{1, 1, 0.5f, 1, 1};
    std::string player = "Player";
    render::GraphicsSettings graphics;
    std::vector<model::ConfigSetting> mod;
    // Explicit overrides last only for this process. Never replay a benchmark or overwrite
    // a screenshot because of a setting left in a file by a previous run.
    std::map<std::string, std::string> overrides;
    std::string target;
    bool simulate = true;
};

enum class Page { Setup, Home, Mods, Campaign, Freeplay, Credits, Settings, Network, Host, Direct, Quit };

struct Game {
    fs::path file, graphics_file, base;
    std::shared_ptr<drivers::Window> window;
    vfs::Vfs files;
    std::vector<Mod> mods;
    std::size_t active = 0;
    std::vector<model::CampaignMission> missions;
    model::StringTable strings;
    std::vector<std::string> maps, assets, freeplay;
    std::string credits;
    model::UiDialog home;
    Preferences prefs;
    std::string message, loading_map;
    Page page = Page::Setup;
    bool quit = false;
    std::vector<std::string> launch;

    void discover(const fs::path& root);
    std::size_t add_mod(const fs::path& folder);
    bool mount(std::size_t index);
    void load_preferences();
    bool save_preferences();
    void play(std::string target, std::vector<std::string> extra = {}, bool advanced = false);
};

bool input(const char* label, std::string& text, const char* hint = "", std::size_t max = 512);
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
    void label(const std::string& text, float x, float y, float w, float h, float size = 16,
               ImU32 color = IM_COL32_WHITE, bool left = false) const;
    bool button(const std::string& art, const std::string& title, float x, float y, float w, float h,
                bool enabled = true, int alignment = 0);
    bool ok(const std::string& title, bool enabled = true);
    bool back(const std::string& title = "Back");
    void panel(const std::string& background, const std::string& title);
    bool list(const char* id, const std::vector<std::string>& items, std::size_t& selected, float y,
              float height, float row = 30);

  private:
    struct Picture {
        std::uint64_t id = 0;
        float w = 0, h = 0;
    };
    std::map<std::string, Picture> images_;
};

struct Menu : Screen {
    using Screen::Screen;
    Preferences draft;
    int tab = 0;
    std::string folder_path, filter, address, pin, port = "42140", bans;
    bool challenge = false, advertise = true;
    std::size_t chosen = 0, map = 0, mission = 0, network_map = 0;
    std::future<Result<std::vector<net::LanListing>>> scan;
    std::vector<net::LanListing> hosts;
    void run();
    void main_page();
    void settings();
    void network();
    void refresh();
    void previous();
};

bool lobby(Game& game, drivers::Renderer& gpu, net::GameClient& client, net::Lan& lan);
} // namespace oe::game
