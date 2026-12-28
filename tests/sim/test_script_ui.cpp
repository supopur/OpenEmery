// Interface elements made by scripts (oe/sim/script_ui.hpp): ownership, limits, what a
// player's click does, and the views.
#include "oe/sim/simulation.hpp"

#include <doctest/doctest.h>

#include <limits>
#include <string>
#include <vector>

using namespace oe;
using namespace oe::sim;

namespace {

model::Widget widget(model::WidgetKind kind, const std::string& text = {}) {
    model::Widget w;
    w.kind = kind;
    w.text = text;
    return w;
}

std::uint32_t make(Simulation& sim, std::uint32_t parent, model::WidgetKind kind, PlayerId player = kNoPlayer,
                   const std::string& text = {}, ObjectId owner = {}) {
    const std::uint32_t id = sim.world().script_ui().next_id();
    cmd::CreateWidget c;
    c.script = 7;
    c.parent = parent;
    c.player = player;
    c.owner = owner;
    c.widget = widget(kind, text);
    sim.execute(std::move(c));
    return sim.world().script_ui().find(id) ? id : 0;
}

void input(Simulation& sim, PlayerId player, std::uint32_t id, model::UiInputKind kind, std::int32_t value = 0) {
    sim.submit(CommandMessage{player, cmd::UiInput{id, kind, value}});
    sim.tick();
}

} // namespace

TEST_CASE("sim script ui: trees, views per player and destroying") {
    Simulation sim(SimSetup{});
    const ScriptUiTable& ui = sim.world().script_ui();
    const std::uint32_t all = make(sim, 0, model::WidgetKind::Panel);
    const std::uint32_t mine = make(sim, 0, model::WidgetKind::Panel, PlayerId{2});
    REQUIRE(all);
    REQUIRE(mine);
    const std::uint32_t row = make(sim, mine, model::WidgetKind::Row);
    const std::uint32_t label = make(sim, row, model::WidgetKind::Label, kNoPlayer, "Hi");
    REQUIRE(label);
    // Children take the panel's player.
    CHECK(ui.find(label)->player == PlayerId{2});
    CHECK(make(sim, label, model::WidgetKind::Label) == 0); // a label takes no children
    CHECK(make(sim, 0, model::WidgetKind::Label) == 0);     // nor does nothing
    CHECK(make(sim, row, model::WidgetKind::Panel) == 0);

    CHECK(ui.view(PlayerId{1})->widgets.size() == 1);
    CHECK(ui.view(PlayerId{2})->widgets.size() == 4);
    const auto before = ui.view(PlayerId{2});
    sim.execute(cmd::SetWidget{label, model::WidgetProperty::Text, 0, 0, "Hi"}); // no change
    CHECK(ui.view(PlayerId{2}) == before);
    sim.execute(cmd::SetWidget{label, model::WidgetProperty::Text, 0, 0, "Bye"});
    CHECK(ui.view(PlayerId{2}) != before);
    CHECK(ui.view(PlayerId{2})->widgets[3].text == "Bye");

    sim.execute(cmd::DestroyWidget{mine, 0});
    CHECK(ui.size() == 1);
    CHECK(ui.size(PlayerId{2}) == 0);
    sim.execute(cmd::DestroyWidget{0, 7});
    CHECK(ui.size() == 0);
    CHECK(ui.view(PlayerId{2})->widgets.empty());
}

TEST_CASE("sim script ui: a panel dies with its object, a player's with the number given up") {
    Simulation sim(SimSetup{});
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "car", {0, 0, 0}, 0, kHostPlayer});
    const ObjectId car = sim.world().id(0);
    const ScriptUiTable& ui = sim.world().script_ui();
    const std::uint32_t bound = make(sim, 0, model::WidgetKind::Panel, kNoPlayer, "", car);
    const std::uint32_t child = make(sim, bound, model::WidgetKind::Label);
    REQUIRE(child);
    CHECK(make(sim, 0, model::WidgetKind::Panel, kNoPlayer, "", ObjectId{9999}) == 0);
    sim.execute(cmd::Remove{car});
    sim.tick();
    CHECK(ui.size() == 0);

    make(sim, 0, model::WidgetKind::Panel, PlayerId{3});
    sim.remove_player(PlayerId{3});
    CHECK(ui.size(PlayerId{3}) == 1); // kept for a rejoin
    sim.clear_player_data(PlayerId{3});
    CHECK(ui.size() == 0);
}

TEST_CASE("sim script ui: limits") {
    Simulation sim(SimSetup{});
    const ScriptUiTable& ui = sim.world().script_ui();
    for (std::size_t i = 0; i < kMaxPanelsPerPlayer + 3; ++i) {
        make(sim, 0, model::WidgetKind::Panel, PlayerId{1});
    }
    CHECK(ui.size(PlayerId{1}) == kMaxPanelsPerPlayer);

    const std::uint32_t panel = make(sim, 0, model::WidgetKind::Panel);
    std::uint32_t at = panel;
    for (std::size_t depth = 2; depth <= model::kMaxWidgetDepth; ++depth) {
        at = make(sim, at, model::WidgetKind::Column);
        CHECK(at != 0);
    }
    CHECK(make(sim, at, model::WidgetKind::Column) == 0);

    for (std::size_t i = 0; i < 2 * kMaxWidgetsPerPlayer; ++i) {
        make(sim, panel, model::WidgetKind::Label);
    }
    CHECK(ui.size(kNoPlayer) == kMaxWidgetsPerPlayer);

    const std::uint32_t other = make(sim, 0, model::WidgetKind::Panel, PlayerId{2});
    const std::uint32_t list = make(sim, other, model::WidgetKind::List);
    for (std::size_t i = 0; i < model::kMaxListItems + 3; ++i) {
        sim.execute(cmd::SetWidgetItem{list, model::WidgetItemOp::Add, 0, "row", "", 0});
    }
    CHECK(ui.find(list)->widget.items.size() == model::kMaxListItems);
    const auto dialog = make(sim, 0, model::WidgetKind::Dialog, PlayerId{2});
    REQUIRE(dialog);
    for (std::size_t i = 0; i < model::kMaxDialogItems + 1; ++i) {
        sim.execute(cmd::SetWidgetItem{dialog, model::WidgetItemOp::Add, 0, std::to_string(i), "", 1});
    }
    CHECK(ui.find(dialog)->widget.items.size() == model::kMaxDialogItems);
    // Long texts are cut without splitting a character.
    sim.execute(cmd::SetWidget{other, model::WidgetProperty::Text, 0, 0, std::string(255, 'a') + "\xC5\x99xx"});
    CHECK(ui.find(other)->widget.text == std::string(255, 'a'));
    // Values out of range are clamped or ignored.
    sim.execute(cmd::SetWidget{list, model::WidgetProperty::Selected, 5000, 0, ""});
    CHECK(ui.find(list)->widget.selected == -1);
    sim.execute(cmd::SetWidget{other, model::WidgetProperty::OffsetX, 1 << 30, 0, ""});
    CHECK(ui.find(other)->widget.x == model::kMaxWidgetSize);
}

TEST_CASE("sim script ui: a player's input changes what it sees and raises events") {
    Simulation sim(SimSetup{});
    const ScriptUiTable& ui = sim.world().script_ui();
    std::vector<WidgetInput> handled;
    sim.set_ui_handler([&](const WidgetInput& in) { handled.push_back(in); });

    const std::uint32_t panel = make(sim, 0, model::WidgetKind::Panel, PlayerId{2});
    const std::uint32_t id = ui.next_id();
    cmd::CreateWidget c;
    c.script = 7;
    c.parent = panel;
    c.callback = "OnTick";
    c.user = 11;
    c.widget = widget(model::WidgetKind::Checkbox, "Sirens");
    sim.execute(std::move(c));
    const std::uint32_t list = make(sim, panel, model::WidgetKind::List);
    sim.execute(cmd::SetWidgetItem{list, model::WidgetItemOp::Add, 0, "one", "", 0});
    sim.execute(cmd::SetWidgetItem{list, model::WidgetItemOp::Add, 0, "two", "", 0});
    const std::uint32_t button = make(sim, panel, model::WidgetKind::Button, kNoPlayer, "Go");

    input(sim, PlayerId{1}, id, model::UiInputKind::Toggle, 1); // not its panel
    CHECK_FALSE(ui.find(id)->widget.checked);
    input(sim, PlayerId{2}, id, model::UiInputKind::Click); // not a button
    CHECK(handled.empty());
    input(sim, PlayerId{2}, id, model::UiInputKind::Toggle, 1);
    CHECK(ui.find(id)->widget.checked);
    REQUIRE(handled.size() == 1);
    CHECK(handled[0].user == 11);
    CHECK(handled[0].value == 1);
    CHECK(handled[0].player == PlayerId{2});
    CHECK(handled[0].changed);
    input(sim, PlayerId{2}, id, model::UiInputKind::Toggle, 1); // already so
    CHECK(handled.size() == 1);

    input(sim, PlayerId{2}, list, model::UiInputKind::Select, 1);
    CHECK(ui.find(list)->widget.selected == 1);
    input(sim, PlayerId{2}, list, model::UiInputKind::Select, 2); // no such row
    CHECK(ui.find(list)->widget.selected == 1);

    sim.execute(cmd::SetWidget{panel, model::WidgetProperty::Enabled, 0, 0, ""});
    input(sim, PlayerId{2}, button, model::UiInputKind::Click); // the panel is off
    CHECK(handled.size() == 1);
    sim.execute(cmd::SetWidget{panel, model::WidgetProperty::Enabled, 1, 0, ""});

    // A button without a callback raises its event only; a game command cannot click.
    input(sim, PlayerId{2}, button, model::UiInputKind::Click);
    input(sim, kSystemPlayer, id, model::UiInputKind::Toggle, 0);
    CHECK(handled.size() == 1);
    CHECK(ui.find(id)->widget.checked);
    const auto view = sim.world().events().view();
    REQUIRE(view->recent.size() == 3);
    CHECK(view->recent[0].event == "UIChanged");
    CHECK(view->recent[0].user == static_cast<std::int32_t>(id));
    CHECK(view->recent[2].event == "UIClicked");
    CHECK(view->recent[2].text == "Go");
}

TEST_CASE("sim script ui: tabs, world labels, full-screen menus and a menu that pauses the game") {
    Simulation sim(SimSetup{});
    const ScriptUiTable& ui = sim.world().script_ui();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "car", {0, 0, 0}, 0, kHostPlayer});
    const ObjectId car = sim.world().id(0);
    std::vector<WidgetInput> handled;
    sim.set_ui_handler([&](const WidgetInput& in) { handled.push_back(in); });

    // A tab on a strip of the HUD shows and hides a panel, and is drawn pressed while it is shown.
    const std::uint32_t strip = make(sim, 0, model::WidgetKind::Panel, kNoPlayer);
    const std::uint32_t menu = make(sim, 0, model::WidgetKind::Panel, kNoPlayer, "Station");
    sim.execute(cmd::SetWidget{menu, model::WidgetProperty::Visible, 0, 0, ""});
    const std::uint32_t tab_id = ui.next_id();
    cmd::CreateWidget tab;
    tab.script = 7;
    tab.parent = strip;
    tab.toggles = menu;
    tab.widget = widget(model::WidgetKind::Button, "Station");
    sim.execute(std::move(tab));
    REQUIRE(ui.find(tab_id));
    const auto pressed = [&] {
        for (const model::Widget& w : ui.view(kNoPlayer)->widgets) {
            if (w.id == tab_id) {
                return w.checked;
            }
        }
        return false;
    };
    CHECK_FALSE(pressed());
    input(sim, PlayerId{1}, tab_id, model::UiInputKind::Click);
    CHECK(ui.find(menu)->widget.visible);
    CHECK(pressed());
    input(sim, PlayerId{1}, tab_id, model::UiInputKind::Click);
    CHECK_FALSE(ui.find(menu)->widget.visible);
    CHECK_FALSE(pressed());
    // A tab of something that is no panel is not made.
    cmd::CreateWidget bad;
    bad.script = 7;
    bad.parent = strip;
    bad.toggles = tab_id;
    bad.widget = widget(model::WidgetKind::Button, "Bad");
    const std::uint32_t bad_id = ui.next_id();
    sim.execute(std::move(bad));
    CHECK(ui.find(bad_id) == nullptr);

    // A world label is a root. It hangs on an object and dies with it; with a callback it is
    // clickable; a point in the world needs no object; a bad point is not made.
    const auto label = [&](std::uint32_t target, float x, const char* callback) {
        const std::uint32_t id = ui.next_id();
        cmd::CreateWidget c;
        c.script = 7;
        c.callback = callback;
        c.widget = widget(model::WidgetKind::WorldLabel, "Chief");
        c.widget.target = target;
        c.widget.at_x = x;
        sim.execute(std::move(c));
        return ui.find(id) ? id : 0;
    };
    const std::uint32_t on_car = label(car.value, 0, "OnLabel");
    const std::uint32_t at_point = label(0, 500, "");
    REQUIRE(on_car);
    REQUIRE(at_point);
    CHECK(label(9999, 0, "") == 0);
    const std::uint32_t wild = label(0, std::numeric_limits<float>::infinity(), "");
    REQUIRE(wild);
    CHECK(ui.find(wild)->widget.at_x == 0); // a point that is no number is put at 0
    sim.execute(cmd::DestroyWidget{wild, 0});
    CHECK(ui.find(on_car)->object == car);
    const auto clickable = [&](std::uint32_t id) {
        for (const model::Widget& w : ui.view(kNoPlayer)->widgets) {
            if (w.id == id) {
                return w.checked;
            }
        }
        return false;
    };
    CHECK(clickable(on_car));
    CHECK_FALSE(clickable(at_point));
    handled.clear();
    input(sim, PlayerId{1}, on_car, model::UiInputKind::Click);
    CHECK(handled.size() == 1);
    input(sim, PlayerId{1}, at_point, model::UiInputKind::Click); // no callback, no click
    CHECK(handled.size() == 1);
    sim.execute(cmd::Remove{car});
    sim.tick();
    CHECK(ui.find(on_car) == nullptr);
    CHECK(ui.find(at_point) != nullptr);

    // A full-screen menu: the click on its X hides it.
    const std::uint32_t full = ui.next_id();
    cmd::CreateWidget f;
    f.script = 7;
    f.widget = widget(model::WidgetKind::Panel, "Management");
    f.widget.anchor = model::UiAnchor::Fullscreen;
    sim.execute(std::move(f));
    CHECK(ui.find(full)->widget.anchor == model::UiAnchor::Fullscreen);
    input(sim, PlayerId{1}, full, model::UiInputKind::Click);
    CHECK_FALSE(ui.find(full)->widget.visible);

    // A menu that asks for it stops the game, for as long as it is shown.
    CHECK_FALSE(ui.wants_pause(PlayerId{1}));
    sim.execute(cmd::SetWidget{full, model::WidgetProperty::Pause, 1, 0, ""});
    CHECK_FALSE(ui.wants_pause(PlayerId{1})); // hidden
    sim.execute(cmd::SetWidget{full, model::WidgetProperty::Visible, 1, 0, ""});
    CHECK(ui.wants_pause(PlayerId{1}));
    CHECK(ui.wants_pause(PlayerId{2}));
    sim.execute(cmd::SetWidget{strip, model::WidgetProperty::Pause, 1, 0, ""});
    sim.execute(cmd::SetWidget{full, model::WidgetProperty::Pause, 0, 0, ""});
    CHECK(ui.wants_pause(PlayerId{1})); // the strip asks as well
    sim.execute(cmd::SetWidget{strip, model::WidgetProperty::Pause, 0, 0, ""});
    CHECK_FALSE(ui.wants_pause(PlayerId{1}));

    // The command stops time; a player cannot send it.
    const std::uint64_t before = sim.tick_count();
    sim.submit(CommandMessage{PlayerId{1}, cmd::SetMenuPause{true}});
    sim.tick();
    CHECK_FALSE(sim.menu_paused());
    sim.execute(cmd::SetMenuPause{true});
    CHECK(sim.menu_paused());
    for (int i = 0; i < 5; ++i) {
        sim.tick();
    }
    CHECK(sim.tick_count() == before + 1); // the tick that took the command was the last
    sim.execute(cmd::SetMenuPause{false});
    sim.tick();
    CHECK(sim.tick_count() > before + 1);
}

TEST_CASE("sim script ui: a text field takes one clean line from its own player") {
    Simulation sim(SimSetup{});
    const ScriptUiTable& ui = sim.world().script_ui();
    std::vector<WidgetInput> handled;
    sim.set_ui_handler([&](const WidgetInput& in) { handled.push_back(in); });
    const std::uint32_t panel = make(sim, 0, model::WidgetKind::Panel, PlayerId{2});
    const std::uint32_t field = ui.next_id();
    cmd::CreateWidget c;
    c.script = 7;
    c.parent = panel;
    c.callback = "OnName";
    c.widget = widget(model::WidgetKind::TextInput, "old");
    c.widget.max_length = 4;
    sim.execute(std::move(c));
    REQUIRE(ui.find(field));

    const auto type = [&](PlayerId player, const std::string& text) {
        sim.submit(CommandMessage{player, cmd::UiInput{field, model::UiInputKind::Text, 0, text}});
        sim.tick();
    };
    type(PlayerId{1}, "no");            // not this player's panel
    type(PlayerId{2}, "12345");         // too long
    type(PlayerId{2}, "a\nb");          // a control character
    type(PlayerId{2}, "a\xC2\x85");     // a C1 control character
    type(PlayerId{2}, "\xff");          // not UTF-8
    type(PlayerId{2}, "old");           // unchanged
    type(kSystemPlayer, "sys");         // only players type
    CHECK(ui.find(field)->widget.text == "old");
    CHECK(handled.empty());

    type(PlayerId{2}, "\xc4\x8c\xc5\x99\xc5\xa1" "a"); // four characters, seven bytes
    CHECK(ui.find(field)->widget.text == "\xc4\x8c\xc5\x99\xc5\xa1" "a");
    REQUIRE(handled.size() == 1);
    CHECK(handled[0].changed);

    sim.execute(cmd::SetWidget{field, model::WidgetProperty::Enabled, 0, 0, ""});
    type(PlayerId{2}, "off");
    CHECK(handled.size() == 1);
}

TEST_CASE("sim script ui: bound keys reach the script as the player who pressed, not too often") {
    Simulation sim(SimSetup{});
    const ScriptUiTable& ui = sim.world().script_ui();
    std::vector<WidgetInput> handled;
    sim.set_ui_handler([&](const WidgetInput& in) { handled.push_back(in); });
    CHECK(ui.view(PlayerId{1})->keys.empty());
    sim.execute(cmd::BindKey{7, "radio", "ctrl+k", "Radio", "OnRadio"});
    REQUIRE(ui.find_key("radio"));
    CHECK(ui.find_key("radio")->shown.key == "Ctrl+K");
    REQUIRE(ui.view(PlayerId{2})->keys.size() == 1);
    CHECK(ui.check_binding("other", "Ctrl+K", "", "") == KeyBindStatus::KeyTaken);
    CHECK(ui.check_binding("other", "W", "", "") == KeyBindStatus::Reserved);
    CHECK(ui.check_binding("other", "Escape", "", "") == KeyBindStatus::Reserved);
    CHECK(ui.check_binding("other", "Banana", "", "") == KeyBindStatus::BadKey);
    CHECK(ui.check_binding("", "F9", "", "") == KeyBindStatus::BadAction);
    CHECK(ui.check_binding("radio", "F9", "", "") == KeyBindStatus::Ok);

    const auto press = [&](PlayerId player, const std::string& action) {
        sim.submit(CommandMessage{player, cmd::KeyPress{action}});
    };
    press(PlayerId{2}, "nothing");
    press(kSystemPlayer, "radio");
    sim.tick();
    CHECK(handled.empty());
    for (std::uint32_t i = 0; i < kKeyPressesPerWindow + 5; ++i) {
        press(PlayerId{2}, "radio");
    }
    sim.tick();
    REQUIRE(handled.size() == kKeyPressesPerWindow);
    CHECK(handled[0].player == PlayerId{2});
    CHECK(handled[0].action == "radio");
    for (int i = 0; i < 100; ++i) {
        sim.tick();
    }
    press(PlayerId{2}, "radio");
    sim.tick();
    CHECK(handled.size() == kKeyPressesPerWindow + 1);

    sim.execute(cmd::UnbindKey{"radio"});
    CHECK(ui.find_key("radio") == nullptr);
    CHECK(ui.view(PlayerId{1})->keys.empty());
}

TEST_CASE("sim script ui: a map marker goes with its object and takes a colour and a place") {
    Simulation sim(SimSetup{});
    const ScriptUiTable& ui = sim.world().script_ui();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "car", {0, 0, 0}, 0, kHostPlayer});
    const ObjectId car = sim.world().id(0);
    const auto marker = [&](std::uint32_t target) {
        const std::uint32_t id = ui.next_id();
        cmd::CreateWidget c;
        c.script = 7;
        c.widget = widget(model::WidgetKind::MapMarker);
        c.widget.target = target;
        sim.execute(std::move(c));
        return id;
    };
    const std::uint32_t on_car = marker(car.value);
    const std::uint32_t at_point = marker(0);
    REQUIRE(ui.find(on_car));
    REQUIRE(ui.find(at_point));
    sim.execute(cmd::SetWidget{at_point, model::WidgetProperty::Color, 0x0000ff, 0, ""});
    CHECK(ui.find(at_point)->widget.color == 0xff0000ffu);
    sim.execute(cmd::SetWidget{at_point, model::WidgetProperty::PositionX, 0, 120.0f, ""});
    CHECK(ui.find(at_point)->widget.at_x == 120.0f);
    sim.execute(cmd::SetWidget{on_car, model::WidgetProperty::PositionX, 0, 120.0f, ""});
    CHECK(ui.find(on_car)->widget.at_x == 0.0f); // it follows its object
    sim.execute(cmd::Remove{car});
    sim.tick();
    CHECK(ui.find(on_car) == nullptr);
    CHECK(ui.find(at_point) != nullptr);
}
