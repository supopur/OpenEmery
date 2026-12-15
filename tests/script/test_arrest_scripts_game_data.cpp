// The base game's Arrest, ReleaseArrested and PutInCar command scripts run unchanged: a
// policeman walks up to a civilian, holds it, leads it, lets it go, or puts it into the
// patrol van (docs/legacy/behaviour.md, "Arrest"). Needs OE_GAME_DIR; skipped otherwise.
#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/legacy/units.hpp"
#include "oe/script/legacy_dispatch.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

std::filesystem::path game_data() {
    std::filesystem::path p = std::getenv("OE_GAME_DIR");
    return std::filesystem::is_directory(p / "Data") ? p / "Data" : p;
}

bool run_until_idle(Simulation& sim, ObjectId id, float seconds) {
    const auto ticks = static_cast<int>(seconds / sim.dt());
    for (int i = 0; i < ticks; ++i) {
        sim.tick();
        const Mover* m = sim.world().mover(id);
        if (!m || m->actions.empty()) {
            return true;
        }
    }
    return false;
}

Vec3 pos(const Simulation& sim, ObjectId id) {
    return sim.world().position(sim.world().slot(id));
}

} // namespace

TEST_CASE("base game: Arrest, ReleaseArrested and PutInCar lead a civilian away" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto m = vfs::DirectoryMount::open(game_data());
    REQUIRE(m);
    vfs::Vfs v;
    v.add_mount("base", std::move(*m));
    const codec::legacy::FileReader read = [&](const std::string& p) -> std::optional<Bytes> {
        auto r = v.read(p);
        return r ? std::optional<Bytes>(std::move(*r)) : std::nullopt;
    };
    auto xml = v.read("Specs/vehicles.xml");
    REQUIRE(xml);
    auto seats = codec::legacy::read_vehicle_seats(*xml);
    REQUIRE(seats);
    constexpr const char* kCop = "mod:Prototypes/Persons/Police/policeman_m.e4p";
    constexpr const char* kCivil = "mod:Prototypes/Persons/Civil/civilman01.e4p";
    constexpr const char* kStw = "mod:Prototypes/Vehicles/Police/stw.e4p";
    SimSetup setup;
    setup.units = codec::legacy::unit_prototypes(read, model::Map{}, *seats, {kCop, kCivil});
    Simulation sim(setup);
    const ObjectId cop = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, kCop, "cop", {0, 0, 0}, 0, PlayerId{1}});
    const ObjectId civil = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, kCivil, "civil", {600, 0, 0}, 0, kNoPlayer});
    const ObjectId stw = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, kStw, "stw", {0, 2500, 0}, 0, PlayerId{1}});

    auto host_res = LegacyScriptHost::create(v);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto load = [&](const char* path) {
        auto id = host.load(path);
        REQUIRE_MESSAGE(id, path);
        return *id;
    };
    const ScriptId arrest = load("Scripts/Game/Command/arrest.script");
    const ScriptId release = load("Scripts/Game/Command/ReleaseArrested.script");
    const ScriptId put = load("Scripts/Game/Command/putincar.script");
    auto args = [](ObjectId caller, ObjectId target) {
        return std::vector<Value>{game_object_ref(caller), game_object_ref(target), std::int64_t{0}};
    };
    auto check = [&](ScriptId sid, const char* object, const char* fn, ObjectId caller, ObjectId target) {
        auto ok = host.call_method(sid, object, fn, args(caller, target));
        REQUIRE(ok);
        return std::get<bool>(*ok);
    };

    auto possible = [&](ObjectId caller) {
        auto ok = host.call_method(put, "PutInCar", "CheckPossible", std::vector<Value>{game_object_ref(caller)});
        REQUIRE(ok);
        return std::get<bool>(*ok);
    };

    // Nobody is arrested yet: nothing to release, nobody to put in the car.
    CHECK(check(arrest, "Arrest", "CheckTarget", cop, civil));
    CHECK_FALSE(check(arrest, "Arrest", "CheckTarget", cop, cop));
    CHECK_FALSE(check(release, "ReleaseArrested", "CheckTarget", cop, civil));
    CHECK_FALSE(possible(cop));

    // Arrest: walk up, hold.
    REQUIRE(host.call_method(arrest, "Arrest", "PushActions", args(cop, civil)));
    REQUIRE(run_until_idle(sim, cop, 40));
    CHECK(sim.persons().find(cop)->leading == civil);
    CHECK(sim.persons().find(civil)->arrested);
    CHECK_FALSE(check(arrest, "Arrest", "CheckTarget", cop, civil)); // the cop is linked now
    CHECK(check(release, "ReleaseArrested", "CheckTarget", cop, civil));
    CHECK(check(release, "ReleaseArrested", "CheckTarget", cop, cop));

    // Led away: the civilian goes where the cop goes.
    sim.execute(cmd::MoveTo{cop, {-800, -800, 0}});
    for (int i = 0; i < 20 * 40 && !sim.world().mover(cop)->actions.empty(); ++i) {
        sim.tick();
    }
    CHECK(distance_xy(pos(sim, civil), pos(sim, cop)) < 100);
    CHECK(distance_xy(pos(sim, cop), {-800, -800, 0}) < 60);

    // ReleaseArrested.
    REQUIRE(host.call_method(release, "ReleaseArrested", "PushActions", args(cop, civil)));
    sim.tick();
    CHECK_FALSE(sim.persons().find(cop)->leading);
    CHECK_FALSE(sim.persons().find(civil)->arrested);
    CHECK_FALSE(sim.persons().find(civil)->led_by);

    // Arrest again and PutInCar: the civilian rides in the van.
    REQUIRE(host.call_method(arrest, "Arrest", "PushActions", args(cop, civil)));
    REQUIRE(run_until_idle(sim, cop, 40));
    REQUIRE(sim.persons().find(cop)->leading == civil);
    CHECK(possible(cop));
    REQUIRE(host.call_method(put, "PutInCar", "PushActions", args(cop, stw)));
    REQUIRE(run_until_idle(sim, cop, 60));
    const Mover* van = sim.world().mover(stw);
    REQUIRE(van);
    CHECK(std::find(van->transports.begin(), van->transports.end(), civil) != van->transports.end());
    CHECK_FALSE(sim.persons().find(cop)->leading);
    CHECK(sim.persons().find(civil)->arrested);
}
