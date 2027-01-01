// Installed scripts run in the legacy host. Needs OE_GAME_DIR and, for mod checks,
// OE_AUBMP_DIR or OE_FUBMP_DIR.

#include "oe/codec/legacy/units.hpp"
#include "oe/script/legacy_api_table.hpp"
#include "oe/script/legacy_command_dispatch.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <algorithm>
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

void check_light_mast(const char* directory, const char* vehicle) {
    using namespace oe;
    auto base = vfs::DirectoryMount::open(game_data());
    auto mod = vfs::DirectoryMount::open(directory);
    REQUIRE(base);
    REQUIRE(mod);
    vfs::Vfs fs;
    fs.add_mount("base", std::move(*base));
    fs.add_mount("mod", std::move(*mod));
    sim::SimSetup setup;
    setup.load_prototype = [&](const std::string& path) {
        return codec::legacy::prototype_data([&](const std::string& name) -> std::optional<Bytes> {
            auto bytes = fs.read(name);
            if (!bytes) return std::nullopt;
            return std::move(*bytes);
        }, path);
    };
    sim::Simulation sim(setup);
    const auto& world = sim.world();
    const auto truck = world.next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Vehicle, vehicle, "01_46_01", {1400, 800, 0}, 0, sim::PlayerId{1}});
    for (const char* command : {"VCmdLiMa", "ALARM_DUMMY", "GENERATOR_ON", "MoveTo"})
        sim.execute(sim::cmd::AssignCommand{truck, command});
    LegacyScriptHost::Options options;
    options.engine = true;
    auto created = LegacyScriptHost::create(fs, options);
    REQUIRE(created);
    auto& host = **created;
    host.set_simulation(&sim);
    REQUIRE(host.load("mod:Scripts/Game/Command/VCmdLichtmast.script"));
    sim.set_script_player(sim::PlayerId{1});
    sim.execute(sim::cmd::SetSelected{truck, true});
    REQUIRE(sim.is_selected(truck, sim::PlayerId{1}));
    const auto mast = world.next_id();
    REQUIRE(press_command(host, sim, "VCmdLiMa", truck).ran);
    REQUIRE(world.exists(mast));
    INFO(world.prototype(world.slot(mast)));
    REQUIRE(world.find_command(world.slot(mast), "LM"));
    REQUIRE(world.find_command(world.slot(truck), "TurnLM"));
    REQUIRE(world.find_command(world.slot(truck), "MoveTo"));
    CHECK_FALSE(world.find_command(world.slot(truck), "MoveTo")->enabled);
    for (int i = 0; i < 100; ++i) sim.tick();
    const Vec3 point{1900, 1700, 0};
    const auto choice = choose_command(host, sim, {&truck, 1}, sim::kNoObject, point);
    REQUIRE(choice.command == "TurnLM");
    CHECK(choice.check.cursor == "aim");
    const auto aim = run_command(host, sim, choice.command, truck, choice.target, point);
    REQUIRE(aim.ran);
    CHECK_FALSE(aim.deselect);
    CHECK(world.lights(mast).special);
    for (int i = 0; i < 100; ++i) sim.tick();
    REQUIRE(world.mover(mast));
    CHECK(world.mover(mast)->heading == doctest::Approx(sim::heading_to(world.position(world.slot(mast)), point)));
    sim::Snapshot snapshot;
    sim.write_snapshot(snapshot);
    CHECK(std::ranges::any_of(snapshot.lights, [&](const auto& light) {
        return light.id == mast && (light.groups & sim::light_bit(model::LightGroup::Special));
    }));
    REQUIRE(press_command(host, sim, "TurnLM", truck).ran);
    CHECK_FALSE(world.lights(mast).special);
    for (int i = 0; i < 240; ++i) sim.tick();
    CHECK_FALSE(world.exists(mast));
    REQUIRE(world.find_command(world.slot(truck), "MoveTo"));
    CHECK(world.find_command(world.slot(truck), "MoveTo")->enabled);
}

} // namespace

TEST_CASE("AUBMP: deployed light mast aims at the ground and folds on a button press" *
          doctest::skip(!std::getenv("OE_GAME_DIR") || !std::getenv("OE_AUBMP_DIR"))) {
    check_light_mast(std::getenv("OE_AUBMP_DIR"), "mod:Prototypes/Vehicles/01 Feuerwehr Auenburg/1_HLF_1.e4p");
}

TEST_CASE("FUBMP: deployed light mast aims at the ground and folds on a button press" *
          doctest::skip(!std::getenv("OE_GAME_DIR") || !std::getenv("OE_FUBMP_DIR"))) {
    check_light_mast(std::getenv("OE_FUBMP_DIR"), "mod:Prototypes/Vehicles/__ Flughafen Feuerwehr/ROT_HTLF_1.e4p");
}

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
