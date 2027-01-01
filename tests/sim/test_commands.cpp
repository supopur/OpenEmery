#include "oe/sim/commands.hpp"

#include <set>
#include <doctest/doctest.h>

#include <limits>

using namespace oe::sim;

namespace {

CommandMessage round_trip(const CommandMessage& m) {
    oe::Bytes bytes;
    encode(m, bytes);
    oe::ByteReader r(bytes);
    auto back = decode(r);
    REQUIRE_MESSAGE(back.ok(), (back.ok() ? "" : back.error().message));
    CHECK(r.at_end());
    return *back;
}

} // namespace

TEST_CASE("sim commands: entered house preserves adjacent IDs above float precision") {
    const ObjectId house{16'777'217};
    const auto back = round_trip({kSystemPlayer, cmd::SetPersonBehaviour{
        ObjectId{1}, cmd::BehaviourSetting::EnteredHouse, 0, false, {}, house}});
    CHECK(back.command.get<cmd::SetPersonBehaviour>().house == house);
}

TEST_CASE("sim commands: every command survives encode and decode") {
    std::vector<Command> all = {
        cmd::MoveTo{ObjectId{7}, {1.5f, -2, 3}, ActionInsert::Append, true},
        cmd::MoveTo{ObjectId{7}, {11, 12, 13}, ActionInsert::NewList, false, 777},
        cmd::MoveTo{ObjectId{7}, {4, 5, 6}, ActionInsert::Insert, false, 0, ObjectId{987}},
        cmd::FollowPath{ObjectId{8}, "traffic_car04", ActionInsert::NewList},
        cmd::Wait{ObjectId{9}, 2.5f, ActionInsert::InsertAfterFirst},
        cmd::Wait{ObjectId{9}, 0, ActionInsert::Append, cmd::WaitKind::Nop},
        cmd::Wait{ObjectId{9}, 2, ActionInsert::Append, cmd::WaitKind::DogDig},
        cmd::Wait{ObjectId{9}, 5, ActionInsert::Append, cmd::WaitKind::Scout},
        cmd::DeleteOwner{ObjectId{9}, ActionInsert::Append, 2.5f},
        cmd::Release{ObjectId{10}, ActionInsert::Insert, true},
        cmd::RotateTarget{ObjectId{10}, ObjectId{12}, {0, 0, -1.92f}, 1, ActionInsert::Append},
        cmd::TurnTo{ObjectId{10}, {4, 5, 6}, ActionInsert::Insert},
        cmd::EnterVehicle{ObjectId{11}, ObjectId{12}, ActionInsert::ReplaceFirst},
        cmd::LeaveVehicle{ObjectId{11}, ActionInsert::InsertBeforeLast},
        cmd::ClearActions{ObjectId{13}},
        cmd::SetPosition{ObjectId{14}, {7, 8, 9}},
        cmd::SetHeading{ObjectId{15}, 1.25f},
        cmd::SetMaxSpeed{ObjectId{16}, 300},
        cmd::SetHidden{ObjectId{17}, true},
        cmd::SetCommandable{ObjectId{18}, false},
        cmd::SetOwner{ObjectId{19}, PlayerId{3}},
        cmd::Spawn{
            ObjectKind::Vehicle, "mod:Prototypes/Vehicles/rtw.e4p", "RTW 1", {1, 2, 3}, 0.5f, PlayerId{2}},
        cmd::Remove{ObjectId{20}},
        cmd::SetResponse{ObjectId{21}, Response::LightsAndSiren},
        cmd::Flee{ObjectId{22}, {10, 20, 0}, 500, ActionInsert::Insert},
        cmd::MoveGroup{{ObjectId{1}, ObjectId{2}, ObjectId{3}}, {9, 9, 0}, ActionInsert::NewList},
        cmd::Ignite{ObjectId{23}, FireId{4}, 120.5f},
        cmd::StopBurning{ObjectId{24}, FireId{}},
        cmd::ExtinguishAll{},
        cmd::Extinguish{ObjectId{25}, FireId{2}, Agent::FoamB, 12.5f, ObjectId{26}},
        cmd::Explode{ObjectId{27}, 3500},
        cmd::ExplodeAt{{1, 2, 3}, 1000, 700},
        cmd::SetFireValue{ObjectId{28}, FireId{9}, FireValue::Class, 2},
        cmd::SetFireValue{ObjectId{28}, {}, FireValue::DestroyVehicle, 0},
        cmd::SetFireValue{ObjectId{28}, {}, FireValue::DamageVehicle, 50},
        cmd::SetFireMaterial{FireId{9}, "Wood"},
        cmd::SetHeldInput{cmd::SetHeldInput::left_button},
        cmd::SetWind{{0, 1, 0}, 6.5f},
        cmd::SetFireParam{"agent.water_jet.solid", 0.9f},
        cmd::SetRule{"combat.zone_damage.head", 6.5f},
        cmd::ExtinguishAction{ObjectId{29},
                              ObjectId{30},
                              FireId{},
                              {5, 6, 7},
                              Agent::Powder,
                              ExtinguishMode::Cannon,
                              25,
                              ActionInsert::NewList},
        cmd::ReceivePersonEnergy{ObjectId{31}, false, 50.0f},
        cmd::AssignCommand{ObjectId{32}, "DummyHasWarningLights"},
        cmd::RemoveCommand{ObjectId{33}, "VcmdAlarm"},
        cmd::EnableCommand{ObjectId{34}, "Extinguish", false},
        cmd::DisableAllCommands{ObjectId{35}},
        cmd::FlyTo{ObjectId{132}, {100, 200, 0}, true, 1.5f, ActionInsert::Append},
        cmd::EnterHouse{ObjectId{133}, ObjectId{134}, ActionInsert::Append},
        cmd::LeaveHouse{ObjectId{133}, ObjectId{134}, ActionInsert::NewList},
        cmd::PutInVehicle{ObjectId{135}, ObjectId{136}, ObjectId{137}, ActionInsert::Append},
        cmd::ReturnToBase{ObjectId{138}, ActionInsert::NewList},
        cmd::DeleteOwner{ObjectId{139}, ActionInsert::Append},
        cmd::SwitchAnim{ObjectId{140}, "kneeldown", ActionInsert::Insert},
        cmd::SwitchAnim{ObjectId{140}, "usescissors", ActionInsert::Append, 7.0f}, // InterruptAnim
        cmd::PlaceInRightHand{ObjectId{141}, "Equipment/Besen.v3o"},
        cmd::SetGameSpeed{2.0f},
        cmd::SetMoney{75000},
        cmd::AddMoney{-1250},
        cmd::SetGroup{3, {ObjectId{232}, ObjectId{233}}},
        cmd::GetEquipment{ObjectId{240}, ObjectId{241}, 256, ActionInsert::Append},
        cmd::RemoveEquipment{ObjectId{240}, ActionInsert::NewList},
        cmd::SetEquipment{ObjectId{240}, 0x80000000u},
        cmd::UseEquipment{ObjectId{240}, ObjectId{242}, -3, {1, 2, 3}, 10, ActionInsert::Append},
        cmd::CheckFreeConnector{ObjectId{240}, ObjectId{241}, ActionInsert::Append},
        cmd::ConnectHose{ObjectId{240}, ObjectId{242}, 2},
        cmd::DisconnectHose{ObjectId{240}},
        cmd::MoveWithHose{ObjectId{240}, {4, 5, 6}, ActionInsert::NewList},
        cmd::CoolAction{ObjectId{240}, ObjectId{243}, Agent::WaterSpray, ExtinguishMode::Hand, 3.3f,
                        ActionInsert::Append},
        cmd::TurnBase{ObjectId{244}, {7, 8, 9}, ActionInsert::NewList},
        cmd::SetObjectFlags{ObjectId{245}, 0x80080000u},
        cmd::HurtPerson{ObjectId{340}, InjuryReason::Shot, 250},
        cmd::InjurePerson{ObjectId{341}, InjuryReason::Energy},
        cmd::KillPerson{ObjectId{342}, InjuryReason::Fire},
        cmd::SetPersonValue{ObjectId{343}, PersonValue::MedicalLifeGain, 12.5f},
        cmd::Contaminate{ObjectId{344}, cmd::ContaminationKind::Chemical, true},
        cmd::Heal{ObjectId{345}, ObjectId{346}, true, ActionInsert::Append},
        cmd::Lift{ObjectId{347}, ObjectId{348}, ActionInsert::InsertAfterFirst},
        cmd::UnloadPerson{ObjectId{349}, ActionInsert::NewList},
        cmd::SetUserData{ObjectId{350}, -42},
        cmd::AddPassenger{ObjectId{351}, ObjectId{352}},
        cmd::SetSelected{ObjectId{353}, true},
        cmd::SetSelectable{ObjectId{354}, false},
        cmd::SetObjectsSelectable{false},
        cmd::SetFirePosition{FireId{12}, {10.5f, 20.5f, 30.5f}},
        cmd::SetTimeOfDay{43215.5f},
        cmd::ChangePrototype{ObjectId{360}, "mod:Prototypes/x.e4p"},
        cmd::ChangeModel{ObjectId{361}, "mod:Models/y.v3o"},
        cmd::SetMaxPassengers{ObjectId{362}, 6, true},
        cmd::SetMaxTransports{ObjectId{363}, 2, false},
        cmd::RemovePassenger{ObjectId{364}, ObjectId{365}},
        cmd::AddTransport{ObjectId{366}, ObjectId{367}},
        cmd::RemoveTransport{ObjectId{368}, ObjectId{369}},
        cmd::SetEnclosedPerson{ObjectId{370}, ObjectId{371}},
        cmd::RemoveEnclosedPerson{ObjectId{372}},

        cmd::ExecuteCommand{ObjectId{3},
                            "Extinguish",
                            ObjectId{4},
                            FireId{5},
                            {1.5f, 2.5f, 3.5f},
                            true,
                            7,
                            false,
                            ActionInsert::Insert},

        cmd::SetHouseState{ObjectId{300}, 2, true, false},
        cmd::ShowCeiling{ObjectId{301}, false},
        cmd::Arrest{ObjectId{380}, ObjectId{381}, true, ActionInsert::Append, true},
        cmd::Release{ObjectId{382}, ActionInsert::NewList},
        cmd::SetPersonResistance{ObjectId{380}, InjuryReason::Fire, 0.25f},
        cmd::AttachObject{ObjectId{381}, ObjectId{382}, true},
        cmd::CallDog{ObjectId{383}, ObjectId{384}, ActionInsert::Append},
        cmd::DogSearch{ObjectId{385}, ActionInsert::NewList},
        cmd::SetCarried{ObjectId{386}, ObjectId{387}, true},
        cmd::SetPersonBehaviour{ObjectId{302}, cmd::BehaviourSetting::EscapePath, 2.5f, true, "Escape_1"},
        cmd::StopMovement{ObjectId{303}},
        cmd::PushOrder{ObjectId{310},
                       OrderKind::Tag,
                       ObjectId{311},
                       {1, 2, 3},
                       4.5f,
                       2,
                       true,
                       false,
                       "stopped",
                       ActionInsert::Append},
        cmd::PushCustomAction{ObjectId{312}, 2, "splint", ObjectId{313}, 4.5f, "treatinjured1", 60, "OnSplint",
                              7, ActionInsert::Append},
        cmd::FinishCustomAction{ObjectId{314}},

        cmd::EquipWeapon{ObjectId{400}, false, ActionInsert::Append},
        cmd::Shoot{ObjectId{401}, ObjectId{402}, ActionInsert::Insert},
        cmd::FistFight{ObjectId{403}, ObjectId{404}, true, ActionInsert::NewList},
        cmd::ThrowAction{ObjectId{405}, {1, 2, 3}, ThrowKind::Molotov, 1500, 250, ActionInsert::Append},
        cmd::AimAction{ObjectId{406}, true, ActionInsert::NewList},
        cmd::SetCombat{ObjectId{407}, CombatValue::PrimaryTarget, 2.5f, ObjectId{408}},
        cmd::SetLight{ObjectId{409}, LightKind::Blinker, 3},
        cmd::LightOnAction{ObjectId{410}, false, ActionInsert::Insert},
        cmd::SetLightEnabled{ObjectId{411}, 7, false},
        cmd::SetDayCycle{64800, 25200},
        cmd::SetObjectAnimation{ObjectId{410}, cmd::AnimOp::SetTime, "rotation", 1.5f, false},
        cmd::SetChildEnabled{ObjectId{411}, "smoke", true},
        cmd::PlayDoorAnimation{ObjectId{412}, "type:2", false, 0.75f, ObjectId{413}},
        cmd::SetTrainWaggon{ObjectId{409}, ObjectId{410}, true},

        cmd::PushLadder{
            ObjectId{410}, LadderOp::Install, ObjectId{411}, {1, 2, 3}, 4, true, ActionInsert::Append},
        cmd::WaterAirAction{ObjectId{410}, WaterAirKind::LiftWithRope, ObjectId{411}, 5.5f,
                            ActionInsert::Append},
        cmd::WaterAirAction{ObjectId{413}, WaterAirKind::CrossBridge, {}, 0, ActionInsert::Append, 70000001},
        cmd::SetWaterAir{ObjectId{412}, WaterAirValue::Floatage, 0.75f},

        cmd::SetPhysics{ObjectId{500}, PhysicsValue::Velocity, 1.5f, {1, 2, 3}},
        cmd::ApplyForce{ObjectId{501}, {1, 2, 3}, {4, 5, 6}, true},
        cmd::ExplosionForce{ObjectId{502}, 1500, 900},
        cmd::SetVehicleBody{ObjectId{505}, 180, 83, 62.5f, 1400, 22, 11},
        cmd::LaunchVehicle{ObjectId{506}, 868},
        cmd::SetVehicleGrip{ObjectId{507}, 640, 1000},
        cmd::SetVehicleHandling{ObjectId{507}, HandlingValue::TurningRadius, 300},
        cmd::ReleaseVehicleBody{ObjectId{508}},
        cmd::DentVehicle{ObjectId{505}, {1, 2, 3}, {0, -1, 0}, 24.5f},
        cmd::RepairVehicle{ObjectId{506}},
        cmd::ThrowDebris{ObjectId{507}, {4, 5, 6}, {0, 0, 1}, 300},
        cmd::PlaceEffect{5, ObjectId{507}, {4, 5, 6}, {0.5f, 0.25f, 1}, true, 80, 0.5f, 3},
        cmd::ChangeEffect{7, 2, {0.1f, 0.2f, 0.3f}},
        cmd::StopEffect{7, ObjectId{507}},
        cmd::SwitchParticles{ObjectId{507}, false},
        cmd::SetInterface{PlayerId{2}, 3, false, 7, true},
        cmd::HoseOrder{HoseOperation::SetSegment, 4, 2, ObjectId{507}, {1, 2, 3}, {4, 5, 6}, "valve", 0.5f, true},
        cmd::FreeEnclosedPerson{ObjectId{508}},
        cmd::JoinScene{ObjectId{509}, "door_removal", ObjectId{510}},
        cmd::CancelScene{ObjectId{511}},
        cmd::SetTrafficEnabled{true},
        cmd::CloseRoad{1, {1, 2, 3}, {4, 5, 6}, 0, 1},
        cmd::OpenRoad{1},
        cmd::SetSignalPhase{0, 1, 20},
        cmd::SetSignalMode{0, 2},
        cmd::SetPathOnFinishDeleteObject{4, true},
        cmd::SetMoverClass{ObjectId{122}, 1},
        cmd::RemoveFromRouter{ObjectId{32}},
        cmd::SetDaySpeed{2.5f},
        cmd::HealPerson{ObjectId{343}, 18.5f},
        cmd::SetCurrentPathSpeed{ObjectId{82}, 125.0f, -5.0f},
        cmd::SetPathPaused{ObjectId{82}, true},
        cmd::SetAreaTerrain{8, "wood"},
        cmd::CreateArea{"cordon", true, {1, 2, 3}, {}, 50.0f},
        cmd::RemoveArea{"cordon"},
        cmd::CreatePath{"beat"},
        cmd::AddPathPoint{"beat", {4, 5, 6}},
        cmd::SetPathLoop{"beat", true},
        cmd::RemovePath{"beat"},
        cmd::CreateSpawner{"cars", "beat", 12.5f, 3},
        cmd::AddSpawnPrototype{"cars", "mod:Prototypes/car.e4p", 2.0f},
        cmd::SetSpawnerInterval{"cars", 4.0f},
        cmd::SetSpawnerLimit{"cars", 2},
        cmd::RemoveSpawner{"cars"},
        cmd::SetSpawnPointEnabled{"east", true},
        cmd::WaterOrder{},
        cmd::AerialOrder{ObjectId{415}, ObjectId{416}, PlayerId{3}, "aim", {100, 200, 300}},
        cmd::PlaySound{"mod:Audio/FX/a.wav", {1, 2, 3}, true, true, 2.5f, ObjectId{503}},
        cmd::StopSound{7},
        cmd::MoveSound{7, {4, 5, 6}, cmd::SoundLoop::Once},
        cmd::AttachSound{ObjectId{504}, 7, false},
        cmd::SetSoundVolume{7, 0.5f},
        cmd::ShowMessage{MessageKind::HintWindow, ObjectId{505}, "text", 3.0f, {1, 0.5f, 0}},
        cmd::SetRotation{ObjectId{506}, {0, 1, 0}, {-1, 0, 0}, {0, 0, 1}},
        cmd::ShowHide{ObjectId{507}, true, ActionInsert::Append},
        cmd::SetCameraLimit{true, 2500},
        cmd::SetCamera{{1, 2, 3}},
        cmd::ReportCamera{{4, 5, 6}, {0, 1, 0}},
        cmd::SetVehicleRole{ObjectId{364}, 19},
        cmd::Pursue{ObjectId{365}, ObjectId{366}, ActionInsert::Append},
        cmd::SetObjectPath{ObjectId{367}, "carescapepath01"},
        cmd::Escape{ObjectId{368}, 45.0f, ActionInsert::Append},
        cmd::SetData{DataOwner::of(ObjectId{369}), "bferf.fms", data_string("on the way")},
        cmd::RemoveData{DataOwner::of(ObjectId{370}), "bferf.fms"},
        cmd::AddData{DataOwner::of(ObjectId{371}), "kh.count", -3},
        cmd::SetDataPrivate{"kh.cause"},
        cmd::AddTag{ObjectId{372}, "kh.medic"},
        cmd::RemoveTag{ObjectId{373}, "kh.medic"},
        cmd::StartTimer{3, "Watch::OnTick", ObjectId{374}, -7, 2.5f, -1, true},
        cmd::CancelTimer{12},
        cmd::CancelObjectTimers{ObjectId{375}},
        cmd::SetTimerPaused{13, false},
        cmd::SubscribeEvent{2, "FireStarted", "OnFire", ObjectId{376}, "mod.tag"},
        cmd::UnsubscribeEvent{14},
        cmd::RaiseEvent{"mod.custom", ObjectId{377}, ObjectId{378}, 11, 22, 1.5f, "hi", 0.5f},
        cmd::JoinPlayer{PlayerId{2}, "Jana"},
        cmd::LeavePlayer{PlayerId{3}},
        cmd::SetEventFrequency{0.5f},
        cmd::SetHook{3, HookKind::Order, "OnOrder"},
        cmd::ClearHook{3, HookKind::Damage, "OnDamage"},
        cmd::ShowFreeplayEvent{"fp_event_key", oe::Vec3{1.0f, 2.0f, 3.0f}, "EFPRandomFire", 40},
        cmd::FinishFreeplayEvent{5, false, 30},
        cmd::SetLightGroup{ObjectId{379}, "stage3", true},
        cmd::SetBeacon{ObjectId{380}, "roof", BeaconOp::Sweep, -45, 45},
        cmd::SetLightSync{ObjectId{381}, false},
        cmd::AddMissionObjective{"EXTINGUISH_FIRES", "c", "h", true},
        cmd::RemoveMissionObjective{"EXTINGUISH_FIRES"},
        cmd::RemoveAllMissionObjectives{},
        cmd::SetMissionObjectiveState{"EXTINGUISH_FIRES", true, false},
        cmd::StartMissionTimer{"t1", 5.0f, true, false},
        cmd::StopMissionTimer{"t1"},
        cmd::SetMissionTimerPaused{"t1", true},
        cmd::StartMissionCountdown{120},
        cmd::StopMissionCountdown{},
        cmd::SetMissionCountdownColor{{1.0f, 0.2f, 0.1f}},
        cmd::IncMissionCounter{"Injured Persons", 2},
        cmd::SetMissionCounter{"Dead Persons", 3},
        cmd::SetWaitingPointActive{"boatpoint", false},
        cmd::HitchVehicle{ObjectId{77}, ObjectId{79}, {-8, 0, 0}, {2, 0, 0}, -45, 70, true},
        cmd::SetHitchAxle{ObjectId{79}, -3.5f},
        cmd::SetLiquidActive{"floodplain", false},
        cmd::SetChildTransform{ObjectId{42}, "display", {1, 2, 3}, {4, 5, 6}},
        cmd::SetAtmosphere{0.5f, {1, 0, 0}, true},
        cmd::FlashNow{false},
        cmd::MissionInput{true, 2, 24, PlayerId{1}},
        cmd::SetHighlight{ObjectId{401}, true},
        cmd::SetMessageGroup{"second", ObjectId{31}, true},
        cmd::ContaminationArea{ObjectId{402}, cmd::ContaminationKind::Biological, 175, cmd::AreaOperation::Check},
        cmd::Expose{ObjectId{403}, cmd::ContaminationKind::Atomic},
        cmd::ContaminationByObject{ObjectId{405}, ObjectId{406}, cmd::ContaminationKind::Chemical, 75},
        cmd::SetTriggerActive{"alarm_terrorists", false},
        cmd::SetMissionCommentPlaying{40},
        cmd::SetMissionActive{false},
        cmd::ResetMissionCounters{},
        cmd::PauseMissionCountdown{false},
        cmd::ModifyMissionTimer{"t1", -2.5f},
        cmd::SetMissionCutscene{true, PlayerId{2}, false},
        cmd::SetMissionBlackBars{false},
        cmd::EndMission{2, "ID_REASON", "ID_COMMENT", 3.5f},
        cmd::SetMissionUpdateOnPause{false},
        cmd::AnnounceSquadArrival{ObjectId{382}},
        cmd::SetWeather{"light rain"},
        cmd::EndFreeplay{},
        cmd::CameraMove{{1, 2, 3}, {0, 1, 0}, 3.0f, false, true, PlayerId{2}},
        cmd::CameraFollow{ObjectId{383}, ObjectId{384}, {0, 0, 5}, PlayerId{3}},
        cmd::CameraSpin{-0.2f, 10.0f},
        cmd::CameraShake{2.0f, 1.5f},
        cmd::CameraShakeEnabled{false},
        cmd::CameraLock{5, true},
        cmd::InvertWheel{1, false, PlayerId{2}},
        cmd::SetCameraPitchLimit{true, 60.0f},
        cmd::PlayMusic{"7", 0.3f},
        cmd::SetMusicLevel{0.6f},
        cmd::SetAmbientVolume{"river01", 0.0f, true},
        cmd::CreateWidget{2, 1, "OnUi", 7, PlayerId{3}, ObjectId{382},
                          oe::model::Widget{0, 0, oe::model::WidgetKind::Checkbox,
                                            oe::model::UiAnchor::BottomRight, 1, -2, 3, 4, 5, true, true,
                                            true, 0.5f, -1, "Sirens", "All of them", "icon", {}}},
        cmd::SetWidget{9, oe::model::WidgetProperty::Height, -1, 0.25f, "x"},
        cmd::SetWidgetItem{9, oe::model::WidgetItemOp::Remove, 2, "a", "b", -3},
        cmd::BindKey{3, "radio", "Ctrl+K", "Radio", "OnRadio"},
        cmd::UnbindKey{"radio"},
        cmd::KeyPress{"radio"},
        cmd::DestroyWidget{9, 0},
        cmd::UiInput{9, oe::model::UiInputKind::Text, 3, "a b"},
        cmd::SetUiField{9, "units", 12, {"name", oe::model::UiValueType::Text, 0, 0.0f, "RTW 1"}},
        cmd::RemoveUiRows{9, "units", 12, true},
        cmd::SetUiAction{9, "dispatch", "OnDispatch"},
        cmd::SendUiNote{9, PlayerId{2}, 5, false, "", "Taken", 3},
        cmd::UiAction{9, 5, "dispatch", {{"unit", oe::model::UiValueType::Int, 12, 0.0f, ""},
                                         {"speed", oe::model::UiValueType::Float, 0, 1.5f, ""}}},
        cmd::RegisterCallout{2, "TrashFire", "fire", 1.5f, 3},
        cmd::SetCalloutRule{CalloutRule::Interval, "fire", 4, 10.0f, 20.0f, 2},
        cmd::StartCallout{"TrashFire"},
        cmd::SetCallout{5, CalloutValue::Hide, ObjectId{383}, oe::Vec3{1.0f, 2.0f, 3.0f}, "Title", -5, 1.5f,
                        2.5f},
        cmd::AddObjective{5, ObjectiveKind::Arrest, ObjectId{384}, 12.0f, "catch"},
        cmd::CompleteObjective{8, false},
        cmd::SetMenuPause{true},
        cmd::SetWeatherTarget{kWeatherRain | kWeatherWind, WeatherValues{0.5f, 0.25f, 1.0f, -3.0f, 4.0f}, 12.5f},
        cmd::MoveToPoint{ObjectId{508}, ObjectId{509}, 18.75f, ActionInsert::Insert},
        cmd::SetArrestValue{ObjectId{510}, ArrestValue::GiveUp, 2.5f},
        cmd::SetCrowd{4, cmd::CrowdOp::Create, ObjectId{512}, 0.5f, 3, true, oe::Vec3{1.0f, 2.0f, 3.0f}},
        cmd::SetFleet{Fleet{true, 35, {FleetUnit{"RW", 3, 0, 15000, 7500}, FleetUnit{"LPF", 0, 0, 30000, 15000}}}},
        cmd::BuyUnit{"LPF"},
        cmd::SellUnit{"RW"},
        cmd::SetFleetOwned{"RW", 4},
        cmd::SetFleetPrice{"RW", 100, 50},
        cmd::SetUnitAvailable{"RW", false},
        cmd::SetProfileData{"kh", "kh.score", data_int(5)},
        cmd::RemoveProfileData{"kh", "kh.score"},
        cmd::DeployUnit{"RW", ObjectId{511}},
        cmd::SetLook{"grade.saturation", 0.5f, 0.25f, -1.0f, 3.0f, true},
    };
    // Every kind of command once at least (SwitchAnim is there twice, as SwitchAnim and InterruptAnim).
    std::set<std::size_t> kinds;
    for (const auto& c : all) {
        kinds.insert(c.index());
    }
    REQUIRE(kinds.size() == Command::kCount);
    for (const auto& c : all) {
        CAPTURE(describe(c));
        const CommandMessage m{PlayerId{42}, c};
        const CommandMessage back = round_trip(m);
        CHECK(back.issuer == m.issuer);
        CHECK(back.command.index() == c.index());
        CHECK(describe(back.command) == describe(c));
        // Encoding the decoded message gives the same bytes.
        oe::Bytes a, b;
        encode(m, a);
        encode(back, b);
        CHECK(a == b);
    }
}

TEST_CASE("sim commands: a stream of several messages decodes in order") {
    oe::Bytes bytes;
    encode({kSystemPlayer, cmd::Wait{ObjectId{1}, 1}}, bytes);
    encode({PlayerId{5}, cmd::Remove{ObjectId{2}}}, bytes);
    oe::ByteReader r(bytes);
    auto a = decode(r);
    auto b = decode(r);
    REQUIRE(a.ok());
    REQUIRE(b.ok());
    CHECK(a->command.holds<cmd::Wait>());
    CHECK(b->command.get<cmd::Remove>().object == ObjectId{2});
    CHECK(b->issuer == PlayerId{5});
    CHECK(r.at_end());
}

TEST_CASE("sim commands: bad input is refused, never read out of bounds") {
    oe::Bytes good;
    encode({PlayerId{1}, cmd::Spawn{ObjectKind::Person, "p.e4p", "n", {1, 2, 3}, 0, PlayerId{1}}}, good);
    // Every truncation fails cleanly.
    for (std::size_t n = 0; n < good.size(); ++n) {
        oe::Bytes cut(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(n));
        oe::ByteReader r(cut);
        CHECK_FALSE(decode(r).ok());
    }
    SUBCASE("unknown type") {
        oe::Bytes b = {200, 0, 0, 0, 0};
        oe::ByteReader r(b);
        CHECK_FALSE(decode(r).ok());
    }
    SUBCASE("enum out of range") {
        oe::Bytes b;
        encode({PlayerId{1}, cmd::MoveTo{ObjectId{1}, {}, ActionInsert::Append}}, b);
        b.back() = 9; // the insert mode
        oe::ByteReader r(b);
        CHECK_FALSE(decode(r).ok());
    }
    SUBCASE("not a finite number") {
        oe::Bytes b;
        encode({PlayerId{1}, cmd::Wait{ObjectId{1}, std::numeric_limits<float>::infinity()}}, b);
        oe::ByteReader r(b);
        CHECK_FALSE(decode(r).ok());
    }
    SUBCASE("huge string") {
        oe::Bytes b = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0xff, 0xff, 0xff, 0x7f};
        oe::ByteReader r(b);
        CHECK_FALSE(decode(r).ok());
    }
}

TEST_CASE("sim commands: SetTrafficEnabled round-trips and describes") {
    oe::Bytes buf;
    encode({kSystemPlayer, cmd::SetTrafficEnabled{false}}, buf);
    encode({kSystemPlayer, cmd::SetTrafficEnabled{true}}, buf);
    oe::ByteReader r(buf);
    auto a = decode(r);
    auto b = decode(r);
    REQUIRE(a.ok());
    REQUIRE(b.ok());
    CHECK(r.at_end());
    CHECK(a->command.get<cmd::SetTrafficEnabled>().enabled == false);
    CHECK(b->command.get<cmd::SetTrafficEnabled>().enabled == true);
    CHECK(describe(a->command) == "SetTrafficEnabled off");
    CHECK(describe(b->command) == "SetTrafficEnabled on");
}

TEST_CASE("sim commands: path options and map targets round trip") {
    const cmd::PathOptions options{125, cmd::PathDirection::Backward, 2};
    const auto follow = round_trip({kSystemPlayer, cmd::FollowPath{ObjectId{8}, "a", ActionInsert::Append, options}});
    const auto set = round_trip({kSystemPlayer, cmd::SetObjectPath{ObjectId{8}, "a", options}});
    for (const auto& saved : {follow.command.get<cmd::FollowPath>().options,
                              set.command.get<cmd::SetObjectPath>().options}) {
        CHECK(saved.id == 2);
        CHECK(saved.speed == 125);
        CHECK(saved.direction == cmd::PathDirection::Backward);
    }
    cmd::ExecuteCommand command;
    command.object = ObjectId{8};
    command.command = "test";
    command.map_target = {cmd::MapTarget::Kind::Spawn, 6};
    const auto back = round_trip({kSystemPlayer, command});
    const auto target = back.command.get<cmd::ExecuteCommand>().map_target;
    CHECK(target.kind == cmd::MapTarget::Kind::Spawn);
    CHECK(target.index == 6);
}

TEST_CASE("sim commands: every type of a data value survives encode and decode") {
    const DataValue values[] = {data_int(-7),         data_float(1.25f),
                                data_bool(true),      data_bool(false),
                                data_string(""),      data_string("Gr\xc3\xbc" "n"),
                                data_vector({1, -2, 3}), data_object(ObjectId{12})};
    for (const DataValue& v : values) {
        CAPTURE(data_text(v));
        const CommandMessage back =
            round_trip({kSystemPlayer, cmd::SetData{DataOwner::of(ObjectId{4}), "a.b", v}});
        const auto& set = back.command.get<cmd::SetData>();
        CHECK(set.owner == DataOwner::of(ObjectId{4}));
        CHECK(set.key == "a.b");
        CHECK(set.value == v);
    }
    // Every scope of an owner.
    for (const DataOwner owner : {DataOwner::global(), DataOwner::player(PlayerId{63}), DataOwner::area(1)}) {
        const CommandMessage back = round_trip({kSystemPlayer, cmd::AddData{owner, "a.b", 5}});
        CHECK(back.command.get<cmd::AddData>().owner == owner);
    }
    // A type or a scope that does not exist is refused.
    oe::Bytes bytes;
    encode({kSystemPlayer, cmd::SetData{DataOwner::of(ObjectId{4}), "a", data_int(1)}}, bytes);
    oe::Bytes bad_scope = bytes;
    bad_scope[6] = kDataScopeCount; // after the two bytes of the type and the issuer
    oe::ByteReader r1(bad_scope);
    CHECK_FALSE(decode(r1).ok());
    oe::Bytes bad_type = bytes;
    bad_type[bytes.size() - 5] = kDataTypeCount; // before the four bytes of the int
    oe::ByteReader r2(bad_type);
    CHECK_FALSE(decode(r2).ok());
}
