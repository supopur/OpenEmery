// The police flow of KH and BFERF with the mods' own command scripts: question, arrest,
// release, into the car, halt, stop, send people away, and back to the station. Needs OE_GAME_DIR and the mods.

#include "freeplay_harness.hpp"

#include <algorithm>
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
    game.load_collision = true; // Use station walls and drivable ground as the server does.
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
    // Place the interview and arrest on the street side of the station.
    // The nearest passable grid cell behind the building can be in a sealed courtyard.
    const auto on_foot = [&](const char* prototype, const char* name, float dx, float dy) {
        const auto id = game.spawn(ObjectKind::Person, prototype, name, car, dx, dy);
        const auto place = sim.nearest_free_place(id, game.position(id), 0, 600);
        REQUIRE(place);
        sim.execute(cmd::SetPosition{id, *place});
        return id;
    };
    const float side = std::string_view(mod).starts_with("BFERF") ? 1.f : -1.f;
    const auto officer = on_foot(officer_prototype, "officer", 300, side * 300);
    const auto colleague = on_foot(officer_prototype, "colleague", -300, side * 300);
    const auto suspect = on_foot(kCivilian, "suspect", 700, side * 500);
    const auto witness = on_foot(kCivilian, "witness", -700, side * 500);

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

// A chase has no time limit. After exercising the open-road part, close
// the escape routes with stationary cars and let the pursuit handle the stop.
void box_in_getaway(FreePlay& game, ObjectId getaway) {
    auto& sim = *game.sim;
    const auto at = game.position(getaway);
    const std::string prototype(sim.world().prototype(sim.world().slot(getaway)));
    const auto body = mover(sim, getaway).params;
    const float yaw = mover(sim, getaway).heading;
    const float c = std::cos(yaw), s = std::sin(yaw);
    const auto block = [&](float x, float y) {
        const Vec3 position{at.x + x * c - y * s, at.y + x * s + y * c, at.z};
        sim.execute(cmd::Spawn{ObjectKind::Vehicle, prototype, "roadblock", position, yaw, kNoPlayer});
    };
    for (float sign : {-1.f, 1.f}) {
        block(sign * (body.length + 35), 0);
        block(0, sign * (body.width + 35));
    }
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
    game.load_collision = true; // Use station walls and drivable ground as the server does.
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
    // A raw offset from the police bay can put the Audi inside a fence.
    const auto& roads = sim.roads();
    const auto street = roads.nearest(game.position(audi), false, 2000);
    REQUIRE(street);
    const auto& edge = roads.edges()[street->edge];
    const auto from = roads.nodes()[edge.a], to = roads.nodes()[edge.b];
    // Face away from the pursuing car.
    const auto cop = game.position(car);
    const float direction = (street->point.x - cop.x) * (to.x - from.x) +
                            (street->point.y - cop.y) * (to.y - from.y);
    const float yaw = direction > 0 ? std::atan2(to.y - from.y, to.x - from.x)
                                    : std::atan2(from.y - to.y, from.x - to.x);
    const auto spot = sim.nearest_free_place(audi, street->point, yaw, 600);
    REQUIRE(spot);
    sim.execute(cmd::SetPosition{audi, *spot});
    sim.execute(cmd::SetHeading{audi, yaw});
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
    for (; seconds < 130 && !mover(sim, audi).gave_up; ++seconds) {
        game.run(1);
        const Vec3 a = game.position(audi), c = game.position(car);
        farthest = std::max(farthest, std::hypot(a.x - start.x, a.y - start.y));
        apart = std::hypot(a.x - c.x, a.y - c.y);
        standing = std::abs(mover(sim, audi).speed) < 50 ? standing + 1 : 0;
        longest_stop = std::max(longest_stop, standing);
    }
    MESSAGE("chased for " << seconds << " s, " << apart << " apart, " << farthest << " from the start");
    CHECK(farthest > 2000);
    CHECK(seconds >= 119);
    CHECK(longest_stop < 10); // it does not get wedged on the way
    if (!mover(sim, audi).gave_up) {
        CHECK(mover(sim, car).chasing);
        box_in_getaway(game, audi);
        game.run(35);
    }
    CHECK(mover(sim, audi).gave_up);
    game.run(10);
    CHECK(mover(sim, audi).passengers.empty());
    CHECK(mover(sim, audi).transports.empty());
    game.report();
}

// Keep the full parking layout as well as the isolated replacement case below.
// ClearVehicleSpace may remove neighbours, but only at the actual incident.
TEST_CASE("KH: a vehicle fire replaces its target and clears only the immediate scene" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    FreePlay game;
    game.load_collision = true;
    if (!game.start("Kralovske Hradiste mod")) return;
    game.run(90);
    const auto car = police_car(game);
    REQUIRE(car != kNoObject);
    REQUIRE(game.ensure_callout_types(car));
    const auto& world = game.sim->world();
    std::vector<std::pair<ObjectId, Vec3>> vehicles;
    for (const auto& m : world.movers()) {
        if (world.kind(m.slot) == ObjectKind::Vehicle) vehicles.emplace_back(m.id, world.position(m.slot));
    }
    const auto first_spawn = world.next_id();
    const auto* call = game.start_call(car, 2);
    REQUIRE(call);
    REQUIRE(call->target >= first_spawn);
    REQUIRE(world.exists(call->target));
    const auto scene = game.position(call->target);
    bool replaced = false;
    for (const auto& [id, at] : vehicles) {
        if (world.exists(id)) continue;
        CAPTURE(id.value);
        const auto distance = std::hypot(at.x - scene.x, at.y - scene.y);
        CHECK(distance <= 300);
        if (distance < 1) replaced = true;
    }
    CHECK(replaced);
    CHECK(game.listed(call->id).has_value());
    CHECK(game.errors.empty());
}

TEST_CASE("KH: truck fire spawns a burning trailer behind the cab" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    FreePlay game;
    game.load_collision = true;
    if (!game.start("Kralovske Hradiste mod")) return;
    const auto officer = game.spawn(ObjectKind::Person, "mod:Prototypes/Persons/__ Bieberfelde/POLm.e4p",
                                    "officer", kNoObject, 0, 0);
    REQUIRE(game.ensure_callout_types(officer));

    const auto* call = game.start_call(officer, 106);
    REQUIRE(call);
    const auto number = call->id;
    const auto scene = call->place;
    game.sim->execute(cmd::SetPosition{officer, scene + Vec3{700, 0, 0}});
    game.run(2);
    call = game.sim->callouts().find(number);
    REQUIRE(call);
    REQUIRE(call->phase == CalloutPhase::Arrived);

    const auto& world = game.sim->world();
    std::map<std::string, ObjectId> parts;
    for (const auto id : call->objects) {
        if (!world.exists(id)) continue;
        const auto path = folded(std::string(world.prototype(world.slot(id))));
        parts.emplace(path.substr(path.find_last_of('/') + 1), id);
    }
    for (int i = 1; i <= 3; ++i) {
        const auto name = "protolkw_" + std::to_string(i) + ".e4p";
        CAPTURE(name);
        REQUIRE(parts.contains(name));
        const auto id = parts.at(name);
        CHECK(game.sim->fire().is_burning(id));
        CHECK((world.flags(world.slot(id)) & kHidden) == 0);
        const auto at = game.position(id);
        const auto rotation = world.rotation(world.slot(id));
        CHECK(at.x + 300 * rotation.m[0][0] == doctest::Approx(scene.x).epsilon(0.00001));
        CHECK(at.y + 300 * rotation.m[1][0] == doctest::Approx(scene.y).epsilon(0.00001));
    }
    CHECK(std::any_of(call->objectives.begin(), call->objectives.end(), [&](const CalloutObjective& o) {
        return o.kind == ObjectiveKind::Fire && o.object == parts.at("protolkw_1.e4p") && !o.done;
    }));
    CHECK(game.errors.empty());
}

// The debug HUD's callout spawner runs KH's own insert command: id + 1000 * place number. It
// lists the calls from the `AddCallToList(id, service, type, ...); // name` lines of the mod's
// FOXCallManager.script (src/server/src/session.cpp) and each id must start its call type on OECallout.
// A building fire needs free fire points, the stolen car the civilians as a list, and the
// demonstration crashed CINT.
TEST_CASE("KH: callouts from the debug panel spawn" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    FreePlay game;
    game.load_collision = true; // Use station walls and drivable ground as the server does.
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

    // Exercise one-for-one replacement for the vehicle fire. KH clears every
    // civilian within 300 of the chosen car. Only offer isolated cars for this
    // fixture, then restore the other candidates before running the next call.
    const auto& world = sim.world();
    std::vector<ObjectId> crowded;
    std::vector<ObjectId> isolated;
    for (const auto& candidate : world.movers()) {
        const auto slot = candidate.slot;
        if (world.kind(slot) != ObjectKind::Vehicle || (world.flags(slot) & kHidden)) continue;
        const auto name = folded(std::string(world.name(slot)));
        if (!name.starts_with("parking") && !name.starts_with("civilcar")) continue;
        const Vec3 at = world.position(slot);
        const bool nearby = std::any_of(world.movers().begin(), world.movers().end(), [&](const Mover& m) {
            if (m.id == candidate.id || (world.flags(m.slot) & kHidden)) return false;
            const Vec3 other = world.position(m.slot);
            return std::hypot(other.x - at.x, other.y - at.y) <= 300;
        });
        (nearby ? crowded : isolated).push_back(candidate.id);
    }
    REQUIRE_FALSE(isolated.empty());
    for (auto vehicle : crowded) sim.execute(cmd::SetHidden{vehicle, true});

    // Vehicle fire, building fire, stolen car, demonstration: each makes its call, which is listed.
    for (const int id : {2, 5, 721, 801}) {
        const auto persons = sim.world().size();
        const auto first_spawn = world.next_id();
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
        if (id == 2) {
            CHECK(call->target >= first_spawn);
            CHECK(world.exists(call->target));
            const auto gone = [&](ObjectId v) { return !world.exists(v); };
            CHECK(std::count_if(isolated.begin(), isolated.end(), gone) == 1);
            for (auto vehicle : crowded) {
                REQUIRE(world.exists(vehicle));
                sim.execute(cmd::SetHidden{vehicle, false});
            }
        }
        game.run(1);
        CHECK(game.listed(number).has_value());
        game.end_call(number);
    }
    for (const auto& e : game.errors) MESSAGE(e);
    CHECK(game.errors.empty());
}

// The KH rewrite of the stolen car, on OECallout: the call is listed and its scene is
// hidden until a unit comes near. The car stands there with its thieves inside; when the first unit
// arrives it drives off, and a police car can chase it.
TEST_CASE("KH: the stolen car call is at the scene and can be chased" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    FreePlay game;
    game.load_collision = true; // Use station walls and drivable ground as the server does.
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
    const auto thieves = mover(sim, audi).passengers;
    REQUIRE(thieves.size() >= 2);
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
    // Allow time to reverse out around neighbours before reaching the street.
    for (int i = 0; i < 20 && distance(audi, standing) <= 1500; ++i) game.run(1);
    CHECK(distance(audi, standing) > 1500);
    sim.execute(cmd::SetPosition{car, scene});
    sim.execute(cmd::EnterVehicle{officer, car});
    game.run(8);
    // Not waiting for the order's actions (`game.order` does): the chase itself is what is measured.
    CHECK(run_command(*game.host, sim, "FOXChase", car, audi, sim.world().position(sim.world().slot(audi))).ran);
    float farthest = 0;
    for (int second = 0; second < 200 && !mover(sim, audi).passengers.empty(); second += 5) {
        if (second == 150 && !mover(sim, audi).gave_up) {
            CHECK(mover(sim, car).chasing);
            box_in_getaway(game, audi);
        }
        game.run(5);
        farthest = std::max(farthest, distance(audi, scene));
        const Vec3 p = sim.world().position(sim.world().slot(audi)); // it stays in the city
        CHECK(sim.grid().cell_at(p.x - 1500, p.y - 1500));
        CHECK(sim.grid().cell_at(p.x + 1500, p.y + 1500));
    }
    CHECK(farthest > 3000);
    // The call manager can unload the thieves when a police car is near,
    // before the engine's own boxed-in timer expires.
    CHECK(mover(sim, audi).passengers.empty());
    for (const auto thief : thieves) CHECK_FALSE(mover(sim, thief).vehicle);
    CHECK(distance(car, sim.world().position(sim.world().slot(audi))) > 150); // not driven into it
    for (const auto& e : game.errors) MESSAGE(e);
    CHECK(game.errors.empty());
}
