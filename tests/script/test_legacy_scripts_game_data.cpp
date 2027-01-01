// The scripts of the base game load into the legacy host and their entry points run
// against the stub API. Needs OE_GAME_DIR (the game folder).

#include "oe/script/legacy_api_table.hpp"
#include "oe/script/legacy_command_dispatch.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdlib>
#include <filesystem>
#include <string>

using namespace oe::script;

namespace {

std::filesystem::path game_data()
{
    std::filesystem::path p = std::getenv("OE_GAME_DIR");
    return std::filesystem::is_directory(p / "Data") ? p / "Data" : p;
}

Value neutral(std::string_view type) { return ObjectRef{std::string(type), oe::legacy_api::neutral_object(type)}; }

} // namespace

TEST_CASE("base game: startup.script and every command script load and run" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr))
{
    auto mount = oe::vfs::DirectoryMount::open(game_data());
    REQUIRE(mount);
    oe::vfs::Vfs vfs;
    vfs.add_mount("base", std::move(*mount));
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    LegacyScriptHost& host = **created;

    auto startup = host.load("Scripts/startup.script");
    REQUIRE(startup);
    auto on_load = host.call_function(*startup, "OnLoad");
    REQUIRE(on_load);
    CHECK(std::holds_alternative<bool>(*on_load));

    std::size_t commands = 0;
    for (const std::string& path : vfs.list()) {
        const std::string folded = oe::vfs::fold_case(path);
        if (folded.rfind("scripts/game/command/", 0) != 0 || !folded.ends_with(".script")) continue;
        CAPTURE(path);
        auto id = host.load(path);
        REQUIRE(id);
        for (const auto& obj : host.objects(*id)) {
            if (obj.base != "CommandScript") continue;
            ++commands;
            const Value caller[] = {neutral("GameObject")};
            const Value target[] = {neutral("GameObject"), neutral("Actor"), std::int64_t{0}};
            if (host.has_method(*id, obj.name, "CheckPossible")) CHECK(host.call_method(*id, obj.name, "CheckPossible", caller));
            if (host.has_method(*id, obj.name, "CheckTarget")) CHECK(host.call_method(*id, obj.name, "CheckTarget", target));
            if (host.has_method(*id, obj.name, "PushActions")) CHECK(host.call_method(*id, obj.name, "PushActions", target));
            if (host.has_method(*id, obj.name, "CheckGroupVisibility")) {
                CHECK(host.call_method(*id, obj.name, "CheckGroupVisibility", caller));
            }
        }
    }
    CHECK(commands >= 90);
}

TEST_CASE("FUBMP: emergency case pickup uses the ambulance locker" *
          doctest::skip(!std::getenv("OE_GAME_DIR") || !std::getenv("OE_FUBMP_DIR"))) {
    using namespace oe;
    auto base = vfs::DirectoryMount::open(game_data());
    auto mod = vfs::DirectoryMount::open(std::getenv("OE_FUBMP_DIR"));
    REQUIRE(base);
    REQUIRE(mod);
    vfs::Vfs fs;
    fs.add_mount("base", std::move(*base));
    fs.add_mount("mod", std::move(*mod));
    sim::SimSetup setup;
    setup.units["ambulance"].children.push_back({"POS_G1", 1, {0, 130, 0}});
    setup.units["medic"].commands = {"GetEmcase"};
    sim::Simulation sim(setup);
    const auto temporary = sim.world().next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Object, "", "temporary", {}, 0, sim::kNoPlayer});
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Vehicle, "ambulance", "11_83_01", {1400, 800, 0}, 0, sim::PlayerId{1}});
    const auto doc = sim.world().next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Person, "medic", "11_83_01", {1400, 1100, 0}, 0, sim::PlayerId{1}});
    sim.execute(sim::cmd::Remove{temporary});
    auto created = LegacyScriptHost::create(fs);
    REQUIRE(created);
    auto& host = **created;
    host.set_simulation(&sim);
    REQUIRE(host.load("mod:Scripts/Game/Command/FOXEquip.script"));

    SUBCASE("manual pickup") {
        const auto result = press_command(host, sim, "GetEmcase", doc);
        INFO(result.refused);
        REQUIRE(result.ran);
    }
    SUBCASE("queued pickup on disembarking") {
        sim::cmd::ExecuteCommand command;
        command.object = command.target = doc;
        command.command = "GetEmcase";
        sim.execute(command);
        sim.tick();
    }
    const auto& actions = sim.world().mover(doc)->actions;
    REQUIRE_FALSE(actions.empty());
    CHECK(actions.front().target.x == 1400);
    CHECK(actions.front().target.y == 930);
    for (int i = 0; i < 120; ++i) sim.tick();
    CHECK(sim.world().mover(doc)->equipment == model::kEquipEmergencyCase);
    CHECK(sim.world().find_command(sim.world().slot(doc), "Heal"));
}
