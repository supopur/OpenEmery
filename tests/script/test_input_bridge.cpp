// OpenEmery's OEInput and the text fields, colours and map markers of OEUI, from a script
// against a bound oe::sim::Simulation.
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <variant>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

const char* kScript = R"(
int g_field; int g_marker; int g_label;
int g_calls = 0; int g_player = 0; int g_events = 0; int g_typed = 0;

void OnRadio(GameObject* o, int element, int player) { g_calls++; g_player = player * 100 + OEUI::GetPlayer(); }
void OnName(GameObject* o, int element, int user) { g_typed++; }
void OnEvent(GameObject* o, int sub, int user)
{
    if (OEEvent::GetInt() == 2) g_events++;
}

int Setup()
{
    int panel = OEUI::Panel(OEUI::CENTER);
    g_field = OEUI::TextInput(panel, "Name", "OnName", 8);
    g_label = OEUI::Label(panel, "Red");
    g_marker = OEUI::MapMarker(Vector(10.0f, 20.0f, 0.0f), "", "Base", 0);
    OEEvent::Subscribe("KeyAction", "OnEvent");
    if (!OEInput::Bind("radio", "f9", "Radio", "OnRadio")) return 1;
    if (!OEInput::IsBound("radio")) return 2;
    return 0;
}

int Checks()
{
    if (OEInput::Bind("x", "W") || OEInput::Bind("x", "F9") || OEInput::Bind("", "M")) return 1;
    if (OEInput::Bind("x", "M", "", "Missing") || OEInput::IsBound("x") || OEInput::Unbind("x")) return 2;
    if (OEInput::IsBound(NULL) || OEInput::Bind(NULL, NULL)) return 3;
    if (OEUI::TextInput(0, "x") != 0 || OEUI::TextInput(OEUI::Panel(0), "too long", "", 3) != 0) return 4;
    if (OEUI::MapMarkerOn(NULL) != 0) return 5;
    if (!OEUI::SetColor(g_marker, 1.0f, 0.0f, 0.0f) || !OEUI::SetColor(g_label, 0.0f, 1.0f, 0.0f)) return 6;
    if (OEUI::SetColor(g_field, 1.0f, 0.0f, 0.0f) || OEUI::SetColor(12345, 1.0f, 0.0f, 0.0f)) return 7;
    if (OEUI::GetColor(g_marker).x < 0.9f || OEUI::GetColor(12345).x != 0.0f) return 8;
    if (!OEUI::SetPosition(g_marker, Vector(30.0f, 40.0f, 0.0f)) || OEUI::GetPosition(g_marker).x != 30.0f) return 9;
    if (OEUI::SetPosition(g_label, Vector(1.0f, 1.0f, 1.0f))) return 10;
    return 0;
}

int Field() { return g_field; }
int Calls() { return g_calls; }
int Player() { return g_player; }
int Events() { return g_events; }
int Typed() { return g_typed; }
int Drop() { return OEInput::Unbind("radio") && !OEInput::IsBound("radio") ? 1 : 0; }
)";

int call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn, {});
    REQUIRE_MESSAGE(r, r.error().message);
    return static_cast<int>(std::get<std::int64_t>(*r));
}

} // namespace

TEST_CASE("script: OEInput bindings, OEUI text fields, colours and map markers") {
    Simulation sim(SimSetup{});
    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("input_test.script", kScript);
    REQUIRE_MESSAGE(sid, sid.error().message);

    REQUIRE(call_int(host, *sid, "Setup") == 0);
    CHECK(call_int(host, *sid, "Checks") == 0);
    REQUIRE(sim.world().script_ui().find_key("radio"));
    CHECK(sim.world().script_ui().find_key("radio")->shown.key == "F9");

    sim.submit(CommandMessage{PlayerId{2}, cmd::KeyPress{"radio"}});
    sim.tick();
    sim.tick(); // events of the tick
    CHECK(call_int(host, *sid, "Calls") == 1);
    CHECK(call_int(host, *sid, "Player") == 202);
    CHECK(call_int(host, *sid, "Events") == 1);

    const auto field = static_cast<std::uint32_t>(call_int(host, *sid, "Field"));
    sim.submit(CommandMessage{kHostPlayer, cmd::UiInput{field, model::UiInputKind::Text, 0, "Alpha"}});
    sim.tick();
    CHECK(call_int(host, *sid, "Typed") == 1);
    CHECK(sim.world().script_ui().find(field)->widget.text == "Alpha");

    CHECK(call_int(host, *sid, "Drop") == 1);
    host.set_simulation(nullptr);
}
