// Behaviour and fleeing of persons (docs/sim.md, "Behaviour and fleeing").
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"
#include "sim_test_maps.hpp"

#include <doctest/doctest.h>

#include <cmath>

using namespace oe;
using namespace oe::sim;

namespace {

SimSetup behaviour_setup(bool legacy_paths = false) {
    SimSetup s;
    s.start_placed_paths = false;
    s.behaviour.legacy_escape_paths = legacy_paths;
    model::UnitPrototype cop;
    cop.person = model::PersonPrototype{};
    cop.person->role = 2;
    cop.person->squad_type = 2;
    s.units["cop.e4p"] = cop;
    return s;
}

model::Map path_map() {
    model::Map m = test::flat_map();
    model::MapEntity esc;
    esc.kind = model::MapEntityKind::Path;
    esc.name = "Escape_1";
    esc.points = {{0, -900, 0}, {0, -1500, 0}};
    esc.path_mode = 0;
    m.entities.push_back(esc);
    model::MapEntity home;
    home.kind = model::MapEntityKind::Path;
    home.name = "Home";
    home.points = {{300, 0, 0}, {600, 0, 0}};
    home.path_mode = 0;
    m.entities.push_back(home);
    return m;
}

ObjectId spawn(Simulation& sim, const char* proto, Vec3 at) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, proto, "", at, 0, kNoPlayer});
    return id;
}

Vec3 pos(const Simulation& sim, ObjectId id) {
    return sim.world().position(sim.world().slot(id));
}

void run(Simulation& sim, float seconds) {
    const auto ticks = static_cast<int>(std::lround(seconds / sim.dt()));
    for (int i = 0; i < ticks; ++i) {
        sim.tick();
    }
}

void set(Simulation& sim, ObjectId id, cmd::BehaviourSetting what, float value = 0, bool flag = false,
         std::string text = {}) {
    sim.execute(cmd::SetPersonBehaviour{id, what, value, flag, std::move(text)});
}

} // namespace

TEST_CASE("behaviour: stored values, squad default and the house") {
    Simulation sim(path_map(), behaviour_setup());
    const ObjectId civ = spawn(sim, "civil.e4p", {0, 0, 0});
    const ObjectId cop = spawn(sim, "cop.e4p", {500, 0, 0});
    CHECK(sim.persons().find(cop)->behaviour == 2);
    CHECK(sim.persons().find(civ)->behaviour == 0);
    set(sim, civ, cmd::BehaviourSetting::Behaviour, 6);
    CHECK(sim.persons().find(civ)->behaviour == 6);
    set(sim, civ, cmd::BehaviourSetting::NeverResort, 0, true);
    set(sim, civ, cmd::BehaviourSetting::StandardPath, 0, false, "Home");
    CHECK(sim.persons().find(civ)->never_resort);
    CHECK(sim.persons().find(civ)->standard_path == "Home");

    const ObjectId house = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::House, "house.e4p", "", {900, 900, 0}, 0, kNoPlayer});
    sim.execute(cmd::SetPersonBehaviour{civ, cmd::BehaviourSetting::EnteredHouse, 0, false, {}, house});
    CHECK(sim.world().mover(civ)->house == house);
    set(sim, civ, cmd::BehaviourSetting::EnteredHouse, 0);
    CHECK_FALSE(sim.world().mover(civ)->house);
}

TEST_CASE("behaviour: a fleeing civilian runs from the danger, calms down and returns to its path") {
    Simulation sim(path_map(), behaviour_setup());
    const ObjectId civ = spawn(sim, "civil.e4p", {0, 0, 0});
    const ObjectId cop = spawn(sim, "cop.e4p", {-200, 0, 0});
    set(sim, civ, cmd::BehaviourSetting::StandardPath, 0, false, "Home");
    set(sim, civ, cmd::BehaviourSetting::Fleeing, 0, true);
    const PersonState* p = sim.persons().find(civ);
    REQUIRE(p->fleeing);
    CHECK(distance_xy(p->flee_from, pos(sim, cop)) < 1); // the nearest squad member
    run(sim, 1);
    CHECK(sim.persons().find(civ)->fleeing);
    CHECK(pos(sim, civ).x > 0); // away from the cop at -200
    for (int i = 0; i < 20 * 30 && sim.persons().find(civ)->fleeing; ++i) {
        sim.tick();
    }
    p = sim.persons().find(civ);
    CHECK_FALSE(p->fleeing);
    CHECK(distance_xy(pos(sim, civ), pos(sim, cop)) >= sim.behaviour_rules().flee_range);
    // Calmed: it walks back to its standard path.
    CHECK(p->resorting);
    run(sim, 30);
    CHECK_FALSE(sim.persons().find(civ)->resorting);
    CHECK(distance_xy(pos(sim, civ), {600, 0, 0}) < 50); // the end of "Home"
}

TEST_CASE("behaviour: never resort keeps the person where it calmed down") {
    Simulation sim(path_map(), behaviour_setup());
    const ObjectId civ = spawn(sim, "civil.e4p", {0, 0, 0});
    spawn(sim, "cop.e4p", {-200, 0, 0});
    set(sim, civ, cmd::BehaviourSetting::StandardPath, 0, false, "Home");
    set(sim, civ, cmd::BehaviourSetting::NeverResort, 0, true);
    set(sim, civ, cmd::BehaviourSetting::Fleeing, 0, true);
    run(sim, 30);
    CHECK_FALSE(sim.persons().find(civ)->fleeing);
    CHECK_FALSE(sim.persons().find(civ)->resorting);
    CHECK(sim.world().mover(civ)->actions.empty());
}

TEST_CASE("behaviour: the escape path is used only with the legacy option") {
    for (const bool legacy : {false, true}) {
        CAPTURE(legacy);
        Simulation sim(path_map(), behaviour_setup(legacy));
        const ObjectId civ = spawn(sim, "civil.e4p", {0, -300, 0});
        spawn(sim, "cop.e4p", {0, 200, 0});
        set(sim, civ, cmd::BehaviourSetting::EscapePath, 0, false, "Escape_1");
        set(sim, civ, cmd::BehaviourSetting::Fleeing, 0, true);
        run(sim, 0.2f);
        const Mover* m = sim.world().mover(civ);
        REQUIRE(!m->actions.empty());
        CHECK((m->actions.front().mode == 1) == legacy);
        run(sim, 30);
        CHECK_FALSE(sim.persons().find(civ)->fleeing);
        if (legacy) {
            CHECK(pos(sim, civ).y < -1400); // the end of the escape path
        }
    }
}

TEST_CASE("behaviour: civilians in range flee from a person who makes them, a hostage stays") {
    Simulation sim(path_map(), behaviour_setup());
    const ObjectId thug = spawn(sim, "civil.e4p", {0, 0, 0});
    const ObjectId near = spawn(sim, "civil.e4p", {300, 0, 0});
    const ObjectId far = spawn(sim, "civil.e4p", {1900, 0, 0});
    const ObjectId hostage = spawn(sim, "civil.e4p", {0, 300, 0});
    set(sim, hostage, cmd::BehaviourSetting::Behaviour, 2);
    set(sim, thug, cmd::BehaviourSetting::CivilsFleeRange, 800);
    set(sim, thug, cmd::BehaviourSetting::CivilsFleeing, 0, true);
    run(sim, 0.2f);
    CHECK(sim.persons().find(near)->fleeing);
    CHECK_FALSE(sim.persons().find(far)->fleeing);
    CHECK_FALSE(sim.persons().find(hostage)->fleeing);
    CHECK_FALSE(sim.persons().find(thug)->fleeing);
}

TEST_CASE("behaviour: stopping movement ends the flight; SetFleeing false drops it") {
    Simulation sim(path_map(), behaviour_setup());
    const ObjectId a = spawn(sim, "civil.e4p", {0, 0, 0});
    const ObjectId b = spawn(sim, "civil.e4p", {0, 400, 0});
    spawn(sim, "cop.e4p", {-200, 0, 0});
    set(sim, a, cmd::BehaviourSetting::Fleeing, 0, true);
    set(sim, b, cmd::BehaviourSetting::Fleeing, 0, true);
    run(sim, 0.5f);
    sim.execute(cmd::StopMovement{a});
    set(sim, b, cmd::BehaviourSetting::Fleeing, 0, false);
    CHECK_FALSE(sim.persons().find(a)->fleeing);
    CHECK_FALSE(sim.persons().find(b)->fleeing);
    CHECK(sim.world().mover(a)->actions.empty());
    CHECK(sim.world().mover(b)->actions.empty());
}

TEST_CASE("behaviour: a civilian flees from a threat before a nearer officer in either order") {
    for (const bool officer_first : {true, false}) {
        Simulation sim(path_map(), behaviour_setup());
        const ObjectId civ = spawn(sim, "civil.e4p", {});
        if (officer_first) {
            spawn(sim, "cop.e4p", {100, 0, 0});
        }
        const ObjectId thug = spawn(sim, "civil.e4p", {-500, 0, 0});
        set(sim, thug, cmd::BehaviourSetting::CivilsFleeing, 0, true);
        if (!officer_first) {
            spawn(sim, "cop.e4p", {100, 0, 0});
        }
        set(sim, civ, cmd::BehaviourSetting::Fleeing, 0, true);
        CHECK(sim.persons().find(civ)->flee_from == pos(sim, thug));
    }
}

TEST_CASE("behaviour: SetFleeing(true, false) with a queued move runs to the target instead of fleeing") {
    Simulation sim(path_map(), behaviour_setup());
    const ObjectId civ = spawn(sim, "civil.e4p", {0, 0, 0});
    spawn(sim, "cop.e4p", {200, 0, 0}); // in front of the target: fleeing would run toward -X
    set(sim, civ, cmd::BehaviourSetting::Fleeing, 0, true);
    sim.execute(cmd::MoveTo{civ, {600, 0, 0}, ActionInsert::NewList});
    run(sim, 1.5f);
    const Mover* m = sim.world().mover(civ);
    REQUIRE(m != nullptr);
    REQUIRE_FALSE(m->actions.empty());
    CHECK(m->actions.front().type == Action::Type::Move);
    CHECK(pos(sim, civ).x > 100);
}
