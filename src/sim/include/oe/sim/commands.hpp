#pragma once
// Commands: the only way to change the simulation's state.
//
// UI input, scripts, AI, remote players and replays all produce the same
// commands (docs/architecture.md). A command names its objects by ObjectId and
// is a plain value: it can be copied to another thread, written to a replay or
// sent over the network with encode() / decode().
//
// Actions follow the legacy script API: every vehicle and person has a queue of
// actions (move, wait, turn, enter or leave a vehicle, follow a path), and a
// command adds an action to that queue in one of the legacy insert modes.

#include "oe/core/bytes.hpp"
#include "oe/core/math.hpp"
#include "oe/core/result.hpp"
#include "oe/sim/fire.hpp"
#include "oe/sim/ids.hpp"
#include "oe/sim/persons.hpp"

#include <cstdint>
#include <string>
#include <variant>
#include <vector>

namespace oe::sim {

// Where a new action goes in the queue. Values as the legacy ActionInsertMode.
enum class ActionInsert : std::uint8_t {
    Append = 0,           // after the last action
    Insert = 1,           // before the current action, which resumes afterwards
    InsertAfterFirst = 2, // after the current action
    InsertBeforeLast = 3, // before the last action
    NewList = 4,          // replaces every action
    ReplaceFirst = 5,     // replaces the current action
};

// How a vehicle responds. Responding is driving with emergency lights or siren.
enum class Response : std::uint8_t {
    None = 0,           // normal driving, right-hand lane
    Lights = 1,         // emergency lights only: calmer, but fast
    LightsAndSiren = 2, // lights and siren: the aggressive response
};

namespace cmd {

// Drive or walk to `target`. Vehicles use the road network, people the walk grid.
struct MoveTo {
    ObjectId object;
    Vec3 target;
    ActionInsert insert = ActionInsert::NewList;
};
// Follow the map path named `path` from its first point to its last.
struct FollowPath {
    ObjectId object;
    std::string path;
    ActionInsert insert = ActionInsert::NewList;
};
struct Wait {
    ObjectId object;
    float seconds = 0;
    ActionInsert insert = ActionInsert::Append;
};
// Turn on the spot (people) or in place (vehicles, for now) to face `target`.
struct TurnTo {
    ObjectId object;
    Vec3 target;
    ActionInsert insert = ActionInsert::NewList;
};
// The person walks to the vehicle and gets in.
struct EnterVehicle {
    ObjectId person;
    ObjectId vehicle;
    ActionInsert insert = ActionInsert::NewList;
};
// The person gets out of the vehicle it is in.
struct LeaveVehicle {
    ObjectId person;
    ActionInsert insert = ActionInsert::NewList;
};
struct ClearActions {
    ObjectId object;
};
struct SetPosition {
    ObjectId object;
    Vec3 position;
};
struct SetHeading {
    ObjectId object;
    float heading = 0; // radians around +Z, 0 along +X
};
// Top speed in world units per second; 0 restores the default of the object's kind.
struct SetMaxSpeed {
    ObjectId object;
    float speed = 0;
};
struct SetHidden {
    ObjectId object;
    bool hidden = false;
};
struct SetCommandable {
    ObjectId object;
    bool commandable = true;
};
struct SetOwner {
    ObjectId object;
    PlayerId owner;
};
// Creates an object. Its id is the next free id; an ObjectSpawned event reports it.
struct Spawn {
    ObjectKind kind = ObjectKind::Object;
    std::string prototype;
    std::string name;
    Vec3 position;
    float heading = 0;
    PlayerId owner;
};
struct Remove {
    ObjectId object;
};
// How urgently a vehicle drives (docs/legacy/engine.md, "Movement and navigation").
struct SetResponse {
    ObjectId object;
    Response response = Response::None;
};
// The object runs from danger at `from` to a reachable place at least `radius`
// away. Inserted before the current action by default, so that what it was doing
// (e.g. following its path) resumes afterwards. Scripts and danger sources (fire,
// explosions) use it.
struct Flee {
    ObjectId object;
    Vec3 from;
    float radius = 0;
    ActionInsert insert = ActionInsert::Insert;
};
// Sends several objects to one place, each to its own spot around `target`, so
// that a group spreads out instead of queueing for one point.
struct MoveGroup {
    std::vector<ObjectId> objects;
    Vec3 target;
    ActionInsert insert = ActionInsert::NewList;
};


// --- Fire (fire.hpp, docs/fire.md). The game only, except ExtinguishAction. ---

// Sets fire to an object (every fire of it, or the first only: FireParams::burn_ignites_all)
// or to one fire. With `heat` > 0, adds that much heat instead, which ignites what
// reaches its ignition heat.
struct Ignite {
    ObjectId object;
    FireId fire; // if set, this fire only (`object` may be none)
    float heat = 0;
};
// Puts the fires out at once, with no heat left (StopBurning).
struct StopBurning {
    ObjectId object;
    FireId fire;
};
// Every fire of the world goes out (ExtinguishAllFires).
struct ExtinguishAll {};
// Puts `amount` units of an agent on an object's fires (or one fire), now.
struct Extinguish {
    ObjectId object;
    FireId fire;
    Agent agent = Agent::WaterJet;
    float amount = 0;
    ObjectId by; // who uses it (an electrical fire shocks a person using water)
};
// The object explodes; force 0 takes its material's force.
struct Explode {
    ObjectId object;
    float force = 0;
};
// An explosion at a point that belongs to no object.
struct ExplodeAt {
    Vec3 position;
    float force = 0;
    float radius = 0;
};
// Changes one value of an object or of a fire (FireValue).
struct SetFireValue {
    ObjectId object;
    FireId fire;
    FireValue what = FireValue::Temperature;
    float value = 0;
};
// Wind: direction on the ground and speed in m/s.
struct SetWind {
    Vec3 direction{1, 0, 0};
    float speed = 0;
};
// Changes a fire parameter by name (FireParams::table()).
struct SetFireParam {
    std::string name;
    float value = 0;
};
// A unit puts out a fire: moves into reach if needed, then delivers `rate` units of
// agent per second until the target stops burning. `target` may be a point (Air).
struct ExtinguishAction {
    ObjectId object;
    ObjectId target;
    FireId fire;
    Vec3 point;
    Agent agent = Agent::WaterJet;
    ExtinguishMode mode = ExtinguishMode::Hand;
    float rate = 0;
    ActionInsert insert = ActionInsert::Append;
};
// Applies fire heat or water cooling to a person (Person::ReceiveEnergy).
struct ReceivePersonEnergy {
    ObjectId person;
    bool is_water = false;
    float amount = 0;
};


// --- Commands of an object (legacy GameObject::AssignCommand and friends; world.hpp,
// ObjectCommand). The game only. Names compare without ASCII case. ---

// The object gets the command, enabled. If it has it already (in any case), nothing changes.
struct AssignCommand {
    ObjectId object;
    std::string name;
};
struct RemoveCommand {
    ObjectId object;
    std::string name;
};
// Enables or disables a command the object has; a name it lacks changes nothing.
struct EnableCommand {
    ObjectId object;
    std::string name;
    bool enabled = true;
};
struct DisableAllCommands {
    ObjectId object;
};
// --- Units: the rest of the legacy unit actions (docs/sim.md, "Unit actions"). ---

// Flies straight to `target` at flying height (helicopters, planes). With `land`, lands
// there, facing `heading` (radians around +Z, 0 to 2 pi) unless it is negative.
struct FlyTo {
    ObjectId object;
    Vec3 target;
    bool land = false;
    float heading = -1;
    ActionInsert insert = ActionInsert::NewList;
};
// The person goes into a building (an open house) where it stands, or comes out of it.
struct EnterHouse {
    ObjectId person;
    ObjectId house;
    ActionInsert insert = ActionInsert::NewList;
};
struct LeaveHouse {
    ObjectId person;
    ObjectId house; // the house it is in; none: whichever
    ActionInsert insert = ActionInsert::NewList;
};
// `object` walks to the vehicle and puts `person` into one of its transport places
// (a prisoner, a dog). Without `person`, the one it leads (Mover::linked).
struct PutInVehicle {
    ObjectId object;
    ObjectId vehicle;
    ObjectId person;
    ActionInsert insert = ActionInsert::NewList;
};
// Goes back to base: drives (or flies, or walks) to SimSetup::base and leaves the game
// there with everyone inside; without a base it leaves at once.
struct ReturnToBase {
    ObjectId object;
    ActionInsert insert = ActionInsert::NewList;
};
// The object removes itself when this action comes up (end of a scripted walk).
struct DeleteOwner {
    ObjectId object;
    ActionInsert insert = ActionInsert::Append;
};
// Plays an animation by name (Mover::animation); done at once for now.
struct SwitchAnim {
    ObjectId object;
    std::string animation;
    ActionInsert insert = ActionInsert::Append;
};
// Game speed for everyone: 0 pauses (commands are still applied), 1 is normal,
// 2 and 4 run that many ticks in the time of one. Values are clamped to 0..8.
struct SetGameSpeed {
    float speed = 1;
};
// The money the players have (legacy Mission::SetMoney); the game only.
struct SetMoney {
    std::int32_t amount = 0;
};
// Adds to the money (negative: spends); the game only.
struct AddMoney {
    std::int32_t amount = 0;
};
// Makes group `group` (1..kGroupCount) exactly these objects (an empty list
// clears it). Objects may be in several groups.
struct SetGroup {
    std::int32_t group = 0;
    std::vector<ObjectId> objects;
};


// --- Casualties (persons.hpp, docs/sim.md "Casualties"). The game only, except the
// actions Heal, Lift and UnloadPerson. ---

// Takes health (legacy Person::Hurt); at 0 the person is injured.
struct HurtPerson {
    ObjectId person;
    InjuryReason reason = InjuryReason::Unknown;
    float amount = 0;
};
// The person is injured now: lies down, its life drains (legacy Person::Injure).
struct InjurePerson {
    ObjectId person;
    InjuryReason reason = InjuryReason::Unknown;
};
struct KillPerson {
    ObjectId person;
    InjuryReason reason = InjuryReason::Unknown;
};
// Changes one value of a person (PersonValue).
struct SetPersonValue {
    ObjectId person;
    PersonValue what = PersonValue::Life;
    float value = 0;
};
// Contaminates a person with one kind, or cleans it of that kind.
enum class ContaminationKind : std::uint8_t { Atomic = 0, Chemical = 1, Biological = 2 };
struct Contaminate {
    ObjectId person;
    ContaminationKind kind = ContaminationKind::Atomic;
    bool on = true;
};
// `object` treats `target` (walks there first if it is not in reach) until the target's
// life is full again; with `keep_alive` it only holds the life (no gain, no drain) until
// it is given something else to do.
struct Heal {
    ObjectId object;
    ObjectId target;
    bool keep_alive = false;
    ActionInsert insert = ActionInsert::Append;
};
// `object` picks up the injured or drowning `target` and carries it.
struct Lift {
    ObjectId object;
    ObjectId target;
    ActionInsert insert = ActionInsert::Append;
};
// `object` puts down the person it carries, in front of it.
struct UnloadPerson {
    ObjectId object;
    ActionInsert insert = ActionInsert::NewList;
};

} // namespace cmd

// Unit groups: the keys 1..6 of the original, numbered from 1.
inline constexpr std::int32_t kGroupCount = 9;

// The order of the alternatives is part of the encoded form: only append.
using Command = std::variant<cmd::MoveTo, cmd::FollowPath, cmd::Wait, cmd::TurnTo, cmd::EnterVehicle,
                             cmd::LeaveVehicle, cmd::ClearActions, cmd::SetPosition, cmd::SetHeading,
                             cmd::SetMaxSpeed, cmd::SetHidden, cmd::SetCommandable, cmd::SetOwner, cmd::Spawn,
                             cmd::Remove, cmd::SetResponse, cmd::Flee, cmd::MoveGroup, cmd::Ignite,
                             cmd::StopBurning, cmd::ExtinguishAll, cmd::Extinguish, cmd::Explode, cmd::ExplodeAt,
                             cmd::SetFireValue, cmd::SetWind, cmd::SetFireParam, cmd::ExtinguishAction,
                             cmd::ReceivePersonEnergy, cmd::AssignCommand, cmd::RemoveCommand,
                             cmd::EnableCommand, cmd::DisableAllCommands,
                             cmd::FlyTo, cmd::EnterHouse, cmd::LeaveHouse,
                             cmd::PutInVehicle, cmd::ReturnToBase, cmd::DeleteOwner, cmd::SwitchAnim,
                             cmd::SetGameSpeed, cmd::SetMoney, cmd::AddMoney, cmd::SetGroup,
                             cmd::HurtPerson, cmd::InjurePerson, cmd::KillPerson, cmd::SetPersonValue,
                             cmd::Contaminate, cmd::Heal, cmd::Lift, cmd::UnloadPerson>;

// A command and who gave it.
struct CommandMessage {
    PlayerId issuer = kSystemPlayer;
    Command command;
};

// Appends the encoded message to `out`: u8 type, u32 issuer, then the fields in
// declaration order, little-endian (ids u32, floats IEEE 754, bools and enums u8,
// strings u32 byte count + UTF-8, lists u32 count + items; fire ids u32).
void encode(const CommandMessage& message, Bytes& out);
// Reads one message. Fails on unknown types, enum values out of range, numbers
// that are not finite, strings over 4096 bytes, lists over 4096 items and
// truncated input.
Result<CommandMessage> decode(ByteReader& in);

// Short text for logs and tests, e.g. "MoveTo #12 (100, 200, 0)".
std::string describe(const Command& command);

} // namespace oe::sim
