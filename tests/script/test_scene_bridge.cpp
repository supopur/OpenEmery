// OpenEmery's OEScene (joint scenes on vehicles) from a script against a bound
// oe::sim::Simulation. Calls every function of api/openemery/scene.json.
#include "oe/model/scene.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <variant>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* prototype, const char* name, Vec3 at) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, prototype, name, at, 0, PlayerId{1}});
    return id;
}

// Two firefighters cut the door off and lay it down.
model::SceneDef door_scene() {
    model::SceneDef def;
    def.name = "door_removal";
    def.roles = {{"cut1", model::kEquipShears, {5, 45, 0}, true}, {"cut2", model::kEquipShears, {-45, 45, 0}, true}};
    def.parts = {{"door", model::ScenePart::Kind::Door, {}, 0.66f}};
    model::ScenePhase cut;
    cut.name = "cut";
    cut.seconds = 1;
    cut.clips = {"usescissors", "usescissors"};
    model::ScenePhase lay;
    lay.name = "lay";
    lay.seconds = 1;
    lay.clips = {"putheavyobj", "putheavyobj"};
    lay.part = 0;
    lay.has_to = true;
    lay.to = {0, 80, 0};
    lay.lay = true;
    def.phases = {cut, lay};
    return def;
}

const char* kScript = R"(
int NoScenes()
{
    GameObjectList lc("car"); GameObject *Car = lc.GetObject(0);
    GameObjectList lp("ff1"); Person P(lp.GetObject(0));
    if (OEScene::Has("door_removal") || OEScene::Has(NULL)) return 1;
    if (OEScene::CanJoin("door_removal", Car, &P) || OEScene::Join("door_removal", Car, &P)) return 2;
    return 0;
}

int Join()
{
    GameObjectList lc("car"); GameObject *Car = lc.GetObject(0);
    GameObjectList lp("ff1"); Person P(lp.GetObject(0));
    GameObjectList lq("ff2"); Person Q(lq.GetObject(0));
    int mask = 0;
    if (OEScene::Has("door_removal") && !OEScene::Has("other")) mask |= 1;
    if (OEScene::CanJoin("door_removal", Car, &P) && !OEScene::CanJoin("other", Car, &P)) mask |= 2;
    if (!OEScene::IsRunning(Car) && OEScene::GetPhase(Car) == -1 && !OEScene::Cancel(Car)) mask |= 4;
    if (OEScene::Join("door_removal", Car, &P) && OEScene::Join("door_removal", Car, &Q)) mask |= 8;
    if (OEScene::IsRunning(Car) && OEScene::GetPhase(Car) == 0) mask |= 16;
    if (!OEScene::IsDone(Car, "door_removal") && !OEScene::HasPartRemoved(Car, "door")) mask |= 32;
    return mask;
}

int Cancel()
{
    GameObjectList lc("car"); GameObject *Car = lc.GetObject(0);
    if (!OEScene::Cancel(Car)) return 1;
    return OEScene::IsRunning(Car) ? 2 : 0;
}

int Done()
{
    GameObjectList lc("car"); GameObject *Car = lc.GetObject(0);
    int mask = 0;
    if (OEScene::IsDone(Car, "door_removal")) mask |= 1;
    if (OEScene::HasPartRemoved(Car, "door") && !OEScene::HasPartRemoved(Car, "roof")
        && !OEScene::HasPartRemoved(Car, NULL)) mask |= 2;
    if (!OEScene::IsRunning(Car)) mask |= 4;
    return mask;
}

int Nulls()
{
    GameObjectList lc("car"); GameObject *Car = lc.GetObject(0);
    GameObjectList ln("nobody"); GameObject *Gone = ln.GetObject(0);
    GameObject *None = NULL;
    Person *Nobody = NULL;
    if (OEScene::CanJoin("door_removal", None, Nobody) || OEScene::Join("door_removal", Car, Nobody)) return 1;
    if (OEScene::Join(NULL, Gone, Nobody) || OEScene::Cancel(None) || OEScene::Cancel(Gone)) return 2;
    if (OEScene::IsRunning(None) || OEScene::IsDone(None, "door_removal") || OEScene::IsDone(Car, NULL)) return 3;
    if (OEScene::GetPhase(None) != -1 || OEScene::HasPartRemoved(None, "door")) return 4;
    return 0;
}
)";

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

} // namespace

TEST_CASE("script: OEScene joins, cancels and finishes a scene on a car") {
    SimSetup setup;
    model::UnitPrototype car;
    model::UnitDoor door{{0, -40, 50}, model::DoorUse::Person, false};
    door.id = 5;
    car.doors = {door};
    setup.units["car.e4p"] = car;
    setup.vehicle_sizes["car.e4p"] = {180, 80};
    Simulation sim(setup);
    const ObjectId vehicle = spawn(sim, ObjectKind::Vehicle, "car.e4p", "car", {0, 0, 0});
    const ObjectId ff1 = spawn(sim, ObjectKind::Person, "ff.e4p", "ff1", {100, -150, 0});
    const ObjectId ff2 = spawn(sim, ObjectKind::Person, "ff.e4p", "ff2", {-100, -150, 0});
    sim.execute(cmd::SetEquipment{ff1, model::kEquipShears});
    sim.execute(cmd::SetEquipment{ff2, model::kEquipShears});
    REQUIRE(sim.world().exists(vehicle));

    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto script = host.load_source("scene.script", kScript);
    REQUIRE(script);

    CHECK(call_int(host, *script, "NoScenes") == 0);
    sim.set_scenes({door_scene()});
    CHECK(call_int(host, *script, "Join") == 63);
    CHECK(call_int(host, *script, "Cancel") == 0);
    CHECK(call_int(host, *script, "Join") == 63);
    for (int i = 0; i < static_cast<int>(30.0f / sim.dt()) && !sim.scene_done(vehicle, "door_removal"); ++i) {
        sim.tick();
    }
    CHECK(call_int(host, *script, "Done") == 7);
    CHECK(call_int(host, *script, "Nulls") == 0);
    host.set_simulation(nullptr);
}
