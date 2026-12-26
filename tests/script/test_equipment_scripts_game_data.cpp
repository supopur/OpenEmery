// The base game's own extinguishing commands (GetFirehose, AttachFireHose, Extinguish,
// Cool, RemoveFirehose, RemoveEquipment, GetExtinguisher) against the simulation, with the
// equipment tender, hydrant and hose box read from the game's prototypes. Needs
// OE_GAME_DIR; skipped otherwise.

#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/legacy/fire.hpp"
#include "oe/codec/legacy/units.hpp"
#include "oe/script/legacy_dispatch.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdlib>
#include <filesystem>
#include <string>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

std::filesystem::path game_data() {
    std::filesystem::path p = std::getenv("OE_GAME_DIR");
    return std::filesystem::is_directory(p / "Data") ? p / "Data" : p;
}

constexpr const char* kGtf = "mod:Prototypes/Vehicles/Fire Department/gtf.e4p";
constexpr const char* kRw = "mod:Prototypes/Vehicles/Fire Department/rw.e4p";
constexpr const char* kHydrant = "mod:Prototypes/Objects/Street/hydrant01.e4p";
constexpr const char* kHoseBox = "mod:Prototypes/Objects/Misc/firehosebox.e4p";

std::string lower(std::string s) {
    for (char& c : s) {
        c = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    }
    return s;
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

struct Game {
    vfs::Vfs v;
    codec::legacy::FileReader read;

    Game() {
        auto m = vfs::DirectoryMount::open(game_data());
        REQUIRE(m);
        v.add_mount("base", std::move(*m));
        read = [this](const std::string& p) -> std::optional<Bytes> {
            auto r = v.read(p);
            return r ? std::optional<Bytes>(std::move(*r)) : std::nullopt;
        };
    }

    model::UnitPrototype unit(const char* path) {
        auto bytes = read(path);
        REQUIRE_MESSAGE(bytes, path);
        auto doc = codec::legacy::read_e4p(*bytes);
        REQUIRE_MESSAGE(doc, path);
        return codec::legacy::unit_prototype(*doc);
    }

    model::FirePrototype fire(const char* path) {
        auto bytes = read(path);
        REQUIRE_MESSAGE(bytes, path);
        auto doc = codec::legacy::read_e4p(*bytes);
        REQUIRE_MESSAGE(doc, path);
        return codec::legacy::fire_prototype(*doc);
    }
};

} // namespace

TEST_CASE("base game: equipment, hose connectors and hydrants of prototypes" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    Game g;
    const auto gtf = g.unit(kGtf);
    CHECK(gtf.type == 200); // VT_FIREFIGHTERS_GTF
    CHECK(gtf.carries == (model::kEquipFireExtinguisher | model::kEquipFireHose | model::kEquipFireAxe));
    CHECK((gtf.object_flags & (1u << 19)) != 0); // OF_HAS_HOSE
    REQUIRE(gtf.connectors.size() == 4);
    CHECK(gtf.connectors[0].x == doctest::Approx(-17.7f).epsilon(0.01));
    CHECK_FALSE(gtf.hydrant);
    const auto rw = g.unit(kRw);
    CHECK((rw.carries & model::kEquipFireHose) != 0);
    CHECK((rw.carries & model::kEquipJumppad) != 0);
    CHECK(g.unit(kHydrant).hydrant);
    CHECK(g.unit(kHoseBox).carries == model::kEquipFireHose);
}

TEST_CASE("base game: GetFirehose, AttachFireHose, Extinguish and RemoveFirehose" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    Game g;
    auto xml = g.v.read("Specs/vehicles.xml");
    REQUIRE(xml);
    auto seats = codec::legacy::read_vehicle_seats(*xml);
    REQUIRE(seats);
    SimSetup setup;
    setup.units = codec::legacy::unit_prototypes(g.read, model::Map{}, *seats);
    setup.units[lower(kHydrant)] = g.unit(kHydrant); // map objects come from the map
    auto materials_xml = g.v.read("Specs/materials.xml");
    REQUIRE(materials_xml);
    auto materials = codec::legacy::read_fire_materials(*materials_xml);
    REQUIRE(materials);
    setup.fire.materials = &materials->materials;
    setup.fire.prototypes.emplace(lower(kGtf), g.fire(kGtf));
    // A wooden crate with one fire point (the scripts want an object with fire children);
    // it burns for minutes on its own.
    model::FirePrototype crate_fire;
    crate_fire.material = "Wood";
    model::FireChildSpec flame;
    flame.name = "FireObject";
    flame.id = 1;
    flame.position = {0, 0, 50};
    flame.inner_radius = 60;
    flame.outer_radius = 150;
    crate_fire.children.push_back(flame);
    setup.fire.prototypes["crate.e4p"] = crate_fire;
    Simulation sim(setup);

    auto spawn = [&](ObjectKind kind, const char* proto, const char* name, Vec3 at) {
        const ObjectId id = sim.world().next_id();
        sim.execute(cmd::Spawn{kind, proto, name, at, 0, PlayerId{1}});
        return id;
    };
    const ObjectId gtf = spawn(ObjectKind::Vehicle, kGtf, "gtf", {0, 0, 0});
    const ObjectId hydrant = spawn(ObjectKind::Object, kHydrant, "hydrant", {1200, 800, 0});
    const ObjectId crate = spawn(ObjectKind::Object, "crate.e4p", "crate", {2400, 0, 0});
    const ObjectId ff = spawn(ObjectKind::Person, "", "ff", {400, -500, 0});
    REQUIRE(sim.connector_count(gtf) == 4);
    REQUIRE(sim.is_hydrant(hydrant));

    auto host_res = LegacyScriptHost::create(g.v);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto load = [&](const char* path) {
        auto id = host.load(path);
        REQUIRE_MESSAGE(id, path);
        return *id;
    };
    const ScriptId get_hose = load("Scripts/Game/Command/GetFirehose.script");
    const ScriptId attach = load("Scripts/Game/Command/attachfirehose.script");
    const ScriptId extinguish = load("Scripts/Game/Command/extinguish.script");
    const ScriptId cool = load("Scripts/Game/Command/cool.script");
    const ScriptId remove_hose = load("Scripts/Game/Command/removefirehose.script");
    const ScriptId remove_equipment = load("Scripts/Game/Command/RemoveEquipment.script");
    const ScriptId get_extinguisher = load("Scripts/Game/Command/GetExtinguisher.script");

    auto args = [](ObjectId caller, ObjectId target) {
        return std::vector<Value>{game_object_ref(caller), game_object_ref(target), std::int64_t{0}};
    };
    auto check = [&](ScriptId sid, const char* command, ObjectId caller, ObjectId target) {
        auto ok = host.call_method(sid, command, "CheckTarget", args(caller, target));
        REQUIRE_MESSAGE(ok, command);
        return std::get<bool>(*ok);
    };
    auto order = [&](ScriptId sid, const char* command, ObjectId caller, ObjectId target) {
        REQUIRE_MESSAGE(host.call_method(sid, command, "PushActions", args(caller, target)), command);
    };

    // GetFirehose: to the tender's equipment door, take a hose.
    CHECK_FALSE(check(get_hose, "GetFirehose", ff, hydrant));
    REQUIRE(check(get_hose, "GetFirehose", ff, gtf));
    order(get_hose, "GetFirehose", ff, gtf);
    REQUIRE(run_until_idle(sim, ff, 30));
    CHECK(sim.equipment(ff) == model::kEquipFireHose);

    // A burning crate; without a connected hose Extinguish refuses.
    sim.execute(cmd::Ignite{crate, {}, 0});
    for (int i = 0; i < 40; ++i) {
        sim.tick();
    }
    REQUIRE(sim.fire().is_burning(crate));
    CHECK_FALSE(check(extinguish, "Extinguish", ff, crate));
    CHECK_FALSE(check(cool, "Cool", ff, crate));

    // AttachFireHose to the hydrant (the tender's connectors would do too).
    CHECK(check(attach, "AttachFireHose", ff, gtf));
    REQUIRE(check(attach, "AttachFireHose", ff, hydrant));
    order(attach, "AttachFireHose", ff, hydrant);
    REQUIRE(run_until_idle(sim, ff, 30));
    REQUIRE(sim.hose_of(ff));
    CHECK(sim.hose_of(ff)->source == hydrant);
    CHECK(sim.hydrant_in_use(hydrant));
    CHECK_FALSE(check(attach, "AttachFireHose", ff, hydrant)); // already connected

    // Extinguish: drag the hose into reach, spray until the fire is out, well before
    // the wood would burn out on its own.
    CHECK(check(cool, "Cool", ff, crate));
    REQUIRE(check(extinguish, "Extinguish", ff, crate));
    order(extinguish, "Extinguish", ff, crate);
    REQUIRE(run_until_idle(sim, ff, 120));
    CHECK_FALSE(sim.fire().is_burning(crate));
    CHECK(sim.world().exists(crate));
    CHECK(sim.time() < 90); // out by water, not burnt out (Wood burns 180 s)
    CHECK(sim.hose_of(ff));

    // RemoveFirehose on oneself: back to the hydrant, unscrew.
    CHECK(check(remove_hose, "RemoveFirehose", ff, hydrant));
    CHECK_FALSE(check(remove_hose, "RemoveFirehose", ff, gtf));
    REQUIRE(check(remove_hose, "RemoveFirehose", ff, ff));
    order(remove_hose, "RemoveFirehose", ff, ff);
    // Measure the coupling work separately from walking back to the hydrant.
    const auto& actions = sim.world().mover(ff)->actions;
    const int walk_ticks = static_cast<int>(60 / sim.dt());
    for (int i = 0; i < walk_ticks && !actions.empty() &&
                    actions.front().type == Action::Type::MoveWithHose; ++i) {
        sim.tick();
    }
    REQUIRE_FALSE(actions.empty());
    REQUIRE(actions.front().type == Action::Type::UseEquipment);
    REQUIRE(sim.hose_of(ff));
    CHECK(actions.front().value == 10.0f);
    sim.tick();
    CHECK(sim.world().mover(ff)->actions.empty());
    CHECK_FALSE(sim.hose_of(ff));
    CHECK_FALSE(sim.hydrant_in_use(hydrant));
    CHECK(sim.equipment(ff) == model::kEquipFireHose);

    // RemoveEquipment, then GetExtinguisher from the tender.
    {
        const auto a = args(ff, ff);
        auto possible = host.call_method(remove_equipment, "RemoveEquipment", "CheckPossible",
                                         std::span(a).first(1));
        REQUIRE(possible);
        CHECK(std::get<bool>(*possible));
    }
    REQUIRE(check(remove_equipment, "RemoveEquipment", ff, ff));
    order(remove_equipment, "RemoveEquipment", ff, ff);
    REQUIRE(run_until_idle(sim, ff, 5));
    CHECK(sim.equipment(ff) == 0);
    REQUIRE(check(get_extinguisher, "GetExtinguisher", ff, gtf));
    order(get_extinguisher, "GetExtinguisher", ff, gtf);
    REQUIRE(run_until_idle(sim, ff, 30));
    CHECK(sim.equipment(ff) == model::kEquipFireExtinguisher);

    // A monitor can cover the crate from here without driving into hand-hose range.
    const ObjectId tlf = spawn(ObjectKind::Vehicle, "mod:Prototypes/Vehicles/Fire Department/tlf.e4p",
                               "tlf", {2400, 2400, 0});
    sim.execute(cmd::Ignite{crate, {}, 0});
    sim.tick();
    REQUIRE(check(extinguish, "Extinguish", tlf, crate));
    order(extinguish, "Extinguish", tlf, crate);
    auto check_monitor = [&] {
        sim.tick();
        Snapshot frame;
        sim.write_snapshot(frame);
        REQUIRE(frame.agent_jets.size() == 1);
        const auto& jet = frame.agent_jets.front();
        CHECK(jet.source == tlf);
        CHECK(jet.mode == ExtinguishMode::Cannon);
        CHECK(jet.agent == Agent::WaterJet);
        CHECK(jet.target.y == 0);
        CHECK(sim.world().position(sim.world().slot(tlf)).y == 2400);
    };
    check_monitor();
    // The monitor delivers, but scripts (emptycar, missions) still see a plain extinguish.
    const Mover* monitor = sim.world().mover(tlf);
    REQUIRE_FALSE(monitor->actions.empty());
    CHECK(action_class_name(monitor->actions.front()) == "EActionExtinguish");
    order(cool, "Cool", tlf, crate);
    check_monitor();
    host.set_simulation(nullptr);
}
