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
