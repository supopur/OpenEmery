// Interface elements made by scripts (oe/sim/script_ui.hpp): ownership, limits, what a
// player's click does, and the views.
#include "oe/sim/simulation.hpp"

#include <doctest/doctest.h>

#include <string>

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
