// Legacy script freeplay API: Game::IsFreeplay, Get/SetGlobalEventFrequencyFactor,
// ShowEvent, and SetEventFinished against oe::sim::Simulation.
#include "oe/codec/legacy/e4m.hpp"
#include "oe/codec/legacy/units.hpp"
#include "oe/script/legacy_command_dispatch.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <variant>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

int call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn, {});
    REQUIRE_MESSAGE(r, r.error().message);
    return static_cast<int>(std::get<std::int64_t>(*r));
}

} // namespace

TEST_CASE("script: Game::ShowEvent, SetEventFinished, and GlobalEventFrequencyFactor") {
    model::FreeplayParams fp;
    fp.global_event_frequency_factor = 2.0f;

    SimSetup setup;
    setup.freeplay = true;
    setup.freeplay_params = fp;

    Simulation sim(setup);
    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);

    const char* source = R"(
int g_id = 0;

int CheckInit()
{
    if (!Game::IsFreeplay()) return 0;
    if (Game::GetGlobalEventFrequencyFactor() < 1.9f) return 0;
    Game::SetGlobalEventFrequencyFactor(0.0f);
    if (Game::GetGlobalEventFrequencyFactor() > 0.1f) return 0;
    g_id = Game::ShowEvent("ID_FREEPLAY_EVENT_START", Vector(10.0f, 20.0f, 0.0f));
    return g_id;
}

int FinishBad()
{
    return Game::SetEventFinished(99999, true, 10) ? 1 : 0;
}

int FinishGood()
{
    return Game::SetEventFinished(g_id, true, 250) ? 1 : 0;
}
)";

    auto sid = host.load_source("freeplay_bridge.script", source);
    REQUIRE_MESSAGE(sid, sid.error().message);

    const int ev_id = call_int(host, *sid, "CheckInit");
    CHECK(ev_id > 0);
    CHECK(sim.event_frequency_factor() == doctest::Approx(0.0f));
    REQUIRE(sim.freeplay_events().size() == 1);
    CHECK(sim.freeplay_events()[0].id == ev_id);

    CHECK(call_int(host, *sid, "FinishBad") == 0);
    CHECK(call_int(host, *sid, "FinishGood") == 1);
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.freeplay_score() == 250);

    host.set_simulation(nullptr);
}

TEST_CASE("script: multiplayer desk shortcuts preserve other players' groups and skip unrelated units") {
    SimSetup setup;
    setup.multiplayer = true;
    setup.policy = ControlPolicy::Owner;
    Simulation sim(setup);
    vfs::Vfs vfs;
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    const auto panel = [&](PlayerId player, bool hidden, const char* command) {
        const auto id = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Vehicle, "desk", "radio", {}, 0, player});
        sim.execute(cmd::SetHidden{id, hidden});
        sim.execute(cmd::SetCommandable{id, true});
        sim.execute(cmd::AssignCommand{id, command});
        return id;
    };
    const auto first = panel({1}, true, "Dispatch");
    const auto second = panel({2}, true, "Dispatch");
    panel({3}, false, "Dispatch");
    panel({4}, true, "Other");
    panel({5}, true, "Dispatch");
    const auto existing = panel({5}, false, "Other");
    sim.set_script_player({5});
    sim.execute(cmd::SetGroup{6, {existing}});
    sim.set_script_player({1});
    auto sid = (*host)->load_source("panels.script", R"(
int Assign()
{
    VehicleList desks("radio");
    Game::AddToGroup(desks.GetVehicle(0), 5);
    return 1;
}
)");
    REQUIRE(sid);
    REQUIRE(call_int(**host, *sid, "Assign") == 1);
    CHECK(sim.script_player() == PlayerId{1});
    CHECK(sim.group(6) == std::vector<ObjectId>{first});
    sim.set_script_player({2});
    CHECK(sim.group(6) == std::vector<ObjectId>{second});
    sim.set_script_player({3});
    CHECK(sim.group(6).empty());
    sim.set_script_player({4});
    CHECK(sim.group(6).empty());
    sim.set_script_player({5});
    CHECK(sim.group(6) == std::vector<ObjectId>{existing});
    (*host)->set_simulation(nullptr);
}

TEST_CASE("base game: the engineer uses a failed traffic light and can resume after interruption" *
          doctest::skip(!std::getenv("OE_GAME_DIR"))) {
    std::filesystem::path game = std::getenv("OE_GAME_DIR");
    if (std::filesystem::is_directory(game / "Data")) game /= "Data";
    auto base = vfs::DirectoryMount::open(game);
    REQUIRE(base);
    vfs::Vfs files;
    files.add_mount("base", std::move(*base));
    auto bytes = files.read("Maps/freeplay.e4m");
    REQUIRE(bytes);
    auto map = codec::legacy::read_e4m(*bytes);
    REQUIRE(map);
    auto xml = files.read("Specs/vehicles.xml");
    REQUIRE(xml);
    auto seats = codec::legacy::read_vehicle_seats(*xml);
    REQUIRE(seats);
    SimSetup setup;
    setup.units = codec::legacy::unit_prototypes([&](const std::string& path) -> std::optional<Bytes> {
        auto data = files.read(path);
        if (!data) return {};
        return std::move(*data);
    }, *map, *seats, {"mod:Prototypes/Persons/TEC/engineer.e4p"});
    setup.freeplay = true;
    auto& params = setup.freeplay_params.emplace();
    params.seed = 11;
    params.max_idle_duration = 0.5f;
    params.initial_event_wait_duration = 0;
    params.min_duration_between_events = 0;
    params.global_event_frequency_factor = 1;
    auto& def = params.events.emplace_back();
    def.name = "EFPEventTrafficLightFailure";
    def.enabled = true;
    def.average_frequency = 2;
    def.worth = 5;
    Simulation sim(*map, setup);
    auto host = LegacyScriptHost::create(files);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    REQUIRE((*host)->load("Scripts/Game/Command/Use.script"));
    REQUIRE((*host)->load("Scripts/Game/Command/repair.script"));
    for (int i = 0; i < 80 && sim.freeplay_events().empty(); ++i) sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    sim.execute(cmd::SetEventFrequency{0});
    const auto lamp = sim.freeplay_events().front().target;
    const auto& world = sim.world();
    const auto at = world.position(world.slot(lamp));
    const auto engineer = world.next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "mod:Prototypes/Persons/TEC/engineer.e4p", "engineer",
                           at, 0, kHostPlayer});
    sim.execute(cmd::SetEquipment{engineer, model::kEquipThwCase});
    sim.tick();
    const auto use = [&] {
        CAPTURE(sim.object_flags(lamp));
        CAPTURE(sim.mission_counter("usable objects"));
        REQUIRE(world.find_command(world.slot(engineer), "Use"));
        const auto choice = default_command(**host, sim, engineer, lamp, at);
        REQUIRE(choice == "Use");
        REQUIRE(run_command(**host, sim, choice, engineer, lamp, at).ran);
    };
    use();
    for (int i = 0; i < 60; ++i) sim.tick();
    sim.execute(cmd::ClearActions{engineer});
    CHECK(world.lights(lamp).traffic == 0);
    CHECK(sim.freeplay_events().size() == 1);
    use();
    for (int i = 0; i < 400 && !sim.freeplay_events().empty(); ++i) sim.tick();
    CHECK(sim.freeplay_events().empty());
    CHECK(world.lights(lamp).traffic != 0);
    CHECK(sim.freeplay_score() == 5);
    CHECK_FALSE(check_target(**host, sim, "Use", engineer, lamp, at).valid);
    (*host)->set_simulation(nullptr);
}
