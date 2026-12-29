// HTML documents of mods on the server (sim/ui_documents.cpp): who sees what, and what a player's
// page may ask for.
#include "oe/sim/simulation.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <string>

using namespace oe;
using namespace oe::sim;

namespace {

std::uint32_t document(Simulation& sim, PlayerId player = {}) {
    const std::uint32_t id = sim.world().script_ui().next_id();
    cmd::CreateWidget c;
    c.script = 7;
    c.player = player;
    c.widget.kind = model::WidgetKind::Document;
    c.widget.icon = "mod:UI/a.html";
    sim.execute(std::move(c));
    return id;
}
model::UiField number(const char* name, int v) {
    return {name, model::UiValueType::Int, v, 0, {}};
}

} // namespace

TEST_CASE("sim documents: rows reach only the players who have the page") {
    Simulation sim(SimSetup{});
    const PlayerId one{1}, two{2};
    const std::uint32_t mine = document(sim, one), shared = document(sim);
    sim.execute(cmd::SetUiField{mine, "units", 12, number("crew", 2)});
    sim.execute(cmd::SetUiField{shared, "", 0, number("score", 5)});
    const ScriptUiTable& ui = sim.world().script_ui();
    CHECK(ui.view(one)->rows.size() == 2);
    REQUIRE(ui.view(two)->rows.size() == 1);
    CHECK(ui.view(two)->rows[0].document == shared);

    // The same value again changes nothing; another field joins the row.
    const auto before = ui.view(one);
    sim.execute(cmd::SetUiField{mine, "units", 12, number("crew", 2)});
    CHECK(ui.view(one) == before);
    sim.execute(cmd::SetUiField{mine, "units", 12, number("seats", 4)});
    CHECK(ui.find_row(mine, "units", 12)->fields.size() == 2);

    sim.execute(cmd::SetUiField{mine, "bad name", 1, number("x", 1)});
    CHECK(ui.find_row(mine, "bad name", 1) == nullptr);
    sim.execute(cmd::RemoveUiRows{mine, "units", 0, true});
    CHECK(ui.view(one)->rows.size() == 1);
    sim.execute(cmd::DestroyWidget{shared, 0});
    CHECK(ui.view(one)->rows.empty());
}

TEST_CASE("sim documents: a document's rows and a player's documents are limited") {
    Simulation sim(SimSetup{});
    const std::uint32_t id = document(sim);
    for (int i = 0; i <= static_cast<int>(model::kMaxUiRows); ++i) {
        sim.execute(cmd::SetUiField{id, "t", i, number("x", i)});
    }
    CHECK(sim.world().script_ui().view(PlayerId{1})->rows.size() == model::kMaxUiRows);
    for (std::size_t i = 0; i < kMaxDocumentsPerPlayer + 2; ++i) {
        document(sim);
    }
    CHECK(sim.world().script_ui().size() == kMaxDocumentsPerPlayer);
}

TEST_CASE("sim documents: an action runs its callback as the player and is answered once") {
    Simulation sim(SimSetup{});
    const PlayerId one{1}, two{2};
    const std::uint32_t id = document(sim, one);
    sim.execute(cmd::SetUiAction{id, "send", "OnSend"});
    int runs = 0;
    sim.set_ui_handler([&](const WidgetInput& in) {
        ++runs;
        CHECK(in.callback == "OnSend");
        CHECK(in.player == one);
        REQUIRE(sim.world().script_ui().action());
        REQUIRE(in.arguments.size() == 1);
        CHECK(in.arguments[0].integer == 12);
        sim.execute(cmd::SendUiNote{id, in.player, in.request, false, {}, "Taken", 0});
        sim.execute(cmd::SendUiNote{id, in.player, in.request, true, {}, "too late", 0});
    });
    const auto ask = [&](PlayerId who, std::uint32_t request, const char* name) {
        sim.submit(CommandMessage{who, cmd::UiAction{id, request, name, {number("unit", 12)}}});
        sim.tick();
    };
    ask(one, 5, "send");
    CHECK(runs == 1);
    CHECK(sim.world().script_ui().action() == nullptr);
    const auto& notes = sim.world().script_ui().view(one)->notes;
    REQUIRE(notes.size() == 1);
    CHECK(notes[0].request == 5);
    CHECK_FALSE(notes[0].ok);
    CHECK(notes[0].text == "Taken");

    ask(two, 6, "send"); // not this player's page
    CHECK(runs == 1);
    ask(one, 7, "steal"); // not offered: refused, not run
    CHECK(runs == 1);
    CHECK(sim.world().script_ui().view(one)->notes.back().text == "unknown action");

    // A silent callback has accepted; notes go after a while.
    sim.set_ui_handler([](const WidgetInput&) {});
    ask(one, 8, "send");
    CHECK(sim.world().script_ui().view(one)->notes.back().ok);
    for (int i = 0; i < 200; ++i) {
        sim.tick();
    }
    CHECK(sim.world().script_ui().view(one)->notes.empty());
}

TEST_CASE("sim documents: a player cannot flood actions or write the page's data") {
    Simulation sim(SimSetup{});
    const PlayerId one{1};
    const std::uint32_t id = document(sim, one);
    sim.execute(cmd::SetUiAction{id, "send", "OnSend"});
    int runs = 0;
    sim.set_ui_handler([&](const WidgetInput&) { ++runs; });
    for (std::uint32_t i = 1; i <= 200; ++i) {
        sim.submit(CommandMessage{one, cmd::UiAction{id, i, "send", {}}});
    }
    sim.submit(CommandMessage{one, cmd::SetUiField{id, "", 0, number("money", 1000000)}});
    sim.submit(CommandMessage{one, cmd::SetUiAction{id, "cheat", "OnSend"}});
    sim.tick();
    CHECK(runs == static_cast<int>(kUiActionsPerWindow));
    CHECK(sim.world().script_ui().find_row(id, "", 0) == nullptr);
}
