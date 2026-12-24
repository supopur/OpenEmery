// The siren commands of BFERF and KH (Scripts/Game/Command/Sirens.script), run unchanged on
// one of each mod's police vans. Needs OE_GAME_DIR and the mods next to it; skipped otherwise.

#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/legacy/fire.hpp"
#include "oe/codec/legacy/ui.hpp"
#include "oe/codec/legacy/units.hpp"
#include "oe/script/legacy_command_dispatch.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <string>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

std::string folded(std::string s) {
    for (char& c : s) c = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    return s;
}

void run_siren(const char* mod_folder, const char* vehicle, const char* expected_sound) {
    std::filesystem::path game = std::getenv("OE_GAME_DIR");
    if (std::filesystem::is_directory(game / "Data")) game /= "Data";
    const std::filesystem::path mod = std::filesystem::path(std::getenv("OE_GAME_DIR")).parent_path().parent_path() /
                                      "mods" / mod_folder;
    if (!std::filesystem::exists(mod)) {
        MESSAGE("skipped, mod not found: ", mod_folder);
        return;
    }
    auto base = vfs::DirectoryMount::open(game);
    auto m = vfs::DirectoryMount::open(mod);
    REQUIRE(base);
    REQUIRE(m);
    vfs::Vfs v;
    v.add_mount("base", std::move(*base));
    v.add_mount("mod1", std::move(*m));
    const codec::legacy::FileReader read = [&](const std::string& p) -> std::optional<Bytes> {
        auto r = v.read(p);
        return r ? std::optional<Bytes>(std::move(*r)) : std::nullopt;
    };
    auto seats_xml = v.read("Specs/vehicles.xml");
    REQUIRE(seats_xml);
    auto seats = codec::legacy::read_vehicle_seats(*seats_xml);
    REQUIRE(seats);
    SimSetup setup;
    setup.units = codec::legacy::unit_prototypes(read, model::Map{}, *seats, {vehicle});
    auto materials_xml = v.read("Specs/materials.xml");
    REQUIRE(materials_xml);
    auto materials = codec::legacy::read_fire_materials(*materials_xml);
    REQUIRE(materials);
    setup.fire.materials = &materials->materials;
    const auto proto_bytes = read(vehicle);
    REQUIRE(proto_bytes);
    auto doc = codec::legacy::read_e4p(*proto_bytes);
    REQUIRE(doc);
    setup.fire.prototypes.emplace(folded(vehicle), codec::legacy::fire_prototype(*doc));

    Simulation sim(setup);
    const ObjectId car = sim.world().next_id();
    // The BFERF script picks the file by the first letter of the object's name.
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, vehicle, "P_1", {0, 0, 0}, 0, PlayerId{1}});
    for (const char* command : {"MoveTo", "VCmdSiren"}) {
        sim.execute(cmd::AssignCommand{car, command});
    }

    auto host_res = LegacyScriptHost::create(v);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    const model::StringTable strings = codec::legacy::load_string_tables(read, "us", nullptr);
    host.set_game_string([&strings](std::string_view key) -> std::optional<std::string> {
        const std::string* s = strings.find(key);
        return s ? std::optional<std::string>(*s) : std::nullopt;
    });
    for (const auto& path : v.list()) {
        const std::string f = folded(path);
        if (f.starts_with("scripts/game/command/") && f.ends_with(".script")) {
            (void)host.load(path);
        }
    }

    const auto at = [&](ObjectId id) { return sim.world().position(sim.world().slot(id)); };
    const auto has = [&](const char* command) {
        for (const ObjectCommand& c : sim.world().commands(sim.world().slot(car))) {
            if (folded(c.name) == folded(command)) return true;
        }
        return false;
    };
    const auto ticks = [&](float seconds) {
        for (int i = 0; i < static_cast<int>(seconds / sim.dt()); ++i) sim.tick();
    };
    const auto siren = [&] {
        const CommandRun r = run_command(host, sim, "VCmdSiren", car, car, at(car));
        CAPTURE(std::string(r.refused));
        REQUIRE(r.ran);
    };
    const auto drive = [&](Vec3 to) {
        const CommandRun r = run_command(host, sim, "MoveTo", car, kNoObject, to);
        CAPTURE(std::string(r.refused));
        REQUIRE(r.ran);
    };

    // The move command requires a driver. This isolated spawn skips station setup,
    // and BFERF's van has no seats from the prototype or catalogue.
    if (sim.world().mover(car)->max_passengers == 0) {
        sim.execute(cmd::SetMaxPassengers{car, 1});
    }
    const ObjectId officer = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "officer", {0, -200, 0}, 0, PlayerId{1}});
    sim.execute(cmd::EnterVehicle{officer, car});
    ticks(10);
    REQUIRE((sim.world().flags(sim.world().slot(officer)) & kInVehicle) != 0);

    // The siren is the one looping sound (the commands also play radio status samples).
    const auto looping = [&] {
        std::vector<ScriptSound> out;
        for (const ScriptSound& snd : sim.sounds()) {
            if (snd.loop) out.push_back(snd);
        }
        return out;
    };
    const auto check_siren = [&](const char* step) {
        CAPTURE(std::string(step));
        const auto list = looping();
        REQUIRE(list.size() == 1);
        CHECK(folded(list[0].path) == folded(expected_sound));
        CHECK(list[0].object == car);
        CHECK(sim.sound_playing(list[0].id));
        CHECK(distance_xy(list[0].position, at(car)) < 1.0f);
        CHECK(sim.world().lights(car).blue);
        CHECK(has("DummyHasSiren"));
    };
    const auto check_arrived = [&] {
        CHECK(sim.world().mover(car)->speed == 0.0f);
        CHECK(looping().empty());
        CHECK(sim.world().lights(car).blue); // the lights stay
        CHECK_FALSE(has("DummyHasSiren"));
    };

    siren();
    check_siren("standing");
    // Both mods' move command stops the siren's sample itself, and starts it again only
    // with their auto siren on.
    drive({12000, 0, 0});
    CHECK(looping().empty());
    ticks(3);
    CHECK_FALSE(has("DummyHasSiren"));

    // Switched on while driving: it follows the vehicle until it arrives.
    siren();
    ticks(3);
    check_siren("switched on while driving");
    CHECK(at(car).x > 2000);
    // The mod's own speed, in metres per second: faster than its 6.x without lights.
    CHECK(sim.world().mover(car)->params.max_speed > 6.5f * 50.0f);
    ticks(60);
    check_arrived();

    // The van has the mods' auto siren (from its prototype): the next drive starts it.
    CHECK(has("VCmdAutoSirenOff"));
    drive({0, 0, 0});
    ticks(3);
    check_siren("auto siren");

    // Off by the command while driving.
    siren();
    CHECK(looping().empty());
    ticks(4);
    CHECK(looping().empty());
    CHECK_FALSE(has("DummyHasSiren"));

    host.set_simulation(nullptr);
}

} // namespace

TEST_CASE("BFERF: the siren command of the mod's scripts" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    run_siren("BFERF v1.0.2", "mod:Prototypes/Vehicles/__ Polizei/MTW_01_1.e4p",
              "mod:Audio/FX/Sirens/PP_10_71_1.wav");
}

TEST_CASE("KH: the siren command of the mod's scripts" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    run_siren("Kralovske Hradiste mod", "mod:Prototypes/Vehicles/__ Polizei/DP_50_01.e4p",
              "mod:Audio/FX/Sirens/PP_50_01.wav");
}
