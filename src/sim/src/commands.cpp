#include "oe/sim/commands.hpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <type_traits>

namespace oe::sim {
namespace {

constexpr std::uint32_t kMaxString = 4096;

// The fields of each command, listed once for writing and reading.
template <class A> void fields(A& a, cmd::MoveTo& c) {
    a(c.object, c.target, c.landing_stage, c.follow, c.keep_action, c.insert);
}
template <class A> void fields(A& a, cmd::FollowPath& c) {
    a(c.object, c.path, c.insert, c.options.speed, c.options.direction, c.options.id);
}
template <class A> void fields(A& a, cmd::Wait& c) {
    a(c.object, c.seconds, c.insert, c.kind, c.effect);
}
template <class A> void fields(A& a, cmd::TurnTo& c) {
    a(c.object, c.target, c.insert);
}
template <class A> void fields(A& a, cmd::RotateTarget& c) {
    a(c.object, c.target, c.radians, c.seconds, c.insert);
}
template <class A> void fields(A& a, cmd::MoveToPoint& c) {
    a(c.object, c.target, c.speed, c.insert);
}
template <class A> void fields(A& a, cmd::SetFleet& c) {
    a(c.fleet);
}
template <class A> void fields(A& a, cmd::BuyUnit& c) {
    a(c.unit);
}
template <class A> void fields(A& a, cmd::SellUnit& c) {
    a(c.unit);
}
template <class A> void fields(A& a, cmd::SetFleetOwned& c) {
    a(c.unit, c.count);
}
template <class A> void fields(A& a, cmd::SetFleetPrice& c) {
    a(c.unit, c.cost, c.sale);
}
template <class A> void fields(A& a, cmd::SetUnitAvailable& c) {
    a(c.unit, c.available);
}
template <class A> void fields(A& a, cmd::SetProfileData& c) {
    a(c.mod, c.key, c.value);
}
template <class A> void fields(A& a, cmd::RemoveProfileData& c) {
    a(c.mod, c.key);
}
template <class A> void fields(A& a, cmd::DeployUnit& c) {
    a(c.unit, c.object);
}
template <class A> void fields(A& a, cmd::SetCrowd& c) {
    a(c.crowd, c.op, c.person, c.value, c.count, c.flag, c.point);
}
template <class A> void fields(A& a, cmd::EnterVehicle& c) {
    a(c.person, c.vehicle, c.insert);
}
template <class A> void fields(A& a, cmd::LeaveVehicle& c) {
    a(c.person, c.insert);
}
template <class A> void fields(A& a, cmd::ClearActions& c) {
    a(c.object);
}
template <class A> void fields(A& a, cmd::SetPosition& c) {
    a(c.object, c.position);
}
template <class A> void fields(A& a, cmd::SetHeading& c) {
    a(c.object, c.heading);
}
template <class A> void fields(A& a, cmd::SetMaxSpeed& c) {
    a(c.object, c.speed);
}
template <class A> void fields(A& a, cmd::SetHidden& c) {
    a(c.object, c.hidden);
}
template <class A> void fields(A& a, cmd::SetCommandable& c) {
    a(c.object, c.commandable);
}
template <class A> void fields(A& a, cmd::SetOwner& c) {
    a(c.object, c.owner);
}
template <class A> void fields(A& a, cmd::Spawn& c) {
    a(c.kind, c.prototype, c.name, c.position, c.heading, c.owner, c.unplaced);
}
template <class A> void fields(A& a, cmd::Remove& c) {
    a(c.object);
}
template <class A> void fields(A& a, cmd::SetResponse& c) {
    a(c.object, c.response);
}
template <class A> void fields(A& a, cmd::Flee& c) {
    a(c.object, c.from, c.radius, c.insert);
}
template <class A> void fields(A& a, cmd::MoveGroup& c) {
    a(c.objects, c.target, c.insert);
}

template <class A> void fields(A& a, cmd::Ignite& c) {
    a(c.object, c.fire, c.heat);
}
template <class A> void fields(A& a, cmd::StopBurning& c) {
    a(c.object, c.fire);
}
template <class A> void fields(A&, cmd::ExtinguishAll&) {}
template <class A> void fields(A& a, cmd::Extinguish& c) {
    a(c.object, c.fire, c.agent, c.amount, c.by);
}
template <class A> void fields(A& a, cmd::Explode& c) {
    a(c.object, c.force);
}
template <class A> void fields(A& a, cmd::ExplodeAt& c) {
    a(c.position, c.force, c.radius);
}
template <class A> void fields(A& a, cmd::SetFireValue& c) {
    a(c.object, c.fire, c.what, c.value);
}
template <class A> void fields(A& a, cmd::SetFireMaterial& c) {
    a(c.fire, c.name);
}
template <class A> void fields(A& a, cmd::SetHeldInput& c) {
    a(c.bits);
}
template <class A> void fields(A& a, cmd::SetWind& c) {
    a(c.direction, c.speed);
}
template <class A> void fields(A& a, cmd::SetFireParam& c) {
    a(c.name, c.value);
}
template <class A> void fields(A& a, cmd::SetRule& c) {
    a(c.name, c.value);
}
template <class A> void fields(A& a, cmd::ExtinguishAction& c) {
    a(c.object, c.target, c.fire, c.point, c.agent, c.mode, c.rate, c.insert, c.plain_order, c.cool_target);
}
template <class A> void fields(A& a, cmd::AssignCommand& c) {
    a(c.object, c.name);
}
template <class A> void fields(A& a, cmd::RemoveCommand& c) {
    a(c.object, c.name);
}
template <class A> void fields(A& a, cmd::EnableCommand& c) {
    a(c.object, c.name, c.enabled);
}
template <class A> void fields(A& a, cmd::DisableAllCommands& c) {
    a(c.object);
}
template <class A> void fields(A& a, cmd::ReceivePersonEnergy& c) {
    a(c.person, c.is_water, c.amount);
}
template <class A> void fields(A& a, cmd::FlyTo& c) {
    a(c.object, c.target, c.land, c.heading, c.insert);
}
template <class A> void fields(A& a, cmd::EnterHouse& c) {
    a(c.person, c.house, c.insert);
}
template <class A> void fields(A& a, cmd::LeaveHouse& c) {
    a(c.person, c.house, c.insert);
}
template <class A> void fields(A& a, cmd::PutInVehicle& c) {
    a(c.object, c.vehicle, c.person, c.insert);
}
template <class A> void fields(A& a, cmd::ReturnToBase& c) {
    a(c.object, c.insert);
}
template <class A> void fields(A& a, cmd::DeleteOwner& c) {
    a(c.object, c.insert, c.delay);
}
template <class A> void fields(A& a, cmd::ShowHide& c) {
    a(c.object, c.hidden, c.insert);
}
template <class A> void fields(A& a, cmd::SetCameraLimit& c) {
    a(c.upper, c.z);
}
template <class A> void fields(A& a, cmd::SetCamera& c) {
    a(c.eye);
}
template <class A> void fields(A& a, cmd::ReportCamera& c) {
    a(c.eye, c.forward, c.up);
}
template <class A> void fields(A& a, cmd::AerialOrder& c) {
    a(c.vehicle, c.target, c.player.value, c.operation, c.point);
}
template <class A> void fields(A& a, cmd::WaterOrder& c) {
    a(c.operation, c.vehicle, c.person, c.player.value, c.name, c.position, c.port, c.heading, c.size, c.direction,
      c.capacity, c.foam, c.flow, c.pressure, c.spread, c.seconds, c.length, c.open, c.automatic, c.color);
}
template <class A> void fields(A& a, cmd::SwitchAnim& c) {
    a(c.object, c.animation, c.insert, c.duration);
}
template <class A> void fields(A& a, cmd::PlaceInRightHand& c) {
    a(c.person, c.model);
}
template <class A> void fields(A& a, cmd::SetGameSpeed& c) {
    a(c.speed);
}
template <class A> void fields(A& a, cmd::SetMoney& c) {
    a(c.amount);
}
template <class A> void fields(A& a, cmd::AddMoney& c) {
    a(c.amount);
}
template <class A> void fields(A& a, cmd::SetGroup& c) {
    a(c.group, c.objects);
}
template <class A> void fields(A& a, cmd::GetEquipment& c) {
    a(c.person, c.source, c.equipment, c.insert, c.scripted);
}
template <class A> void fields(A& a, cmd::RemoveEquipment& c) {
    a(c.person, c.insert);
}
template <class A> void fields(A& a, cmd::SetEquipment& c) {
    a(c.person, c.equipment);
}
template <class A> void fields(A& a, cmd::UseEquipment& c) {
    a(c.person, c.target, c.child, c.point, c.seconds, c.insert);
}
template <class A> void fields(A& a, cmd::CheckFreeConnector& c) {
    a(c.person, c.vehicle, c.insert);
}
template <class A> void fields(A& a, cmd::ConnectHose& c) {
    a(c.person, c.source, c.connector);
}
template <class A> void fields(A& a, cmd::DisconnectHose& c) {
    a(c.person);
}
template <class A> void fields(A& a, cmd::HoseOrder& c) {
    a(c.operation, c.hose, c.index, c.object, c.point, c.other, c.name, c.value, c.flag);
}
template <class A> void fields(A& a, cmd::MoveWithHose& c) {
    a(c.object, c.target, c.insert, c.keep_action);
}
template <class A> void fields(A& a, cmd::CoolAction& c) {
    a(c.object, c.target, c.agent, c.mode, c.rate, c.insert);
}
template <class A> void fields(A& a, cmd::TurnBase& c) {
    a(c.object, c.target, c.insert);
}
template <class A> void fields(A& a, cmd::SetObjectFlags& c) {
    a(c.object, c.flags);
}
template <class A> void fields(A& a, cmd::HurtPerson& c) {
    a(c.person, c.reason, c.amount);
}
template <class A> void fields(A& a, cmd::InjurePerson& c) {
    a(c.person, c.reason);
}
template <class A> void fields(A& a, cmd::KillPerson& c) {
    a(c.person, c.reason);
}
template <class A> void fields(A& a, cmd::SetPersonValue& c) {
    a(c.person, c.what, c.value);
}
template <class A> void fields(A& a, cmd::Contaminate& c) {
    a(c.person, c.kind, c.on);
}
template <class A> void fields(A& a, cmd::ContaminationArea& c) {
    a(c.source, c.kind, c.radius, c.operation);
}
template <class A> void fields(A& a, cmd::Expose& c) {
    a(c.person, c.kind);
}
template <class A> void fields(A& a, cmd::ContaminationByObject& c) {
    a(c.emitter, c.source, c.kind, c.radius, c.insert);
}
template <class A> void fields(A& a, cmd::Heal& c) {
    a(c.object, c.target, c.keep_alive, c.insert);
}
template <class A> void fields(A& a, cmd::Lift& c) {
    a(c.object, c.target, c.insert);
}
template <class A> void fields(A& a, cmd::UnloadPerson& c) {
    a(c.object, c.insert);
}
template <class A> void fields(A& a, cmd::AddPassenger& c) {
    a(c.vehicle, c.person);
}
template <class A> void fields(A& a, cmd::SetUserData& c) {
    a(c.object, c.value);
}
template <class A> void fields(A& a, cmd::SetSelected& c) {
    a(c.object, c.selected);
}
template <class A> void fields(A& a, cmd::SetSelectable& c) {
    a(c.object, c.selectable);
}
template <class A> void fields(A& a, cmd::SetObjectsSelectable& c) {
    a(c.selectable);
}
template <class A> void fields(A& a, cmd::SetFirePosition& c) {
    a(c.fire, c.position);
}
template <class A> void fields(A& a, cmd::SetHouseState& c) {
    a(c.object, c.door, c.open, c.locked);
}
template <class A> void fields(A& a, cmd::Arrest& c) {
    a(c.object, c.target, c.link_only, c.insert, c.fight);
}
template <class A> void fields(A& a, cmd::SetArrestValue& c) {
    a(c.person, c.what, c.value);
}
template <class A> void fields(A& a, cmd::Release& c) {
    a(c.object, c.insert, c.unfasten);
}
template <class A> void fields(A& a, cmd::ShowCeiling& c) {
    a(c.object, c.show, c.operate_entrance, c.close_now, c.op);
}
template <class A> void fields(A& a, cmd::SetPersonBehaviour& c) {
    a(c.person, c.what);
    if (c.what == cmd::BehaviourSetting::EnteredHouse) {
        a(c.house);
    } else {
        a(c.value, c.flag, c.text);
    }
}
template <class A> void fields(A& a, cmd::StopMovement& c) {
    a(c.object);
}
template <class A> void fields(A& a, cmd::SetTimeOfDay& c) {
    a(c.seconds);
}
template <class A> void fields(A& a, cmd::SetDaySpeed& c) {
    a(c.speed);
}
template <class A> void fields(A& a, cmd::SetMoverClass& c) {
    a(c.object, c.mover_class);
}
template <class A> void fields(A& a, cmd::SetAreaTerrain& c) {
    a(c.area, c.terrain);
}
template <class A> void fields(A& a, cmd::CreateArea& c) {
    a(c.name, c.circle, c.a, c.b, c.radius);
}
template <class A> void fields(A& a, cmd::RemoveArea& c) {
    a(c.name);
}
template <class A> void fields(A& a, cmd::CreatePath& c) {
    a(c.name);
}
template <class A> void fields(A& a, cmd::AddPathPoint& c) {
    a(c.name, c.point);
}
template <class A> void fields(A& a, cmd::SetPathLoop& c) {
    a(c.name, c.loop);
}
template <class A> void fields(A& a, cmd::RemovePath& c) {
    a(c.name);
}
template <class A> void fields(A& a, cmd::CreateSpawner& c) {
    a(c.name, c.path, c.interval, c.limit);
}
template <class A> void fields(A& a, cmd::AddSpawnPrototype& c) {
    a(c.name, c.prototype, c.weight);
}
template <class A> void fields(A& a, cmd::SetSpawnerInterval& c) {
    a(c.name, c.seconds);
}
template <class A> void fields(A& a, cmd::SetSpawnerLimit& c) {
    a(c.name, c.limit);
}
template <class A> void fields(A& a, cmd::RemoveSpawner& c) {
    a(c.name);
}
template <class A> void fields(A& a, cmd::SetDayCycle& c) {
    a(c.night_from, c.night_to);
}
template <class A> void fields(A& a, cmd::SetTrafficEnabled& c) {
    a(c.enabled);
}
template <class A> void fields(A& a, cmd::CloseRoad& c) {
    a(c.closure, c.from, c.to, c.radius, c.who);
}
template <class A> void fields(A& a, cmd::OpenRoad& c) {
    a(c.closure);
}
template <class A> void fields(A& a, cmd::SetSignalPhase& c) {
    a(c.signal, c.phase, c.seconds);
}
template <class A> void fields(A& a, cmd::SetSignalMode& c) {
    a(c.signal, c.mode);
}
template <class A> void fields(A& a, cmd::PlaySound& c) {
    a(c.path, c.position, c.positional, c.loop, c.length, c.object);
}
template <class A> void fields(A& a, cmd::StopSound& c) {
    a(c.sound);
}
template <class A> void fields(A& a, cmd::MoveSound& c) {
    a(c.sound, c.position, c.loop);
}
template <class A> void fields(A& a, cmd::AttachSound& c) {
    a(c.object, c.sound, c.attach);
}
template <class A> void fields(A& a, cmd::SetSoundVolume& c) {
    a(c.sound, c.volume);
}
template <class A> void fields(A& a, cmd::SetRotation& c) {
    a(c.object, c.row0, c.row1, c.row2);
}
template <class A> void fields(A& a, cmd::ShowMessage& c) {
    a(c.kind, c.object, c.text, c.duration, c.color);
}
template <class A> void fields(A& a, cmd::ChangePrototype& c) {
    a(c.object, c.prototype);
}
template <class A> void fields(A& a, cmd::ChangeModel& c) {
    a(c.object, c.model);
}
template <class A> void fields(A& a, cmd::SetMaxPassengers& c) {
    a(c.vehicle, c.max, c.force);
}
template <class A> void fields(A& a, cmd::SetMaxTransports& c) {
    a(c.vehicle, c.max, c.force);
}
template <class A> void fields(A& a, cmd::SetVehicleRole& c) {
    a(c.vehicle, c.type);
}
template <class A> void fields(A& a, cmd::Pursue& c) {
    a(c.object, c.target, c.insert);
}
template <class A> void fields(A& a, cmd::Escape& c) {
    a(c.object, c.seconds, c.insert);
}
template <class A> void fields(A& a, cmd::SetObjectPath& c) {
    a(c.object, c.path, c.options.speed, c.options.direction, c.options.id);
}
template <class A> void fields(A& a, cmd::RemoveFromRouter& c) {
    a(c.object);
}
template <class A> void fields(A& a, cmd::HealPerson& c) { a(c.person, c.amount); }
template <class A> void fields(A& a, cmd::SetCurrentPathSpeed& c) { a(c.object, c.speed, c.step); }
template <class A> void fields(A& a, cmd::SetPathPaused& c) {
    a(c.object, c.paused);
}
template <class A> void fields(A& a, cmd::SetSpawnPointEnabled& c) {
    a(c.name, c.enabled);
}
template <class A> void fields(A& a, cmd::SetPathOnFinishDeleteObject& c) {
    a(c.path_index, c.delete_on_finish);
}
template <class A> void fields(A& a, cmd::RemovePassenger& c) {
    a(c.vehicle, c.person);
}
template <class A> void fields(A& a, cmd::AddTransport& c) {
    a(c.vehicle, c.person);
}
template <class A> void fields(A& a, cmd::RemoveTransport& c) {
    a(c.vehicle, c.person);
}
template <class A> void fields(A& a, cmd::SetEnclosedPerson& c) {
    a(c.vehicle, c.person);
}
template <class A> void fields(A& a, cmd::RemoveEnclosedPerson& c) {
    a(c.vehicle);
}
template <class A> void fields(A& a, cmd::SetData& c) {
    a(c.owner, c.key, c.value);
}
template <class A> void fields(A& a, cmd::RemoveData& c) {
    a(c.owner, c.key);
}
template <class A> void fields(A& a, cmd::AddData& c) {
    a(c.owner, c.key, c.delta);
}
template <class A> void fields(A& a, cmd::SetDataPrivate& c) {
    a(c.key);
}
template <class A> void fields(A& a, cmd::AddTag& c) {
    a(c.object, c.tag);
}
template <class A> void fields(A& a, cmd::RemoveTag& c) {
    a(c.object, c.tag);
}
template <class A> void fields(A& a, cmd::StartTimer& c) {
    a(c.script, c.callback, c.object, c.user, c.seconds, c.first, c.repeat);
}
template <class A> void fields(A& a, cmd::CancelTimer& c) {
    a(c.timer);
}
template <class A> void fields(A& a, cmd::CancelObjectTimers& c) {
    a(c.object);
}
template <class A> void fields(A& a, cmd::SetTimerPaused& c) {
    a(c.timer, c.paused);
}
template <class A> void fields(A& a, cmd::SubscribeEvent& c) {
    a(c.script, c.event, c.callback, c.filter_object, c.filter_tag);
}
template <class A> void fields(A& a, cmd::UnsubscribeEvent& c) {
    a(c.subscription);
}
template <class A> void fields(A& a, cmd::RaiseEvent& c) {
    a(c.event, c.object, c.other, c.user, c.extra, c.value, c.text, c.delay_seconds);
}
template <class A> void fields(A& a, cmd::JoinPlayer& c) {
    a(c.player, c.name);
}
template <class A> void fields(A& a, cmd::LeavePlayer& c) {
    a(c.player);
}
template <class A> void fields(A& a, cmd::CreateWidget& c) {
    model::Widget& w = c.widget;
    a(c.script, c.parent, c.callback, c.user, c.player, c.owner, w.kind, w.anchor, w.x, w.y, w.width,
      w.height, w.rows, w.checked, w.value, w.text, w.tooltip, w.icon, w.pause, w.target, w.at_x, w.at_y,
      w.at_z, w.max_length, w.color, c.toggles);
}
template <class A> void fields(A& a, cmd::SetWidget& c) {
    a(c.widget, c.property, c.number, c.value, c.text);
}
template <class A> void fields(A& a, cmd::SetWidgetItem& c) {
    a(c.widget, c.op, c.index, c.text, c.tooltip, c.user);
}
template <class A> void fields(A& a, cmd::BindKey& c) {
    a(c.script, c.action, c.key, c.label, c.callback);
}
template <class A> void fields(A& a, cmd::UnbindKey& c) {
    a(c.action);
}
template <class A> void fields(A& a, cmd::KeyPress& c) {
    a(c.action);
}
template <class A> void fields(A& a, cmd::DestroyWidget& c) {
    a(c.widget, c.script);
}
template <class A> void fields(A& a, cmd::UiInput& c) {
    a(c.widget, c.kind, c.value, c.text);
}
template <class A> void fields(A& a, cmd::RegisterCallout& c) {
    a(c.script, c.name, c.category, c.weight, c.max_active);
}
template <class A> void fields(A& a, cmd::SetCalloutRule& c) {
    a(c.rule, c.name, c.count, c.a, c.b, c.script);
}
template <class A> void fields(A& a, cmd::StartCallout& c) {
    a(c.name);
}
template <class A> void fields(A& a, cmd::SetCallout& c) {
    a(c.call, c.value, c.object, c.position, c.text, c.integer, c.a, c.b);
}
template <class A> void fields(A& a, cmd::AddObjective& c) {
    a(c.call, c.kind, c.object, c.radius, c.text);
}
template <class A> void fields(A& a, cmd::CompleteObjective& c) {
    a(c.objective, c.success);
}
template <class A> void fields(A& a, cmd::SetMenuPause& c) {
    a(c.paused);
}
template <class A> void fields(A& a, cmd::SetLook& c) {
    a(c.setting, c.x, c.y, c.z, c.seconds, c.clear);
}
template <class A> void fields(A& a, cmd::SetWeatherTarget& c) {
    a(c.channels, c.values.rain, c.values.snow, c.values.storm, c.values.wind_x, c.values.wind_y, c.seconds);
}
template <class A> void fields(A& a, cmd::SetEventFrequency& c) {
    a(c.factor);
}
template <class A> void fields(A& a, cmd::SetHook& c) {
    a(c.script, c.hook, c.callback);
}
template <class A> void fields(A& a, cmd::ClearHook& c) {
    a(c.script, c.hook, c.callback);
}
template <class A> void fields(A& a, cmd::ShowFreeplayEvent& c) {
    a(c.key, c.position, c.type, c.worth);
}
template <class A> void fields(A& a, cmd::FinishFreeplayEvent& c) {
    a(c.id, c.success, c.score);
}
template <class A> void fields(A& a, cmd::SetAtmosphere& c) {
    a(c.fog, c.color, c.hail);
}
template <class A> void fields(A& a, cmd::FlashNow& c) { a(c.active); }
template <class A> void fields(A& a, cmd::MissionInput& c) { a(c.jump, c.service, c.vehicle_type, c.player); }
template <class A> void fields(A& a, cmd::SetHighlight& c) { a(c.object, c.enabled); }
template <class A> void fields(A& a, cmd::SetMessageGroup& c) { a(c.group, c.person, c.use_default); }
template <class A> void fields(A& a, cmd::SetWeather& c) {
    a(c.state);
}
template <class A> void fields(A& a, cmd::EndFreeplay& c) {
    a(c.quiet);
}
template <class A> void fields(A& a, cmd::CameraMove& c) {
    a(c.eye, c.forward, c.seconds, c.restore, c.report, c.player);
}
template <class A> void fields(A& a, cmd::CameraFollow& c) {
    a(c.follow, c.look_at, c.offset, c.player);
}
template <class A> void fields(A& a, cmd::CameraSpin& c) {
    a(c.rate, c.angle, c.player);
}
template <class A> void fields(A& a, cmd::CameraShake& c) {
    a(c.strength, c.seconds, c.player);
}
template <class A> void fields(A& a, cmd::CameraShakeEnabled& c) {
    a(c.enabled, c.player);
}
template <class A> void fields(A& a, cmd::CameraLock& c) {
    a(c.locks, c.locked, c.player);
}
template <class A> void fields(A& a, cmd::InvertWheel& c) {
    a(c.directions, c.inverted, c.player);
}
template <class A> void fields(A& a, cmd::SetCameraPitchLimit& c) {
    a(c.upper, c.degrees, c.player);
}
template <class A> void fields(A& a, cmd::PlayMusic& c) {
    a(c.soundtrack, c.level);
}
template <class A> void fields(A& a, cmd::SetMusicLevel& c) {
    a(c.level);
}
template <class A> void fields(A& a, cmd::SetAmbientVolume& c) {
    a(c.name, c.volume, c.by_file);
}
template <class A> void fields(A& a, cmd::AddMissionObjective& c) {
    a(c.key, c.comment, c.hint, c.play_comment);
}
template <class A> void fields(A& a, cmd::RemoveMissionObjective& c) {
    a(c.key);
}
template <class A> void fields(A&, cmd::RemoveAllMissionObjectives&) {}
template <class A> void fields(A& a, cmd::SetMissionObjectiveState& c) {
    a(c.key, c.accomplished, c.failed);
}
template <class A> void fields(A& a, cmd::StartMissionTimer& c) {
    a(c.name, c.seconds, c.repeat, c.physics_clock);
}
template <class A> void fields(A& a, cmd::StopMissionTimer& c) {
    a(c.name);
}
template <class A> void fields(A& a, cmd::SetMissionTimerPaused& c) {
    a(c.name, c.paused);
}
template <class A> void fields(A& a, cmd::StartMissionCountdown& c) {
    a(c.seconds);
}
template <class A> void fields(A&, cmd::StopMissionCountdown&) {}
template <class A> void fields(A& a, cmd::SetMissionCountdownColor& c) {
    a(c.color);
}
template <class A> void fields(A& a, cmd::IncMissionCounter& c) {
    a(c.name, c.delta);
}
template <class A> void fields(A& a, cmd::SetMissionCounter& c) {
    a(c.name, c.value);
}
template <class A> void fields(A& a, cmd::SetLiquidActive& c) {
    a(c.name, c.active);
}
template <class A> void fields(A& a, cmd::SetWaitingPointActive& c) {
    a(c.name, c.active);
}
template <class A> void fields(A& a, cmd::SetTriggerActive& c) {
    a(c.name, c.active);
}
template <class A> void fields(A& a, cmd::SetMissionCommentPlaying& c) {
    a(c.ticks);
}
template <class A> void fields(A& a, cmd::SetMissionActive& c) {
    a(c.active);
}
template <class A> void fields(A&, cmd::ResetMissionCounters&) {}
template <class A> void fields(A& a, cmd::PauseMissionCountdown& c) {
    a(c.paused);
}
template <class A> void fields(A& a, cmd::ModifyMissionTimer& c) {
    a(c.name, c.seconds);
}
template <class A> void fields(A& a, cmd::SetMissionCutscene& c) {
    a(c.running, c.player, c.keep_height_limits);
}
template <class A> void fields(A& a, cmd::SetMissionBlackBars& c) {
    a(c.shown);
}
template <class A> void fields(A& a, cmd::EndMission& c) {
    a(c.result, c.fail_reason, c.comment, c.rating);
}
template <class A> void fields(A& a, cmd::SetMissionUpdateOnPause& c) {
    a(c.enabled);
}
template <class A> void fields(A& a, cmd::AnnounceSquadArrival& c) {
    a(c.object);
}
template <class A> void fields(A& a, cmd::PushOrder& c) {
    a(c.object, c.kind, c.target, c.point, c.value, c.halt_type, c.flag_a, c.flag_b, c.text, c.insert);
}
template <class A> void fields(A& a, cmd::PushCustomAction& c) {
    a(c.object, c.script, c.name, c.target, c.seconds, c.animation, c.reach, c.callback, c.user, c.insert);
}
template <class A> void fields(A& a, cmd::FinishCustomAction& c) {
    a(c.object);
}
template <class A> void fields(A& a, cmd::ExecuteCommand& c) {
    a(c.object, c.command, c.target, c.fire, c.target_pos, c.has_pos, c.child_id, c.check_target, c.insert,
      c.map_target.kind, c.map_target.index);
}
template <class A> void fields(A& a, cmd::SetPersonResistance& c) {
    a(c.person, c.reason, c.value);
}
template <class A> void fields(A& a, cmd::AttachObject& c) {
    a(c.object, c.person, c.on);
}
template <class A> void fields(A& a, cmd::CallDog& c) {
    a(c.object, c.dog, c.insert);
}
template <class A> void fields(A& a, cmd::SetCarried& c) {
    a(c.person, c.carrier, c.on);
}
template <class A> void fields(A& a, cmd::DogSearch& c) {
    a(c.object, c.insert);
}
template <class A> void fields(A& a, cmd::EquipWeapon& c) {
    a(c.person, c.draw, c.insert);
}
template <class A> void fields(A& a, cmd::Shoot& c) {
    a(c.person, c.target, c.insert);
}
template <class A> void fields(A& a, cmd::FistFight& c) {
    a(c.person, c.target, c.to_the_end, c.insert);
}
template <class A> void fields(A& a, cmd::ThrowAction& c) {
    a(c.person, c.point, c.kind, c.power, c.radius, c.insert);
}
template <class A> void fields(A& a, cmd::AimAction& c) {
    a(c.person, c.end, c.insert);
}
template <class A> void fields(A& a, cmd::SetCombat& c) {
    a(c.object, c.what, c.value, c.target);
}
template <class A> void fields(A& a, cmd::SetLight& c) {
    a(c.object, c.kind, c.value);
}
template <class A> void fields(A& a, cmd::SetLightEnabled& c) {
    a(c.object, c.light, c.enabled);
}
template <class A> void fields(A& a, cmd::SetLightGroup& c) {
    a(c.object, c.group, c.on);
}
template <class A> void fields(A& a, cmd::SetBeacon& c) {
    a(c.object, c.beacon, c.op, c.a, c.b);
}
template <class A> void fields(A& a, cmd::SetLightSync& c) {
    a(c.object, c.sync);
}
template <class A> void fields(A& a, cmd::LightOnAction& c) {
    a(c.object, c.on, c.insert);
}
template <class A> void fields(A& a, cmd::SetObjectAnimation& c) {
    a(c.object, c.op, c.animation, c.time, c.flag);
}
template <class A> void fields(A& a, cmd::SetChildTransform& c) {
    a(c.object, c.child, c.offset, c.rotation);
}
template <class A> void fields(A& a, cmd::SetChildEnabled& c) {
    a(c.object, c.child, c.enabled);
}
template <class A> void fields(A& a, cmd::PlayDoorAnimation& c) {
    a(c.object, c.door, c.open, c.duration, c.person);
}

template <class A> void fields(A& a, cmd::SetTrainWaggon& c) {
    a(c.train, c.waggon, c.on);
}
template <class A> void fields(A& a, cmd::HitchVehicle& c) {
    a(c.leader, c.follower, c.leader_point, c.follower_point, c.min_angle, c.max_angle, c.on);
}
template <class A> void fields(A& a, cmd::SetHitchAxle& c) {
    a(c.follower, c.x);
}
template <class A> void fields(A& a, cmd::PushLadder& c) {
    a(c.object, c.op, c.target, c.point, c.number, c.flag, c.insert);
}
template <class A> void fields(A& a, cmd::WaterAirAction& c) {
    a(c.object, c.kind, c.target, c.value, c.bridge_point, c.insert);
}
template <class A> void fields(A& a, cmd::SetWaterAir& c) {
    a(c.object, c.what, c.value);
}
template <class A> void fields(A& a, cmd::SetPhysics& c) {
    a(c.object, c.what, c.value, c.vec);
}
template <class A> void fields(A& a, cmd::ApplyForce& c) {
    a(c.object, c.force, c.point, c.impulse);
}
template <class A> void fields(A& a, cmd::ExplosionForce& c) {
    a(c.object, c.radius, c.speed);
}
template <class A> void fields(A& a, cmd::SetVehicleBody& c) {
    a(c.object, c.length, c.width, c.height, c.mass, c.centre_height, c.crumple_ends, c.crumple_sides);
}
template <class A> void fields(A& a, cmd::LaunchVehicle& c) {
    a(c.object, c.speed);
}
template <class A> void fields(A& a, cmd::SetVehicleGrip& c) {
    a(c.object, c.along, c.across);
}
template <class A> void fields(A& a, cmd::SetVehicleHandling& c) {
    a(c.object, c.what, c.value);
}
template <class A> void fields(A& a, cmd::ReleaseVehicleBody& c) {
    a(c.object);
}
template <class A> void fields(A& a, cmd::DentVehicle& c) {
    a(c.object, c.point, c.direction, c.depth);
}
template <class A> void fields(A& a, cmd::RepairVehicle& c) {
    a(c.object);
}
template <class A> void fields(A& a, cmd::ThrowDebris& c) {
    a(c.object, c.point, c.out, c.strength);
}
template <class A> void fields(A& a, cmd::PlaceEffect& c) {
    a(c.kind, c.object, c.position, c.color, c.tinted, c.size, c.strength, c.seconds);
}
template <class A> void fields(A& a, cmd::ChangeEffect& c) {
    a(c.effect, c.what, c.value);
}
template <class A> void fields(A& a, cmd::StopEffect& c) {
    a(c.effect, c.object);
}
template <class A> void fields(A& a, cmd::SwitchParticles& c) {
    a(c.object, c.on);
}
template <class A> void fields(A& a, cmd::FreeEnclosedPerson& c) {
    a(c.vehicle);
}
template <class A> void fields(A& a, cmd::JoinScene& c) {
    a(c.object, c.scene, c.vehicle);
}
template <class A> void fields(A& a, cmd::CancelScene& c) {
    a(c.vehicle);
}
template <class A> void fields(A& a, cmd::SetUiField& c) {
    a(c.document, c.table, c.row, c.field);
}
template <class A> void fields(A& a, cmd::RemoveUiRows& c) {
    a(c.document, c.table, c.row, c.all);
}
template <class A> void fields(A& a, cmd::SetUiAction& c) {
    a(c.document, c.name, c.callback);
}
template <class A> void fields(A& a, cmd::SendUiNote& c) {
    a(c.document, c.player, c.request, c.ok, c.name, c.text, c.value);
}
template <class A> void fields(A& a, cmd::SetInterface& c) {
    a(c.player, c.part, c.shown, c.groups, c.reset);
}
template <class A> void fields(A& a, cmd::UiAction& c) {
    a(c.document, c.request, c.name, c.arguments);
}
constexpr std::uint8_t max_enum(model::UiValueType) {
    return model::kUiValueTypeCount - 1;
}

constexpr std::uint8_t max_enum(model::WidgetKind) {
    return model::kWidgetKindCount - 1;
}
constexpr std::uint8_t max_enum(model::UiAnchor) {
    return model::kUiAnchorCount - 1;
}
constexpr std::uint8_t max_enum(model::WidgetProperty) {
    return model::kWidgetPropertyCount - 1;
}
constexpr std::uint8_t max_enum(model::WidgetItemOp) {
    return model::kWidgetItemOpCount - 1;
}
constexpr std::uint8_t max_enum(CalloutRule) {
    return kCalloutRuleCount - 1;
}
constexpr std::uint8_t max_enum(CalloutValue) {
    return kCalloutValueCount - 1;
}
constexpr std::uint8_t max_enum(ObjectiveKind) {
    return kObjectiveKindCount - 1;
}
constexpr std::uint8_t max_enum(model::UiInputKind) {
    return model::kUiInputKindCount - 1;
}
constexpr std::uint8_t max_enum(cmd::CeilingOp) {
    return static_cast<std::uint8_t>(cmd::CeilingOp::Refresh);
}
constexpr std::uint8_t max_enum(cmd::PathDirection) {
    return static_cast<std::uint8_t>(cmd::PathDirection::Backward);
}
constexpr std::uint8_t max_enum(cmd::MapTarget::Kind) {
    return static_cast<std::uint8_t>(cmd::MapTarget::Kind::Spawn);
}
constexpr std::uint8_t max_enum(DataScope) {
    return kDataScopeCount - 1;
}
constexpr std::uint8_t max_enum(DataType) {
    return kDataTypeCount - 1;
}
constexpr std::uint8_t max_enum(PhysicsValue) {
    return kPhysicsValueCount - 1;
}
constexpr std::uint8_t max_enum(Agent) {
    return static_cast<std::uint8_t>(Agent::Count) - 1;
}
constexpr std::uint8_t max_enum(WaterOperation) { return static_cast<std::uint8_t>(WaterOperation::RemoveSupply); }
constexpr std::uint8_t max_enum(HoseOperation) { return static_cast<std::uint8_t>(HoseOperation::ResetSegment); }
constexpr std::uint8_t max_enum(HoseSize) { return static_cast<std::uint8_t>(HoseSize::D); }
constexpr std::uint8_t max_enum(PortDirection) { return static_cast<std::uint8_t>(PortDirection::Reversible); }
constexpr std::uint8_t max_enum(ExtinguishMode) {
    return static_cast<std::uint8_t>(ExtinguishMode::Air);
}
constexpr std::uint8_t max_enum(FireValue) {
    return static_cast<std::uint8_t>(FireValue::DamageVehicle);
}
constexpr std::uint8_t max_enum(cmd::WaitKind) {
    return static_cast<std::uint8_t>(cmd::WaitKind::EmitParticles);
}
constexpr std::uint8_t max_enum(ActionInsert) {
    return static_cast<std::uint8_t>(ActionInsert::ReplaceFirst);
}
constexpr std::uint8_t max_enum(Response) {
    return static_cast<std::uint8_t>(Response::LightsAndSiren);
}
constexpr std::uint8_t max_enum(InjuryReason) {
    return kInjuryReasonCount - 1;
}
constexpr std::uint8_t max_enum(PersonValue) {
    return kPersonValueCount - 1;
}
constexpr std::uint8_t max_enum(cmd::BehaviourSetting) {
    return cmd::kBehaviourSettingCount - 1;
}
constexpr std::uint8_t max_enum(cmd::AreaOperation) {
    return static_cast<std::uint8_t>(cmd::AreaOperation::Remove);
}
constexpr std::uint8_t max_enum(cmd::ContaminationKind) {
    return static_cast<std::uint8_t>(cmd::ContaminationKind::Biological);
}
constexpr std::uint8_t max_enum(OrderKind) {
    return kOrderKindCount - 1;
}
constexpr std::uint8_t max_enum(HookKind) {
    return kHookKinds - 1;
}
constexpr std::uint8_t max_enum(HandlingValue) {
    return static_cast<std::uint8_t>(HandlingValue::All);
}
constexpr std::uint8_t max_enum(LadderOp) {
    return kLadderOpCount - 1;
}
constexpr std::uint8_t max_enum(ThrowKind) {
    return static_cast<std::uint8_t>(ThrowKind::Molotov);
}
constexpr std::uint8_t max_enum(CombatValue) {
    return kCombatValueCount - 1;
}
constexpr std::uint8_t max_enum(ArrestValue) {
    return kArrestValueCount - 1;
}
constexpr std::uint8_t max_enum(LightKind) {
    return kLightKindCount - 1;
}
constexpr std::uint8_t max_enum(BeaconOp) {
    return kBeaconOpCount - 1;
}
constexpr std::uint8_t max_enum(WaterAirKind) {
    return kWaterAirKindCount - 1;
}
constexpr std::uint8_t max_enum(WaterAirValue) {
    return kWaterAirValueCount - 1;
}
constexpr std::uint8_t max_enum(ObjectKind) {
    return static_cast<std::uint8_t>(ObjectKind::Person);
}

constexpr std::uint8_t max_enum(MessageKind) {
    return static_cast<std::uint8_t>(MessageKind::Video);
}
constexpr std::uint8_t max_enum(cmd::SoundLoop) {
    return static_cast<std::uint8_t>(cmd::SoundLoop::Repeat);
}
constexpr std::uint8_t max_enum(cmd::AnimOp) {
    return static_cast<std::uint8_t>(cmd::AnimOp::Stop);
}
constexpr std::uint8_t max_enum(cmd::CrowdOp) {
    return cmd::kCrowdOpCount - 1;
}

class Writer {
  public:
    explicit Writer(Bytes& out) : out_(out) {}
    template <class... T> void operator()(T&... v) { (put(v), ...); }

    void u8(std::uint8_t v) { out_.push_back(v); }
    void u16(std::uint16_t v) {
        u8(static_cast<std::uint8_t>(v & 0xff));
        u8(static_cast<std::uint8_t>(v >> 8));
    }
    void u32(std::uint32_t v) {
        for (int i = 0; i < 4; ++i) {
            out_.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
        }
    }

  private:
    void put(ObjectId v) { u32(v.value); }
    void put(PlayerId v) { u32(v.value); }
    void put(FireId v) { u32(v.value); }
    void put(bool v) { u8(v ? 1 : 0); }
    void put(std::uint8_t v) { u8(v); }
    void put(std::int32_t v) { u32(static_cast<std::uint32_t>(v)); }
    void put(std::uint32_t v) { u32(v); }
    void put(float v) {
        std::uint32_t bits;
        std::memcpy(&bits, &v, 4);
        u32(bits);
    }
    void put(Vec3 v) {
        put(v.x);
        put(v.y);
        put(v.z);
    }
    void put(const std::string& s) {
        u32(static_cast<std::uint32_t>(s.size()));
        out_.insert(out_.end(), s.begin(), s.end());
    }
    template <class E> requires std::is_enum_v<E> void put(E v) { u8(static_cast<std::uint8_t>(v)); }
    void put(const DataOwner& o) {
        put(o.scope);
        u32(o.id);
    }
    // The type, then the member of that type.
    void put(const DataValue& v) {
        put(v.type);
        switch (v.type) {
        case DataType::Int: put(v.integer); break;
        case DataType::Float: put(v.number); break;
        case DataType::Bool: put(v.integer != 0); break;
        case DataType::String: put(v.text); break;
        case DataType::Vector: put(v.vector); break;
        case DataType::Object: put(v.object); break;
        }
    }
    void put(const std::vector<ObjectId>& v) {
        u32(static_cast<std::uint32_t>(v.size()));
        for (auto id : v) {
            put(id);
        }
    }
    void put(const model::UiField& f) {
        put(f.name);
        put(f.type);
        put(f.integer);
        put(f.number);
        put(f.text);
    }
    void put(const std::vector<model::UiField>& v) {
        u32(static_cast<std::uint32_t>(v.size()));
        for (const model::UiField& f : v) {
            put(f);
        }
    }
    void put(const Fleet& f) {
        put(f.active);
        put(f.parking);
        u32(static_cast<std::uint32_t>(f.units.size()));
        for (const FleetUnit& u : f.units) {
            put(u.unit);
            put(u.owned);
            put(u.buy_price);
            put(u.sell_price);
        }
    }

    Bytes& out_;
};

class Reader {
  public:
    explicit Reader(ByteReader& in) : in_(in) {}
    template <class... T> void operator()(T&... v) { (get(v), ...); }
    bool ok() const { return error_.empty(); }
    const std::string& error() const { return error_; }
    void fail(std::string what) {
        if (error_.empty()) {
            error_ = std::move(what);
        }
    }

  private:
    void get(ObjectId& v) { take(in_.u32(), v.value); }
    void get(PlayerId& v) { take(in_.u32(), v.value); }
    void get(FireId& v) { take(in_.u32(), v.value); }
    void get(std::int32_t& v) {
        std::uint32_t u = 0;
        take(in_.u32(), u);
        v = static_cast<std::int32_t>(u);
    }
    void get(std::uint32_t& v) { take(in_.u32(), v); }
    void get(std::uint8_t& v) { take(in_.u8(), v); }
    void get(bool& v) {
        std::uint8_t b = 0;
        take(in_.u8(), b);
        if (b > 1) {
            fail("bad boolean");
        }
        v = b != 0;
    }
    void get(float& v) {
        take(in_.f32(), v);
        if (ok() && !std::isfinite(v)) {
            fail("number is not finite");
        }
    }
    void get(Vec3& v) {
        get(v.x);
        get(v.y);
        get(v.z);
    }
    void get(std::string& s) {
        std::uint32_t n = 0;
        take(in_.u32(), n);
        if (!ok()) {
            return;
        }
        if (n > kMaxString) {
            fail("string too long");
            return;
        }
        auto bytes = in_.bytes(n);
        if (!bytes) {
            fail("truncated");
            return;
        }
        s.assign(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    }
    void get(std::vector<ObjectId>& v) {
        std::uint32_t n = 0;
        take(in_.u32(), n);
        if (!ok()) {
            return;
        }
        if (n > kMaxString) {
            fail("list too long");
            return;
        }
        v.resize(n);
        for (auto& id : v) {
            get(id);
        }
    }
    void get(model::UiField& f) {
        get(f.name);
        get(f.type);
        get(f.integer);
        get(f.number);
        get(f.text);
    }
    void get(std::vector<model::UiField>& v) {
        std::uint32_t n = 0;
        take(in_.u32(), n);
        if (!ok()) {
            return;
        }
        if (n > model::kMaxUiArguments) {
            fail("too many arguments");
            return;
        }
        v.resize(n);
        for (model::UiField& f : v) {
            get(f);
        }
    }
    void get(Fleet& f) {
        get(f.active);
        get(f.parking);
        std::uint32_t n = 0;
        take(in_.u32(), n);
        if (!ok()) {
            return;
        }
        if (n > kMaxFleetUnits) {
            fail("fleet too long");
            return;
        }
        f.units.resize(n);
        for (FleetUnit& u : f.units) {
            get(u.unit);
            get(u.owned);
            get(u.buy_price);
            get(u.sell_price);
            if (!ok()) {
                return;
            }
        }
    }
    template <class E> requires std::is_enum_v<E> void get(E& v) {
        std::uint8_t b = 0;
        take(in_.u8(), b);
        if (ok() && b > max_enum(E{})) {
            fail("enum value out of range");
        }
        v = static_cast<E>(b);
    }
    void get(DataOwner& o) {
        get(o.scope);
        get(o.id);
    }
    void get(DataValue& v) {
        v = DataValue{};
        get(v.type);
        if (!ok()) {
            return;
        }
        switch (v.type) {
        case DataType::Int: get(v.integer); break;
        case DataType::Float: get(v.number); break;
        case DataType::Bool: {
            bool b = false;
            get(b);
            v.integer = b ? 1 : 0;
            break;
        }
        case DataType::String: get(v.text); break;
        case DataType::Vector: get(v.vector); break;
        case DataType::Object: get(v.object); break;
        }
    }
    template <class T, class U> void take(std::optional<T> got, U& v) {
        if (!ok()) {
            return;
        }
        if (!got) {
            fail("truncated");
            return;
        }
        v = static_cast<U>(*got);
    }

    ByteReader& in_;
    std::string error_;
};

template <std::size_t I = 0> bool decode_alternative(std::size_t index, Reader& r, Command& out) {
    if constexpr (I < Command::kCount) {
        if (index == I) {
            Command::Alternative<I> c{};
            fields(r, c);
            out = std::move(c);
            return true;
        }
        return decode_alternative<I + 1>(index, r, out);
    } else {
        return false;
    }
}

std::string id_text(ObjectId id) {
    return "#" + std::to_string(id.value);
}
std::string fire_text(FireId f) {
    return f ? " fire " + std::to_string(f.value) : std::string{};
}
std::string vec_text(Vec3 v) {
    char buf[96];
    std::snprintf(buf, sizeof buf, "(%g, %g, %g)", static_cast<double>(v.x), static_cast<double>(v.y),
                  static_cast<double>(v.z));
    return buf;
}

} // namespace

// --- Command ----------------------------------------------------------------------
// Copy, move and destroy of the held alternative: one small function each per alternative, in a
// table indexed like CommandTypes (commands.hpp explains why Command is not a std::variant).

namespace {

struct CommandOps {
    void (*copy)(void* to, const void* from);
    void (*move)(void* to, void* from) noexcept;
    void (*destroy)(void* what) noexcept;
};

template <std::size_t I> void copy_alternative(void* to, const void* from) {
    using T = Command::Alternative<I>;
    ::new (to) T(*static_cast<const T*>(from));
}
template <std::size_t I> void move_alternative(void* to, void* from) noexcept {
    using T = Command::Alternative<I>;
    static_assert(std::is_nothrow_move_constructible_v<T>, "every command must be nothrow movable");
    ::new (to) T(std::move(*static_cast<T*>(from)));
}
template <std::size_t I> void destroy_alternative(void* what) noexcept {
    using T = Command::Alternative<I>;
    static_cast<T*>(what)->~T();
}

template <std::size_t... I> constexpr std::array<CommandOps, sizeof...(I)> make_command_ops(std::index_sequence<I...>) {
    return {{CommandOps{&copy_alternative<I>, &move_alternative<I>, &destroy_alternative<I>}...}};
}

constexpr auto kCommandOps = make_command_ops(std::make_index_sequence<Command::kCount>{});

} // namespace

Command::Command() : index_(0) {
    ::new (static_cast<void*>(storage_)) Alternative<0>();
}
Command::Command(const Command& other) : index_(other.index_) {
    kCommandOps[index_].copy(storage_, other.storage_);
}
Command::Command(Command&& other) noexcept : index_(other.index_) {
    kCommandOps[index_].move(storage_, other.storage_);
}
Command& Command::operator=(const Command& other) {
    if (this != &other) {
        Command copy(other); // may throw: this stays as it was
        *this = std::move(copy);
    }
    return *this;
}
Command& Command::operator=(Command&& other) noexcept {
    if (this != &other) {
        kCommandOps[index_].destroy(storage_);
        index_ = other.index_;
        kCommandOps[index_].move(storage_, other.storage_);
    }
    return *this;
}
Command::~Command() {
    kCommandOps[index_].destroy(storage_);
}

static_assert(Command::kCount <= 0xffff, "the command's index is sent as 16 bits");

void encode(const CommandMessage& message, Bytes& out) {
    Writer w(out);
    w.u16(static_cast<std::uint16_t>(message.command.index()));
    w.u32(message.issuer.value);
    message.command.visit([&](const auto& c) {
        auto copy = c; // fields() takes references for reading and writing alike
        fields(w, copy);
    });
}

Result<CommandMessage> decode(ByteReader& in) {
    auto type = in.u16();
    auto issuer = in.u32();
    if (!type || !issuer) {
        return make_error("command: truncated");
    }
    CommandMessage m;
    m.issuer = PlayerId{*issuer};
    Reader r(in);
    if (!decode_alternative(*type, r, m.command)) {
        return make_error("command: unknown type " + std::to_string(*type));
    }
    if (!r.ok()) {
        return make_error("command: " + r.error());
    }
    return m;
}

std::string describe(const Command& command) {
    struct Visitor {
        std::string operator()(const cmd::MoveTo& c) const {
            return "MoveTo " + id_text(c.object) + " " + vec_text(c.target);
        }
        std::string operator()(const cmd::FollowPath& c) const {
            return "FollowPath " + id_text(c.object) + " '" + c.path + "'";
        }
        std::string operator()(const cmd::Wait& c) const {
            const char* name = "Wait ";
            switch (c.kind) {
            case cmd::WaitKind::Wait: break;
            case cmd::WaitKind::Nop: name = "NOP "; break;
            case cmd::WaitKind::DogDig: name = "DogDig "; break;
            case cmd::WaitKind::Scout: name = "Scout "; break;
            case cmd::WaitKind::EmitParticles: name = "EmitParticles "; break;
            }
            return name + id_text(c.object) + " " + std::to_string(c.seconds) + " s";
        }
        std::string operator()(const cmd::SetCrowd& c) const {
            return "SetCrowd " + std::to_string(c.crowd) + " op " + std::to_string(static_cast<int>(c.op)) + " " +
                   id_text(c.person) + " " + std::to_string(c.value) + " " + std::to_string(c.count);
        }
        std::string operator()(const cmd::MoveToPoint& c) const {
            return "MoveToPoint " + id_text(c.object) + " to " + id_text(c.target) + " at " + std::to_string(c.speed);
        }
        std::string operator()(const cmd::RotateTarget& c) const {
            return "RotateTarget " + id_text(c.object) + " " + id_text(c.target) + " " + vec_text(c.radians);
        }
        std::string operator()(const cmd::TurnTo& c) const {
            return "TurnTo " + id_text(c.object) + " " + vec_text(c.target);
        }
        std::string operator()(const cmd::EnterVehicle& c) const {
            return "EnterVehicle " + id_text(c.person) + " into " + id_text(c.vehicle);
        }
        std::string operator()(const cmd::LeaveVehicle& c) const { return "LeaveVehicle " + id_text(c.person); }
        std::string operator()(const cmd::ClearActions& c) const { return "ClearActions " + id_text(c.object); }
        std::string operator()(const cmd::SetPosition& c) const {
            return "SetPosition " + id_text(c.object) + " " + vec_text(c.position);
        }
        std::string operator()(const cmd::SetHeading& c) const {
            return "SetHeading " + id_text(c.object) + " " + std::to_string(c.heading);
        }
        std::string operator()(const cmd::SetMaxSpeed& c) const {
            return "SetMaxSpeed " + id_text(c.object) + " " + std::to_string(c.speed);
        }
        std::string operator()(const cmd::SetHidden& c) const {
            return std::string(c.hidden ? "Hide " : "Show ") + id_text(c.object);
        }
        std::string operator()(const cmd::SetCommandable& c) const {
            return "SetCommandable " + id_text(c.object) + (c.commandable ? " on" : " off");
        }
        std::string operator()(const cmd::SetOwner& c) const {
            return "SetOwner " + id_text(c.object) + " player " + std::to_string(c.owner.value);
        }
        std::string operator()(const cmd::Spawn& c) const {
            return "Spawn '" + c.prototype + "' at " + vec_text(c.position);
        }
        std::string operator()(const cmd::Remove& c) const { return "Remove " + id_text(c.object); }
        std::string operator()(const cmd::SetResponse& c) const {
            return "SetResponse " + id_text(c.object) + " " + std::to_string(static_cast<int>(c.response));
        }
        std::string operator()(const cmd::Flee& c) const {
            return "Flee " + id_text(c.object) + " from " + vec_text(c.from);
        }
        std::string operator()(const cmd::MoveGroup& c) const {
            return "MoveGroup of " + std::to_string(c.objects.size()) + " to " + vec_text(c.target);
        }
        std::string operator()(const cmd::Ignite& c) const {
            return "Ignite " + id_text(c.object) + fire_text(c.fire) +
                   (c.heat > 0 ? " heat " + std::to_string(c.heat) : std::string{});
        }
        std::string operator()(const cmd::StopBurning& c) const {
            return "StopBurning " + id_text(c.object) + fire_text(c.fire);
        }
        std::string operator()(const cmd::ExtinguishAll&) const { return "ExtinguishAll"; }
        std::string operator()(const cmd::Extinguish& c) const {
            return "Extinguish " + id_text(c.object) + fire_text(c.fire) + " " + std::to_string(c.amount) + " " +
                   std::string(agent_name(c.agent));
        }
        std::string operator()(const cmd::Explode& c) const { return "Explode " + id_text(c.object); }
        std::string operator()(const cmd::ExplodeAt& c) const { return "ExplodeAt " + vec_text(c.position); }
        std::string operator()(const cmd::SetFireValue& c) const {
            return "SetFireValue " + id_text(c.object) + fire_text(c.fire) + " " +
                   std::to_string(static_cast<int>(c.what)) + " = " + std::to_string(c.value);
        }
        std::string operator()(const cmd::SetWind& c) const {
            return "SetWind " + vec_text(c.direction) + " " + std::to_string(c.speed) + " m/s";
        }
        std::string operator()(const cmd::SetFireMaterial& c) const {
            return "SetFireMaterial" + fire_text(c.fire) + " " + c.name;
        }
        std::string operator()(const cmd::SetHeldInput& c) const {
            return "SetHeldInput " + std::to_string(c.bits);
        }
        std::string operator()(const cmd::SetFireParam& c) const {
            return "SetFireParam " + c.name + " = " + std::to_string(c.value);
        }
        std::string operator()(const cmd::SetRule& c) const {
            return "SetRule " + c.name + " = " + std::to_string(c.value);
        }
        std::string operator()(const cmd::ExtinguishAction& c) const {
            return "ExtinguishAction " + id_text(c.object) + " on " + id_text(c.target) + fire_text(c.fire) + " " +
                   std::string(agent_name(c.agent));
        }
        std::string operator()(const cmd::AssignCommand& c) const {
            return "AssignCommand " + id_text(c.object) + " " + c.name;
        }
        std::string operator()(const cmd::RemoveCommand& c) const {
            return "RemoveCommand " + id_text(c.object) + " " + c.name;
        }
        std::string operator()(const cmd::EnableCommand& c) const {
            return "EnableCommand " + id_text(c.object) + " " + c.name + (c.enabled ? " on" : " off");
        }
        std::string operator()(const cmd::DisableAllCommands& c) const {
            return "DisableAllCommands " + id_text(c.object);
        }
        std::string operator()(const cmd::ReceivePersonEnergy& c) const {
            return "ReceivePersonEnergy " + id_text(c.person) + (c.is_water ? " water " : " fire ") +
                   std::to_string(c.amount);
        }
        std::string operator()(const cmd::FlyTo& c) const {
            return "FlyTo " + id_text(c.object) + " " + vec_text(c.target) + (c.land ? " and land" : "");
        }
        std::string operator()(const cmd::EnterHouse& c) const {
            return "EnterHouse " + id_text(c.person) + " into " + id_text(c.house);
        }
        std::string operator()(const cmd::LeaveHouse& c) const { return "LeaveHouse " + id_text(c.person); }
        std::string operator()(const cmd::PutInVehicle& c) const {
            return "PutInVehicle " + id_text(c.object) + " puts " + id_text(c.person) + " into " +
                   id_text(c.vehicle);
        }
        std::string operator()(const cmd::ReturnToBase& c) const { return "ReturnToBase " + id_text(c.object); }
        std::string operator()(const cmd::DeleteOwner& c) const {
            if (c.delay >= 0) return "Disappear " + id_text(c.object) + " " + std::to_string(c.delay) + " s";
            return "DeleteOwner " + id_text(c.object);
        }
        std::string operator()(const cmd::ShowHide& c) const {
            return std::string(c.hidden ? "Hide " : "Show ") + id_text(c.object) + " (queued)";
        }
        std::string operator()(const cmd::SetCameraLimit& c) const {
            return std::string(c.upper ? "SetCameraMaxZ " : "SetCameraMinZ ") + std::to_string(c.z);
        }
        std::string operator()(const cmd::SetCamera& c) const {
            return "SetCamera " + std::to_string(c.eye.x) + " " + std::to_string(c.eye.y) + " " +
                   std::to_string(c.eye.z);
        }
        std::string operator()(const cmd::ReportCamera&) const { return "ReportCamera"; }
        std::string operator()(const cmd::PlaceInRightHand& c) const {
            return "PlaceInRightHand " + id_text(c.person) + " '" + c.model + "'";
        }
        std::string operator()(const cmd::AerialOrder& c) const {
            return "AerialOrder " + id_text(c.vehicle) + " " + c.operation;
        }
        std::string operator()(const cmd::WaterOrder& c) const {
            return "WaterOrder " + id_text(c.vehicle) + " by " + id_text(c.person);
        }
        std::string operator()(const cmd::SwitchAnim& c) const {
            return "SwitchAnim " + id_text(c.object) + " '" + c.animation + "'" +
                   (c.duration >= 0 ? " interrupt " + std::to_string(c.duration) : std::string{});
        }
        std::string operator()(const cmd::SetGameSpeed& c) const {
            return "SetGameSpeed " + std::to_string(c.speed);
        }
        std::string operator()(const cmd::SetMoney& c) const { return "SetMoney " + std::to_string(c.amount); }
        std::string operator()(const cmd::AddMoney& c) const { return "AddMoney " + std::to_string(c.amount); }
        std::string operator()(const cmd::SetGroup& c) const {
            return "SetGroup " + std::to_string(c.group) + " of " + std::to_string(c.objects.size());
        }
        std::string operator()(const cmd::GetEquipment& c) const {
            return "GetEquipment " + id_text(c.person) + " takes " + std::to_string(c.equipment) + " from " +
                   id_text(c.source) + (c.scripted ? " (script)" : "");
        }
        std::string operator()(const cmd::RemoveEquipment& c) const {
            return "RemoveEquipment " + id_text(c.person);
        }
        std::string operator()(const cmd::SetEquipment& c) const {
            return "SetEquipment " + id_text(c.person) + " " + std::to_string(c.equipment);
        }
        std::string operator()(const cmd::UseEquipment& c) const {
            return "UseEquipment " + id_text(c.person) + " on " + id_text(c.target) + " for " +
                   std::to_string(c.seconds) + " s";
        }
        std::string operator()(const cmd::CheckFreeConnector& c) const {
            return "CheckFreeConnector " + id_text(c.person) + " at " + id_text(c.vehicle);
        }
        std::string operator()(const cmd::ConnectHose& c) const {
            return "ConnectHose " + id_text(c.person) + " to " + id_text(c.source);
        }
        std::string operator()(const cmd::DisconnectHose& c) const { return "DisconnectHose " + id_text(c.person); }
        std::string operator()(const cmd::HoseOrder& c) const {
            return "HoseOrder " + std::to_string(static_cast<int>(c.operation)) + " on hose " +
                   std::to_string(c.hose) + (c.name.empty() ? "" : " " + c.name);
        }
        std::string operator()(const cmd::MoveWithHose& c) const {
            return "MoveWithHose " + id_text(c.object) + " " + vec_text(c.target);
        }
        std::string operator()(const cmd::CoolAction& c) const {
            return "CoolAction " + id_text(c.object) + " cools " + id_text(c.target);
        }
        std::string operator()(const cmd::SetObjectFlags& c) const {
            return "SetObjectFlags " + id_text(c.object) + " " + std::to_string(c.flags);
        }
        std::string operator()(const cmd::TurnBase& c) const {
            return "TurnBase " + id_text(c.object) + " " + vec_text(c.target);
        }
        std::string operator()(const cmd::HurtPerson& c) const {
            return "HurtPerson " + id_text(c.person) + " " + std::to_string(c.amount) + " (" +
                   std::string(injury_reason_name(c.reason)) + ")";
        }
        std::string operator()(const cmd::InjurePerson& c) const {
            return "InjurePerson " + id_text(c.person) + " (" + std::string(injury_reason_name(c.reason)) + ")";
        }
        std::string operator()(const cmd::KillPerson& c) const {
            return "KillPerson " + id_text(c.person) + " (" + std::string(injury_reason_name(c.reason)) + ")";
        }
        std::string operator()(const cmd::SetPersonValue& c) const {
            return "SetPersonValue " + id_text(c.person) + " " + std::to_string(static_cast<int>(c.what)) + " = " +
                   std::to_string(c.value);
        }
        std::string operator()(const cmd::Contaminate& c) const {
            return "Contaminate " + id_text(c.person) + " " + std::to_string(static_cast<int>(c.kind)) +
                   (c.on ? " on" : " off");
        }
        std::string operator()(const cmd::ContaminationArea& c) const {
            return "ContaminationArea " + id_text(c.source) + " " + std::to_string(static_cast<int>(c.kind)) +
                   " radius " + std::to_string(c.radius) + " op " + std::to_string(static_cast<int>(c.operation));
        }
        std::string operator()(const cmd::Expose& c) const {
            return "Expose " + id_text(c.person) + " " + std::to_string(static_cast<int>(c.kind));
        }
        std::string operator()(const cmd::ContaminationByObject& c) const {
            return "ContaminationByObject " + id_text(c.emitter) + " follows " + id_text(c.source) +
                   " kind " + std::to_string(static_cast<int>(c.kind)) + " radius " + std::to_string(c.radius);
        }
        std::string operator()(const cmd::Heal& c) const {
            return "Heal " + id_text(c.object) + " treats " + id_text(c.target) + (c.keep_alive ? " (keep alive)" : "");
        }
        std::string operator()(const cmd::Lift& c) const {
            return "Lift " + id_text(c.object) + " lifts " + id_text(c.target);
        }
        std::string operator()(const cmd::UnloadPerson& c) const { return "UnloadPerson " + id_text(c.object); }
        std::string operator()(const cmd::AddPassenger& c) const {
            return "AddPassenger " + id_text(c.person) + " into " + id_text(c.vehicle);
        }
        std::string operator()(const cmd::SetUserData& c) const {
            return "SetUserData " + id_text(c.object) + " " + std::to_string(c.value);
        }
        std::string operator()(const cmd::SetSelected& c) const {
            return std::string(c.selected ? "Select " : "Deselect ") + id_text(c.object);
        }
        std::string operator()(const cmd::SetSelectable& c) const {
            return "SetSelectable " + id_text(c.object) + (c.selectable ? " on" : " off");
        }
        std::string operator()(const cmd::SetObjectsSelectable& c) const {
            return std::string("SetObjectsSelectable ") + (c.selectable ? "on" : "off");
        }
        std::string operator()(const cmd::SetFirePosition& c) const {
            return "SetFirePosition" + fire_text(c.fire) + " " + vec_text(c.position);
        }
        std::string operator()(const cmd::SetHouseState& c) const {
            return "SetHouseState " + id_text(c.object) + " door " + std::to_string(c.door) +
                   (c.open ? " open" : " closed") + (c.locked ? " locked" : " unlocked");
        }
        std::string operator()(const cmd::Arrest& c) const {
            return std::string(c.link_only ? "Link " : "Arrest ") + id_text(c.object) + " holds " + id_text(c.target);
        }
        std::string operator()(const cmd::Release& c) const {
            return (c.unfasten ? "Unfasten " : "Release ") + id_text(c.object);
        }
        std::string operator()(const cmd::SetFleet& c) const {
            return std::string("SetFleet ") + (c.fleet.active ? "on" : "off") + " parking " +
                   std::to_string(c.fleet.parking) + ", " + std::to_string(c.fleet.units.size()) + " units";
        }
        std::string operator()(const cmd::BuyUnit& c) const { return "BuyUnit " + c.unit; }
        std::string operator()(const cmd::SellUnit& c) const { return "SellUnit " + c.unit; }
        std::string operator()(const cmd::SetFleetOwned& c) const {
            return "SetFleetOwned " + c.unit + " " + std::to_string(c.count);
        }
        std::string operator()(const cmd::SetFleetPrice& c) const {
            return "SetFleetPrice " + c.unit + " " + std::to_string(c.cost) + "/" + std::to_string(c.sale);
        }
        std::string operator()(const cmd::SetUnitAvailable& c) const {
            return "SetUnitAvailable " + c.unit + (c.available ? " on" : " off");
        }
        std::string operator()(const cmd::SetProfileData& c) const {
            return "SetProfileData " + c.mod + " " + c.key + " = " + data_text(c.value);
        }
        std::string operator()(const cmd::RemoveProfileData& c) const {
            return "RemoveProfileData " + c.mod + " " + c.key;
        }
        std::string operator()(const cmd::DeployUnit& c) const {
            return "DeployUnit " + c.unit + " " + id_text(c.object);
        }
        std::string operator()(const cmd::SetArrestValue& c) const {
            return "SetArrestValue " + id_text(c.person) + " value " + std::to_string(static_cast<int>(c.what)) +
                   " = " + std::to_string(c.value);
        }
        std::string operator()(const cmd::PushOrder& c) const {
            return "PushOrder " + id_text(c.object) + " kind " + std::to_string(static_cast<int>(c.kind));
        }
        std::string operator()(const cmd::PushCustomAction& c) const {
            return "PushCustomAction " + id_text(c.object) + " '" + c.name + "'";
        }
        std::string operator()(const cmd::FinishCustomAction& c) const {
            return "FinishCustomAction " + id_text(c.object);
        }
        std::string operator()(const cmd::ShowCeiling& c) const {
            return "ShowCeiling " + id_text(c.object) + (c.show ? " on" : " off");
        }
        std::string operator()(const cmd::SetPersonBehaviour& c) const {
            if (c.what == cmd::BehaviourSetting::EnteredHouse)
                return "EnteredHouse " + id_text(c.person) + " " + id_text(c.house);
            return "SetPersonBehaviour " + id_text(c.person) + " " + std::to_string(static_cast<int>(c.what)) +
                   " = " + std::to_string(c.value) + (c.flag ? " on" : " off") + " '" + c.text + "'";
        }
        std::string operator()(const cmd::StopMovement& c) const {
            return "StopMovement " + id_text(c.object);
        }
        std::string operator()(const cmd::SetDaySpeed& c) const {
            return "SetDaySpeed " + std::to_string(c.speed);
        }
        std::string operator()(const cmd::SetMoverClass& c) const {
            return "SetMoverClass " + id_text(c.object) + " " + std::to_string(c.mover_class);
        }
        std::string operator()(const cmd::SetAreaTerrain& c) const {
            return "SetVirtualObjectTerrain " + std::to_string(c.area) + " " + c.terrain;
        }
        std::string operator()(const cmd::CreateArea& c) const {
            return std::string(c.circle ? "CreateCircle " : "CreateBox ") + c.name;
        }
        std::string operator()(const cmd::RemoveArea& c) const { return "RemoveArea " + c.name; }
        std::string operator()(const cmd::CreatePath& c) const { return "CreatePath " + c.name; }
        std::string operator()(const cmd::AddPathPoint& c) const {
            return "AddPathPoint " + c.name + " " + vec_text(c.point);
        }
        std::string operator()(const cmd::SetPathLoop& c) const {
            return "SetPathLoop " + c.name + (c.loop ? " true" : " false");
        }
        std::string operator()(const cmd::RemovePath& c) const { return "RemovePath " + c.name; }
        std::string operator()(const cmd::CreateSpawner& c) const {
            return "CreateSpawner " + c.name + " " + c.path + " " + std::to_string(c.interval) + " " +
                   std::to_string(c.limit);
        }
        std::string operator()(const cmd::AddSpawnPrototype& c) const {
            return "AddSpawnPrototype " + c.name + " " + c.prototype + " " + std::to_string(c.weight);
        }
        std::string operator()(const cmd::SetSpawnerInterval& c) const {
            return "SetSpawnerInterval " + c.name + " " + std::to_string(c.seconds);
        }
        std::string operator()(const cmd::SetSpawnerLimit& c) const {
            return "SetSpawnerLimit " + c.name + " " + std::to_string(c.limit);
        }
        std::string operator()(const cmd::RemoveSpawner& c) const { return "RemoveSpawner " + c.name; }
        std::string operator()(const cmd::SetTimeOfDay& c) const {
            return "SetTimeOfDay " + std::to_string(c.seconds);
        }
        std::string operator()(const cmd::SetDayCycle& c) const {
            return "SetDayCycle " + std::to_string(c.night_from) + " " + std::to_string(c.night_to);
        }
        std::string operator()(const cmd::SetTrafficEnabled& c) const {
            return c.enabled ? "SetTrafficEnabled on" : "SetTrafficEnabled off";
        }
        std::string operator()(const cmd::CloseRoad& c) const {
            return "CloseRoad " + std::to_string(c.closure) + " " + vec_text(c.from) +
                   (c.radius > 0 ? " radius " + std::to_string(c.radius) : " to " + vec_text(c.to)) + " for " +
                   std::to_string(c.who);
        }
        std::string operator()(const cmd::OpenRoad& c) const { return "OpenRoad " + std::to_string(c.closure); }
        std::string operator()(const cmd::SetSignalPhase& c) const {
            return "SetSignalPhase " + std::to_string(c.signal) + " " + std::to_string(c.phase) + " for " +
                   std::to_string(c.seconds);
        }
        std::string operator()(const cmd::SetSignalMode& c) const {
            return "SetSignalMode " + std::to_string(c.signal) + " " + std::to_string(c.mode);
        }
        std::string operator()(const cmd::PlaySound& c) const {
            return "PlaySound '" + c.path + "' at " + vec_text(c.position) + (c.loop ? " looping" : "");
        }
        std::string operator()(const cmd::StopSound& c) const { return "StopSound " + std::to_string(c.sound); }
        std::string operator()(const cmd::MoveSound& c) const {
            return "MoveSound " + std::to_string(c.sound) + " to " + vec_text(c.position);
        }
        std::string operator()(const cmd::AttachSound& c) const {
            return std::string(c.attach ? "AttachSound " : "UnattachSound ") + std::to_string(c.sound) + " " +
                   id_text(c.object);
        }
        std::string operator()(const cmd::SetSoundVolume& c) const {
            return "SetSoundVolume " + std::to_string(c.sound) + " = " + std::to_string(c.volume);
        }
        std::string operator()(const cmd::SetRotation& c) const { return "SetRotation " + id_text(c.object); }
        std::string operator()(const cmd::ShowMessage& c) const {
            const char* kind = c.kind == MessageKind::HintWindow ? "ShowHint '"
                               : c.kind == MessageKind::Video ? "PlayVideo '"
                               : c.kind == MessageKind::Supervisor ? "ShowSupervisor '"
                                                                   : "ShowTicker '";
            return kind + c.text + "'";
        }
        std::string operator()(const cmd::ChangePrototype& c) const {
            return "ChangePrototype " + id_text(c.object) + " " + c.prototype;
        }
        std::string operator()(const cmd::ChangeModel& c) const {
            return "ChangeModel " + id_text(c.object) + " " + c.model;
        }
        std::string operator()(const cmd::SetMaxPassengers& c) const {
            return "SetMaxPassengers " + id_text(c.vehicle) + " " + std::to_string(c.max);
        }
        std::string operator()(const cmd::SetVehicleRole& c) const {
            return "SetVehicleRole " + id_text(c.vehicle) + " " + std::to_string(c.type);
        }
        std::string operator()(const cmd::Pursue& c) const {
            return "Pursue " + id_text(c.object) + " " + id_text(c.target);
        }
        std::string operator()(const cmd::Escape& c) const {
            return "Escape " + id_text(c.object);
        }
        std::string operator()(const cmd::SetObjectPath& c) const {
            return "SetObjectPath " + id_text(c.object) + " " + c.path;
        }
        std::string operator()(const cmd::RemoveFromRouter& c) const {
            return "RemoveFromRouter " + id_text(c.object);
        }
        std::string operator()(const cmd::HealPerson& c) const {
            return "HealPerson " + id_text(c.person) + " " + std::to_string(c.amount);
        }
        std::string operator()(const cmd::SetCurrentPathSpeed& c) const {
            return "SetCurrentPathSpeed " + id_text(c.object) + " " + std::to_string(c.speed);
        }
        std::string operator()(const cmd::SetPathPaused& c) const {
            return "SetPathPaused " + id_text(c.object) + (c.paused ? " true" : " false");
        }
        std::string operator()(const cmd::SetSpawnPointEnabled& c) const {
            return "SetSpawnPointEnabled " + c.name + (c.enabled ? " true" : " false");
        }
        std::string operator()(const cmd::SetPathOnFinishDeleteObject& c) const {
            return "SetPathOnFinishDeleteObject " + std::to_string(c.path_index) + " " +
                   (c.delete_on_finish ? "true" : "false");
        }
        std::string operator()(const cmd::SetMaxTransports& c) const {
            return "SetMaxTransports " + id_text(c.vehicle) + " " + std::to_string(c.max);
        }
        std::string operator()(const cmd::RemovePassenger& c) const {
            return "RemovePassenger " + id_text(c.person) + " from " + id_text(c.vehicle);
        }
        std::string operator()(const cmd::AddTransport& c) const {
            return "AddTransport " + id_text(c.person) + " into " + id_text(c.vehicle);
        }
        std::string operator()(const cmd::RemoveTransport& c) const {
            return "RemoveTransport " + id_text(c.person) + " from " + id_text(c.vehicle);
        }
        std::string operator()(const cmd::SetEnclosedPerson& c) const {
            return "SetEnclosedPerson " + id_text(c.person) + " in " + id_text(c.vehicle);
        }
        std::string operator()(const cmd::RemoveEnclosedPerson& c) const {
            return "RemoveEnclosedPerson " + id_text(c.vehicle);
        }
        std::string operator()(const cmd::SetPersonResistance& c) const {
            return "SetPersonResistance " + id_text(c.person) + " (" + std::string(injury_reason_name(c.reason)) +
                   ") = " + std::to_string(c.value);
        }
        std::string operator()(const cmd::AttachObject& c) const {
            return "AttachObject " + id_text(c.object) + (c.on ? " to " : " off ") + id_text(c.person);
        }
        std::string operator()(const cmd::CallDog& c) const {
            return "CallDog " + id_text(c.object) + " calls " + id_text(c.dog);
        }
        std::string operator()(const cmd::SetCarried& c) const {
            return "SetCarried " + id_text(c.person) + (c.on ? " by " : " no longer by ") + id_text(c.carrier);
        }
        std::string operator()(const cmd::DogSearch& c) const { return "DogSearch " + id_text(c.object); }
        std::string operator()(const cmd::ExecuteCommand& c) const {
            return "ExecuteCommand " + id_text(c.object) + " '" + c.command + "'";
        }
        std::string operator()(const cmd::SetData& c) const {
            return "SetData " + data_owner_text(c.owner) + " " + c.key + " = " + data_text(c.value);
        }
        std::string operator()(const cmd::RemoveData& c) const {
            return "RemoveData " + data_owner_text(c.owner) + " " + c.key;
        }
        std::string operator()(const cmd::AddData& c) const {
            return "AddData " + data_owner_text(c.owner) + " " + c.key + " + " + std::to_string(c.delta);
        }
        std::string operator()(const cmd::SetDataPrivate& c) const { return "SetDataPrivate " + c.key; }
        std::string operator()(const cmd::AddTag& c) const {
            return "AddTag " + id_text(c.object) + " " + c.tag;
        }
        std::string operator()(const cmd::RemoveTag& c) const {
            return "RemoveTag " + id_text(c.object) + " " + c.tag;
        }
        std::string operator()(const cmd::StartTimer& c) const {
            return std::string(c.repeat ? "StartTimer every " : "StartTimer after ") +
                   std::to_string(c.seconds) + " s " + c.callback;
        }
        std::string operator()(const cmd::CancelTimer& c) const {
            return "CancelTimer " + std::to_string(c.timer);
        }
        std::string operator()(const cmd::CancelObjectTimers& c) const {
            return "CancelObjectTimers " + id_text(c.object);
        }
        std::string operator()(const cmd::SetTimerPaused& c) const {
            return (c.paused ? "PauseTimer " : "ResumeTimer ") + std::to_string(c.timer);
        }
        std::string operator()(const cmd::SubscribeEvent& c) const {
            return "SubscribeEvent " + c.event + " -> " + c.callback;
        }
        std::string operator()(const cmd::UnsubscribeEvent& c) const {
            return "UnsubscribeEvent " + std::to_string(c.subscription);
        }
        std::string operator()(const cmd::RaiseEvent& c) const {
            return "RaiseEvent " + c.event;
        }
        std::string operator()(const cmd::JoinPlayer& c) const {
            return "JoinPlayer " + std::to_string(c.player.value) + " '" + c.name + "'";
        }
        std::string operator()(const cmd::LeavePlayer& c) const {
            return "LeavePlayer " + std::to_string(c.player.value);
        }
        std::string operator()(const cmd::CreateWidget& c) const {
            return "CreateWidget kind " + std::to_string(static_cast<int>(c.widget.kind)) + " in " +
                   std::to_string(c.parent) + " '" + c.widget.text + "'";
        }
        std::string operator()(const cmd::SetWidget& c) const {
            return "SetWidget " + std::to_string(c.widget) + " property " +
                   std::to_string(static_cast<int>(c.property));
        }
        std::string operator()(const cmd::SetWidgetItem& c) const {
            return "SetWidgetItem " + std::to_string(c.widget) + " op " + std::to_string(static_cast<int>(c.op));
        }
        std::string operator()(const cmd::BindKey& c) const {
            return "BindKey " + c.action + " " + c.key;
        }
        std::string operator()(const cmd::UnbindKey& c) const {
            return "UnbindKey " + c.action;
        }
        std::string operator()(const cmd::KeyPress& c) const {
            return "KeyPress " + c.action;
        }
        std::string operator()(const cmd::DestroyWidget& c) const {
            return c.script != 0 ? "DestroyWidgets of script " + std::to_string(c.script)
                                 : "DestroyWidget " + std::to_string(c.widget);
        }
        std::string operator()(const cmd::UiInput& c) const {
            return "UiInput " + std::to_string(c.widget) + " kind " + std::to_string(static_cast<int>(c.kind)) +
                   " = " + std::to_string(c.value);
        }
        std::string operator()(const cmd::SetUiField& c) const {
            return "SetUiField " + std::to_string(c.document) + " " + c.table + "[" + std::to_string(c.row) + "]." +
                   c.field.name;
        }
        std::string operator()(const cmd::RemoveUiRows& c) const {
            return "RemoveUiRows " + std::to_string(c.document) + " " + c.table;
        }
        std::string operator()(const cmd::SetUiAction& c) const {
            return "SetUiAction " + std::to_string(c.document) + " " + c.name;
        }
        std::string operator()(const cmd::SendUiNote& c) const {
            return "SendUiNote " + std::to_string(c.document) + " " + c.name;
        }
        std::string operator()(const cmd::UiAction& c) const {
            return "UiAction " + std::to_string(c.document) + " " + c.name;
        }
        std::string operator()(const cmd::RegisterCallout& c) const {
            return "RegisterCallout " + c.name;
        }
        std::string operator()(const cmd::SetCalloutRule& c) const {
            return "SetCalloutRule " + std::to_string(static_cast<int>(c.rule)) + " " + c.name;
        }
        std::string operator()(const cmd::StartCallout& c) const {
            return "StartCallout " + c.name;
        }
        std::string operator()(const cmd::SetCallout& c) const {
            return "SetCallout #" + std::to_string(c.call) + " value " +
                   std::to_string(static_cast<int>(c.value));
        }
        std::string operator()(const cmd::AddObjective& c) const {
            return "AddObjective of call #" + std::to_string(c.call) + " kind " +
                   std::to_string(static_cast<int>(c.kind));
        }
        std::string operator()(const cmd::CompleteObjective& c) const {
            return "CompleteObjective #" + std::to_string(c.objective) + (c.success ? " ok" : " fail");
        }
        std::string operator()(const cmd::SetMenuPause& c) const {
            return std::string("SetMenuPause ") + (c.paused ? "on" : "off");
        }
        std::string operator()(const cmd::SetLook& c) const {
            return "SetLook " + (c.setting.empty() ? std::string("all") : c.setting) +
                   (c.clear ? " clear" : " " + std::to_string(c.x));
        }
        std::string operator()(const cmd::SetWeatherTarget& c) const {
            return "SetWeatherTarget rain " + std::to_string(c.values.rain) + " snow " +
                   std::to_string(c.values.snow) + " storm " + std::to_string(c.values.storm) + " over " +
                   std::to_string(c.seconds) + " s";
        }
        std::string operator()(const cmd::SetEventFrequency& c) const {
            return "SetEventFrequency " + std::to_string(c.factor);
        }
        std::string operator()(const cmd::SetHook& c) const {
            return std::string("SetHook ") + hook_name(c.hook) + " -> " + c.callback;
        }
        std::string operator()(const cmd::ClearHook& c) const {
            return std::string("ClearHook ") + hook_name(c.hook) + " -> " + c.callback;
        }
        std::string operator()(const cmd::ShowFreeplayEvent& c) const {
            return "ShowFreeplayEvent " + c.key;
        }
        std::string operator()(const cmd::FinishFreeplayEvent& c) const {
            return "FinishFreeplayEvent #" + std::to_string(c.id) + (c.success ? " ok" : " fail");
        }
        std::string operator()(const cmd::MissionInput&) const { return "MissionInput"; }
        std::string operator()(const cmd::SetHighlight& c) const { return "SetHighlight " + id_text(c.object); }
        std::string operator()(const cmd::SetMessageGroup& c) const { return "SetMessageGroup " + c.group; }
        std::string operator()(const cmd::FlashNow&) const { return "FlashNow"; }
        std::string operator()(const cmd::SetAtmosphere& c) const {
            return "SetAtmosphere " + vec_text(c.color);
        }
        std::string operator()(const cmd::SetWeather& c) const {
            return "SetWeather " + c.state;
        }
        std::string operator()(const cmd::EndFreeplay&) const {
            return "EndFreeplay";
        }
        std::string operator()(const cmd::CameraMove& c) const {
            return std::string("CameraMove") + (c.restore ? " restore" : "");
        }
        std::string operator()(const cmd::CameraFollow& c) const {
            return "CameraFollow #" + std::to_string(c.follow.value) + " #" + std::to_string(c.look_at.value);
        }
        std::string operator()(const cmd::CameraSpin&) const {
            return "CameraSpin";
        }
        std::string operator()(const cmd::CameraShake&) const {
            return "CameraShake";
        }
        std::string operator()(const cmd::CameraShakeEnabled& c) const {
            return std::string("CameraShakeEnabled ") + (c.enabled ? "1" : "0");
        }
        std::string operator()(const cmd::CameraLock& c) const {
            return std::string(c.locked ? "CameraLock " : "CameraUnlock ") + std::to_string(c.locks);
        }
        std::string operator()(const cmd::InvertWheel& c) const {
            return std::string("InvertWheel ") + std::to_string(c.directions) + (c.inverted ? " on" : " off");
        }
        std::string operator()(const cmd::SetCameraPitchLimit&) const {
            return "SetCameraPitchLimit";
        }
        std::string operator()(const cmd::PlayMusic& c) const {
            return "PlayMusic " + c.soundtrack;
        }
        std::string operator()(const cmd::SetMusicLevel&) const {
            return "SetMusicLevel";
        }
        std::string operator()(const cmd::SetAmbientVolume& c) const {
            return "SetAmbientVolume " + c.name;
        }
        std::string operator()(const cmd::AddMissionObjective& c) const {
            return "AddMissionObjective " + c.key;
        }
        std::string operator()(const cmd::RemoveMissionObjective& c) const {
            return "RemoveMissionObjective " + c.key;
        }
        std::string operator()(const cmd::RemoveAllMissionObjectives&) const {
            return "RemoveAllMissionObjectives";
        }
        std::string operator()(const cmd::SetMissionObjectiveState& c) const {
            return "SetMissionObjectiveState " + c.key;
        }
        std::string operator()(const cmd::StartMissionTimer& c) const {
            return "StartMissionTimer " + c.name;
        }
        std::string operator()(const cmd::StopMissionTimer& c) const {
            return "StopMissionTimer " + c.name;
        }
        std::string operator()(const cmd::SetMissionTimerPaused& c) const {
            return std::string(c.paused ? "PauseMissionTimer " : "ResumeMissionTimer ") + c.name;
        }
        std::string operator()(const cmd::StartMissionCountdown& c) const {
            return "StartMissionCountdown " + std::to_string(c.seconds);
        }
        std::string operator()(const cmd::StopMissionCountdown&) const { return "StopMissionCountdown"; }
        std::string operator()(const cmd::SetMissionCountdownColor&) const { return "SetMissionCountdownColor"; }
        std::string operator()(const cmd::IncMissionCounter& c) const {
            return "IncMissionCounter " + c.name + " " + std::to_string(c.delta);
        }
        std::string operator()(const cmd::SetMissionCounter& c) const {
            return "SetMissionCounter " + c.name + " " + std::to_string(c.value);
        }
        std::string operator()(const cmd::SetLiquidActive& c) const {
            return std::string(c.active ? "ActivateLiquid " : "DeactivateLiquid ") + c.name;
        }
        std::string operator()(const cmd::SetWaitingPointActive& c) const {
            return std::string(c.active ? "ActivateWaitingPoint " : "DeactivateWaitingPoint ") + c.name;
        }
        std::string operator()(const cmd::SetTriggerActive& c) const {
            return std::string(c.active ? "ActivateTrigger " : "DeactivateTrigger ") + c.name;
        }
        std::string operator()(const cmd::SetMissionCommentPlaying& c) const {
            return "SetMissionCommentPlaying " + std::to_string(c.ticks);
        }
        std::string operator()(const cmd::SetMissionActive& c) const {
            return c.active ? "StartMission" : "StopMission";
        }
        std::string operator()(const cmd::ResetMissionCounters&) const { return "ResetMissionCounters"; }
        std::string operator()(const cmd::PauseMissionCountdown& c) const {
            return c.paused ? "PauseMissionCountdown" : "ResumeMissionCountdown";
        }
        std::string operator()(const cmd::ModifyMissionTimer& c) const {
            return "ModifyMissionTimer " + c.name + " " + std::to_string(c.seconds);
        }
        std::string operator()(const cmd::SetMissionCutscene& c) const {
            return c.running ? "StartCutScene" : "EndCutScene";
        }
        std::string operator()(const cmd::SetMissionBlackBars& c) const {
            return c.shown ? "ShowBlackBars" : "HideBlackBars";
        }
        std::string operator()(const cmd::EndMission& c) const {
            return "EndMission " + std::to_string(c.result) + " " + c.fail_reason;
        }
        std::string operator()(const cmd::SetMissionUpdateOnPause& c) const {
            return std::string("SetMissionUpdateOnPause ") + (c.enabled ? "on" : "off");
        }
        std::string operator()(const cmd::AnnounceSquadArrival& c) const {
            return "AnnounceSquadArrival " + id_text(c.object);
        }
        std::string operator()(const cmd::EquipWeapon& c) const {
            return std::string(c.draw ? "DrawWeapon " : "HolsterWeapon ") + id_text(c.person);
        }
        std::string operator()(const cmd::Shoot& c) const {
            return "Shoot " + id_text(c.person) + " at " + id_text(c.target);
        }
        std::string operator()(const cmd::FistFight& c) const {
            return "FistFight " + id_text(c.person) + " with " + id_text(c.target);
        }
        std::string operator()(const cmd::ThrowAction& c) const {
            return "Throw " + std::to_string(static_cast<int>(c.kind)) + " " + id_text(c.person) + " at " +
                   vec_text(c.point);
        }
        std::string operator()(const cmd::AimAction& c) const {
            return std::string(c.end ? "AimEnd " : "PrepareAim ") + id_text(c.person);
        }
        std::string operator()(const cmd::SetTrainWaggon& c) const {
            return std::string(c.on ? "Couple " : "Uncouple ") + id_text(c.waggon) + " at train " + id_text(c.train);
        }
        std::string operator()(const cmd::HitchVehicle& c) const {
            return c.on ? "Hitch " + id_text(c.follower) + " behind " + id_text(c.leader)
                        : "Unhitch " + id_text(c.follower);
        }
        std::string operator()(const cmd::SetHitchAxle& c) const {
            return "SetHitchAxle " + id_text(c.follower) + " " + std::to_string(c.x);
        }
        std::string operator()(const cmd::SetCombat& c) const {
            return "SetCombat " + id_text(c.object) + " value " + std::to_string(static_cast<int>(c.what)) + " = " +
                   std::to_string(c.value);
        }
        std::string operator()(const cmd::SetLight& c) const {
            return "SetLight " + id_text(c.object) + " kind " + std::to_string(static_cast<int>(c.kind)) + " = " +
                   std::to_string(c.value);
        }
        std::string operator()(const cmd::SetLightGroup& c) const {
            return "SetLightGroup " + id_text(c.object) + " \"" + c.group + "\" " + (c.on ? "on" : "off");
        }
        std::string operator()(const cmd::SetBeacon& c) const {
            return "SetBeacon " + id_text(c.object) + " \"" + c.beacon + "\" op " +
                   std::to_string(static_cast<int>(c.op));
        }
        std::string operator()(const cmd::SetLightSync& c) const {
            return "SetLightSync " + id_text(c.object) + (c.sync ? " on" : " off");
        }
        std::string operator()(const cmd::SetLightEnabled& c) const {
            return "SetLightEnabled " + id_text(c.object) + " light " + std::to_string(c.light) +
                   (c.enabled ? " on" : " off");
        }
        std::string operator()(const cmd::LightOnAction& c) const {
            return std::string(c.on ? "LightOn " : "LightOff ") + id_text(c.object);
        }
        std::string operator()(const cmd::SetObjectAnimation& c) const {
            return "SetObjectAnimation " + id_text(c.object) + " op " + std::to_string(static_cast<int>(c.op)) +
                   " '" + c.animation + "' " + std::to_string(c.time);
        }
        std::string operator()(const cmd::SetChildTransform& c) const {
            return "SetChildTransform " + id_text(c.object) + " '" + c.child + "'";
        }
        std::string operator()(const cmd::SetChildEnabled& c) const {
            return "SetChildEnabled " + id_text(c.object) + " '" + c.child + "' " + (c.enabled ? "on" : "off");
        }
        std::string operator()(const cmd::PlayDoorAnimation& c) const {
            return "PlayDoorAnimation " + id_text(c.object) + " '" + c.door + "' " + (c.open ? "open" : "close");
        }
        std::string operator()(const cmd::PushLadder& c) const {
            return "PushLadder " + id_text(c.object) + " op " + std::to_string(static_cast<int>(c.op));
        }
        std::string operator()(const cmd::WaterAirAction& c) const {
            return "WaterAir " + std::to_string(static_cast<int>(c.kind)) + " " + id_text(c.object) + " target " +
                   id_text(c.target) + " " + std::to_string(c.value);
        }
        std::string operator()(const cmd::SetWaterAir& c) const {
            return "SetWaterAir " + id_text(c.object) + " value " + std::to_string(static_cast<int>(c.what)) + " = " +
                   std::to_string(c.value);
        }
        std::string operator()(const cmd::SetPhysics& c) const {
            return "SetPhysics " + id_text(c.object) + " value " + std::to_string(static_cast<int>(c.what)) + " = " +
                   std::to_string(c.value) + " " + vec_text(c.vec);
        }
        std::string operator()(const cmd::ApplyForce& c) const {
            return std::string(c.impulse ? "ApplyImpulse " : "ApplyForce ") + id_text(c.object) + " " +
                   vec_text(c.force) + " at " + vec_text(c.point);
        }
        std::string operator()(const cmd::ExplosionForce& c) const {
            return "ExplosionForce " + id_text(c.object) + " radius " + std::to_string(c.radius) + " speed " +
                   std::to_string(c.speed);
        }
        std::string operator()(const cmd::SetVehicleBody& c) const {
            return "SetVehicleBody " + id_text(c.object) + " size " + std::to_string(c.length) + " " +
                   std::to_string(c.width) + " " + std::to_string(c.height) + " mass " + std::to_string(c.mass) +
                   " centre " + std::to_string(c.centre_height) + " crumple " + std::to_string(c.crumple_ends) +
                   " " + std::to_string(c.crumple_sides);
        }
        std::string operator()(const cmd::LaunchVehicle& c) const {
            return "LaunchVehicle " + id_text(c.object) + " at " + std::to_string(c.speed);
        }
        std::string operator()(const cmd::SetVehicleGrip& c) const {
            return "SetVehicleGrip " + id_text(c.object) + " along " + std::to_string(c.along) + " across " +
                   std::to_string(c.across);
        }
        std::string operator()(const cmd::SetVehicleHandling& c) const {
            return "SetVehicleHandling " + id_text(c.object) + " " + std::to_string(static_cast<int>(c.what)) +
                   " " + std::to_string(c.value);
        }
        std::string operator()(const cmd::ReleaseVehicleBody& c) const {
            return "ReleaseVehicleBody " + id_text(c.object);
        }
        std::string operator()(const cmd::DentVehicle& c) const {
            return "DentVehicle " + id_text(c.object) + " " + vec_text(c.point) + " towards " +
                   vec_text(c.direction) + " depth " + std::to_string(c.depth);
        }
        std::string operator()(const cmd::RepairVehicle& c) const { return "RepairVehicle " + id_text(c.object); }
        std::string operator()(const cmd::ThrowDebris& c) const {
            return "ThrowDebris " + id_text(c.object) + " " + vec_text(c.point) + " out " + vec_text(c.out) +
                   " strength " + std::to_string(c.strength);
        }
        std::string operator()(const cmd::PlaceEffect& c) const {
            return "PlaceEffect kind " + std::to_string(c.kind) + " on " + id_text(c.object) + " at " +
                   vec_text(c.position) + " size " + std::to_string(c.size) + " seconds " + std::to_string(c.seconds);
        }
        std::string operator()(const cmd::ChangeEffect& c) const {
            return "ChangeEffect " + std::to_string(c.effect) + " what " + std::to_string(c.what) + " " +
                   vec_text(c.value);
        }
        std::string operator()(const cmd::StopEffect& c) const {
            return "StopEffect " + std::to_string(c.effect) + " on " + id_text(c.object);
        }
        std::string operator()(const cmd::SwitchParticles& c) const {
            return "SwitchParticles " + id_text(c.object) + (c.on ? " on" : " off");
        }
        std::string operator()(const cmd::SetInterface& c) const {
            return "SetInterface player " + std::to_string(c.player.value) +
                   (c.reset ? std::string(" reset")
                            : " part " + std::to_string(c.part) + (c.shown ? " shown" : " hidden") + " groups " +
                                  std::to_string(c.groups));
        }
        std::string operator()(const cmd::FreeEnclosedPerson& c) const {
            return "FreeEnclosedPerson " + id_text(c.vehicle);
        }
        std::string operator()(const cmd::JoinScene& c) const {
            return "JoinScene " + id_text(c.object) + " '" + c.scene + "' on " + id_text(c.vehicle);
        }
        std::string operator()(const cmd::CancelScene& c) const { return "CancelScene " + id_text(c.vehicle); }
    };
    return command.visit(Visitor{});
}

} // namespace oe::sim
