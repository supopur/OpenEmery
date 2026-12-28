// Hooks (docs/sim.md "Hooks"): a C++ function stands where a mod's script would.
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <variant>
#include <vector>

using namespace oe;
using namespace oe::sim;

namespace {

SimSetup setup() {
    SimSetup s;
    model::UnitPrototype gangster;
    gangster.person = model::PersonPrototype{};
    gangster.person->role = 3;
    s.units["gangster.e4p"] = gangster;
    model::UnitPrototype cop;
    cop.person = model::PersonPrototype{};
    cop.person->role = 2;
    cop.person->squad_type = 11; // PT_POLICEMEN
    cop.type = 11;
    s.units["cop.e4p"] = cop;
    s.combat.aim_time = 0;
    return s;
}

ObjectId person(Simulation& sim, const char* proto, Vec3 at) {
    const ObjectId id = sim.world().next_id();
    const PlayerId owner = std::string(proto) == "cop.e4p" ? PlayerId{1} : kNoPlayer;
    sim.execute(cmd::Spawn{ObjectKind::Person, proto, "", at, 0, owner});
    return id;
}

const PersonState& state(const Simulation& sim, ObjectId id) {
    const PersonState* p = sim.persons().find(id);
    REQUIRE(p);
    return *p;
}

// Registers one hook and records what was asked; `answer` decides.
struct Hooked {
    std::vector<HookCall> calls;
    std::function<HookAnswer(const HookCall&)> answer = [](const HookCall&) { return HookAnswer{}; };

    Hooked(Simulation& sim, HookKind kind, std::uint32_t script = 1) {
        sim.set_hook_handler([this](const HookCall& call) {
            calls.push_back(call);
            return answer(call);
        });
        sim.execute(cmd::SetHook{script, kind, "OnHook"});
    }
};

HookAnswer deny() {
    HookAnswer a;
    a.deny = true;
    return a;
}

HookAnswer amount(float value) {
    HookAnswer a;
    a.amount = value;
    return a;
}

void run(Simulation& sim, float seconds) {
    const auto ticks = static_cast<int>(std::lround(seconds / sim.dt()));
    for (int i = 0; i < ticks; ++i) {
        sim.tick();
    }
}

void throw_stone(Simulation& sim, ObjectId by, Vec3 at, float power) {
    sim.execute(cmd::ThrowAction{by, at, ThrowKind::Stone, power, 0});
    run(sim, 3);
}

} // namespace

TEST_CASE("sim hooks: Damage denies or changes a hit, and hooks multiply through") {
    Simulation sim(setup());
    const ObjectId a = person(sim, "gangster.e4p", {0, 0, 0});
    const ObjectId b = person(sim, "", {500, 0, 0});
    const float full = state(sim, b).health;

    SUBCASE("no hook: the stone does its damage") {
        throw_stone(sim, a, {500, 0, 0}, 100);
        CHECK(state(sim, b).health == doctest::Approx(full - 100));
    }
    SUBCASE("deny") {
        Hooked hook(sim, HookKind::Damage);
        hook.answer = [](const HookCall&) { return deny(); };
        throw_stone(sim, a, {500, 0, 0}, 100);
        CHECK(state(sim, b).health == doctest::Approx(full));
        REQUIRE(hook.calls.size() == 1);
        CHECK(hook.calls[0].subject == b);
        CHECK(hook.calls[0].other == a);
        CHECK(hook.calls[0].kind == static_cast<int>(DamageCause::Thrown));
        CHECK(hook.calls[0].amount == doctest::Approx(100));
    }
    SUBCASE("two hooks halve in turn") {
        Hooked hook(sim, HookKind::Damage);
        sim.execute(cmd::SetHook{2, HookKind::Damage, "OnHook"});
        hook.answer = [](const HookCall& c) { return amount(c.amount * 0.5f); };
        throw_stone(sim, a, {500, 0, 0}, 100);
        CHECK(state(sim, b).health == doctest::Approx(full - 25));
        REQUIRE(hook.calls.size() == 2);
        CHECK(hook.calls[1].script == 2);
    }
    SUBCASE("what a command orders is not asked") {
        Hooked hook(sim, HookKind::Damage);
        hook.answer = [](const HookCall&) { return deny(); };
        sim.execute(cmd::HurtPerson{b, InjuryReason::Shot, 100.0f});
        sim.tick();
        CHECK(state(sim, b).health == doctest::Approx(full - 100));
        CHECK(hook.calls.empty());
    }
}

TEST_CASE("sim hooks: a continuous loss is asked once a second and the share holds") {
    Simulation sim(setup());
    const ObjectId p = person(sim, "", {0, 0, 0});
    sim.execute(cmd::InjurePerson{p, InjuryReason::Shot});
    sim.tick();
    const float life = state(sim, p).life;
    Hooked hook(sim, HookKind::Damage);
    hook.answer = [](const HookCall&) { return deny(); };
    run(sim, 5);
    CHECK(state(sim, p).life == doctest::Approx(life));
    CHECK(hook.calls.size() >= 4);
    CHECK(hook.calls.size() <= 7);
}

TEST_CASE("sim hooks: Injure keeps a person standing and is not asked again for a second") {
    Simulation sim(setup());
    const ObjectId a = person(sim, "gangster.e4p", {0, 0, 0});
    const ObjectId b = person(sim, "", {500, 0, 0});
    Hooked hook(sim, HookKind::Injure);
    hook.answer = [](const HookCall&) { return deny(); };
    throw_stone(sim, a, {500, 0, 0}, 100000);
    CHECK_FALSE(state(sim, b).injured);
    CHECK(state(sim, b).health > 0);
    CHECK(state(sim, b).health < state(sim, b).max_health * 0.1f);
    CHECK(hook.calls.size() == 1);
    sim.execute(cmd::ClearHook{1, HookKind::Injure, "OnHook"});
    throw_stone(sim, a, {500, 0, 0}, 100000);
    CHECK(state(sim, b).injured);
}

TEST_CASE("sim hooks: Ignite keeps a molotov from lighting a crate") {
    model::FireMaterial mat;
    mat.name = "WoodCrate";
    mat.ignition_heat = 2000.0f;
    mat.heat_output = 1000.0f;
    mat.burn_time = 60.0f;
    mat.growth_time = 10.0f;
    mat.cooling = 20.0f;
    const model::FireMaterials materials{{mat}};
    model::FirePrototype proto;
    proto.children.push_back(
        {"FireObject", 1, {0, 0, 0}, 60.0f, 600.0f, "WoodCrate", false, false, std::nullopt});

    for (const bool refused : {false, true}) {
        SimSetup s = setup();
        s.fire.materials = &materials;
        s.fire.prototypes["crate.e4p"] = proto;
        Simulation sim(s);
        const ObjectId a = person(sim, "gangster.e4p", {0, 0, 0});
        const ObjectId crate = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Object, "crate.e4p", "", {800, 0, 0}, 0, kNoPlayer});
        Hooked hook(sim, HookKind::Ignite);
        if (refused) {
            hook.answer = [](const HookCall&) { return deny(); };
        }
        sim.execute(cmd::ThrowAction{a, {800, 0, 0}, ThrowKind::Molotov, 5000, 250});
        run(sim, 3);
        CHECK(sim.fire().is_burning(crate) != refused);
        CHECK_FALSE(hook.calls.empty());
    }
}

TEST_CASE("sim hooks: Arrest refuses an arrest at the moment it would succeed") {
    for (const bool refused : {false, true}) {
        Simulation sim(setup());
        const ObjectId cop = person(sim, "cop.e4p", {0, 0, 0});
        const ObjectId suspect = person(sim, "gangster.e4p", {300, 0, 0});
        Hooked hook(sim, HookKind::Arrest);
        if (refused) {
            hook.answer = [](const HookCall&) { return deny(); };
        }
        sim.execute(cmd::SetArrestValue{suspect, ArrestValue::NextOutcome,
                                        static_cast<float>(ArrestOutcome::Comply)});
        sim.execute(cmd::Arrest{cop, suspect, false, ActionInsert::NewList});
        run(sim, 20);
        CHECK(state(sim, suspect).arrested != refused);
        REQUIRE(hook.calls.size() == 1);
        CHECK(hook.calls[0].subject == suspect);
        CHECK(hook.calls[0].other == cop);
    }
}

TEST_CASE("sim hooks: AutoAttack holds fire and is asked once a second") {
    Simulation sim(setup());
    const ObjectId g = person(sim, "gangster.e4p", {0, 0, 0});
    const ObjectId cop = person(sim, "cop.e4p", {1000, 0, 0});
    sim.execute(cmd::SetCombat{g, CombatValue::Accuracy, 1, kNoObject});
    sim.execute(cmd::SetCombat{g, CombatValue::AutoTarget, 1, kNoObject});
    Hooked hook(sim, HookKind::AutoAttack);
    hook.answer = [](const HookCall&) { return deny(); };
    const float full = state(sim, cop).health;
    run(sim, 5);
    CHECK(state(sim, cop).health == doctest::Approx(full));
    CHECK_FALSE(hook.calls.empty());
    CHECK(hook.calls.size() <= 7);
    CHECK(hook.calls[0].subject == g);
    CHECK(hook.calls[0].other == cop);
    sim.execute(cmd::ClearHook{1, HookKind::AutoAttack, "OnHook"});
    run(sim, 3);
    CHECK(state(sim, cop).health < full);
}

TEST_CASE("sim hooks: Order drops an order, and failures switch a hook off") {
    Simulation sim(setup());
    const ObjectId p = person(sim, "cop.e4p", {0, 0, 0});
    CHECK(sim.allow_order("MoveTo", p, kNoObject, {1, 2, 0}, kHostPlayer));
    Hooked hook(sim, HookKind::Order);
    hook.answer = [](const HookCall&) { return deny(); };
    CHECK_FALSE(sim.allow_order("MoveTo", p, kNoObject, {1, 2, 0}, kHostPlayer));
    REQUIRE(hook.calls.size() == 1);
    CHECK(hook.calls[0].text == "MoveTo");
    CHECK(hook.calls[0].player == kHostPlayer);

    hook.answer = [](const HookCall&) {
        HookAnswer a;
        a.status = HookAnswer::Status::Failed;
        a.deny = true; // ignored
        return a;
    };
    hook.calls.clear();
    for (int i = 0; i < kMaxHookFailures; ++i) {
        CHECK(sim.allow_order("MoveTo", p, kNoObject, {}, kHostPlayer));
    }
    CHECK_FALSE(sim.hooks().has(HookKind::Order));
    REQUIRE(hook.calls.size() == static_cast<std::size_t>(kMaxHookFailures) + 1);
    CHECK(hook.calls.back().dropped);
}
