// The police flow of KH and BFERF with the mods' own command scripts: question, arrest,
// release, into the car, halt, stop, send people away, and back to the station. Needs OE_GAME_DIR and the mods.

#include "freeplay_harness.hpp"

using namespace freeplay_test;

namespace {

constexpr const char* kCivilian = "mod:Prototypes/Persons/Civil/arabman01.e4p";

const PersonState& person(const Simulation& sim, ObjectId id) {
    const PersonState* state = sim.persons().find(id);
    REQUIRE(state);
    return *state;
}

const Mover& mover(const Simulation& sim, ObjectId id) {
    const Mover* m = sim.world().mover(id);
    REQUIRE(m);
    return *m;
}

// A spawned patrol car that can take a prisoner: a police vehicle type with a transport place.
ObjectId police_car(FreePlay& game) {
    Snapshot snap;
    game.sim->write_snapshot(snap);
    for (const auto& s : snap.spawned) {
        const int type = static_cast<int>(game.sim->vehicle_type(s.id));
        const bool police = (type >= 14 && type <= 19) || type == 300; // VT_POLICE_*
        if (s.vehicle && police) MESSAGE("V ", s.name, " type ", type, " transports ", mover(*game.sim, s.id).max_transports);
        if (s.vehicle && police && mover(*game.sim, s.id).max_transports > 0) {
            MESSAGE("police car: ", s.name, " type ", type);
            return s.id;
        }
    }
    return kNoObject;
}

void police_flow(const char* mod, const char* officer_prototype, const char* arrest) {
    FreePlay game;
    if (!game.start(mod)) return;
    Simulation& sim = *game.sim;
    if (std::string(mod).starts_with("BFERF")) { // its dispatch desk spawns the vehicles
        const ObjectId desk = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Vehicle, "mod:Prototypes/Vehicles/__Leitstand/BFE_ALL.e4p", "BFE_ALL",
                               {0, 0, 0}, 0, PlayerId{1}});
        game.run(1);
        CHECK(run_command(*game.host, sim, "VCmdStartInit", desk, desk, game.position(desk)).ran);
    }
    game.run(90);
    const ObjectId car = police_car(game);
    REQUIRE(car != kNoObject);
    // As in play: the car is alarmed first; only an alarmed car can be sent back.
    CHECK(run_command(*game.host, sim, "VCmdAlarm", car, car, game.position(car)).ran);
    game.run(30);
    const ObjectId officer = game.spawn(ObjectKind::Person, officer_prototype, "officer", car, 300, 300);
    const ObjectId colleague = game.spawn(ObjectKind::Person, officer_prototype, "colleague", car, -300, 300);
    const ObjectId suspect = game.spawn(ObjectKind::Person, kCivilian, "suspect", car, 700, 500);
    const ObjectId witness = game.spawn(ObjectKind::Person, kCivilian, "witness", car, -700, 500);

    CHECK(game.order("AskPerson", officer, witness, {witness}));
    CHECK(game.order(arrest, officer, suspect));
    CHECK(person(sim, suspect).arrested);
    CHECK(person(sim, suspect).led_by == officer);
    CHECK(game.order("ReleaseArrested", officer, officer));
    CHECK_FALSE(person(sim, suspect).arrested);
    CHECK(game.order(arrest, officer, suspect));
    CHECK(game.order("PutInCar", officer, car));
    CHECK(person(sim, suspect).arrested);
    CHECK(mover(sim, suspect).vehicle == car);
    CHECK(mover(sim, officer).linked == kNoObject);

    // Stop people and move a crowd: self orders, then Stop.
    CHECK(run_command(*game.host, sim, "Halt", colleague, colleague, game.position(colleague)).ran);
    game.run(2);
    CHECK_FALSE(mover(sim, colleague).actions.empty());
    CHECK(game.order("Stop", colleague, colleague));
    CHECK(mover(sim, colleague).actions.empty());
    // The click is on the ground next to the witness.
    CHECK(run_command(*game.host, sim, "SendPeople", colleague, kNoObject, game.position(witness)).ran);
    game.run(10);

    // The alarm put the car's own crew aboard; the officers on foot stay.
    CHECK_FALSE(mover(sim, car).passengers.empty());
    // Back to the station: the mod unloads the prisoner there (BFERF: at the jail).
    CHECK(game.order("VCmdParking", car, car));
    for (int i = 0; i < 40 && sim.world().exists(suspect); ++i) game.run(10);
    CHECK_FALSE(sim.world().exists(suspect));
    game.report();
}

} // namespace

TEST_CASE("KH: police arrest, transport and crowd orders" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    police_flow("Kralovske Hradiste mod", "mod:Prototypes/Persons/__ Bieberfelde/POLm.e4p", "FOXArrest1");
}

TEST_CASE("BFERF: police arrest, transport and crowd orders" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    police_flow("BFERF v1.0.2", "mod:Prototypes/Persons/__ Bieberfelde/POLm.e4p", "Arrest");
}

// The getaway chase with KH's own FOXChase command (which drives it through PushActionMoveFollow).
TEST_CASE("KH: a police car chases a getaway car until it is done for and its people run" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    FreePlay game;
    if (!game.start("Kralovske Hradiste mod")) return;
    Simulation& sim = *game.sim;
    game.run(90);
    const ObjectId car = police_car(game);
    REQUIRE(car != kNoObject);
    CHECK(run_command(*game.host, sim, "VCmdAlarm", car, car, game.position(car)).ran);
    game.run(30);
    REQUIRE_FALSE(mover(sim, car).passengers.empty());

    // A car with two gangsters, as the mod's call manager makes it.
    const ObjectId audi = game.spawn(ObjectKind::Vehicle, "mod:Prototypes/Vehicles/Missionspec/AudiF.e4p",
                                     "getaway", car, 1500, 0);
    std::vector<ObjectId> gangsters;
    for (int i = 0; i < 2; ++i) {
        gangsters.push_back(game.spawn(ObjectKind::Person, kCivilian, "getaway", car, 1500, 300.0f + 150.0f * static_cast<float>(i)));
        sim.execute(cmd::AddPassenger{audi, gangsters.back()});
    }
    sim.execute(cmd::SetOwner{audi, kNoPlayer}); // a civilian car, as in play
    sim.execute(cmd::SetVehicleRole{audi, 28}); // VT_GANGSTER_GETAWAY
    game.run(1);

    CHECK(run_command(*game.host, sim, "FOXChase", car, audi, game.position(audi)).ran);
    float farthest = 0, apart = 0;
    const Vec3 start = game.position(audi);
    int seconds = 0, standing = 0, longest_stop = 0;
    for (; seconds < 600 && !mover(sim, audi).gave_up; ++seconds) {
        game.run(1);
        const Vec3 a = game.position(audi), c = game.position(car);
        farthest = std::max(farthest, std::hypot(a.x - start.x, a.y - start.y));
        apart = std::hypot(a.x - c.x, a.y - c.y);
        standing = std::abs(mover(sim, audi).speed) < 50 ? standing + 1 : 0;
        longest_stop = std::max(longest_stop, standing);
        if (standing == 15) { // DEBUGTMP
            const Mover& m = mover(sim, audi);
            MESSAGE("DBG stuck t=", seconds, " pos ", a.x, ",", a.y, " car ", c.x, ",", c.y, " speed ", m.speed, " actions ",
                    m.actions.size(), " route ", m.route.size(), " chase_time ", m.chase_time, " stall ", m.stall_time,
                    " jam ", m.jam_time, " blocked ", m.blocked_time, " stuck ", m.stuck_time, " blocker ", m.blocker.value,
                    " dead_end ", m.dead_end, " chasing ", m.chasing, " passengers ", m.passengers.size());
            if (m.blocker) {
                const auto bs = sim.world().slot(m.blocker);
                MESSAGE("DBG blocker ", sim.world().name(bs), " proto ", sim.world().prototype(bs), " at ",
                        sim.world().position(bs).x, ",", sim.world().position(bs).y, " speed ",
                        sim.world().mover(m.blocker) ? sim.world().mover(m.blocker)->speed : -1.0f);
            }
        }
    }
    MESSAGE("done for after " << seconds << " s, " << apart << " apart, " << farthest << " from the start");
    CHECK(farthest > 2000);
    CHECK(seconds >= 119);
    CHECK(longest_stop < 10); // it does not get wedged on the way
    CHECK(mover(sim, audi).gave_up);
    game.run(60);
    CHECK(mover(sim, audi).passengers.empty());
    CHECK(mover(sim, audi).transports.empty());
    game.report();
}

// The debug HUD's callout spawner runs KH's own insert command: id + 1000 * place number.
// A building fire needs free fire points, the stolen car the civilians as a list, and the
// demonstration crashed CINT.
TEST_CASE("KH: callouts from the debug panel spawn" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    FreePlay game;
    if (!game.start("Kralovske Hradiste mod")) return;
    Simulation& sim = *game.sim;
    game.run(90);
    const ObjectId car = police_car(game);
    REQUIRE(car != kNoObject);
    const auto waiting = [&] {
        Snapshot snap;
        sim.write_snapshot(snap);
        return std::count_if(snap.spawned.begin(), snap.spawned.end(),
                             [](const auto& s) { return s.name == "FOXCM WAIT OBJECT"; });
    };
    // Vehicle fire, building fire, stolen car, demonstration.
    for (const int id : {2, 1, 721, 801}) {
        const auto had = waiting();
        const auto persons = sim.world().size();
        for (int place = 1; place <= 6 && waiting() == had; ++place) {
            cmd::ExecuteCommand run;
            run.object = run.target = car;
            run.command = "FOXCMInsertCall";
            run.child_id = id + 1000 * place;
            run.check_target = false;
            sim.execute(run);
            game.run(8);
        }
        CAPTURE(id);
        CHECK(waiting() > had);
        CHECK(sim.world().size() >= persons);
    }
    for (const auto& e : game.errors) MESSAGE(e);
    CHECK(game.errors.empty());
}

// The maintainer's KH rewrite of the stolen car: the scene is at the marker, the car drives off
// with its thieves inside and a police car can chase it.
TEST_CASE("KH: the stolen car call is at the scene and can be chased") {
    FreePlay game;
    if (!game.start("Kralovske Hradiste mod")) return;
    Simulation& sim = *game.sim;
    game.run(90);
    const ObjectId car = police_car(game);
    REQUIRE(car != kNoObject);
    const auto named = [&](const char* name) {
        std::vector<ObjectId> out;
        const auto& w = sim.world();
        for (std::uint32_t s = 0; s < w.size(); ++s) {
            if (w.name(s) == name) out.push_back(w.id(s));
        }
        return out;
    };
    const auto distance = [&](ObjectId a, Vec3 b) {
        const Vec3 p = sim.world().position(sim.world().slot(a));
        return std::hypot(p.x - b.x, p.y - b.y);
    };
    for (int place = 1; place <= 6 && named("FOXCM WAIT OBJECT").empty(); ++place) {
        cmd::ExecuteCommand run;
        run.object = run.target = car;
        run.command = "FOXCMInsertCall";
        run.child_id = 721 + 1000 * place;
        run.check_target = false;
        sim.execute(run);
        game.run(8);
    }
    REQUIRE(named("FOXCM WAIT OBJECT").size() == 1);
    const Vec3 scene = sim.world().position(sim.world().slot(named("FOXCM WAIT OBJECT")[0]));
    const ObjectId officer = game.spawn(ObjectKind::Person, "mod:Prototypes/Persons/__ Bieberfelde/POLm.e4p",
                                        "officer", car, 300, 300);
    sim.execute(cmd::SetPosition{officer, scene + Vec3{700, 0, 0}});
    game.run(2);
    ObjectId audi = kNoObject;
    for (const ObjectId id : named("FOXCM_CALL_1_P")) {
        CHECK(distance(id, scene) < 3000);
        if (sim.vehicle_type(id) == 28) audi = id;
    }
    REQUIRE(audi != kNoObject);
    CHECK(mover(sim, audi).passengers.size() >= 2);
    const Vec3 parked = sim.world().position(sim.world().slot(audi));
    game.run(8);
    CHECK(distance(audi, parked) > 1500);
    sim.execute(cmd::SetPosition{car, scene});
    sim.execute(cmd::EnterVehicle{officer, car});
    game.run(8);
    // Not waiting for the order's actions (`game.order` does): the chase itself is what is measured.
    CHECK(run_command(*game.host, sim, "FOXChase", car, audi, sim.world().position(sim.world().slot(audi))).ran);
    float farthest = 0;
    for (int second = 0; second < 200 && !mover(sim, audi).passengers.empty(); second += 5) {
        game.run(5);
        farthest = std::max(farthest, distance(audi, scene));
        const Vec3 p = sim.world().position(sim.world().slot(audi)); // it stays in the city
        CHECK(sim.grid().cell_at(p.x - 1500, p.y - 1500));
        CHECK(sim.grid().cell_at(p.x + 1500, p.y + 1500));
    }
    CHECK(farthest > 3000);
    CHECK(mover(sim, audi).passengers.empty()); // cornered or wrecked: they ran for it
    CHECK(distance(car, sim.world().position(sim.world().slot(audi))) > 150); // not driven into it
    for (const auto& e : game.errors) MESSAGE(e);
    CHECK(game.errors.empty());
}
