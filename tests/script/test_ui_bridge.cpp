// OpenEmery's OEUI (api/openemery/ui.json) from a script against a bound sim: the example
// mod under tests/mods, clicks of players and bad calls.
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <string>
#include <variant>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

const ScriptWidget* find_by(const Simulation& sim, model::WidgetKind kind, const std::string& text = {},
                            const std::string& icon = {}) {
    for (std::uint32_t id = 1; id < sim.world().script_ui().next_id(); ++id) {
        const ScriptWidget* w = sim.world().script_ui().find(id);
        if (w && w->widget.kind == kind && (text.empty() || w->widget.text == text) &&
            (icon.empty() || w->widget.icon == icon)) {
            return w;
        }
    }
    return nullptr;
}

void click(Simulation& sim, const ScriptWidget* w, PlayerId player, model::UiInputKind kind, std::int32_t value = 0) {
    REQUIRE(w);
    sim.submit(CommandMessage{player, cmd::UiInput{w->widget.id, kind, value}});
    sim.tick();
}

int call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn, {});
    REQUIRE_MESSAGE(r, r.error().message);
    return static_cast<int>(std::get<std::int64_t>(*r));
}

} // namespace

TEST_CASE("script: OEUI, the example mod makes a panel and answers clicks") {
    Simulation sim(SimSetup{});
    vfs::Vfs vfs;
    auto mount = vfs::DirectoryMount::open(std::filesystem::path(OE_TEST_MODS_DIR) / "oeui-example");
    REQUIRE(mount);
    vfs.add_mount("mod1", std::move(*mount));
    std::string problems;
    LegacyScriptHost::Options options;
    options.on_message = [&problems](const ScriptMessage& m) {
        if (m.severity != ScriptMessage::Severity::Log) {
            problems += m.text + "\n";
        }
    };
    auto host_res = LegacyScriptHost::create(vfs, std::move(options));
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    const auto started = host.start_mission("Scripts/Game/Mission/fp_freeplay.script");
    REQUIRE_MESSAGE(started, started.error().message);
    problems.clear(); // CINT reports some namespaces' types while it first reads the API

    const ScriptWidget* panel = find_by(sim, model::WidgetKind::Panel, "Station");
    const ScriptWidget* list = find_by(sim, model::WidgetKind::List);
    const ScriptWidget* send = find_by(sim, model::WidgetKind::Button, "Send");
    const ScriptWidget* bar = find_by(sim, model::WidgetKind::Progress);
    const ScriptWidget* siren = find_by(sim, model::WidgetKind::Checkbox, "Sirens");
    const ScriptWidget* status = find_by(sim, model::WidgetKind::Label, "Pick a unit");
    REQUIRE(panel);
    REQUIRE(list);
    REQUIRE(send);
    REQUIRE(bar);
    REQUIRE(siren);
    REQUIRE(status);
    CHECK(find_by(sim, model::WidgetKind::Button, "", "extinguish"));
    CHECK(find_by(sim, model::WidgetKind::Image));
    CHECK(list->widget.items.size() == 5);
    CHECK(list->widget.items[2].tooltip == "Turntable ladder");
    CHECK(siren->widget.checked);
    const std::uint32_t status_id = status->widget.id, list_id = list->widget.id;
    const auto text_of = [&](std::uint32_t id) { return sim.world().script_ui().find(id)->widget.text; };

    click(sim, send, kHostPlayer, model::UiInputKind::Click);
    CHECK(text_of(status_id) == "Pick a unit"); // nothing picked
    click(sim, sim.world().script_ui().find(list_id), kHostPlayer, model::UiInputKind::Select, 2);
    CHECK(text_of(status_id) == "Ladder picked");
    click(sim, send, kHostPlayer, model::UiInputKind::Click);
    CHECK(text_of(status_id) == "Sent: Ladder");
    CHECK(sim.world().script_ui().find(list_id)->widget.items.size() == 4);
    CHECK(sim.world().script_ui().find(list_id)->widget.selected == -1);
    CHECK(bar->widget.value == doctest::Approx(0.75f));

    // The callback knows who clicked.
    click(sim, siren, PlayerId{2}, model::UiInputKind::Toggle, 0);
    bool on = true;
    CHECK(sim.world().data().get_bool(DataOwner::player(PlayerId{2}), "oeui.siren", on));
    CHECK_FALSE(on);

    click(sim, find_by(sim, model::WidgetKind::Button, "Close"), kHostPlayer, model::UiInputKind::Click);
    CHECK(find_by(sim, model::WidgetKind::Panel, "Station") == nullptr);
    // What is left is the places: a strip with its tab, a menu with its label, a world label.
    CHECK(sim.world().script_ui().size() == 5);
    CHECK(find_by(sim, model::WidgetKind::WorldLabel, "Station"));
    CHECK_MESSAGE(problems.empty(), problems);
    host.set_simulation(nullptr);
}

TEST_CASE("script: OEUI reads and changes elements, refuses bad calls, and reaches OEEvent") {
    const char* source = R"(
int g_panel; int g_list; int g_bar; int g_check;
int g_clicked = 0; int g_changed = 0; int g_player = 0; int g_method = 0;

void OnEvent(GameObject* o, int sub, int user)
{
    if (OEEvent::GetInt() > 0) g_clicked += 1;
    g_player = OEUI::GetPlayer() * 100 + OEData::GetLocalPlayer();
}
void OnChanged(GameObject* o, int sub, int user) { g_changed = OEEvent::GetInt2(); }
object Panels : CommandScript
{
    void OnButton(GameObject* o, int element, int user) { g_method = user + 1000 * OEUI::GetPlayer(); }
};
int Setup()
{
    g_panel = OEUI::Panel(OEUI::BOTTOM_RIGHT, "Test", 2);
    g_list = OEUI::List(g_panel, "", 3, 5);
    g_bar = OEUI::ProgressBar(g_panel, 0.25f);
    g_check = OEUI::CheckBox(g_panel, "On");
    int button = OEUI::Button(g_panel, "Go", "Panels::OnButton", "Tip", 7);
    OEEvent::Subscribe("UIClicked", "OnEvent");
    OEEvent::Subscribe("UIChanged", "OnChanged");
    OEUI::AddItem(g_list, "a", 3, "tip a");
    int b = OEUI::AddItem(g_list, "b", 4);
    OEUI::AddItem(g_list, "c", 5);
    OEUI::SetItem(g_list, 2, "see");
    OEUI::RemoveItem(g_list, 0);
    OEUI::Select(g_list, 1);
    OEUI::SetValue(g_bar, 2.0f);
    OEUI::SetOffset(g_panel, 10, -20);
    OEUI::SetSize(g_bar, 200, 12);
    OEUI::SetTooltip(g_bar, "Bar");
    OEUI::SetText(g_panel, "Renamed");
    OEUI::SetChecked(g_check, true);
    OEUI::SetIcon(button, "get");
    OEUI::SetEnabled(button, true);
    OEUI::SetVisible(button, true);
    int mask = 0;
    if (b == 1 && OEUI::ItemCount(g_list) == 2) mask |= 1;
    if (strcmp(OEUI::GetItemText(g_list, 1), "see") == 0 && OEUI::GetItemUser(g_list, 1) == 5) mask |= 2;
    if (OEUI::GetSelected(g_list) == 1 && OEUI::GetValue(g_bar) == 1.0f) mask |= 4;
    if (OEUI::Exists(button) && strcmp(OEUI::GetText(g_panel), "Renamed") == 0 && OEUI::IsChecked(g_check)) mask |= 8;
    OEUI::ClearItems(g_list);
    if (OEUI::ItemCount(g_list) == 0 && OEUI::GetSelected(g_list) == -1) mask |= 16;
    return mask;
}
int Bad()
{
    int ids = 0;
    for (int i = 0; i < 3; i++) ids += OEUI::Button(g_panel, "x", "NoSuchFunction");
    ids += OEUI::Button(g_bar, "x");
    ids += OEUI::Label(0, "x");
    ids += OEUI::Label(12345, "x");
    ids += OEUI::Panel(42);
    ids += OEUI::Panel(0, "p", -1);
    ids += OEUI::Panel(0, "p", 1000);
    OEUI::SetText(0, "x");
    OEUI::SetText(-1, "x");
    OEUI::Destroy(999);
    ids += OEUI::AddItem(g_bar, "x") + 1;
    ids += OEUI::GetSelected(g_panel) + 1;
    return ids;
}
int Clicked() { return g_clicked; }
int Changed() { return g_changed; }
int Player() { return g_player; }
int Method() { return g_method; }
int Gone() { OEUI::DestroyAll(); return OEUI::Exists(g_panel) ? 1 : 0; }
int Button() { return g_panel; }
)";
    Simulation sim(SimSetup{});
    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("ui_test.script", source);
    REQUIRE_MESSAGE(sid, sid.error().message);

    CHECK(call_int(host, *sid, "Setup") == 31);
    CHECK(sim.world().script_ui().view(kHostPlayer)->widgets.empty());
    CHECK(sim.world().script_ui().view(PlayerId{2})->widgets.size() == 5);
    const ScriptWidget* panel = find_by(sim, model::WidgetKind::Panel);
    REQUIRE(panel);
    CHECK(panel->widget.anchor == model::UiAnchor::BottomRight);
    CHECK(panel->widget.x == 10);
    CHECK(panel->widget.y == -20);

    CHECK(call_int(host, *sid, "Bad") == 0);
    const auto messages = host.messages(*sid);
    CHECK(std::count_if(messages.begin(), messages.end(), [](const ScriptMessage& m) {
              return m.text.find("NoSuchFunction") != std::string::npos;
          }) == 1);

    const ScriptWidget* button = find_by(sim, model::WidgetKind::Button);
    REQUIRE(button);
    click(sim, button, PlayerId{2}, model::UiInputKind::Click);
    sim.tick(); // events of the tick
    CHECK(call_int(host, *sid, "Method") == 2007);
    CHECK(call_int(host, *sid, "Clicked") == 1);
    CHECK(call_int(host, *sid, "Player") == 202);
    CHECK(sim.script_player() == kNoPlayer); // restored after the handlers
    const ScriptWidget* check = find_by(sim, model::WidgetKind::Checkbox);
    click(sim, check, PlayerId{2}, model::UiInputKind::Toggle, 0);
    CHECK(call_int(host, *sid, "Changed") == 0);

    CHECK(call_int(host, *sid, "Gone") == 0);
    CHECK(sim.world().script_ui().size() == 0);
    host.set_simulation(nullptr);
}

TEST_CASE("script: OEUI shows and hides parts of the new interface, for everybody or one player") {
    const char* source = R"(
int Setup()
{
    int bad = 0;
    if (!OEUI::IsPartShown(OEUI::PART_SPEED)) bad += 1;
    OEUI::ShowPart(OEUI::PART_FIRE, false);
    OEUI::ShowPart(OEUI::PART_STATS, false, 2);
    OEUI::SetGroupCount(12, 2);
    OEUI::SetGroupCount(3, -1);
    OEUI::ShowPart(99, false);             // no such part
    OEUI::ShowPart(OEUI::PART_UNIT, false, -2); // no such player
    return bad;
}
int Fire() { return OEUI::IsPartShown(OEUI::PART_FIRE, 2); }
void Reset() { OEUI::ResetParts(2); }
void ResetAll() { OEUI::ResetParts(); }
)";
    SimSetup setup;
    setup.interface_parts.show(model::InterfacePart::Messages, false); // as a mod.toml would
    Simulation sim(setup);
    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs, {});
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    const auto sid = host.load_source("parts.script", source);
    REQUIRE_MESSAGE(sid, sid.error().message);
    CHECK_FALSE(sim.world().script_ui().parts(kHostPlayer));

    CHECK(call_int(host, *sid, "Setup") == 0);
    const auto everyone = sim.world().script_ui().parts(kHostPlayer);
    REQUIRE(everyone);
    CHECK_FALSE(everyone->shown(model::InterfacePart::Fire));
    CHECK_FALSE(everyone->shown(model::InterfacePart::Messages)); // the mod's stays
    CHECK(everyone->shown(model::InterfacePart::Stats));
    CHECK(everyone->shown(model::InterfacePart::Unit));
    CHECK(everyone->groups == 3);
    const auto two = sim.world().script_ui().parts(PlayerId{2});
    REQUIRE(two);
    CHECK_FALSE(two->shown(model::InterfacePart::Stats));
    CHECK(two->groups == 3); // set for everybody after the player's 9
    CHECK(call_int(host, *sid, "Fire") == 0);

    REQUIRE(host.call_function(*sid, "Reset", {}));
    CHECK_FALSE(sim.world().script_ui().parts(PlayerId{2}));
    CHECK(sim.world().script_ui().parts(kHostPlayer));
    CHECK(call_int(host, *sid, "Fire") == 1);
    REQUIRE(host.call_function(*sid, "ResetAll", {}));
    CHECK_FALSE(sim.world().script_ui().parts(kHostPlayer));
    host.set_simulation(nullptr);
}

TEST_CASE("script: OEUI places, a tab, a label in the world, a full-screen menu that pauses") {
    const char* source = R"(
int g_strip; int g_menu; int g_tab; int g_label; int g_clicks = 0;
object Labels : CommandScript
{
    void OnLabel(GameObject* o, int element, int user) { g_clicks += user; }
};
int Setup()
{
    g_strip = OEUI::Panel(OEUI::COMMAND_BAR);
    g_menu = OEUI::Panel(OEUI::FULLSCREEN, "Management");
    OEUI::SetVisible(g_menu, false);
    OEUI::SetPause(g_menu, true);
    g_tab = OEUI::Tab(g_strip, "Station", g_menu, "Manage the station");
    Vector v;
    v.x = 1000.0f; v.y = 2000.0f; v.z = 0.0f;
    g_label = OEUI::WorldLabelAt(v, "Chief", "", 0, "Labels::OnLabel", 5);
    int bad = 0;
    bad += OEUI::Tab(g_strip, "x", g_tab);          // a button is no panel
    bad += OEUI::Tab(0, "x", g_menu);               // no strip
    bad += OEUI::WorldLabel(0, "x");                // no object
    OEUI::SetPause(g_tab, true);                    // not a panel
    return bad;
}
int Tab() { return g_tab; }
int Label() { return g_label; }
int Menu() { return g_menu; }
int Clicks() { return g_clicks; }
)";
    Simulation sim(SimSetup{});
    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("ui_places.script", source);
    REQUIRE_MESSAGE(sid, sid.error().message);
    CHECK(call_int(host, *sid, "Setup") == 0);

    const ScriptUiTable& ui = sim.world().script_ui();
    const ScriptWidget* menu = ui.find(static_cast<std::uint32_t>(call_int(host, *sid, "Menu")));
    const ScriptWidget* tab = ui.find(static_cast<std::uint32_t>(call_int(host, *sid, "Tab")));
    const ScriptWidget* label = ui.find(static_cast<std::uint32_t>(call_int(host, *sid, "Label")));
    REQUIRE(menu);
    REQUIRE(tab);
    REQUIRE(label);
    CHECK(menu->widget.anchor == model::UiAnchor::Fullscreen);
    CHECK(menu->widget.pause);
    CHECK_FALSE(menu->widget.visible);
    CHECK(tab->toggles == menu->widget.id);
    CHECK(label->widget.kind == model::WidgetKind::WorldLabel);
    CHECK(label->widget.at_x == doctest::Approx(1000.0f).epsilon(0.5));
    CHECK_FALSE(ui.wants_pause(kHostPlayer));

    click(sim, tab, kHostPlayer, model::UiInputKind::Click);
    CHECK(ui.find(menu->widget.id)->widget.visible);
    CHECK(ui.wants_pause(kHostPlayer));
    click(sim, label, kHostPlayer, model::UiInputKind::Click);
    sim.tick();
    CHECK(call_int(host, *sid, "Clicks") == 5);
    host.set_simulation(nullptr);
}

TEST_CASE("script: Audio texture video calls work safely when simulation is unbound") {
    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    auto sid = host.load_source("unbound_video.script", R"(
int Exercise()
{
    if (!Audio::PlayTextureVideo("screen", "intro.mpg", true)) return -1;
    if (!Audio::IsTextureVideoPlaying("screen")) return -2;
    if (!Audio::StopTextureVideo("screen")) return -3;
    if (Audio::IsTextureVideoPlaying("screen")) return -4;
    return 1;
}
)");
    REQUIRE(sid);
    CHECK(call_int(host, *sid, "Exercise") == 1);
}
