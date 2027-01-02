#pragma once
// The in-game interface (HUD) of the original: the bottom bar (navigator with the
// vehicle-service tabs, game speed, statistics, groups and command grid; the
// selected unit's panel), the minimap at the top right, the messages panel at the
// top (its first tab, Tasks, lists the free play's tasks and the freeplay calls) and the
// vehicle list on the left, each a Panel built from the game's own UI files; the game-speed
// sign, tooltips and the original's debug overlay (docs/legacy/ui.md).
//
// The HUD knows nothing of the simulation: each frame it gets a HudData (what to
// show) and pointer input, and answers with HudEvents (what the player asked
// for). Where the original places panels is not in the files (the game program
// does it); the anchors below come from the panels' pictures and are documented
// in docs/formats/ui-xml.md.

#include "oe/model/interface.hpp"
#include "oe/model/text_input.hpp"
#include "oe/model/ui.hpp"
#include "oe/ui/panel.hpp"
#include "oe/ui/ticker.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace oe::ui {

// The dialogs the HUD is made of; a missing one is left out.
struct HudDialogs {
    std::optional<model::UiDialog> navigator;       // UI/Game/Navigator/navigator.xml
    std::optional<model::UiDialog> infobar;         // UI/Game/InfoBar/infobar.xml
    std::optional<model::UiDialog> radar;           // UI/Game/radar/radar.xml
    std::optional<model::UiDialog> basewindow;      // UI/Game/BaseWindow/basewindow.xml
    std::optional<model::UiDialog> vehicle_browser; // UI/Game/VehicleBrowser/VehicleBrowser.xml
    std::optional<model::UiDialog> vehicle_info;    // UI/Game/VehicleBrowser/VehicleInfo.xml
    std::optional<model::UiDialog> add_info;        // UI/Game/VehicleBrowser/AddInfo.xml
    std::optional<model::UiDialog> buy_sell;        // UI/Game/Freeplay/FreeplayBuySell.xml
    std::optional<model::UiDialog> help_text;       // UI/Game/HelpTextWindow/HelpTextWindow.xml
    std::optional<model::UiDialog> game_speed;      // UI/Game/GameSpeedWindow/GameSpeedWindow.xml
};

// How long a counter blinks after its value changed, and how long the game-speed sign shows
// after the speed changed (both **unknown** in the original; picked to match the recordings).
inline constexpr double kCounterFlashSeconds = 3.0;
inline constexpr double kSpeedSignSeconds = 3.0;
// The range of Hud::set_ui_scale.
inline constexpr float kMinUiScale = 0.5f, kMaxUiScale = 2.0f;

// A free play task (an event) as the messages panel's Tasks tab lists it (docs/legacy/ui.md
// "Messages panel"): when it began, its name, the points it gave once it is over, its state.
enum class TaskStatus : std::uint8_t { Open, Complete, Failed };
struct TaskRow {
    double started = 0;      // time of day, seconds after midnight, or negative for a mission objective
    std::string title;       // a text or a string table id
    std::int32_t points = 0; // shown once the task is over
    TaskStatus status = TaskStatus::Open;
    bool operator==(const TaskRow&) const = default;
};
// The colour a task's row is written in (basewindow.xml's defRunningColorNormal, defSolved…,
// defFailed…), R, G, B, A bytes as model::UiColor::packed.
std::uint32_t task_colour(TaskStatus s);

// What a minimap symbol stands for; the radar dialog has a style for each.
enum class RadarSymbol : std::uint8_t {
    FireVehicle,
    FirePerson,
    PoliceVehicle,
    PolicePerson,
    AmbulanceVehicle,
    AmbulancePerson,
    TechnicalVehicle,
    TechnicalPerson,
    Fire,
    Injured,
    Gangster,
    MissionSpot,
    Count
};

// Service::Count means no catalogue entry. For player units, type is the live vehicle
// type or the squad type of a person.
std::optional<RadarSymbol> unit_radar_symbol(model::Service service, bool player, bool vehicle, int type);

// Minimap layers switched by the buttons under the map.
enum class RadarLayer : std::uint8_t { Fires, Injured, People, Vehicles, Count };

// A freeplay call (OECallout, docs/sim.md "Callouts") as the messages panel's first tab lists
// it: its name in the colour of its urgency, the time since the report, and the casualties and
// fires as icons with counts when there are any.
enum class CalloutColour : std::uint8_t { Grey, Orange, Red };
// The colour a call's name is written in (R, G, B, A bytes, as model::UiColor::packed).
std::uint32_t callout_colour(CalloutColour c);

struct CalloutRow {
    std::uint32_t id = 0;
    std::string title; // a text or a string table id
    double age = 0;    // seconds since the report
    int casualties = 0;
    int fires = 0;
    CalloutColour colour = CalloutColour::Orange;
};

// A piece of an info text (Lang/<lang>/infotexts.xml, the info panel's description) in one colour.
// The markup: "§(2)§" switches to colour 2 (green in the original), "§(-1)§" back to the text's
// colour; "§{POI_X}§" starts a link to a text of poi.xml and "§{}§" ends it; a written "\n" is a
// line break. The second mark of each may be missing. Unknown markup is dropped (docs/presentation.md "In-game interface").
struct InfoTextRun {
    std::string text;
    int colour = -1;  // -1: the text's own
    std::string link; // the poi.xml id of a link, or empty
    bool line_break = false; // a run of its own: the line ends here
    bool operator==(const InfoTextRun&) const = default;
};
std::vector<InfoTextRun> parse_info_text(std::string_view text);
// Money as the purchase panel writes it: "75.000,-".
std::string money_text(std::int64_t amount);

// Free play's fleet (docs/sim.md "Purchase") as the vehicle list, the purchase panel and the buy
// dialog show it.
struct HudFleetUnit {
    std::string unit; // UnitEntry id
    int owned = 0, deployed = 0;
    int buy_price = 0, sell_price = 0;
};
struct HudFleet {
    bool active = false; // false: units are sent without owning them, no buy or sell
    int parking = 0, free_spaces = 0;
    std::vector<HudFleetUnit> units;
    // Units a script took out of service: they can be neither bought nor sent in.
    std::vector<std::string> unavailable{};
    const HudFleetUnit* find(std::string_view unit) const; // ASCII case ignored
    bool available(std::string_view unit) const;            // ASCII case ignored
};

// Seats of a vehicle the info bar shows: the cells of the original's dlg/passengers and dlg/transports.
inline constexpr std::size_t kSeatCells = 12;

struct HudData {
    std::int32_t money = 0;
    bool money_blink = false;
    double time_of_day_seconds = 0; // after midnight, shown as h:mm
    int injured = 0;            // casualties still in the area
    int dead = 0;
    std::optional<double> countdown_seconds; // a mission's time limit; hidden without
    // Free play's score, shown in the same field (navigator's `countdown`) when there is no
    // countdown; it blinks for kCounterFlashSeconds after it changed, as the money does.
    std::optional<std::int32_t> score;
    // False until the game's state has arrived: the counters and the speed then change without
    // blinking or showing the speed sign.
    bool state_known = true;
    float game_speed = 1;

    struct Selection {
        std::string portrait;   // picture path (vfs) or empty
        float health = 1;       // 0..1
        std::string name;       // status line
        bool injured = false;
        std::string contamination; // the picture of its contamination, or empty
        // `name` in its parts, for ui::HudPage: the unit, and what a click on the world would do.
        std::string title, action;
        model::Service service = model::Service::Count;
        // `portrait` is drawn from its model (docs/presentation.md "Unit pictures"), and of a vehicle.
        bool rendered = false, vehicle = false;
        std::string livery; // its own strip behind the title, or empty: its service's
        bool livery_light = false; // `livery` needs dark text
    };
    std::optional<Selection> selection;
    struct Seat {
        std::uint32_t person = 0; // zero for an available seat
        float health = 1;
        std::array<std::string, 3> images; // normal, hover, pressed
        std::string name;
        bool rendered = false; // the first picture is drawn from the model
    };
    std::vector<Seat> passengers, transports;
    int selected_count = 0;
    // The selected unit's casualty, or a damaged vehicle under the pointer (infobar's second box): a person
    // shows a heartbeat, a flat line when dead; a vehicle the repair picture.
    struct Casualty {
        float health = 1; // 0..1
        bool dead = false;
        bool vehicle = false;
        // A living casualty: which transports may take it (the on or off pictures of the
        // ambulance and helicopter icons; docs/legacy/behaviour.md "Transport icons").
        bool by_ambulance = false;
        bool by_helicopter = false;
        // Its life ran out and a doctor can still revive it: the life bar blinks and shows the
        // share of that countdown left (`health`).
        bool dying = false;
    };
    std::optional<Casualty> casualty;
    double real_time = 0; // seconds; moves the heartbeat

    // What scripts tell the player: texts new this frame for the running message line
    // of the top panel, and the hint window ("" for none).
    std::vector<std::string> ticker;
    std::string hint;
    // The free play's tasks, oldest first, and the calls after them: the messages panel's first
    // tab (Tasks) lists both.
    std::vector<TaskRow> tasks;
    std::vector<CalloutRow> callouts;

    std::array<bool, model::kMaxUnitGroups> groups_used{}; // groups that have members
    // More about them, and what a selection of several units is made of (ui::HudPage; the original
    // shows neither, and they are not filled for it).
    struct Group {
        int count = 0;
        std::array<bool, model::kServiceCount> services{}; // whose units are in it
        bool selected = false;                             // it is just what is selected
    };
    std::array<Group, model::kMaxUnitGroups> groups{};
    struct UnitType {
        std::string picture;
        int count = 0;
        bool rendered = false, vehicle = false;
    };
    std::vector<UnitType> types; // most units first
    // The new interface: what mods and scripts leave of it, and the pictures of its service buttons (empty: the
    // name instead), drawn from a vehicle's model or the original's.
    model::InterfaceParts parts;
    std::array<std::string, model::kServiceCount> service_pictures;
    bool services_rendered = false;

    // Minimap: the map picture and the world rectangle it shows (x to the right,
    // y up), the symbols and the camera's point of view.
    std::string minimap_image;
    float world_x0 = 0, world_y0 = 0, world_x1 = 1, world_y1 = 1;
    // The same of a picture with margins (map_picture); empty: the rectangle above.
    float padded_x0 = 0, padded_y0 = 0, padded_x1 = 0, padded_y1 = 0;
    struct Symbol {
        float x = 0, y = 0;
        RadarSymbol kind = RadarSymbol::Fire;
    };
    std::vector<Symbol> symbols;
    // Markers scripts put on the minimap (OEUI::MapMarker), drawn over the symbols.
    struct Marker {
        float x = 0, y = 0;
        std::string icon;    // a picture path; empty: a dot
        std::string tooltip; // a text or a string table id
        std::uint32_t color = 0; // packed RGBA; 0: the usual one (a picture as it is)
        std::optional<std::size_t> launch_area{};
    };
    std::vector<Marker> markers;
    float camera_x = 0, camera_y = 0;
    float camera_yaw = 0; // clockwise from north, radians
    std::array<bool, 3> camera_slots{}; // saved camera positions

    // The command bar of the selection (navigator), and the equipment row.
    struct Command {
        // Pictures: normal, under the pointer, pressed (also: the picked command), disabled.
        std::array<std::string, 4> images;
        bool enabled = true;
        bool possible = true; // false: drawn disabled (its CheckPossible failed), still clickable
        bool current = false; // the picked command
        bool blink = false;
        std::string tooltip;  // its name (a text or a string table id), shown under the pointer
    };
    float ticker_speed = Ticker::kSpeed;
    bool browser_hidden = false, browser_disabled = false, radar_disabled = false, info_disabled = false;
    bool action_hidden = false, equip_blink = false;
    bool objectives_locked = false, keep_open = false, objectives_blink = false, open_close_blink = false;
    bool send_blink = false, target_blink = false;
    std::string crew_blink;
    std::vector<Command> commands;  // up to 20, five per row
    // The equipment commands (CGROUP_GETEQUIPMENT), up to 10. When there are any, the first
    // cell of the grid is the Equip button (GetEquipment, `equip_images`) and the commands
    // follow it; Equip toggles the grid to the equipment, from the second cell on (the
    // navigator's buttonEqu0..9 sit there), as the original does.
    std::vector<Command> equipment;
    std::array<std::string, 4> equip_images;
    // The first selected unit: another one closes the equipment.
    std::uint32_t selection_key = 0;
    // A picture drawn at the pointer instead of the system's (a command's cursor), or empty.
    std::string cursor;

    // The navigator as scripts set it (ScriptInterface::…Navigator…).
    bool navigator_hidden = false;
    bool radar_hidden = false, infobar_hidden = false;
    bool navigator_disabled = false;          // its buttons take no clicks
    std::uint64_t navigator_open_requests = 0; // grows with every OpenNavigator
    std::array<bool, 4> service_enabled{true, true, true, true}; // tabs, by model::Service
    std::array<bool, 4> service_blink{};
    std::vector<std::string> blinking_units; // UnitEntry ids whose list button blinks
    // The purchase panel: how many of its unit (Hud::info_unit) are in play; -1: not known.
    int info_active = -1;

    // The original's debug overlay (em4.cfg's debug settings; off in a normal game): frame rate
    // and triangles at the top left, the newest System::Log line of the scripts lower down.
    struct Debug {
        float fps = 0;             // frames per second, averaged
        float frame_fps = 0;       // the second number: 1000 / the last frame's whole milliseconds
        std::uint64_t triangles = 0; // drawn in the last frame
        std::string log;           // the newest script log line
    };
    std::optional<Debug> debug;
    // The info panel beside it: how many of its unit (Hud::add_info_unit, a vehicle or a person)
    // are in play; -1: not known. A vehicle of the fleet shows the fleet's numbers instead.
    int add_info_active = -1;
    // Free play's fleet; null: none. Shared, so a frame copies no list.
    std::shared_ptr<const HudFleet> fleet;
};

struct HudEvents {
    std::uint32_t disembark = 0; // a crew portrait was clicked
    std::optional<float> set_speed;
    int select_group = 0; // 1..9: select the group (the original's panel has 1..6)
    int assign_group = 0; // 1..9: put the selection into the group
    int camera_save = 0, camera_restore = 0, camera_delete = 0; // 1..3
    std::optional<std::size_t> launch_area;
    std::optional<std::pair<float, float>> minimap_jump;         // world x, y to look at
    // The purchase panel's send buttons: deploy `call_count` of this unit (a UnitEntry id). They drive
    // in from the map's entry; `call_to_target`: to a point the player clicks next in the world.
    std::string call_unit;
    int call_count = 1;
    bool call_to_target = false;
    // The persons in its seats as the panel shows them (person UnitEntry ids); `call_crew_chosen`
    // false: the unit's default crew (the list without a purchase panel).
    std::vector<std::string> call_crew;
    bool call_crew_chosen = false;
    // A vehicle bought or sold in the buy dialog (UnitEntry id): a cmd::BuyUnit or cmd::SellUnit.
    std::string buy_unit, sell_unit;
    int command = -1;                                            // command grid button clicked (0..19)
    int equipment = -1;                                          // equipment button clicked (0..9)
    std::optional<std::uint32_t> show_callout;                   // a call's row clicked: look at it
    std::optional<int> show_task; // a task's row clicked (an index into HudData::tasks): look at it
};

// Pointer input in window pixels.
struct HudInput {
    float mouse_x = -1, mouse_y = -1;
    bool left_down = false;
    bool left_pressed = false;  // went down this frame
    bool left_released = false; // went up this frame
    bool right_down = false;
    bool right_pressed = false;
    bool right_released = false;
    bool ctrl = false;
    float wheel = 0; // wheel steps this frame, positive away from the player
    // What was typed this frame, for a text field a script made (ui::ScriptUi).
    std::span<const model::TextInputEvent> typed{};
};

class Hud {
  public:
    Hud() = default;
    Hud(HudDialogs dialogs, UiResources& resources, const model::UnitCatalog* catalog);

    // Places the panels for a window size, handles the pointer and shows `data`.
    HudEvents update(const HudInput& input, const HudData& data, float width, float height);
    void draw(render::UiDrawList& list, double time) const;
    // Where marker `i` of the last update is on the minimap, screen pixels; empty if not shown.
    render::UiRect marker_rect(std::size_t i) const;

    // Whether the pointer is over the interface (or holding a button that was
    // pressed on it): the world must then ignore the mouse.
    bool captures_mouse() const { return captures_; }
    // The tooltip under the pointer (text table id or literal), or empty.
    const std::string& tooltip() const;
    // The command or equipment button under the pointer (index into HudData::commands /
    // equipment), or -1.
    int hovered_command() const { return hovered_command_; }
    int hovered_equipment() const { return hovered_equipment_; }
    // The Equip button is under the pointer; the equipment shows instead of the commands.
    bool hovered_equip_button() const { return hovered_equip_; }
    bool ticker_open() const { return !ticker_.items().empty(); }
    bool equipment_open() const { return equipment_open_; }

    // Screen pixels per layout pixel: min(width / 1024, height / 768) times the UI scale.
    float scale() const { return scale_; }
    // The player's UI scale (1: the panels as high, relative to the screen, as the original's on
    // 4:3), kept within kMinUiScale..kMaxUiScale; takes effect at the next update().
    void set_ui_scale(float s);
    // Another interface shows the bottom bar (ui::HudPage), `navigator` and `infobar` being its two halves on
    // the screen and `radar` its minimap: none of the original's panels is drawn, the rest keeps clear of these. nullopt:
    // the original's panels again. From the next update() on.
    struct Bar {
        render::UiRect navigator, infobar, radar;
        float infobar_tab_height = 0; // above the bar, also when folded; keep the supervisor clear
    };
    void set_bar(std::optional<Bar> bar) { bar_ = bar; }
    float ui_scale() const { return ui_scale_; }
    bool layer(RadarLayer l) const { return layers_[static_cast<std::size_t>(l)]; }
    void set_layer(RadarLayer l, bool on) { layers_[static_cast<std::size_t>(l)] = on; }
    // The service whose vehicle list is open, or Service::Count for none.
    model::Service open_service() const { return service_; }
    // Opens a service's vehicle list (Service::Count closes it), as its tab does.
    void open_service(model::Service s);
    // The purchase panel (VehicleInfo.xml) beside the list: a click on a unit of the list opens
    // it, with the unit's picture, price, crew, how many to send and the two send buttons.
    // The unit it shows (UnitEntry id), or empty when it is closed.
    const std::string& info_unit() const;
    // The visible purchase picture only. Supply a texture after update, or zero to keep the portrait.
    const model::UnitEntry* preview_vehicle() const;
    void set_vehicle_preview(std::uint32_t texture);
    // Opens it for a unit of the open list (UnitEntry id; empty closes it). False if the unit
    // is not in the list.
    bool open_info(const std::string& unit);
    // The persons in the purchase panel's seats (person UnitEntry ids): the unit's default crew
    // when it opens; a click on an available person seats one, on a seat lets it out.
    const std::vector<std::string>& info_crew() const;
    // The info panel (AddInfo.xml) right of the purchase panel: the unit or person it describes
    // (UnitEntry id), or empty when it is closed.
    const std::string& add_info_unit() const;
    // The buy or sell dialog (FreeplayBuySell.xml) over everything; while it is open the rest of
    // the interface and the world take no clicks.
    enum class Trade : std::uint8_t { None, Buy, Sell };
    Trade trade() const;
    // Screen rectangle of an element of the info panel or the dialog, empty when not shown.
    render::UiRect add_info_rect(const std::string& id) const;
    render::UiRect trade_rect(const std::string& id) const;
    // The lines of the info panel's description as laid out last (tests).
    int add_info_lines() const;

    enum class Part : std::uint8_t { Navigator, Infobar, Radar, Basewindow, VehicleBrowser, VehicleInfo, Count };
    bool collapsed(Part p) const { return collapsed_[static_cast<std::size_t>(p)]; }
    void set_collapsed(Part p, bool c) { collapsed_[static_cast<std::size_t>(p)] = c; }
    // Screen rectangle of a panel's picture (for tests and screenshots).
    render::UiRect screen_rect(Part p) const;
    // The messages panel's tabs (btn1..btn5 of basewindow.xml): the picked one, 0..4. The
    // first lists the calls (HudData::callouts); the others show nothing yet.
    int message_tab() const { return message_tab_; }
    // Opens the messages panel on a tab, as a click on the tab does.
    void open_message_tab(int tab);
    // The Tab key: opens the messages panel on the calls, or closes it if it shows them.
    void toggle_callouts();
    // Screen rectangle of a call's row, empty unless the panel shows it (tests, input scripts).
    render::UiRect callout_rect(std::uint32_t id) const;

    // Screen rectangle of an element of a part (by its id), empty when it is not shown (tests,
    // input scripts).
    render::UiRect element_rect(Part p, const std::string& id) const;

    // Screen rectangle of command button `i` (0..19), empty without one.
    render::UiRect command_rect(int i) const;   // the grid's cell i (button<i>)
    render::UiRect equipment_rect(int i) const; // buttonEqu<i>
    // Screen rectangle of task row `i` (HudData::tasks), empty unless the panel shows it.
    render::UiRect task_rect(int i) const;

    // The money and the score (or countdown) blink now.
    bool money_flashing() const { return money_flash_; }
    bool score_flashing() const { return score_flash_; }
    // The game-speed sign, while it shows: its screen rectangle and picture.
    render::UiRect speed_sign_rect() const;
    const std::string& speed_sign_image() const { return speed_image_; }

    // Where a panel the HUD does not own goes (the supervisor window, docs/legacy/ui.md "Screen
    // layout"): `frame` (the layout rectangle of its picture) at the right edge, its bottom on the
    // info bar's top (including the fold tab). Fits the right edge at up to the HUD's scale;
    // zero scale if there is no room. Valid after update().
    UiPlacement above_infobar(const render::UiRect& frame) const;

  private:
    struct Slot {
        Panel panel;
        UiPlacement at;
        render::UiRect frame; // layout rectangle of the panel's background picture
        bool shown = true;
        int open = -1, close = -1; // collapse buttons
    };

    Slot& slot(Part p) { return slots_[static_cast<std::size_t>(p)]; }
    const Slot& slot(Part p) const { return slots_[static_cast<std::size_t>(p)]; }
    void init_slot(Part p, std::optional<model::UiDialog>& dialog, const char* background);
    void place(float width, float height);
    void show(const HudData& data);
    void fill_vehicle_list();
    // The units of the open list, in its order.
    std::vector<const model::UnitEntry*> listed_units() const;
    void init_info();
    void show_info(const HudData& data);
    // The info panel, the buy dialog and the purchase panel's clicks (hud_purchase.cpp).
    void init_purchase(HudDialogs& dialogs);
    void place_purchase(float width, float height);
    bool update_purchase(const HudInput& input, HudEvents& out); // true: it took the pointer
    void purchase_tooltip();
    void clicked_info(const Panel::Hit& hit, bool right, HudEvents& out);
    void draw_purchase(render::UiDrawList& list, double time) const;
    void show_add_info(const HudData& data);
    void show_trade(const HudData& data);
    void layout_add_info_text();
    const HudFleetUnit* fleet_unit(const model::UnitEntry& u) const;
    void clicked(Part p, const Panel::Hit& hit, bool right, HudEvents& out, const HudInput& input);
    void run_ticker(const HudData& data);
    void draw_ticker(render::UiDrawList& list) const;
    std::pair<float, float> minimap_to_world(float sx, float sy) const;
    // The calls on the messages panel's first tab (hud_callouts.cpp).
    void init_callouts();
    void update_callouts(const HudInput& input, HudEvents& out);
    void draw_callouts(render::UiDrawList& list) const;
    bool callouts_shown() const;
    // The list's rows are the tasks, then the calls; row r is task r or call r - tasks.
    int rows() const { return static_cast<int>(tasks_.size() + callouts_.size()); }
    int callout_lines() const;           // rows that fit
    int callouts_listed() const;         // rows shown now
    render::UiRect callout_area() const; // layout pixels of the panel
    render::UiRect callout_line(int line) const;
    void show_tasks(const HudData& data);
    void show_counters(const HudData& data);
    // Over everything: the tooltip and the debug overlay.
    void draw_tooltip(render::UiDrawList& list) const;
    void draw_debug(render::UiDrawList& list) const;

    Ticker ticker_;
    double ticker_time_ = 0; // HudData::real_time of the last step
    // The hint window: no buttons, over the navigator in the middle.
    Panel help_;
    UiPlacement help_at_;
    bool help_shown_ = false;
    std::array<Slot, static_cast<std::size_t>(Part::Count)> slots_;
    std::array<bool, static_cast<std::size_t>(Part::Count)> collapsed_{false, false, false, true, false, false};
    UiResources* resources_ = nullptr;
    const model::UnitCatalog* catalog_ = nullptr;
    std::array<bool, static_cast<std::size_t>(RadarLayer::Count)> layers_{true, true, true, true};
    model::Service service_ = model::Service::Count;
    bool group_mode_ = false; // the group button is down: group numbers assign
    std::array<bool, 3> camera_slots_{};
    float scale_ = 1;
    float ui_scale_ = 1;
    std::optional<Bar> bar_;

    // Pointer.
    Part hover_part_ = Part::Count, held_part_ = Part::Count;
    Panel::Hit held_;
    bool held_right_ = false;
    bool captures_ = false;
    const std::string* tooltip_ = nullptr;

    // Elements the HUD fills, found once (-1: not in the dialog).
    struct Ids {
        int budget = -1, timeofday = -1, survivors = -1, countdown = -1, countdown_button = -1, countdown_bg = -1;
        std::array<int, 4> speed{-1, -1, -1, -1}, service{-1, -1, -1, -1};
        int group = -1;
        int ticker = -1, ticker_box = -1, help_text = -1;
        int selection = -1, portrait = -1, health = -1, status = -1, contam = -1;
        std::array<int, 4> layer{-1, -1, -1, -1};
        std::array<int, 3> camera{-1, -1, -1};
        int list = -1;
        std::array<int, 5> tabs{-1, -1, -1, -1, -1};
    } ids_;
    // Pictures of switched-on layer buttons (normal, under the pointer) and of saved
    // camera buttons (normal, under the pointer, pressed).
    std::array<std::array<std::string, 2>, 4> layer_images_;
    std::array<std::array<std::string, 3>, 3> camera_images_;
    // What the texts show now, so they are only formatted when it changes.
    std::int64_t shown_money_ = INT64_MIN;
    long long shown_minute_ = -1, shown_countdown_ = -1;
    int shown_injured_ = -1;
    struct SeatGrid {
        int box = -1;
        struct Cell {
            int button = -1, health = -1;
            render::UiRect bar{};
        };
        std::array<Cell, kSeatCells> cells{};
    } passengers_, transports_;
    std::uint32_t held_person_ = 0;
    std::string seat_tip_;
    struct InfoIds {
        int box = -1, flat = -1, pulse = -1, repair = -1, health = -1;
        int rtw_on = -1, rtw_off = -1, rhc_on = -1, rhc_off = -1;
        float health_top = 0, health_bottom = 0, pulse_x = 0;
    } info_;
    std::array<int, 20> command_ids_{};
    std::array<int, 10> equipment_ids_{};
    int hovered_command_ = -1, hovered_equipment_ = -1;
    bool hovered_equip_ = false, equip_shown_ = false, equipment_open_ = false;
    std::uint32_t equip_key_ = 0;
    std::vector<HudData::Command> equip_button_ = std::vector<HudData::Command>(1);
    bool radar_hidden_ = false, infobar_hidden_ = false;
    bool navigator_hidden_ = false, navigator_disabled_ = false;
    std::uint64_t open_requests_ = 0;
    std::vector<std::string> blinking_units_;
    std::string cursor_;
    float mouse_x_ = -1, mouse_y_ = -1;
    float health_top_ = 0, health_bottom_ = 0; // the health bar's full extent (layout)

    // The purchase panel.
    struct InfoPanel {
        const model::UnitEntry* unit = nullptr; // shown; null: closed
        int count = 1;                          // how many to send
        int icon = -1, name = -1, price = -1, active = -1, count_text = -1, count_up = -1, count_down = -1;
        int budget = -1, remaining = -1;
        std::array<int, 6> crew{-1, -1, -1, -1, -1, -1}, optional_crew{-1, -1, -1, -1, -1, -1};
        // Free play (hud_purchase.cpp).
        std::array<int, 6> equipment{-1, -1, -1, -1, -1, -1};
        int buy = -1, sell = -1, send = -1, send_target = -1, help = -1, info = -1;
        int box_mission = -1, box_freeplay = -1, parking = -1, budget_fp = -1, remaining_fp = -1;
        std::vector<std::string> seats;               // person unit ids in the seats
        std::vector<const model::UnitEntry*> options; // the available personnel, in order
    } info_panel_;

    // The info panel and the buy dialog (hud_purchase.cpp).
    struct Purchase {
        Panel add_info, trade;
        UiPlacement add_info_at, trade_at;
        bool add_info_open = true; // the info button toggles it
        const model::UnitEntry* add_info_unit = nullptr;
        bool add_info_shown = false;
        Trade trade_kind = Trade::None;
        const model::UnitEntry* trade_unit = nullptr;
        std::shared_ptr<const HudFleet> fleet;
        std::int32_t money = 0;
        // The pointer over the info panel or the dialog: held there since the press.
        int held = 0; // 0 none, 1 info panel, 2 dialog
        Panel::Hit held_hit;
        std::string tooltip;       // composed (the buy button's price)
        std::string shown_text_id; // the description laid out
        struct Line {
            std::vector<InfoTextRun> runs;
        };
        std::vector<Line> lines;
        int first_line = 0;
        float line_height = 10; // layout pixels
        // Elements found once.
        int name = -1, icon = -1, model = -1, price = -1, counter = -1, text_window = -1, text_template = -1;
        int slider = -1, scroll_up = -1, scroll_down = -1, close = -1;
        int t_title = -1, t_name = -1, t_parking_title = -1, t_parking = -1, t_price_title = -1, t_price = -1;
        int t_budget_title = -1, t_budget = -1, t_message = -1, t_ok = -1, t_cancel = -1;
        std::string knob_image;
        float knob_height = 22;
    } purchase_;

    // Minimap.
    const model::UiElement* symbol_styles_[static_cast<std::size_t>(RadarSymbol::Count)] = {};
    std::vector<HudData::Symbol> symbols_;
    std::vector<HudData::Marker> markers_;
    std::string marker_tip_;
    float world_[4] = {0, 0, 1, 1};
    int radar_map_ = -1, radar_square_ = -1, radar_display_ = -1;
    std::optional<render::UiRect> radar_map_full_; // the dialog's own map rectangle

    // The calls on the messages panel's first tab, laid out on the objectives' lines
    // (boxObjectives: ob_text, ob_score and ob_status columns) in layout pixels of the panel.
    struct CalloutLayout {
        int style = -1;           // ob_text0: the font of the panel's lines
        render::UiRect box;       // where the rows go; empty: the panel has no such box
        float top = 0, line = 20; // the first row and the distance between rows
        float name_x0 = 0, name_x1 = 0, time_x0 = 0, time_x1 = 0, counts_x0 = 0;
        // The tips' scroll bar (boxTipps), shown when there are more calls than rows; empty: none.
        render::UiRect track, lane; // its picture and the knob's lane
        std::string track_image, knob_image;
        float knob_height = 22; // layout pixels (and rows of the knob's picture)
    } calls_;
    std::vector<CalloutRow> callouts_;
    // The tasks, and what their rows say, made when they change.
    std::vector<TaskRow> tasks_;
    struct TaskText {
        std::string label;  // "07:31 Vehicle on fire!"
        std::string points; // once it is over
        std::string status; // STILL OPEN, COMPLETE, FAILED
        std::uint32_t colour = 0xffffffffu;
    };
    std::vector<TaskText> task_texts_;
    bool tasks_seen_ = false; // the first task opened the panel
    int message_tab_ = 0;
    int first_call_ = 0;  // the first row shown
    int hover_call_ = -1; // the line under the pointer
    std::optional<std::uint32_t> held_call_;
    std::optional<int> held_task_; // the task row pressed (an index into tasks_)

    float width_ = 1024, height_ = 768; // the window, as the last update() had it
    double real_time_ = 0;              // HudData::real_time of the last update()
    // Counters: the score shown and until when the money and the score blink.
    std::int64_t shown_score_ = INT64_MIN;
    double money_flash_until_ = -1, score_flash_until_ = -1;
    bool money_flash_ = false, score_flash_ = false;
    // The game-speed sign: the speed it was made for, its picture and until when it shows; where
    // GameSpeedWindow.xml puts it (layout pixels from the top left).
    float shown_speed_ = -1;
    std::string speed_image_;
    double speed_sign_until_ = -1;
    bool speed_sign_ = false;
    float speed_x_ = 160, speed_y_ = 150;
    // The command button under the pointer's name, for the tooltip.
    std::string command_tip_;
    // The debug overlay's lines, formatted each frame while it shows.
    bool debug_shown_ = false;
    std::array<std::string, 3> debug_lines_;
    std::string debug_log_;
};

} // namespace oe::ui
