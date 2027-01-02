#pragma once
// The original game's in-game interface in the viewer (--sim): loads the HUD's
// dialogs, pictures, fonts, texts and unit list from the game and mod files,
// fills them from the simulation every frame and turns clicks into orders.
//
//   speed buttons, keypad 0-3: pause, normal, 2x, 4x
//   1-6: select a group; Ctrl + 1-6 (or the group button, then a number): put the
//        selection into the group
//   camera buttons under the minimap: left click saves the view, then brings it
//        back; right click forgets it. A click or drag on the minimap moves the view.
//   command bar: the selection's commands (SimView::command_bar); a click picks one or
//        runs it at once; the status line names the command under the pointer.
//   vehicle list: a click buys the unit (its price) and it drives in at the map's entry.
//   scripts hide, open, disable and highlight the navigator (oe/script/legacy_interface.hpp).
//
// Mouse input over the interface does not reach the world.

#include "assets.hpp"
#include "scene.hpp"
#include "sim_view.hpp"

#include "oe/audio/engine.hpp"
#include "oe/drivers/renderer.hpp"
#include "oe/render/camera.hpp"
#include "oe/render/ui.hpp"
#include "oe/ui/edge_cursor.hpp"
#include "oe/ui/hud.hpp"
#include "oe/ui/hud_buy_page.hpp"
#include "oe/ui/hud_messages_page.hpp"
#include "oe/ui/hud_minimap.hpp"
#include "oe/ui/hud_page.hpp"
#include "unit_pictures.hpp"
#include "oe/ui/options_menu.hpp"
#include "oe/ui/script_ui.hpp"

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace oe::viewer {

class HudResources;
class PageView;
class SupervisorView;

// The options menu (the original's, with the mods' settings) before a map loads: editable, and
// OK saves the player's values. With a screenshot path it draws one frame into that file
// instead, with the pointer at (pointer_x, pointer_y). False if the window was closed.
bool run_options_screen(AssetLoader& loader, drivers::Renderer& renderer, const std::string& screenshot,
                        std::uint32_t width, std::uint32_t height, float pointer_x, float pointer_y);

class HudView {
  public:
    HudView();
    ~HudView();
    HudView(const HudView&) = delete;
    HudView& operator=(const HudView&) = delete;

    // Reads the interface for a map (before the simulation starts: it sets the
    // start money). Problems are noted in `scene.notes`; without the UI files the
    // HUD stays off. `catalog_mission` is the campaign mission whose unit catalogue
    // the server uses (0: the general one).
    void load(AssetLoader& loader, GpuAssets& assets, drivers::Renderer& renderer, const std::string& map_path,
              std::int32_t catalog_mission, Scene& scene, bool interactive);
    bool loaded() const { return hud_ != nullptr; }
    // The engine the supervisor window's clips play their sound through (null: silent).
    void set_audio(audio::Engine* engine);
    // A full-screen menu a script made is open: Escape closes it.
    bool fullscreen_open() const { return options_open_ || (script_ui_ && script_ui_->fullscreen_open()); }
    // The front end's Escape menu, over the live HUD.
    enum class Exit { Open, Continue, Menu, Desktop };
    bool load_exit_panel(AssetLoader& loader);
    Exit exit_panel(const drivers::InputFrame& input, float width, float height, double time);

    // Lays a front end's own menu over the HUD of the last frame().
    void draw_over(const render::UiDrawList& menu) { list_.append(menu); }

    // A text field a script made has the keyboard (as of the last frame()).
    bool text_focused() const { return text_focused_; }
    bool options_open() const { return options_open_; }
    // Opens part of the interface by name: "fire", "police", "ambulance", "technical"
    // (vehicle lists) or "messages"; false for an unknown name.
    bool open(const std::string& what);
    // A line of the engine itself on the running message line (kept until the HUD draws).
    void notice(std::string text) { notices_.push_back(std::move(text)); }

    // Updates the HUD from the simulation and handles its input. Returns the input
    // left for the world: without the mouse while the pointer is over the HUD.
    drivers::InputFrame frame(const drivers::InputFrame& input, SimView& sim, Scene& scene, std::uint32_t width,
                              std::uint32_t height, double time);
    // Project labels only after input and script camera movement have settled.
    void draw_markers(const SimView& sim, const Scene& scene, const MapStream& stream, float width, float height);
    // Top left: a red circle while a recording made by hand runs, and the recorder's last message beside it
    // for a few seconds. A new message takes the place of the old one. After frame().
    void draw_recording(bool recording, std::optional<std::string> message, double time, float width, float height);
    const render::UiDrawList* draw_selection(const SimView& sim, float width, float height, bool show_hud);
    const render::UiDrawList& draw_list() const { return list_; }
    double last_ms() const { return last_ms_; } // CPU time of the last frame()
    // The original's debug overlay (--debug-overlay): frame rate, triangles and the scripts'
    // newest log line. set_frame_stats gives it the last frame's time and triangles.
    bool& debug_buttons() { return list_.debug_buttons; }
    void set_debug_overlay(bool on) { debug_overlay_ = on; }
    // The HUD's size on top of its even scale (--ui-scale; ui::kMinUiScale..kMaxUiScale). After load().
    void set_ui_scale(float s) {
        if (hud_) {
            hud_->set_ui_scale(s);
        }
    }
    void set_frame_stats(double frame_ms, std::uint64_t triangles);
    // The new interface in place of the original's (--new-hud). After load(). `chosen`: the pictures the player
    // picked, over what the mod's mod.toml says; `folders` and `program` as for UnitPictures.
    void use_new_interface(AssetLoader& loader, const model::InterfaceOptions& chosen,
                           const std::vector<std::string>& folders, std::string program);

  private:
    std::optional<ui::RadarSymbol> symbol_kind(const SimView& sim, const sim::ObjectState& object);
    // The pictures of a command icon (normal, over, pressed, disabled), found once.
    const std::array<std::string, 4>& command_images(const std::string& icon);
    // Whether a command's picture shows anything: scripts hide commands (and keep notes
    // about a person) with a blank picture or none. `greyed`: the button shows its disabled
    // picture (disabled, or its CheckPossible failed).
    bool command_visible(const std::string& icon, bool greyed);
    // A cursor picture path, or "" if the game has none of that name.
    const std::string& cursor_image(const std::string& cursor);
    void commands(SimView& sim);
    // For the new bar: groups with their services, and the types of a selection of several units.
    void unit_lists(const SimView& sim, const sim::Snapshot& snap);
    model::Service service_of(const std::string& prototype);
    // Hands the new interface its data, before the pages' frame(); and takes its clicks, after it.
    void show_page(float width, float height, float scale, bool covered);
    void take_page_clicks(SimView& sim, bool ctrl, ui::HudEvents& out);
    // The pictures of a unit for the new interface: where, and whether drawn from its model.
    std::pair<std::string, bool> unit_picture(const std::string& prototype, bool vehicle, const std::string& original);
    void service_pictures();
    // Either interface's vehicle list, purchase panel and messages.
    model::Service open_service() const;
    void open_service(model::Service s);
    const std::string& info_unit() const;
    bool messages_open() const;
    void open_messages(bool on);

    std::unique_ptr<ui::HudPage> bar_; // the new interface; null: the original's, and the next ones too
    std::unique_ptr<ui::HudMessagesPage> messages_;
    std::unique_ptr<ui::HudBuyPage> buy_;
    std::unique_ptr<UnitPictures> pictures_;
    std::unique_ptr<VehiclePreview> preview_; // classic purchase panel only
    std::unordered_map<std::string, std::string> original_pictures_; // for the buy menu, by prototype
    ui::HudMinimap map_panel_;
    ui::PageRows page_rows_;
    model::InterfaceOptions interface_; // the mod's, with the player's choices over it
    std::array<std::vector<sim::ObjectId>, sim::kGroupCount> listed_groups_; // what data_.groups was made from
    std::vector<sim::ObjectId> listed_units_;                                // and data_.types
    std::vector<std::string> type_prototypes_;                               // of data_.types
    bool lists_complete_ = false; // every unit's prototype was known
    std::unique_ptr<HudResources> resources_;
    std::unique_ptr<ui::Hud> hud_;
    std::unique_ptr<ui::ScriptUi> script_ui_; // the elements scripts made (OEUI)
    std::unique_ptr<PageView> pages_; // HTML pages of mods (OEUI::Document)
    std::unique_ptr<SupervisorView> supervisor_; // the supervisor window (supervisor_view.hpp)
    audio::Engine* audio_ = nullptr;
    std::vector<ui::ScriptUiEvent> script_ui_events_;
    bool text_focused_ = false;
    // The options menu over the game (F10): locked while a map is loaded.
    std::unique_ptr<ui::OptionsMenu> options_;
    ui::Panel exit_panel_;
    bool options_open_ = false;
    std::shared_ptr<const model::ConfigList> options_shown_;
    std::unique_ptr<model::UnitCatalog> catalog_;
    render::UiDrawList list_;
    ui::HudData data_;
    std::vector<std::string> notices_;
    std::string recording_message_;
    double recording_message_until_ = 0;
    sim::ObjectId selected_;
    struct RadarInfo {
        model::Service service = model::Service::Count;
        int squad_type = -1;
    };
    std::unordered_map<std::string, RadarInfo> radar_info_;
    // By prototype: its own strip behind the name (empty: its service's) and whether that is light.
    std::unordered_map<std::string, std::pair<std::string, bool>> liveries_;
    std::string minimap_;
    std::array<std::optional<render::Camera>, 3> cameras_;
    bool left_was_down_ = false, right_was_down_ = false;
    std::uint64_t message_seq_ = 0; // the last script message taken
    bool suppress_markers_ = false;
    double hint_until_ = 0;
    double last_ms_ = 0;
    drivers::Renderer* renderer_ = nullptr;
    // The command bar shown: the buttons behind data_.commands and data_.equipment.
    std::uint64_t bar_serial_ = ~0ull;
    std::string bar_current_;
    std::vector<sim::ObjectId> bar_units_;
    std::uint32_t objectives_request_ = 0, close_browsers_ = 0, open_info_ = 0, open_radar_ = 0;
    std::vector<sim::CommandButton> command_buttons_, equipment_buttons_;
    std::unordered_map<std::string, std::array<std::string, 4>> command_images_;
    std::unordered_map<std::string, std::string> cursor_images_;
    std::array<std::uint32_t, ui::kEdgeCursors.size()> edge_cursors_{};
    std::string unit_name_;          // the selected unit's name, for the status line
    std::string status_label_;       // the command the status line names now (a text key)
    bool status_dirty_ = true;       // the unit changed: write the status line again
    double money_blink_until_ = 0;   // a purchase was refused: the money blinks
    // Free play's fleet as the HUD shows it, made again when the snapshot's changes.
    std::shared_ptr<const sim::Fleet> fleet_from_;
    std::shared_ptr<const ui::HudFleet> fleet_shown_;
    double last_time_ = 0;
    std::shared_ptr<const sim::FreeplayTaskList> tasks_shown_; // the list data_.tasks was made from
    // The debug overlay: on or off, and the frame rate averaged over about half a second.
    bool debug_overlay_ = false;
    double fps_ms_ = 0, last_frame_ms_ = 0;
    int fps_frames_ = 0;
    float fps_ = 0;
    std::uint64_t triangles_ = 0;
};

} // namespace oe::viewer
