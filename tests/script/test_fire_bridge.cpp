// Legacy and OEFire script API running against a bound oe::sim::Simulation.
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <limits>
#include <string>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

model::FireMaterial make_mat(const char* name, float ign, float out, float burn, float growth, float cool,
                             float res = 0.0f) {
    model::FireMaterial m;
    m.name = name;
    m.ignition_heat = ign;
    m.heat_output = out;
    m.burn_time = burn;
    m.growth_time = growth;
    m.cooling = cool;
    m.heat_resistance = res;
    return m;
}

const model::FireMaterials& bridge_materials() {
    static const model::FireMaterials m{{
        make_mat("HouseInterior", 2000, 3000, 120, 20, 100, 50),
        make_mat("HouseSmall", 20000, 3000, 120, 20, 100, 50),
        make_mat("Petrol", 500, 5000, 30, 3, 10),
        make_mat("Gas", 1000, 3000, 60, 5, 10),
        make_mat("ElectricalCabinet", 5000, 2000, 60, 10, 20),
        make_mat("Car", 50000, 2000, 1, 1, 100, 150),
        make_mat("Person", 1, 1, 1, 1, 0, 50),
    }};
    return m;
}

SimSetup make_bridge_setup() {
    SimSetup s;
    s.fire.materials = &bridge_materials();

    model::FirePrototype oh;
    oh.children.push_back({"RoomFire", 1, {0, 0, 0}, 120, 300, "HouseInterior", true, false, std::nullopt});
    oh.children.push_back({"RoofFire", 2, {180, 0, 0}, 200, 400, "HouseSmall", false, false, std::nullopt});
    s.fire.prototypes["oh.e4p"] = oh;

    model::FirePrototype spill;
    spill.children.push_back({"Pool", 1, {0, 0, 0}, 100, 300, "Petrol", false, false, std::nullopt});
    s.fire.prototypes["petrol.e4p"] = spill;

    model::FirePrototype elec;
    elec.children.push_back({"Panel", 1, {0, 0, 0}, 60, 200, "ElectricalCabinet", true, false, std::nullopt});
    s.fire.prototypes["elec.e4p"] = elec;

    model::FirePrototype gas;
    gas.children.push_back({"Pipe", 1, {0, 0, 0}, 60, 200, "Gas", false, false, std::nullopt});
    s.fire.prototypes["gas.e4p"] = gas;

    s.fire.prototypes["car.e4p"].material = "Car";
    s.fire.prototypes["ff.e4p"].material = "Person";
    s.fire.map_fires.push_back({10, "map_camp", {4000, 0, 0}, 80, 250, "HouseSmall", std::nullopt});
    return s;
}

} // namespace

TEST_CASE("script: fire simulation bridge and OEFire namespace") {
    Simulation sim(make_bridge_setup());

    const ObjectId house = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::OpenHouse, "oh.e4p", "villa_1", {0, 0, 0}, 0, kNoPlayer});
    const ObjectId petrol = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Object, "petrol.e4p", "spill_1", {1500, 0, 0}, 0, kNoPlayer});
    const ObjectId elec = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Object, "elec.e4p", "panel_1", {2500, 0, 0}, 0, kNoPlayer});
    const ObjectId gas = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Object, "gas.e4p", "valve_1", {3000, 0, 0}, 0, kNoPlayer});
    const ObjectId car = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car.e4p", "engine_1", {1400, 100, 0}, 0, kNoPlayer});
    const ObjectId ff = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "ff.e4p", "ff_1", {100, 0, 0}, 0, kNoPlayer});
    const ObjectId civ = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "ff.e4p", "civ_1", {-2000, 0, 0}, 0, kNoPlayer});

    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    auto host = std::move(*host_res);
    host->set_simulation(&sim);

    const char* script = R"(
int TestFiresAndObjects()
{
    GameObjectList hl = Game::GetGameObjects("villa_1");
    if (hl.GetNumObjects() != 1) return -1;
    GameObject* h = hl.GetObject(0);
    if (!h->IsValid() || !h->HasFireChilds() || h->GetNumFireChilds() != 2) return -2;
    if (h->GetObjectType() != TYPE_OPEN_HOUSE) return -3;
    if (!h->HasName("VILLA_1") || !h->HasNamePrefix("villa")) return -4;

    OpenHouse oh(h);
    if (!oh.IsValid()) return -5;
    FireObjectList inside;
    if (!oh.GetInhouseFires(inside) || inside.GetNumFireObjects() != 1) return -6;
    FireObject* f0 = inside.GetFireObject(0);
    if (!f0->IsValid() || f0->GetType() != ACTOR_FIREOBJECT) return -7;
    Actor child = Game::GetActor(f0->GetID());
    if (child.GetType() != ACTOR_FIREOBJECT || !child.HasName("RoomFire")) return -70;
    h->GetFireChild("RoofFire").SetUserData(7);
    child.SetUserData(-42);
    if (f0->GetUserData() != -42 || h->GetFireChild(1).GetUserData() != 7) return -73;
    f0->SetUserData(0);
    if (child.GetUserData() != 0 || h->GetUserData() != 0) return -74;
    f0->Burn();
    f0->SetTemperature(f0->GetMaxMaterialTemperature() * 0.5f);
    if (!h->IsBurning() || !h->IsBurningInside() || h->IsBurningOutside()) return -8;
    // Enabled points count even when exhausted.
    FireObject second = h->GetFireChild(1);
    second.SetEnergy(-1.f);
    if (!second.IsBurned() || second.GetEnergy() != -1.f) return -83;
    if (h->IsCompletelyBurning() || h->GetNumActiveFireChilds() != 2) return -9;
    second.SetEnergy(1.f);
    if (OEFire::GetHeatRelease(f0) <= 0.0f) return -10;

    // Map FireObject and FireObjectList
    FireObjectList mfl("map_camp");
    if (mfl.GetNumFireObjects() != 1) return -11;
    FireObject* mf = mfl.GetFireObject(0);
    Actor camp = Game::GetActor(mf->GetID());
    if (camp.GetType() != ACTOR_FIREOBJECT || !camp.HasName("map_camp")) return -71;
    if (mf->GetID() == h->GetID() || mf->GetID() == f0->GetID()) return -72;
    mf->SetUserData(5); // a map fire has no object to hold it, and keeps it anyway
    if (camp.GetUserData() != 5 || f0->GetUserData() != 0) return -75;
    mf->Burn();
    if (!mf->IsBurning()) return -12;
    mf->SetActive(false);
    if (mf->IsBurning()) return -13;
    mf->Restart();
    if (!mf->IsBurning()) return -14;
    mf->SetEnergy(1.5f);
    if (mf->GetEnergy() != 1.5f) return -84;
    mf->SetEnergy(0.5f);
    if (mf->GetEnergy() < 0.49f || mf->GetEnergy() > 0.51f) return -15;

    // Burning count and ActorList by type
    ActorList halls(ACTOR_OPEN_HOUSE);
    if (halls.GetNumActors() != 1 || halls.GetActor(0)->GetID() != h->GetID()) return -16;
    if (hl.GetNumBurningObjects() != 1) return -17;

    // Vehicle API
    GameObjectList vl = Game::GetGameObjects("engine_1");
    Vehicle v(vl.GetObject(0));
    if (!v.IsValid()) return -18;
    v.SetEnergy(-1.f);
    if (v.GetEnergy() != -1.f || v.GetNumActiveFireChilds() != 1) return -85;
    v.SetMaxEnergy(200.0f);
    v.SetEnergy(250.0f);
    if (v.GetEnergy() != 250.0f) return -80;
    v.SetEnergy(0.0f);
    if (v.IsDestroyed()) return -81;
    v.SetEnergy(150.0f);
    v.Damage(50.0f);
    if (v.GetEnergy() != 100.0f || v.GetMaxEnergy() != 200.0f) return -19;
    v.SetSmoking(true);
    v.SetSmokeLevelDuration(12.5f);
    if (!v.IsSmoking() || v.GetSmokeLevelDuration() != 12.5f) return -20;
    if (v.IsBurning() || v.GetNumActiveFireChilds() != 1) return -82;

    // Person API
    GameObjectList pl = Game::GetGameObjects("civ_1");
    Person cp(pl.GetObject(0));
    if (!cp.IsValid()) return -21;
    cp.PushIgnoreEnergy();
    cp.ReceiveEnergy(ENERGYTYPE_FIRE, 500.0f, h);
    if (cp.IsInjured()) return -22;
    cp.PopIgnoreEnergy();
    cp.ReceiveEnergy(ENERGYTYPE_FIRE, 500.0f, h);
    if (!cp.IsInjured()) return -23;
    // Life is the injured's life: setting it does not make the person get up.
    cp.SetLife(80.0f);
    if (!cp.IsInjured() || cp.IsDead() || cp.GetLife() != 80.0f) return -24;

    // OEFire params, CutPower, CloseGasValve, PushActionExtinguishWith
    if (!OEFire::SetFireParam("agents_enabled", 1.0f)) return -25;
    if (OEFire::GetFireParam("agents_enabled") != 1.0f) return -26;
    GameObjectList el = Game::GetGameObjects("panel_1");
    OEFire::CutPower(el.GetObject(0));
    GameObjectList gl = Game::GetGameObjects("valve_1");
    OEFire::CloseGasValve(gl.GetObject(0));

    GameObjectList sl = Game::GetGameObjects("spill_1");
    GameObject* s = sl.GetObject(0);
    OEFire::SetFireClass(s, OEFire::FIRECLASS_LIQUID);
    if (OEFire::GetFireClass(s) != OEFire::FIRECLASS_LIQUID) return -28;
    s->Burn();
    if (OEFire::GetHeatRelease(s) <= 0.0f) return -27;
    v.PushActionCannonExtinguish(ACTION_NEWLIST, s, 0.25f, false);
    OEFire::PushActionExtinguishWith(&v, ACTION_NEWLIST, s, OEFire::AGENT_FOAM_B, 5.0f);

    GameObjectList fl = Game::GetGameObjects("ff_1");
    fl.GetObject(0)->PushActionExtinguish(ACTION_NEWLIST, h, 20.0f);

    return 42;
}

int CheckDetached()
{
    GameObjectList all = Game::GetGameObjects();
    return all.GetNumObjects();
}
)";

    auto sid = host->load_source("Scripts/Game/Mission/bridge_test.script", script);
    REQUIRE(sid);
    auto res = host->call_function(*sid, "TestFiresAndObjects");
    REQUIRE(res);
    REQUIRE(std::holds_alternative<std::int64_t>(*res));
    CHECK(std::get<std::int64_t>(*res) == 42);

    // Bridge state effects reflected directly in Simulation:
    CHECK(sim.fire().params().agents_enabled == doctest::Approx(1.0f));
    CHECK_FALSE(sim.fire().is_live(elec));
    CHECK_FALSE(sim.fire().is_live(gas));
    CHECK(sim.fire().is_burning(house));
    CHECK(sim.fire().is_burning(petrol));

    // Stepping simulation executes the FoamB cannon & firefighter hose actions pushed from script.
    for (int i = 0; i < 1400; ++i) {
        sim.tick();
    }
    CHECK_FALSE(sim.fire().is_burning(petrol));
    CHECK_FALSE(sim.fire().is_burning(house));
    CHECK_FALSE(sim.fire().is_smouldering(house));

    // Unused warnings avoid
    (void)car;
    (void)ff;
    (void)civ;

    // Detaching simulation leaves script queries safely returning empty/0.
    host->set_simulation(nullptr);
    auto det = host->call_function(*sid, "CheckDetached");
    REQUIRE(det);
    CHECK(std::get<std::int64_t>(*det) == 0);
}

TEST_CASE("script: repair checks reach on arrival and keeps partial progress") {
    Simulation sim(make_bridge_setup());
    const ObjectId car = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car.e4p", "engine", {100, 0, 0}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Person, "ff.e4p", "mechanic", {}, 0, kNoPlayer});
    vfs::Vfs vfs;
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    const auto sid = (*host)->load_source("repair.script", R"(
void Start()
{
    VehicleList cars("engine");
    PersonList people("mechanic");
    Vehicle car(cars.GetVehicle(0));
    Person worker(people.GetPerson(0));
    car.SetMaxEnergy(200);
    car.SetEnergy(100);
    car.SetSmokeLevelDuration(60);
    car.SetSmoking(true);
    worker.PushActionWait(ACTION_NEWLIST, 2.0f);
    worker.PushActionRepair(ACTION_APPEND, &car);
}
)");
    REQUIRE(sid);
    REQUIRE((*host)->call_function(*sid, "Start"));
    const auto run = [&](float seconds) {
        for (int i = 0; i < static_cast<int>(seconds / sim.dt()); ++i) sim.tick();
    };
    run(1);
    CHECK(sim.fire().is_smoking(car));
    CHECK(sim.fire().energy(car) == 100);
    SUBCASE("vehicle moved away before work began") {
        sim.execute(cmd::SetPosition{car, {2000, 0, 0}});
        run(3);
        CHECK(sim.fire().energy(car) == 100);
    }
    SUBCASE("moving away during work preserves only the completed repair") {
        run(2);
        const float partial = sim.fire().energy(car);
        CHECK(partial > 100);
        CHECK(partial < 200);
        sim.execute(cmd::SetPosition{car, {2000, 0, 0}});
        run(4);
        CHECK(sim.fire().energy(car) == partial);
    }
    SUBCASE("scripted repair with empty hands returns no free case") {
        run(8);
        CHECK(sim.fire().energy(car) == 200);
        CHECK_FALSE(sim.fire().is_smoking(car));
        CHECK(sim.equipment(sim.world().find_by_name("mechanic")) == 0);
    }
    SUBCASE("vehicle lost its remaining energy") {
        run(2);
        sim.execute(cmd::SetFireValue{car, {}, FireValue::Energy, 0});
        run(2);
        CHECK(sim.fire().energy(car) == 0);
    }
    (*host)->set_simulation(nullptr);
}

TEST_CASE("script: fire setters ignore non-finite values") {
    Simulation sim(make_bridge_setup());
    sim.execute(cmd::Spawn{ObjectKind::OpenHouse, "oh.e4p", "h1", {0, 0, 0}, 0, PlayerId{1}});
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car.e4p", "eng", {300, 0, 0}, 0, PlayerId{1}});

    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("fire_nan.script", R"(
int Check(float bad)
{
    GameObject *h = Game::GetGameObjects("h1").GetObject(0);
    FireObject f = h->GetFireChild(0);
    f.SetTemperature(50.0f);
    f.SetEnergy(0.75f);
    f.SetTemperature(bad);
    f.SetEnergy(bad);
    if (f.GetEnergy() < 0.74f || f.GetEnergy() > 0.76f) return -1;

    Vehicle v(Game::GetGameObjects("eng").GetObject(0));
    v.SetMaxEnergy(200.0f);
    v.SetEnergy(150.0f);
    v.SetSmokeLevelDuration(8.0f);
    v.SetMaxEnergy(bad);
    v.SetEnergy(bad);
    v.SetSmokeLevelDuration(bad);
    if (v.GetMaxEnergy() != 200.0f) return -2;
    if (v.GetEnergy() != 150.0f) return -3;
    if (v.GetSmokeLevelDuration() != 8.0f) return -4;
    return 1;
}
)");
    REQUIRE(sid);
    for (double bad : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
        const Value args[] = {Value{bad}};
        auto r = host.call_function(*sid, "Check", args);
        REQUIRE(r);
        CHECK(std::get<std::int64_t>(*r) == 1);
    }
    host.set_simulation(nullptr);
}

TEST_CASE("script: water stream widths and cooling an unlit target with a monitor") {
    auto setup = make_bridge_setup();
    auto& tlf = setup.units["tlf.e4p"];
    tlf.type = 8; // VT_FIREFIGHTERS_TLF
    tlf.mover_class = model::MoverClass::Car;
    Simulation sim(setup);
    const auto truck = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "tlf.e4p", "monitor", {}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car.e4p", "target", {1000, 0, 0}, 0, kNoPlayer});
    vfs::Vfs vfs;
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    auto sid = (*host)->load_source("monitor.script", R"(
int Spray() {
    Vehicle v(Game::GetGameObjects("monitor").GetObject(0));
    Vehicle t(Game::GetGameObjects("target").GetObject(0));
    t.SetWaterStreamStartWidth(2.f);
    if (t.GetWaterStreamStartWidth() != -1 || t.GetWaterStreamEndWidth() != -1) return -1;
    v.SetWaterStreamStartWidth(4.f);
    v.SetWaterStreamEndWidth(18.f);
    if (v.GetWaterStreamStartWidth() != 4 || v.GetWaterStreamEndWidth() != 18) return -2;
    v.PushActionCannonExtinguish(ACTION_NEWLIST, &t, 100.f, true);
    return 1;
}
)");
    REQUIRE_MESSAGE(sid, sid.error().message);
    const auto r = (*host)->call_function(*sid, "Spray");
    REQUIRE(r);
    REQUIRE(std::get<std::int64_t>(*r) == 1);
    sim.tick();
    const auto* mover = sim.world().mover(truck);
    REQUIRE(mover);
    REQUIRE_FALSE(mover->actions.empty());
    CHECK(mover->actions.front().type == Action::Type::Cool);
    Snapshot frame;
    sim.write_snapshot(frame);
    REQUIRE(frame.agent_jets.size() == 1);
    const auto& jet = frame.agent_jets.front();
    CHECK(jet.start_width == 4);
    CHECK(jet.end_width == 18);
    CHECK_FALSE(jet.hits_fire);
    CHECK(jet.flow == doctest::Approx(sim.fire().original() ? 100 * sim.fire().params().legacy_flow_per_energy
                                                            : 4 * sim.fire().params().legacy_cannon_flow));
    (*host)->set_simulation(nullptr);
}
