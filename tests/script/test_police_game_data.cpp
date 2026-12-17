// The police flow of KH and BFERF with the mods' own command scripts: question, arrest,
// release, into the car, halt, stop, send people away, and back to the station. Needs OE_GAME_DIR and the mods.

#include "freeplay_harness.hpp"

#include <cstdio>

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

// The debug HUD's callout spawner runs KH's own insert command: id + 1000 * place number. It
// lists the calls from the `AddCallToList(id, service, type, ...); // name` lines of the mod's
// FOXCallManager.script (src/server/src/session.cpp) and each id must start its call type on OECallout.
// A building fire needs free fire points, the stolen car the civilians as a list, and the
// demonstration crashed CINT.
TEST_CASE("KH: callouts from the debug panel spawn" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    FreePlay game;
    if (!game.start("Kralovske Hradiste mod")) return;
    Simulation& sim = *game.sim;
    game.run(90);
    const ObjectId car = police_car(game);
    REQUIRE(car != kNoObject);
    REQUIRE(game.ensure_callout_types(car));

    // Every id of the debug panel's list is a call type the mod registered.
    const auto script = game.vfs.read("Scripts/Game/Command/FOXCallManager.script");
    REQUIRE(script);
    const std::string text(reinterpret_cast<const char*>(script->data()), script->size());
    std::vector<int> ids;
    for (std::size_t start = 0; start < text.size();) {
        std::size_t end = text.find('\n', start);
        end = end == std::string::npos ? text.size() : end;
        const std::string line = text.substr(start, end - start);
        start = end + 1;
        const std::size_t call = line.find("AddCallToList(");
        if (call == std::string::npos || call > line.find("//")) continue;
        int id = 0, service = 0;
        if (std::sscanf(line.c_str() + call, "AddCallToList( %d , %d", &id, &service) == 2) ids.push_back(id);
    }
    MESSAGE(ids.size(), " calls in the debug panel's list");
    CHECK(ids.size() >= 100);
    for (const int id : ids) {
        const std::string type = game.callout_type_of(id);
        CAPTURE(id);
        CHECK_FALSE(type.empty());
        CHECK(sim.callouts().type(type) != nullptr);
    }

    // Vehicle fire, building fire, stolen car, demonstration: each makes its call, which is listed.
    for (const int id : {2, 5, 721, 801}) {
        const auto persons = sim.world().size();
        const Callout* call = game.start_call(car, id);
        CAPTURE(id);
        REQUIRE(call);
        const std::uint32_t number = call->id;
        CHECK(call->type == game.callout_type_of(id));
        CHECK(call->has_place);
        CHECK(call->phase != CalloutPhase::Setup);
        CHECK(call->reported >= 0);
        CHECK((!call->objects.empty() || !call->objectives.empty()));
        CHECK(sim.world().size() >= persons);
        game.run(1);
        CHECK(game.listed(number).has_value());
        game.end_call(number);
    }
    for (const auto& e : game.errors) MESSAGE(e);
    CHECK(game.errors.empty());
}

// The maintainer's KH rewrite of the stolen car, on OECallout: the call is listed and its scene is
// hidden until a unit comes near. The car stands there with its thieves inside; when the first unit
// arrives it drives off, and a police car can chase it.
TEST_CASE("KH: the stolen car call is at the scene and can be chased" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    FreePlay game;
    if (!game.start("Kralovske Hradiste mod")) return;
    Simulation& sim = *game.sim;
    game.run(90);
    const ObjectId car = police_car(game);
    REQUIRE(car != kNoObject);
    REQUIRE(game.ensure_callout_types(car));
    const auto named = [&](const std::string& name) {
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
    const auto hidden = [&](ObjectId id) { return (sim.world().flags(sim.world().slot(id)) & kHidden) != 0; };

    // A stolen car call none of our units is near yet: reported (listed), nothing of it to be seen.
    const Callout* found = game.start_call(car, 721, true);
    REQUIRE(found);
    const std::uint32_t number = found->id;
    const Vec3 scene = found->place;
    const std::string prefix = "FOXCM_CALL_" + std::to_string(number) + "_P";
    CAPTURE(number);
    CHECK(found->phase == CalloutPhase::Hidden);
    ObjectId audi = kNoObject;
    for (const ObjectId id : named(prefix)) {
        CHECK(distance(id, scene) < 3000);
        if (sim.vehicle_type(id) == 28) audi = id;
    }
    REQUIRE(audi != kNoObject);
    CHECK(hidden(audi));
    CHECK(mover(sim, audi).passengers.size() >= 2);
    CHECK(found->objectives.size() >= 2); // arrest each thief
    game.run(1);
    const auto before = game.listed(number);
    REQUIRE(before);
    CHECK_FALSE(before->revealed);
    CHECK(before->place == scene);

    // It waits for the first unit: nobody is there, so it stays.
    const Vec3 parked = sim.world().position(sim.world().slot(audi));
    game.run(8);
    CHECK(distance(audi, parked) < 100);

    // A unit comes within reach: the call is revealed and arrived at, and the car takes off.
    const ObjectId officer = game.spawn(ObjectKind::Person, "mod:Prototypes/Persons/__ Bieberfelde/POLm.e4p",
                                        "officer", car, 300, 300);
    sim.execute(cmd::SetPosition{officer, scene + Vec3{700, 0, 0}});
    game.run(2);
    const Callout* arrived = sim.callouts().find(number);
    REQUIRE(arrived);
    CHECK(arrived->phase == CalloutPhase::Arrived);
    CHECK_FALSE(hidden(audi));
    const auto after = game.listed(number);
    REQUIRE(after);
    CHECK(after->revealed);
    const Vec3 standing = sim.world().position(sim.world().slot(audi));
    game.run(8);
    CHECK(distance(audi, standing) > 1500);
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
