// Legacy Mission:: API and MissionScript callbacks (OnTimer, OnTrigger, OnCountDownEnded)
// and Game:: trigger queries against oe::sim::Simulation.
#include "../sim/sim_test_maps.hpp"

#include "oe/model/controls.hpp"
#include "oe/script/legacy_command_dispatch.hpp"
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

int call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn, {});
    REQUIRE_MESSAGE(r, r.error().message);
    return static_cast<int>(std::get<std::int64_t>(*r));
}

} // namespace

TEST_CASE("script: mission counter overrides drive person command availability") {
    Simulation sim(SimSetup{});
    sim.execute(cmd::SetMissionActive{true});
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "medic", {}, 0, kHostPlayer});
    vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    LegacyScriptHost& host = **created;
    host.set_simulation(&sim);
    auto sid = host.load_source("counter.script", R"(
int Override()
{
    if (!Game::ExistsNonInjuredPerson() || Game::ExistsInjuredPerson()) return -1;
    if (Mission::DecCounter("Dead witnesses", 2) != -2) return -2;
    if (Mission::IncCounter("Dead witnesses") != -1) return -3;
    Mission::SetCounter("Injured Persons", 1);
    Mission::SetCounter("Drowning", 1);
    Mission::SetCounter("Wounded Squads", 1);
    Mission::SetCounter("Free rescue dogs", 1);
    Mission::SetCounter("Askable Persons", 1);
    if (Game::ExistsNonInjuredPerson() || !Game::ExistsInjuredPerson()) return -4;
    if (!Game::ExistsDrowningPerson() || !Game::ExistsWoundedSquad()) return -5;
    if (!Game::ExistsFreeRescueDog() || !Game::ExistsAskablePerson()) return -6;
    return 1;
}

int Recount()
{
    if (Mission::GetCounter("Dead witnesses") != -1) return -1;
    if (!Game::ExistsNonInjuredPerson() || Game::ExistsInjuredPerson()) return -2;
    if (Game::ExistsDrowningPerson() || Game::ExistsWoundedSquad()) return -3;
    if (Game::ExistsFreeRescueDog() || Game::ExistsAskablePerson()) return -4;
    return 1;
}
)");
    REQUIRE_MESSAGE(sid, sid.error().message);
    CHECK(call_int(host, *sid, "Override") == 1);
    sim.tick();
    CHECK(call_int(host, *sid, "Recount") == 1);
}

TEST_CASE("script: Mission:: API, triggers, and MissionScript callbacks") {
    model::Map map = test::flat_map();
    model::MapEntity trig;
    trig.kind = model::MapEntityKind::Trigger;
    trig.name = "zone_1";
    trig.area = model::MapPolygon{{{-50, -50, 0}, {50, -50, 0}, {50, 50, 0}, {-50, 50, 0}}, {}, {}};
    map.entities.push_back(trig);

    Simulation sim(map, SimSetup{});
    const ObjectId unit = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "p", "Unit1", {200, 0, 0}, 0, kHostPlayer});
    sim.tick();

    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    sim.execute(cmd::SetMissionActive{true});

    const char* source = R"(
int CheckPendingPerson(Person *p) { return p->IsValid() ? 1 : 0; }
int g_scene_updates = 0;
int Scenes() { return g_scene_updates; }
int NextScenePhase() { return Mission::StartSingleTimer("phase", 0.1f, true) ? 1 : 0; }
int g_timers = 0;
int g_triggers = 0;
int g_countdowns = 0;
int g_injured = 0;
int g_skipped = 0;
int g_done = 0;
bool g_finish = false;

object TestMission : MissionScript
{
    bool OnCheckSendToTarget(Vector *point)
    {
        return point->x <= 150.0f;
    }
    bool OnUnitSelected(GameObject *candidate)
    {
        return !candidate->HasName("Unit1");
    }
    void UpdateCutScene() { g_scene_updates++; }
    void OnTimer(const char *Name, float Time)
    {
        g_timers++;
    }

    void OnTrigger(const char *Name, Actor *Triggerer)
    {
        if (Triggerer != NULL && Triggerer->IsValid()) {
            g_triggers++;
        }
    }

    void OnCountDownEnded()
    {
        g_countdowns++;
    }

    void OnPersonInjured(Person *Injured)
    {
        if (Injured && Injured->IsValid()) g_injured++;
    }

    ActionCallbackResult OnPreAction(const char *Action, ActionCallback *Data)
    {
        if (Action == "EActionWait" && Data->Owner->GetID() != 0) {
            g_skipped++;
            return ACTION_SKIP;
        }
        return ACTION_CONTINUE;
    }

    void OnPostAction(const char *Action, ActionCallback *Data)
    {
        if (Action == "EActionMove") g_done++;
    }

    MissionState GetMissionState()
    {
        if (g_finish) return MISSION_FAILED;
        return MISSION_RUNNING;
    }

    const char *GetFailReason() { return "too slow"; }
    const char *GetFailComment() { return "ID_FAIL"; }
};

bool CheckResult(float score, const char *a, const char *b)
{
    const char *first = Mission::GetDefaultCommentForEfficiency(score);
    const char *second = Mission::GetDefaultCommentForEfficiency(score);
    if (StrCompare(first, a) == 0) return StrCompare(second, b) == 0;
    return StrCompare(first, b) == 0 && StrCompare(second, a) == 0;
}

int Setup()
{
    if (!Game::IsMission()) return 0;
    if (!CheckResult(0.9f, "SUPERV_RES01A", "SUPERV_RES01B")) return 0;
    if (!CheckResult(0.7f, "SUPERV_RES02A", "SUPERV_RES02B")) return 0;
    if (!CheckResult(0.5f, "SUPERV_RES03A", "SUPERV_RES03B")) return 0;
    if (!CheckResult(0.3f, "SUPERV_RES04A", "SUPERV_RES04B")) return 0;
    if (!CheckResult(0.299f, "SUPERV_RES05A", "SUPERV_RES05B")) return 0;

    Game::SetGameSpeed(0.75f);
    Mission::SetMoney(5000);
    if (Mission::GetMoneyLeft() != 5000) return 0;

    // No retreat is needed until a squad enters the forbidden area.
    if (Mission::HasObjective("RETREAT") || !Mission::IsObjectiveAccomplished("RETREAT")) return 0;
    Mission::AddObjective("RETREAT");
    if (Mission::IsObjectiveAccomplished("RETREAT")) return 0;
    Mission::RemoveObjective("RETREAT");
    if (!Mission::IsObjectiveAccomplished("RETREAT")) return 0;
    Mission::AddObjective("OBJ1", "c1", "h1");
    if (!Mission::HasObjective("OBJ1") || Mission::AllObjectivesAccomplished()) return 0;
    Mission::SetObjectiveAccomplished("OBJ1", true);
    if (!Mission::IsObjectiveAccomplished("OBJ1") || !Mission::AllObjectivesAccomplished()) return 0;

    Mission::PlayComment("ID_COMM");
    if (!Mission::IsCommentPlaying()) return 0;
    Mission::PlayHint("ID_HINT");

    Mission::StartSingleTimer("t1", 0.10f);
    Mission::StartSingleTimer("paused", 0.10f, true);
    Mission::PauseTimer("paused");
    if (!Mission::StopTimer("absent") || Mission::ModifyTimeOut("absent", 1.f) != -1.f) return 0;
    if (!Mission::TimerIsStarted("t1")) return 0;

    Mission::SetCountDownColor(1.0f, 0.5f, 0.0f);
    Mission::StartCountDown(1);

    Mission::IncCounter("Injured Persons", 2);
    if (Mission::GetCounter("Injured Persons") != 2) return 0;

    if (!Game::IsInTrigger("zone_1", Vector(0.0f, 0.0f, 0.0f))) return 0;
    if (Game::IsSquadInTrigger("zone_1")) return 0;
    return 1;
}

int CheckTriggerAfterMove()
{
    GameObjectList list;
    Game::CollectObstaclesOnTrigger("zone_1", list);
    if (list.GetNumObjects() != 1) return 0;
    if (!Game::IsSquadInTrigger("zone_1")) return 0;
    Game::DeactivateTrigger("zone_1");
    ActorList gates = Game::GetActors("zone_1");
    if (gates.GetNumActors() != 1 || Game::GetNumActors(ACTOR_TRIGGER) != 1) return 0;
    Actor *gate = gates.GetActor(0);
    if (!gate->IsValid() || gate->GetType() != ACTOR_TRIGGER) return 0;
    Actor saved = Game::GetActor(gate->GetID());
    if (!saved.HasName("zone_1") || !Game::IsInTrigger("zone_1", saved.GetPosition())) return 0;
    GameObjectList occupants;
    Game::CollectObstaclesOnTrigger("zone_1", occupants);
    if (occupants.GetNumObjects() != 1) return 0;
    if (!Game::IsInTrigger("zone_1", Vector(0.0f, 0.0f, 0.0f))) return 0;
    Game::ActivateTrigger("zone_1");
    return Game::IsInTrigger("zone_1", Vector(0.0f, 0.0f, 0.0f)) ? 1 : 0;
}

int GetTimers() { return g_timers; }
int Steps() { return Game::GetTick() == Game::GetPhysicsStep() ? Game::GetPhysicsStep() : -1; }
int GetTriggers() { return g_triggers; }
int GetCountdowns() { return g_countdowns; }
int GetInjured() { return g_injured; }
int GetSkipped() { return g_skipped; }
int GetDone() { return g_done; }
int Finish() { g_finish = true; return 1; }

int Order()
{
    GameObjectList l = Game::GetGameObjects("Unit1");
    l.GetObject(0)->PushActionWait(ACTION_NEWLIST, 100.0f);
    l.GetObject(0)->PushActionMove(ACTION_APPEND, Vector(300.0f, 0.0f, 0.0f));
    return 1;
}

int Queries()
{
    if (Mission::IsDefaultLogicNegative() || !Mission::IsDefaultLogicPositive()) return 0;
    if (Mission::GetNumObjectivesAccomplished() != 1) return 0;
    Camera::SetMinCamZ(300.f);
    Camera::SetMaxCamZ(1500.f);
    Mission::StartCutScene(false);
    if (Camera::GetMinCamZ() != 100.f || Camera::GetMaxCamZ() != 100000.f) return 0;
    Mission::EndCutScene(false);
    if (Camera::GetMinCamZ() != 300.f || Camera::GetMaxCamZ() != 1500.f) return 0;
    Mission::StartCutScene(true);
    if (!Mission::IsCutSceneRunning()) return 0;
    Mission::EndCutScene(true, 0.5f);
    Mission::StartSingleTimer("t2", 10.0f);
    if (Mission::ModifyTimeOut("t2", 5.0f) < 14.0f) return 0;
    Mission::StopTimer("t2");
    Mission::DecCounter("Injured Persons", 1);
    Mission::ResetCounters();
    return 1;
}
)";

    auto sid = host.load_source("mission_test.script", source);
    REQUIRE_MESSAGE(sid, sid.error().message);
    CHECK(check_send_to_target({150, 0, 0}));
    CHECK_FALSE(check_send_to_target({151, 0, 0}));
    // A mission may ask IsValid on zeroed or reused member storage before CINT
    // has constructed the Person. The dictionary must not issue a virtual call.
    std::uintptr_t pending[4]{};
    const Value args[] = {ObjectRef{"Person", pending}};
    const auto valid = host.call_function(*sid, "CheckPendingPerson", args);
    REQUIRE(valid);
    CHECK(std::get<std::int64_t>(*valid) == 0);
    pending[0] = 0x41414141u;
    const auto stale = host.call_function(*sid, "CheckPendingPerson", args);
    REQUIRE(stale);
    CHECK(std::get<std::int64_t>(*stale) == 0);
    CHECK(call_int(host, *sid, "Setup") == 1);

    sim.execute({kHostPlayer, cmd::SetSelected{unit, true}});
    CHECK(sim.mission_calls_made(MissionCall::Kind::UnitSelected) == 1);
    CHECK_FALSE(sim.is_selected(unit, kHostPlayer));
    CHECK(sim.game_speed() == doctest::Approx(0.75));
    sim.execute(cmd::SetMissionCutscene{true});

    // A one-shot started in the scene advances its next phase. Timers started
    // before it keep their remaining time and any explicit pause.
    REQUIRE(call_int(host, *sid, "NextScenePhase") == 1);
    sim.execute(cmd::SetPosition{unit, {0, 0, 0}});
    for (int i = 0; i < 20; ++i) {
        sim.tick();
    }

    CHECK(call_int(host, *sid, "Scenes") == 20);
    CHECK(call_int(host, *sid, "Steps") == 21);
    sim.execute(cmd::SetMissionCutscene{false});
    CHECK_FALSE(sim.is_mission_timer_started("phase"));
    CHECK(sim.is_mission_timer_started("t1"));
    CHECK(call_int(host, *sid, "GetTimers") == 1);
    CHECK(call_int(host, *sid, "GetTriggers") == 20);
    for (int i = 0; i < 2; ++i) {
        sim.tick();
    }
    CHECK(call_int(host, *sid, "GetTimers") == 2);
    CHECK(sim.is_mission_timer_started("paused"));
    CHECK(call_int(host, *sid, "GetCountdowns") == 1);
    CHECK(call_int(host, *sid, "CheckTriggerAfterMove") == 1);
    for (int i = 22; i < 69; ++i) sim.tick();
    CHECK(sim.is_comment_playing());
    sim.tick();
    CHECK_FALSE(sim.is_comment_playing());
    CHECK(call_int(host, *sid, "Queries") == 1);

    CHECK(call_int(host, *sid, "Order") == 1);
    for (int i = 0; i < 300; ++i) sim.tick();
    CHECK(call_int(host, *sid, "GetSkipped") == 1);
    CHECK(call_int(host, *sid, "GetDone") == 1);

    sim.execute(cmd::InjurePerson{unit, InjuryReason::Unknown});
    sim.tick();
    CHECK(call_int(host, *sid, "GetInjured") == 1);

    CHECK(call_int(host, *sid, "Finish") == 1);
    for (int i = 0; i < 20; ++i) sim.tick();
    CHECK(sim.mission_status().result == MissionResult::Failed);
    CHECK(sim.mission_status().fail_reason == "too slow");
    CHECK(sim.mission_status().comment == "ID_FAIL");

    host.set_simulation(nullptr);
}

TEST_CASE("script: Camera:: and Audio:: music ask the simulation, not a device") {
    SimSetup setup;
    setup.cameras.push_back({"cs1", {100, 200, 900}, 90.0f, 45.0f, 0.0f});
    Simulation sim(test::flat_map(), setup);
    const ObjectId unit = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "p", "Unit1", {200, 0, 0}, 0, kHostPlayer});
    sim.execute(cmd::SetMissionActive{true});

    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);

    const char* source = R"(
int g_finished = 0;

object CamMission : MissionScript
{
    void OnCameraTransitionFinished() { g_finished++; }
}

int Shots()
{
    Vector pos;
    float yaw, pitch, roll;
    Camera::GetTransition("CS1", pos, yaw, pitch, roll);
    if (pos.z < 899.0f || pos.z > 901.0f || yaw < 89.0f || yaw > 91.0f || pitch < 44.0f || pitch > 46.0f) return 0;
    Camera::StartTransition("cs1", 1.0f);
    if (!Camera::IsCameraTransitioning()) return 0;
    return 1;
}

int Back()
{
    if (Camera::IsCameraTransitioning()) return 0;
    float yaw, pitch, roll;
    Vector eye;
    Camera::Get(eye);
    if (eye.z < 899.0f || eye.z > 901.0f) return 0;
    Camera::GetRotation(yaw, pitch, roll);
    if (yaw < 89.0f || yaw > 91.0f || pitch < 44.0f || pitch > 46.0f) return 0;
    Camera::StartTransition(Vector(0.0f, 0.0f, 300.0f), 0.0f, 30.0f, 0.0f, 0.5f);
    return 1;
}

int Control()
{
    GameObjectList l = Game::GetGameObjects("Unit1");
    Vector offset;
    Camera::FollowTarget(l.GetObject(0), offset, true);
    Camera::Rotate(-10000, 0, 0, -10);
    Camera::DisableCameraXYMovement();
    Camera::LockCameraRotation();
    Camera::SetMinCamPitch(20.0f);
    Camera::SetShakingEnabled(false);
    Camera::StartCamShake(1.0f, 2.0f);
    if (!Camera::IsRotating()) return 0;
    Camera::LookAtPoint(Vector(1.0f, 0.0f, 0.0f), true, 0.0f, 1.0f);
    return 1;
}

int Sound()
{
    Audio::PlaySoundtrack("7", 0.0f);
    Audio::SetMusicLevel(0.4f);
    if (Audio::GetMusicLevel() < 0.39f || Audio::GetMusicLevel() > 0.41f) return 0;
    Game::SetAmbientSoundVolumeByName("river01", 0.0f);
    Game::StopAmbientSound("forest02");
    Mission::StartCutScene();
    Mission::EndCutScene(true, 2.0f);
    return 1;
}

int Target()
{
    OECamera::SetTargetPlayer(2);
    if (OECamera::GetTargetPlayer() != 2) return 0;
    Camera::LockCameraZoom();
    Camera::SetRotation(30.0f, 40.0f, 0.0f);
    OECamera::ClearTargetPlayer();
    return OECamera::GetTargetPlayer() == 1;
}

int Wheel()
{
    System::Execute("invertcontrol ui Mouse0.Z0+ on");
    System::Execute("invertcontrol Mouse0.Z0- on");
    System::Execute("invertcontrol ui Mouse0.Z0+ off");
    System::Execute("invertcontrol ui Keyboard0.W on");
    System::Execute("invertcontrol");
    System::Execute("nosuchcommand 1");
    System::Execute("");
    return 1;
}

int FollowInPlay()
{
    Camera::UnlockCameraMovement();
    Camera::UnlockCameraRotation();
    Camera::UnlockCameraZoom();
    GameObjectList l = Game::GetGameObjects("Unit1");
    Vector offset;
    Camera::FollowTarget(l.GetObject(0), offset, true);
    return 1;
}

int StopFollowing()
{
    Vector offset;
    Camera::FollowTarget(NULL, offset, true);
    return 1;
}

int Finished() { return g_finished; }
)";
    auto sid = host.load_source("camera_test.script", source);
    REQUIRE_MESSAGE(sid, sid.error().message);

    CHECK(call_int(host, *sid, "Shots") == 1);
    CHECK(sim.camera_moving());
    while (sim.time() < 1.5) {
        sim.tick();
    }
    CHECK(call_int(host, *sid, "Finished") == 1);
    CHECK(call_int(host, *sid, "Back") == 1);
    while (sim.time() < 3.0) {
        sim.tick();
    }
    CHECK(call_int(host, *sid, "Finished") == 2);

    CHECK(call_int(host, *sid, "Control") == 1);
    const model::ScriptCamera& camera = sim.script_camera();
    CHECK(camera.look_at == 0);
    CHECK((camera.locks & model::kCameraLockMove) != 0);
    CHECK((camera.locks & model::kCameraLockRotate) != 0);
    CHECK(camera.min_pitch == doctest::Approx(20.0f));
    CHECK(!camera.shake_enabled);
    CHECK(camera.shake_seconds == doctest::Approx(1.0f));
    CHECK(camera.shake_strength == doctest::Approx(2.0f));

    CHECK(call_int(host, *sid, "Sound") == 1);
    CHECK(sim.script_audio().soundtrack == "7");
    CHECK(sim.script_audio().ambient.size() == 2);
    CHECK(sim.script_camera().restore); // EndCutScene(true, ...) asked for the camera back
    (void)unit;

    // OECamera names the player a camera call acts on; the others keep their cameras.
    const std::uint8_t host_locks = sim.script_camera().locks;
    CHECK(call_int(host, *sid, "Target") == 1);
    sim.tick();
    const model::ScriptCamera& other = sim.script_camera_of(sim::PlayerId{2});
    CHECK((other.locks & model::kCameraLockZoom) != 0);
    CHECK(other.move > 0);
    CHECK(sim.script_camera().locks == host_locks);

    // Console lines: only the wheel can be inverted; what is not supported does nothing.
    CHECK(call_int(host, *sid, "Wheel") == 1);
    CHECK(sim.script_camera().inverted_wheel == model::kInvertWheelDown);
    CHECK(sim.script_camera_of(sim::PlayerId{2}).inverted_wheel == 0);

    // Following a unit needs no cut-scene: the player keeps turning and zooming.
    CHECK(call_int(host, *sid, "FollowInPlay") == 1);
    sim.tick();
    CHECK(sim.script_camera().follow == unit.value);
    CHECK(sim.script_camera().locks == 0);
    CHECK_FALSE(sim.script_camera().cutscene);
    CHECK(call_int(host, *sid, "StopFollowing") == 1);
    CHECK(sim.script_camera().follow == 0);
}

TEST_CASE("script: OnExplode can replace vehicle blasts and allow other objects in freeplay") {
    SimSetup setup;
    setup.freeplay = true;
    Simulation sim(setup);
    vfs::Vfs vfs;
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    const auto sid = (*host)->load_source("veto.script", R"(
object TestVeto : MissionScript
{
    bool OnExplode(GameObject *source)
    {
        Vehicle car(source);
        if (!car.IsValid()) return true;
        Mission::SetMoney(321);
        source->Explode();
        return false;
    }
};
)");
    REQUIRE_MESSAGE(sid, sid.error().message);
    const auto car = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "car", {}, 0, kNoPlayer});
    const auto box = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Object, "", "box", {2000, 0, 0}, 0, kNoPlayer});
    sim.execute(cmd::Explode{car});
    sim.execute(cmd::Explode{box});
    sim.tick();
    CHECK(sim.money() == 321);
    int blasts = 0;
    for (const auto& event : sim.events()) {
        if (const auto* blast = std::get_if<event::Exploded>(&event)) {
            CHECK(blast->object == box);
            ++blasts;
        }
    }
    CHECK(blasts == 1);
    sim.tick();
    CHECK(sim.mission_calls_made(MissionCall::Kind::Explode) == 2);
}

TEST_CASE("script: mission pre clear drops the list and post skip keeps the completed action") {
    Simulation sim(SimSetup{});
    const ObjectId unit = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "p", {}, 0, kHostPlayer});
    vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    LegacyScriptHost& host = **created;
    host.set_simulation(&sim);
    sim.execute(cmd::SetMissionActive{true});
    const auto sid = host.load_source("action_results.script", R"(
int g_pre = 0;
object ActionMission : MissionScript
{
    ActionCallbackResult OnPreAction(const char *Action, ActionCallback *Data)
    {
        g_pre++;
        if (g_pre == 2) return ACTION_CLEAR;
        return ACTION_CONTINUE;
    }
    ActionCallbackResult OnPostAction(const char *Action, ActionCallback *Data)
    {
        return ACTION_SKIP;
    }
};
)");
    REQUIRE(sid);
    sim.execute(cmd::Wait{unit, 0});
    sim.execute(cmd::Wait{unit, 10});
    sim.tick();
    CHECK(sim.world().mover(unit)->actions.size() == 2);
    sim.tick();
    CHECK(sim.world().mover(unit)->actions.empty());
    host.set_simulation(nullptr);
}

TEST_CASE("script: mission success replicates weighted efficiency even without a result comment") {
    model::Map map;
    map.legacy_scoring.valid = true;
    map.legacy_scoring.injuries = {0, 4, 1};
    Simulation sim(map, SimSetup{});
    vfs::Vfs files;
    auto created = LegacyScriptHost::create(files);
    REQUIRE(created);
    LegacyScriptHost& host = **created;
    host.set_simulation(&sim);
    sim.execute(cmd::SetMissionActive{true});
    sim.execute(cmd::IncMissionCounter{"Person injuries", 1});
    auto sid = host.load_source("rating.script", R"(
object RatingMission : MissionScript
{
    MissionState GetMissionState() { return MISSION_SUCCEEDED; }
    float GetRating() { return 0.8f; }
};
)");
    REQUIRE(sid);
    sim.tick();
    CHECK(sim.mission_status().result == MissionResult::Succeeded);
    CHECK(sim.mission_status().rating == doctest::Approx(0.6f));
}

TEST_CASE("script: mission rope override permits a roof pickup for one action") {
    SimSetup setup;
    auto& air = setup.units["heli"];
    air.type = 102;
    air.mover_class = model::MoverClass::Airplane;
    Simulation sim(setup);
    const auto& world = sim.world();
    const auto heli = world.next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "heli", "heli", {0, 0, 500}, 0, kHostPlayer});
    const auto engineer = world.next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "engineer", {}, 0, kHostPlayer});
    sim.execute(cmd::AssignCommand{engineer, "Repair"});
    sim.execute(cmd::AddPassenger{heli, engineer});
    REQUIRE(sim.has_engineer_on_board(heli));
    const auto house = world.next_id();
    sim.execute(cmd::Spawn{ObjectKind::OpenHouse, "", "house", {}, 0, kNoPlayer});
    const auto patient = world.next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "patient", {0, 0, 100}, 0, kNoPlayer});
    sim.execute(cmd::SetPersonBehaviour{patient, cmd::BehaviourSetting::EnteredHouse,
                                        0, false, {}, house});
    REQUIRE(world.mover(patient)->house == house);
    vfs::Vfs vfs;
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    sim.execute(cmd::SetMissionActive{true});
    auto sid = (*host)->load_source("roof.script", R"(
int attempts = 0;
int Attempts() { return attempts; }
object RoofMission : MissionScript
{
    ActionCallbackResult OnPreAction(const char *action, ActionCallback *data)
    {
        if (action == "EActionLiftWithRope") {
            int *allow = reinterpret_cast<int*>(data->Parameters[1].pValue);
            if (allow && *allow == 0) {
                ++attempts;
                if (attempts == 2) *allow = 1;
            }
        }
        return ACTION_CONTINUE;
    }
};
)");
    REQUIRE_MESSAGE(sid, sid.error().message);
    const auto lift = [&] {
        sim.execute(cmd::WaterAirAction{heli, WaterAirKind::LiftWithRope, patient});
        for (int i = 0; i < 80; ++i) sim.tick();
    };
    lift();
    CHECK(world.mover(patient)->house == house);
    CHECK_FALSE(world.mover(patient)->vehicle);
    lift();
    CHECK(call_int(**host, *sid, "Attempts") == 2);
    CHECK(world.mover(heli)->stretcher_patient == patient);
    CHECK(world.mover(patient)->vehicle == heli);
    CHECK_FALSE(world.mover(patient)->house);
    CHECK((world.flags(world.mover(patient)->slot) & kInHouse) == 0);
}

TEST_CASE("script: mission pre-actions can write through typed action parameters") {
    Simulation sim(SimSetup{});
    const auto actor = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "worker", "worker", {}, 0, kHostPlayer});
    const auto target = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "target", "target", {50, 0, 0}, 0, kNoPlayer});
    vfs::Vfs vfs;
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    sim.execute(cmd::SetMissionActive{true});
    auto sid = (*host)->load_source("action_params.script", R"(
int writes = 0;
int Writes() { return writes; }
object ParameterMission : MissionScript
{
    ActionCallbackResult OnPreAction(const char *action, ActionCallback *data)
    {
        if (action == "EActionUse") {
            float *time = reinterpret_cast<float*>(data->Parameters[2].pValue);
            if (time) {
                *time = 3.f;
                writes |= 1;
            }
            return ACTION_CONTINUE;
        }
        if (action == "EActionThrowStone") {
            char *activate = reinterpret_cast<char*>(data->Parameters[4].pValue);
            if (activate) {
                *activate = (char)1;
                writes |= 2;
            }
        }
        if (action == "EActionFistFight") {
            float *factor = reinterpret_cast<float*>(data->Parameters[1].pValue);
            if (factor) {
                *factor = 0.f;
                writes |= 4;
            }
        }
        if (action == "EActionLiftWithRope") {
            int *ignoreHouse = reinterpret_cast<int*>(data->Parameters[1].pValue);
            if (ignoreHouse) {
                *ignoreHouse = 1;
                writes |= 8;
            }
        }
        return ACTION_SKIP;
    }
    ActionCallbackResult OnAbortAction(const char *action, ActionCallback *data)
    {
        // Some mods write the duration here too: it must be storage, though nothing reads it.
        if (action == "EActionUse") {
            float *time = reinterpret_cast<float*>(data->Parameters[2].pValue);
            *time = 10.f;
            writes |= 16;
        }
        return ACTION_CONTINUE;
    }
};
)");
    REQUIRE_MESSAGE(sid, sid.error().message);
    sim.execute(cmd::WaterAirAction{actor, WaterAirKind::LiftWithRope, target});
    sim.tick();
    sim.execute(cmd::ThrowAction{actor, {}, ThrowKind::Stone});
    sim.tick();
    sim.execute(cmd::FistFight{actor, target});
    sim.tick();
    cmd::PushOrder use;
    use.object = actor;
    use.kind = OrderKind::Use;
    use.target = target;
    sim.execute(use);
    sim.tick();
    CHECK(call_int(**host, *sid, "Writes") == 15);
    for (int i = 0; i < 50; ++i) sim.tick();
    CHECK_FALSE(sim.world().mover(actor)->actions.empty());
    for (int i = 0; i < 15; ++i) sim.tick();
    CHECK(sim.world().mover(actor)->actions.empty());
    sim.execute(use);
    for (int i = 0; i < 3; ++i) sim.tick();
    sim.execute(cmd::ClearActions{actor});
    for (int i = 0; i < 3; ++i) sim.tick();
    CHECK(call_int(**host, *sid, "Writes") == 31);
    (*host)->set_simulation(nullptr);
}

TEST_CASE("script: mission turn callbacks keep the actor target only for actor turns") {
    Simulation sim(SimSetup{});
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "rescuer", {}, 0, kHostPlayer});
    const auto beam = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Object, "", "beam", {50, 0, 0}, 0, kNoPlayer});
    vfs::Vfs files;
    auto host = LegacyScriptHost::create(files);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    sim.execute(cmd::SetMissionActive{true});
    auto sid = (*host)->load_source("turn.script", R"(
int turns = 0;
int seen = -1;
int StartTurns()
{
    GameObjectList people = Game::GetGameObjects("rescuer");
    GameObjectList beams = Game::GetGameObjects("beam");
    people.GetObject(0)->PushActionTurnTo(ACTION_NEWLIST, beams.GetObject(0));
    people.GetObject(0)->PushActionTurnTo(ACTION_APPEND, Vector(50.f, 0.f, 0.f));
    return 0;
}
int Turns() { return turns; }
int Seen() { return seen; }
object TurnMission : MissionScript
{
    ActionCallbackResult OnPostAction(const char *action, ActionCallback *data)
    {
        if (action == "EActionTurnTo") {
            if (turns == 0) seen = data->Parameters[3].iValue;
            if (turns == 1 && data->Parameters[3].iValue != 0) seen = -1;
            turns++;
        }
        return ACTION_CONTINUE;
    }
};
)");
    REQUIRE_MESSAGE(sid, sid.error().message);
    CHECK(call_int(**host, *sid, "StartTurns") == 0);
    for (int i = 0; i < 40; ++i) sim.tick();
    CHECK(call_int(**host, *sid, "Turns") == 2);
    CHECK(call_int(**host, *sid, "Seen") == static_cast<int>(beam.value));
    (*host)->set_simulation(nullptr);
}

TEST_CASE("script: mission state survives a loop constructing each person from a list") {
    Simulation sim(SimSetup{});
    for (int i = 0; i < 4; ++i) {
        sim.execute(cmd::Spawn{ObjectKind::Person, "p", "crew", {}, 0, kNoPlayer});
    }
    vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    auto& host = **created;
    host.set_simulation(&sim);
    const auto sid = host.load_source("after_loop.script", R"(
class Flight
{
public:
    bool complete;
    Flight() { complete = false; }

    void MarkCrew()
    {
        GameObjectList crew("crew");
        for (int i = 0; i < crew.GetNumObjects(); ++i)
        {
            Person member(crew.GetObject(i));
            member.Injure(INJUREREASON_ENERGY);
        }
        complete = true;
    }

    bool AccountedFor(Person &candidate)
    {
        return candidate.IsInjured() || candidate.IsDead() || candidate.IsArrested();
    }
};

int CheckCrew()
{
    Flight flight;
    flight.MarkCrew();
    if (!flight.complete) return -1;
    GameObjectList group("crew");
    Person first(group.GetObject(0));
    if (flight.AccountedFor(first) && flight.complete && first.IsInjured()) return 1;
    return -2;
}
)");
    REQUIRE_MESSAGE(sid, sid.error().message);
    CHECK(call_int(host, *sid, "CheckCrew") == 1);
}

TEST_CASE("script: civilian trigger queries filter injury and classify vehicles by type") {
    auto map = test::flat_map();
    model::MapEntity trigger;
    trigger.kind = model::MapEntityKind::Trigger;
    trigger.name = "gate";
    trigger.area = model::MapPolygon{{{-300, -300, 0}, {300, -300, 0}, {300, 300, 0}, {-300, 300, 0}}, {}, {}};
    map.entities.push_back(trigger);
    Simulation sim(map, SimSetup{});
    const auto person = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "visitor", {}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "car", {}, 0, kHostPlayer});
    vfs::Vfs vfs;
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    auto sid = (*host)->load_source("gate.script", R"(
int Occupants()
{
    if (!Game::IsCivilianInTrigger("gate", ACTOR_PERSON, false)) return -1;
    if (!Game::IsCivilianInTrigger("gate", ACTOR_VEHICLE, true)) return -2;
    if (Game::IsSquadInTrigger("gate", ACTOR_VEHICLE)) return -3;
    return Game::IsCivilianInTrigger("gate", ACTOR_PERSON, true) ? 1 : 0;
}
)");
    REQUIRE(sid);
    CHECK(call_int(**host, *sid, "Occupants") == 0);
    sim.execute(cmd::InjurePerson{person, InjuryReason::Unknown});
    CHECK(call_int(**host, *sid, "Occupants") == 1);
}

TEST_CASE("script: witnesses distinguish inherited, empty, missing and available reply groups") {
    auto map = test::flat_map();
    map.groups = {{"public", {"first"}}, {"silent", {}}, {"local", {"second"}}};
    map.preset = "public";
    Simulation sim(map, SimSetup{});
    sim.execute(cmd::SetMissionActive{true});
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "visitor", {}, 0, kNoPlayer});
    vfs::Vfs vfs;
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    auto sid = (*host)->load_source("witness.script", R"(
int Witness()
{
    GameObjectList people("visitor");
    Person p(people.GetObject(0));
    if (!p.HasMsgGroup() || !p.CanBeAsked() || StrCompare(p.GetMessageGroup(), "") != 0) return -1;
    p.SetMessageGroup("silent");
    if (!p.HasMsgGroup() || p.CanBeAsked()) return -2;
    p.SetMessageGroup("");
    if (p.HasMsgGroup() || p.CanBeAsked()) return -3;
    p.SetMessageGroup("missing");
    if (!p.HasMsgGroup() || p.CanBeAsked()) return -4;
    p.SetMessageGroup("local");
    if (!p.CanBeAsked() || StrCompare(p.GetMessageGroup(), "local") != 0) return -5;
    Game::SetDefaultMessageGroup("silent");
    if (!p.CanBeAsked()) return -6;
    p.SetDefaultMessageGroup();
    if (!p.HasMsgGroup() || p.CanBeAsked() || StrCompare(p.GetMessageGroup(), "") != 0) return -7;
    Game::SetDefaultMessageGroup("public");
    if (p.CanBeAsked()) return -8;
    p.SetDefaultMessageGroup();
    return p.CanBeAsked() ? 1 : -9;
}
)");
    REQUIRE_MESSAGE(sid, sid.error().message);
    CHECK(call_int(**host, *sid, "Witness") == 1);
}
