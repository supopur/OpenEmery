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

#include "oe/model/interface.hpp"
#include "oe/model/script_ui.hpp"
#include "oe/core/bytes.hpp"
#include "oe/core/math.hpp"
#include "oe/core/result.hpp"
#include "oe/sim/arrest.hpp"
#include "oe/sim/callouts.hpp"
#include "oe/sim/data.hpp"
#include "oe/sim/fire.hpp"
#include "oe/sim/fleet.hpp"
#include "oe/sim/hooks.hpp"
#include "oe/sim/hose.hpp"
#include "oe/sim/ids.hpp"
#include "oe/sim/lights.hpp"
#include "oe/sim/ladder.hpp"
#include "oe/sim/persons.hpp"
#include "oe/sim/physics.hpp"
#include "oe/sim/sounds.hpp"
#include "oe/sim/violence.hpp"
#include "oe/sim/weather.hpp"
#include "oe/sim/water_air.hpp"
#include "oe/sim/water.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <new>
#include <string>
#include <type_traits>
#include <utility>
#include <variant> // std::bad_variant_access
#include <vector>

namespace oe::sim {

namespace detail {

template <typename... Ts> struct TypeList {};

template <typename L> struct ListInfo;
template <typename... Ts> struct ListInfo<TypeList<Ts...>> {
    static constexpr std::size_t size = sizeof...(Ts);
    static constexpr std::size_t max_size = std::max({sizeof(Ts)...});
    static constexpr std::size_t max_align = std::max({alignof(Ts)...});
    template <typename T> static constexpr std::size_t index_of() {
        constexpr bool same[] = {std::is_same_v<T, Ts>...};
        for (std::size_t i = 0; i < sizeof...(Ts); ++i) {
            if (same[i]) {
                return i;
            }
        }
        return sizeof...(Ts);
    }
};

// Flat on purpose: a recursive lookup names a shorter list at every step, and with this many commands
// MSVC ran out of memory (C1060).
template <std::size_t I, typename T> struct Numbered { using type = T; };
template <typename Numbers, typename... Ts> struct NumberedList;
template <std::size_t... I, typename... Ts>
struct NumberedList<std::index_sequence<I...>, Ts...> : Numbered<I, Ts>... {};
template <std::size_t I, typename T> Numbered<I, T> numbered(const Numbered<I, T>&);
template <typename L> struct Numbering;
template <typename... Ts> struct Numbering<TypeList<Ts...>> {
    using type = NumberedList<std::make_index_sequence<sizeof...(Ts)>, Ts...>;
};

template <typename L> inline constexpr std::size_t list_size = ListInfo<L>::size;
template <typename L> inline constexpr std::size_t max_size = ListInfo<L>::max_size;
template <typename L> inline constexpr std::size_t max_align = ListInfo<L>::max_align;
template <typename T, typename L> inline constexpr std::size_t index_of = ListInfo<L>::template index_of<T>();
template <std::size_t I, typename L>
using type_at = typename decltype(numbered<I>(std::declval<const typename Numbering<L>::type&>()))::type;

} // namespace detail

// The police and carrying orders of Action::Type::Order (docs/sim.md "Police orders").
enum class OrderKind : std::uint8_t {
    Halt,           // stop civilians around (Action::agent: HaltType); lasts until cleared
    Redirect,       // turn approaching traffic back until cleared
    RedirectCar,    // a stopped vehicle turns round and drives back
    Negotiate,      // talks to a person for a while
    AskPerson,      // questions a person for a while
    SendPeople,     // civilians around a point flee from it
    Evacuate,       // a flying unit takes the civilians of a house (or around it) aboard
    EvacuatePerson, // a flying unit takes one person aboard
    Tag,            // reports a tag (event::ActionTag), done at once
    PickUp,         // picks up an object (Mover::carried_objects)
    Drop,           // puts down what it carries
    Pull,           // takes hold of an object and drags it behind (Mover::pulling)
    StopPull,       // lets go of the dragged object
    LoadUp,         // a vehicle takes an object or vehicle on board (crane, flatbed, trailer)
    Unload,         // a vehicle sets down everything it carries, behind it
    LiftWithCrane,  // a crane vehicle lifts an object or vehicle
    DropWithCrane,  // a crane vehicle sets what it lifted down at a point
    PutInBase,      // delivers a carried patient, an escorted prisoner or a vehicle's arrested transports
    Follow,         // a person goes after a moving one; done once it is within `value`
    Use,            // a person walks to an object and uses it (a switch: legacy EActionUse)
    Jump,           // a person jumps to point (mission 12)
    ScoutHouse,     // inspect an open house for a few seconds
    TurnToActor,    // same turn as TurnTo, retaining the object for mission callbacks
    Repair,         // restore a nearby vehicle's energy after working on it
};
inline constexpr std::uint8_t kScoutAreaPhase = 5; // active scan in the replicated order pose
inline constexpr std::uint8_t kOrderKindCount = 24;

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

// What cmd::SetVehicleHandling changes (vehicle_handling.cpp, docs/sim.md "Vehicle handling").
enum class HandlingValue : std::uint8_t {
    Acceleration = 0,     // units/s2, 20..3000
    Braking = 1,          // units/s2, 50..3000
    TurningRadius = 2,    // units, 120..1500
    CornerGrip = 3,       // units/s2, 50..3000
    ResponseApproach = 4, // units from the destination, 0..100000; negative: not set
    ResponseYield = 5,    // 0 or 1; negative: not set
    All = 6,              // everything back to not set; the value is ignored
};

namespace cmd {

// Drive or walk to `target`. Vehicles use the road network, people the walk grid.
struct MoveTo {
    ObjectId object;
    Vec3 target;
    ActionInsert insert = ActionInsert::NewList;
    // A player's order (the script bridge sets it while a player's command runs): a running
    // Shoot, Extinguish or Cool goes on while the person walks (SimSetup::move_keeps_action,
    // docs/sim.md "Move keeps the action").
    bool keep_action = false;
    std::uint32_t landing_stage = 0; // TARGET_UNLOAD_TFMB: map waiting point, separate from object IDs
    ObjectId follow{};               // TARGET_FOLLOW: maintain contact with a moving rescue target
};
enum class PathDirection : std::uint8_t { Map, Forward, Backward };
struct PathOptions {
    float speed = 0; // world units/s, zero keeps the mover's speed
    PathDirection direction = PathDirection::Map;
    std::uint32_t id = 0; // 1-based map index for a specific path, zero looks up by name
};
// Follow a map path, starting at its nearest point.
struct FollowPath {
    ObjectId object;
    std::string path;
    ActionInsert insert = ActionInsert::NewList;
    PathOptions options{};
};
// A vehicle chases a moving vehicle or person until that stands and it is close (pursuit.cpp).
struct Pursue {
    ObjectId object;
    ObjectId target;
    ActionInsert insert = ActionInsert::NewList;
};
// A car drives off along the roads for `seconds` with nobody after it yet (OEPolice::Escape); a
// pursuit takes over from there (docs/sim.md "Pursuits").
struct Escape {
    ObjectId object;
    float seconds = 30;
    ActionInsert insert = ActionInsert::NewList;
};
// The map path a script gives an object (GameObject::SetObjectPath); empty: none.
struct SetObjectPath {
    ObjectId object;
    std::string path;
    PathOptions options{};
};
// Takes a map object's obstacles out of route planning for good (Actor::RemoveFromRouter).
struct RemoveFromRouter {
    ObjectId object;
};
struct SetCurrentPathSpeed {
    ObjectId object;
    float speed = 0; // world units per second
    float step = 0;  // signed speed change per path update, zero applies immediately
};
// Holds an object where it is on its path, or lets it go on (GameObject::SetPausePath).
struct SetPathPaused {
    ObjectId object;
    bool paused = false;
};
// Turns a map spawn point's traffic on or off, by its name (SpawnPoint::SetEnabled).
struct SetSpawnPointEnabled {
    std::string name;
    bool enabled = false;
};
// Sets whether finishing a map path deletes the object (Path::SetOnFinishDeleteObject).
struct SetPathOnFinishDeleteObject {
    std::uint32_t path_index = 0;
    bool delete_on_finish = false;
};
// These actions share a countdown but are distinct in script queries and callbacks.
enum class WaitKind : std::uint8_t { Wait, Nop, DogDig, Scout, EmitParticles };
struct Wait {
    ObjectId object;
    float seconds = 0;
    ActionInsert insert = ActionInsert::Append;
    WaitKind kind = WaitKind::Wait;
    std::uint8_t effect = 0; // EmitParticles: the model::PlacedKind that rises while it works
};
// Turn on the spot (people) or in place (vehicles, for now) to face `target`.
struct TurnTo {
    ObjectId object;
    Vec3 target;
    ActionInsert insert = ActionInsert::NewList;
};
// Rotate the target relative to its current pose over seconds. Script orders only.
struct RotateTarget {
    ObjectId object, target;
    Vec3 radians; // about world X, Y, Z
    float seconds = 0;
    ActionInsert insert = ActionInsert::NewList;
};
// Glide in a straight line to the place and rotation of `target`, through anything in the
// way, at `speed` world units per second (GameObject::PushActionMoveToPoint; docs/sim.md
// "Gliding and parking"). 0: at once. Ground vehicles turn no faster than half a turn a second.
struct MoveToPoint {
    ObjectId object;
    ObjectId target;
    float speed = 0;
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
// World units per second. For people this sets the unladen running speed, including
// zero to stop. For other movers zero restores the default top speed.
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
    bool unplaced = false; // an object not shown until placed (kUnplaced)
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
// Replace one fire point's material without starting or stopping the fire.
struct SetFireMaterial {
    FireId fire;
    std::string name;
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
// Changes a rule of the simulation by name (rules.hpp; docs/modding/rules.md).
struct SetRule {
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
    // PushActionExtinguish on a vehicle: the monitor delivers (mode Cannon), but scripts still
    // see EActionExtinguish, not EActionCannonExtinguish.
    bool plain_order = false;
    bool cool_target = false; // directed monitor cooling, including before ignition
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
// there. Helicopters use `heading` (radians around +Z, 0 to 2 pi) as a fallback landing
// axis if the approach heading is blocked. A negative value leaves the direction open.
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
    float delay = -1; // nonnegative for Disappear
};
// How low and how high a view's camera may go (legacy Camera::SetMinCamZ / SetMaxCamZ),
// in world units above the ground. Kept by the simulation so scripts can read it back.
struct SetCameraLimit {
    bool upper = false; // the maximum, else the minimum
    float z = 0;
};
// Where scripts move the player's camera (legacy Camera::Set): the eye goes there and
// keeps its direction.
struct SetCamera {
    Vec3 eye;
};
// Where a view's camera is, for scripts that read it (Camera::Get, GetDirection).
struct ReportCamera {
    Vec3 eye, forward; // forward has length 1
    Vec3 up{0, 0, 1}; // camera up preserves roll
};
// SetHidden as a queued action (legacy PushActionShowHide): any object hides or shows
// itself when its turn comes.
struct ShowHide {
    ObjectId object;
    bool hidden = false;
    ActionInsert insert = ActionInsert::Append;
};
// SwitchAnim (negative duration) sets the persistent clip immediately when the action runs.
// InterruptAnim temporarily overrides it for the given seconds, or one shared person clip
// when duration is zero. Without a known timeline, zero falls back to a plain switch.
struct SwitchAnim {
    ObjectId object;
    std::string animation;
    ActionInsert insert = ActionInsert::Append;
    float duration = -1; // < 0: a plain SwitchAnim
};
// Shows a model in a person's right hand (Person::PlaceObjectInRightHand), on top of
// what its equipment shows; an empty model takes it away. The path is as scripts give it
// (relative to Models/Objects/ unless it has a "mod:" prefix).
struct PlaceInRightHand {
    ObjectId person;
    std::string model;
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
// Time of day in seconds since midnight, wrapped to [0, 86400); the game only
// (legacy Game::SetTime).
struct SetTimeOfDay {
    float seconds = 0;
};
// Game seconds the clock advances per simulated second (legacy Game::SetTimeSpeed; the
// game only). 0 stops the clock.
struct SetDaySpeed {
    float speed = 1;
};
// Which terrain a mover may cross (legacy Actor::SetTerrain; the game only).
struct SetAreaTerrain {
    std::uint32_t area = 0; // index of the map's virtual object
    std::string terrain;    // a terrain type of Specs/terrain.xml
};

// --- Things a mod makes on the map while the game runs (system only; OEMap,
// runtime_map.cpp). Each has a name of its own, apart from the map's. ---

// A circle (centre `a`, `radius`) or an axis-aligned box from corner `a` to corner `b`.
struct CreateArea {
    std::string name;
    bool circle = false;
    Vec3 a, b;
    float radius = 0;
};
struct RemoveArea {
    std::string name;
};
struct CreatePath {
    std::string name;
};
struct AddPathPoint {
    std::string name;
    Vec3 point;
};
struct SetPathLoop {
    std::string name;
    bool loop = false;
};
struct RemovePath {
    std::string name;
};
struct CreateSpawner {
    std::string name;
    std::string path;
    float interval = 10; // seconds
    std::int32_t limit = 1; // alive at once
};
struct AddSpawnPrototype {
    std::string name;
    std::string prototype;
    float weight = 1;
};
// These two work on the map's spawn points too.
struct SetSpawnerInterval {
    std::string name;
    float seconds = 10;
};
struct SetSpawnerLimit {
    std::string name;
    std::int32_t limit = 1;
};
struct RemoveSpawner {
    std::string name;
};
struct SetMoverClass {
    ObjectId object;
    std::uint8_t mover_class = 0; // model::MoverClass
};

// --- Open houses (system only). Doors are addressed by prototype child ID. ---

// Sets whether door `door` of an open house is open and locked (World::house_state).
struct SetHouseState {
    ObjectId object;
    std::int32_t door = 1;
    bool open = false;
    bool locked = false;
};
// Shows or hides the ceiling of an open house (hidden = the legacy "ceiling open").
enum class CeilingOp : std::uint8_t { Show, Close, Refresh };
struct ShowCeiling {
    ObjectId object;
    bool show = true;
    bool operate_entrance = true;
    bool close_now = true;
    CeilingOp op = CeilingOp::Show;
};

// --- Object animations and children (legacy GameObject::SetAnimation & co; the viewer reads
// World::anim_state). ---

enum class AnimOp : std::uint8_t {
    Play = 0,    // start `animation` (empty: same as Stop)
    SetTime = 1, // jump to `time` seconds into the current animation; `flag`: keep playing
    Stop = 2,    // no animation
};
// Starts, positions or stops the object's scripted animation. A person or vehicle (an
// object with a mover) also shows a played animation like SwitchAnim does.
struct SetObjectAnimation {
    ObjectId object;
    AnimOp op = AnimOp::Play;
    std::string animation;
    float time = 0;
    bool flag = true;
};
// Turns an attached child of the object's prototype (by name, ASCII case ignored) on or off.
struct SetChildEnabled {
    ObjectId object;
    std::string child;
    bool enabled = true;
};
// Absolute displacement in prototype space and rotation in degrees about the exported origin.
struct SetChildTransform {
    ObjectId object;
    std::string child;
    Vec3 offset{}, rotation{};
};
// Plays a vehicle door animation. `door` is "type:<n>" (n = DoorUse 1..3, every door of
// that use) or the name of a door child; `duration` is in seconds.
struct PlayDoorAnimation {
    ObjectId object;
    std::string door;
    bool open = true;
    float duration = 1;
    ObjectId person; // who uses the door, or kNoObject
};

// --- Equipment and hoses (docs/sim.md, "Equipment and hoses"). Equipment values are
// model::Equipment bits (one item at a time for a person). ---

struct AerialOrder {
    ObjectId vehicle{}, target{};
    PlayerId player{};
    std::string operation;
    Vec3 point{};
};

struct WaterOrder {
    WaterOperation operation{};
    ObjectId vehicle{}, person{};
    PlayerId player{};
    std::string name;
    Vec3 position{};
    std::int32_t port = -1;
    float heading = 0;
    HoseSize size{};
    PortDirection direction{};
    float capacity = 0, foam = 0, flow = 0, pressure = 0, spread = 0, seconds = 0, length = 0;
    bool open = false, automatic = true;
    std::uint32_t color = 0;
};

// Pick up one item in reach. Scripts may supply their own inventory in place of
// the source's carry flags. Configured stock limits apply to both kinds of order.
struct GetEquipment {
    ObjectId person;
    ObjectId source;
    std::uint32_t equipment = 0;
    ActionInsert insert = ActionInsert::Append;
    bool scripted = false; // system only: the command script has chosen the item and source
};
// The person puts its equipment away (a connected hose comes off first).
struct RemoveEquipment {
    ObjectId person;
    ActionInsert insert = ActionInsert::NewList;
};
// The person holds `equipment` from now on (legacy GameObject::SetEquipment); the game only.
struct SetEquipment {
    ObjectId person;
    std::uint32_t equipment = 0;
};
// The person uses its equipment on `target` (or at `point` without a target) for `seconds`.
// With a hose: connects it to a hydrant or a free vehicle connector, or disconnects it
// from the one it is on. Shears free a trapped person within reach.
struct UseEquipment {
    ObjectId person;
    ObjectId target;
    std::int32_t child = 0;
    Vec3 point;
    float seconds = 0;
    ActionInsert insert = ActionInsert::Append;
};
// Stops the person's actions unless `vehicle` still has a free hose connector.
struct CheckFreeConnector {
    ObjectId person;
    ObjectId vehicle;
    ActionInsert insert = ActionInsert::Append;
};
// Connects the hose the person holds to a hydrant or a vehicle connector (-1: the free one
// nearest to the person) now; the game only.
struct ConnectHose {
    ObjectId person;
    ObjectId source;
    std::int32_t connector = -1;
};
// Takes the person's hose off what it is connected to, now; the game only.
struct DisconnectHose {
    ObjectId person;
};
// Changes the points, settings or ends of a hose (`namespace OEHose`); hose.hpp says which fields
// each operation reads. The game only.
struct HoseOrder {
    HoseOperation operation{};
    std::uint32_t hose = 0;
    std::int32_t index = 0;
    ObjectId object{};
    Vec3 point{}, other{};
    std::string name;
    float value = 0;
    bool flag = false;
};
// Like MoveTo, dragging a connected hose (EActionMoveWithHose). Any walk of a hose holder
// stops where the hose ends.
struct MoveWithHose {
    ObjectId object;
    Vec3 target;
    ActionInsert insert = ActionInsert::NewList;
    bool keep_action = false; // as MoveTo::keep_action
};
// A unit sprays `rate` units of agent per second on an object that does not burn, so that
// it does not catch fire (legacy PushActionCool); puts out what starts burning. Keeps on
// until the action is replaced or the target is gone.
struct CoolAction {
    ObjectId object;
    ObjectId target;
    Agent agent = Agent::WaterSpray;
    ExtinguishMode mode = ExtinguishMode::Hand;
    float rate = 0;
    ActionInsert insert = ActionInsert::Append;
};
// Sets the object's flags (legacy ObjectFlag bits: GameObject::SetFlag, ClearFlag); they
// replace its prototype's flags from now on. The game only.
struct SetObjectFlags {
    ObjectId object;
    std::uint32_t flags = 0;
};
// Turns a turntable ladder's base towards `target` (EActionTurnBase); done at once for now.
struct TurnBase {
    ObjectId object;
    Vec3 target;
    ActionInsert insert = ActionInsert::Append;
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
struct HealPerson {
    ObjectId person;
    float amount = 0; // immediate treatment, no action or healer
};
// Exposure tests the person's resistance. Contaminate explicitly overrides it.
struct Expose {
    ObjectId person;
    ContaminationKind kind = ContaminationKind::Atomic;
};
// A persistent source follows its object. Radius zero removes it. A single check
// exposes nearby people once without changing the persistent source.
enum class AreaOperation : std::uint8_t { Set, Check, Remove };
struct ContaminationArea {
    ObjectId source;
    ContaminationKind kind = ContaminationKind::Atomic;
    float radius = 0;
    AreaOperation operation = AreaOperation::Set;
};
struct ContaminationByObject {
    ObjectId emitter;
    ObjectId source;
    ContaminationKind kind = ContaminationKind::Atomic;
    float radius = 0;
    ActionInsert insert = ActionInsert::Append;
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
// `object` walks up to `target` and takes hold of it (ArrestRules::take_hold_time): the target
// is arrested and from then on stands in front of the officer (ArrestRules::hold_forward,
// hold_side) with its rotation until released or put into a vehicle. A suspect may resist
// (cmd::SetArrestValue, docs/sim.md "Arrests and fights"). With `link_only` it is only linked, at
// once and without resisting (scripted scenes). `fight` is the legacy flag of PushActionArrest
// (ArrestRules::fight_flag_resists).
struct Arrest {
    ObjectId object;
    ObjectId target;
    bool link_only = false;
    ActionInsert insert = ActionInsert::Append;
    bool fight = false;
};
// Changes one value of a person's arrest state (ArrestValue; OEPolice); the game only.
struct SetArrestValue {
    ObjectId person;
    ArrestValue what = ArrestValue::ResistChance;
    float value = 0;
};
// `object` lets go of the person it holds; that person is free (no longer arrested).
struct Release {
    ObjectId object;
    ActionInsert insert = ActionInsert::NewList;
    bool unfasten = false;
};
// Seats a person in a vehicle at once, as if it had got in (legacy Vehicle::AddPassenger;
// a called-in vehicle's crew; game only). Nothing if the vehicle is full or the person
// already sits in one.
struct AddPassenger {
    ObjectId vehicle;
    ObjectId person;
};
// Sets the free script integer on an object (legacy Actor::SetUserData; game only).
struct SetUserData {
    ObjectId object;
    int value = 0;
};
struct SetSelected {
    ObjectId object;
    bool selected = true;
};
struct SetSelectable {
    ObjectId object;
    bool selectable = true;
};
struct SetObjectsSelectable {
    bool selectable = true;
};
struct SetFirePosition {
    FireId fire;
    Vec3 position;
};
struct ChangePrototype {
    ObjectId object;
    std::string prototype;
};
struct ChangeModel {
    ObjectId object;
    std::string model;
};
struct SetMaxPassengers {
    ObjectId vehicle;
    std::uint32_t max = 0;
    bool force = false;
};
// The role a script gives a vehicle (legacy Vehicle::SetVehicleRole): its type from then on.
struct SetVehicleRole {
    ObjectId vehicle;
    std::int32_t type = 0;
};
struct SetMaxTransports {
    ObjectId vehicle;
    std::uint32_t max = 0;
    bool force = false;
};
struct RemovePassenger {
    ObjectId vehicle;
    ObjectId person;
};
struct AddTransport {
    ObjectId vehicle;
    ObjectId person;
};
struct RemoveTransport {
    ObjectId vehicle;
    ObjectId person;
};
struct SetEnclosedPerson {
    ObjectId vehicle;
    ObjectId person;
};
struct RemoveEnclosedPerson {
    ObjectId vehicle;
};

// --- Behaviour and fleeing (docs/sim.md, "Behaviour and fleeing"). The game only. ---

// What cmd::SetPersonBehaviour changes.
enum class BehaviourSetting : std::uint8_t {
    Behaviour,      // value: the PersonBehaviour number
    Fleeing,        // flag: start or stop fleeing; value 1: the second argument of SetFleeing
    NeverResort,    // flag
    EscapePath,     // text: a map path name; empty: none
    StandardPath,   // text
    CivilsFleeing,  // flag: civilians in range run from this person
    CivilsFleeRange, // value
    EnteredHouse,   // house: assign the person at once, or clear with kNoObject
    // The active shooter (docs/sim.md "Gangsters and crowds", OEPolice::SetActiveShooter):
    ActiveShooter,     // flag: on or off; value: the radius it looks for people in (<= 0: 3000)
    ShooterSurrender,  // flag: gives up when outnumbered or hurt (false: fights to the end)
    ShooterSightAngle, // value: degrees it sees ahead (<= 0 or >= 360: all round)
};
inline constexpr std::uint8_t kBehaviourSettingCount = 11;
struct SetPersonBehaviour {
    ObjectId person;
    BehaviourSetting what = BehaviourSetting::Behaviour;
    float value = 0;
    bool flag = false;
    std::string text;
    ObjectId house{};
};
// What cmd::SetCrowd does (docs/sim.md "Gangsters and crowds"; OEPolice).
enum class CrowdOp : std::uint8_t {
    Create,      // a new crowd, numbered Simulation::next_crowd_id(); `person` (if any) leads it
    Remove,      // the crowd ends; its members stay as they are
    Join,        // `person` joins (and leaves the crowd it was in)
    Leave,       // `person` leaves; the last one ends the crowd
    SetLeader,   // `person` (a member, or it joins) leads
    SetMood,     // value: 0..1
    AddMood,     // value: added, the result kept within 0..1
    SetMoodRate, // value: mood per second
    Recruit,     // value: radius (0: nobody joins); count: the most members it gets that way
    Brawl,       // flag: fist fighters hit each other
    MolotovChance, // value: 0..1
    Disperse,    // members flee from `point` until `value` away (0: the flee range) and leave
    Rioter,      // `person` (any person; crowd may be 0) riots: count is a RiotKind
    Calm,        // `person` stops rioting: a civilian again, its fight dropped
    RecruitRiot, // count: the RiotKind recruits riot as; -1: they only join
    MolotovInterval, // value: seconds between two molotovs of a member (0: the rules')
};
inline constexpr std::uint8_t kCrowdOpCount = 16;
// Changes a crowd or a rioter; the game only.
struct SetCrowd {
    std::int32_t crowd = 0;
    CrowdOp op = CrowdOp::Create;
    ObjectId person;
    float value = 0;
    std::int32_t count = 0;
    bool flag = false;
    Vec3 point;
};
// Stops the object where it stands: its actions and route are dropped (legacy Person::StopMovement).
struct StopMovement {
    ObjectId object;
};

// Map actors live outside the world object table. The index is zero-based.
struct MapTarget {
    enum class Kind : std::uint8_t { None, Area, Spawn };
    Kind kind = Kind::None;
    std::uint32_t index = 0;
};
// Queues a command script on `object` (legacy GameObject::PushActionExecuteCommand).
struct ExecuteCommand {
    ObjectId object;
    std::string command;
    ObjectId target;
    FireId fire;
    Vec3 target_pos;
    bool has_pos = false;
    std::int32_t child_id = 0;
    bool check_target = true;
    ActionInsert insert = ActionInsert::NewList;
    MapTarget map_target{};
};

// --- Persons and dogs (legacy Person::SetResistance, SetObjectToEquipmentLocation,
// PushActionCallDog, PushActionDogSearch; the game only except the two actions). ---

// A person's resistance against one injury reason.
struct SetPersonResistance {
    ObjectId person;
    InjuryReason reason = InjuryReason::Unknown;
    float value = 0;
};
// Attaches an object to a person's equipment location (it goes where the person goes), or
// puts it down at the person's feet (`on` false). Nothing for persons and houses as the object.
struct AttachObject {
    ObjectId object;
    ObjectId person;
    bool on = true;
};
// Call a specific rescue dog, or the nearest free one when `dog` is empty.
// Once it reaches the handler the pair walk together until released or loaded.
struct CallDog {
    ObjectId object;
    ObjectId dog;
    ActionInsert insert = ActionInsert::NewList;
};
// The rescue dog `object` searches: it runs to the nearest casualty.
struct DogSearch {
    ObjectId object;
    ActionInsert insert = ActionInsert::NewList;
};

// Tells a person it is carried by `carrier` (on) or no longer is (legacy Person::Carried): sets
// or clears the link both ways, without walking. Only between persons that are free to link.
struct SetCarried {
    ObjectId person;
    ObjectId carrier;
    bool on = false;
};

// Queues a police or carrying order (legacy PushActionHalt, Redirect, RedirectCar, Negotiate,
// AskPerson, SendPeople, Evacuate, EvacuatePerson, Tag, PickUp, Drop). Which fields count:
// Halt: value (radius), halt_type (0 persons, 1 vehicles, 2 both); SendPeople: point, value
// (radius); Negotiate, AskPerson, EvacuatePerson, PickUp: target; Evacuate: target (the house, or
// none for everyone around); Tag: text; RedirectCar: flag_a, flag_b (kept; meaning unknown).
struct PushOrder {
    // System-only dispatch attachment. The vehicle can immediately receive a move order.
    static PushOrder initial_load(ObjectId carrier, ObjectId cargo) {
        PushOrder c;
        c.object = carrier;
        c.kind = OrderKind::LoadUp;
        c.target = cargo;
        c.flag_a = true;
        return c;
    }

    ObjectId object;
    OrderKind kind = OrderKind::Halt;
    ObjectId target;
    Vec3 point;
    float value = 0;
    std::uint32_t halt_type = 0;
    bool flag_a = false;
    bool flag_b = false;
    std::string text;
    ActionInsert insert = ActionInsert::NewList;
};
// A mod's own action (OEAction, custom_action.hpp): the unit walks within `reach` of the target
// (none, or reach 0: stays), turns to it and works for `seconds` (0: until finished) with the
// person clip `animation`. `script` and `callback` say whom to tell. The game only.
struct PushCustomAction {
    ObjectId object;
    std::uint32_t script = 0;
    std::string name;
    ObjectId target;
    float seconds = 0;
    std::string animation;
    float reach = 0;
    std::string callback;
    std::int32_t user = 0;
    ActionInsert insert = ActionInsert::NewList;
};
// Ends the unit's own action it is working on, as finished. The game only.
struct FinishCustomAction {
    ObjectId object;
};
// Couples a waggon behind a train (legacy Vehicle::AddTrainWaggon) or uncouples it; the
// waggons follow their train in line (docs/sim.md "Towing"). The game only.
struct SetTrainWaggon {
    ObjectId train;
    ObjectId waggon;
    bool on = true;
};
// Couples `follower` behind `leader`, or releases it (`on` false; only `follower` counts then).
// The follower is moved until `follower_point` sits on `leader_point` (each in its vehicle's own
// space) and trails behind it, without collision (hitch.cpp, docs/sim.md "Hitched vehicles").
// Angles: the follower's heading relative to the leader's, degrees. The game only.
struct HitchVehicle {
    ObjectId leader;
    ObjectId follower;
    Vec3 leader_point;
    Vec3 follower_point;
    float min_angle = -180;
    float max_angle = 180;
    bool on = true;
};
// Where a hitched follower's rear axle is, along its own X. The game only.
struct SetHitchAxle {
    ObjectId follower;
    float x = 0;
};
// --- Violence (violence.hpp, docs/sim.md "Violence"). The actions are the game's. ---

// The person draws its weapon (a pistol; a rifle stays) or holsters it (legacy PushActionEquipWeapon).
struct EquipWeapon {
    ObjectId person;
    bool draw = true;
    ActionInsert insert = ActionInsert::NewList;
};
// The person shoots at `target`: until a person is down, a burst at a thing, once in the legacy
// rules (CombatRules::continuous_fire). It walks into range and sight first unless it aims a rifle.
struct Shoot {
    ObjectId person;
    ObjectId target;
    ActionInsert insert = ActionInsert::Append;
};
// The person walks up to `target` and hits it with its fists: until the target goes down
// (`to_the_end`) or for a few rounds.
struct FistFight {
    ObjectId person;
    ObjectId target;
    bool to_the_end = false;
    ActionInsert insert = ActionInsert::Append;
};
// The person throws something at `point`. `power`: damage of a stone (0: the rules'), heat
// of a molotov; `radius`: size of a molotov's fire (0: the rules').
struct ThrowAction {
    ObjectId person;
    Vec3 point;
    ThrowKind kind = ThrowKind::Grenade;
    float power = 0;
    float radius = 0;
    ActionInsert insert = ActionInsert::Append;
};
// A rifleman takes aim (`end` false) or lowers the rifle (`end` true).
struct AimAction {
    ObjectId person;
    bool end = false;
    ActionInsert insert = ActionInsert::NewList;
};
// Changes one value of an object's combat state (CombatValue); the game only. `target` is
// the value of PrimaryTarget.
struct SetCombat {
    ObjectId object;
    CombatValue what = CombatValue::Range;
    float value = 0;
    ObjectId target;
};

// Sets one light. Players can only switch Blue on vehicles they control. Blue, Head, Brake, Special, Work
// and Searchlight take 0 or 1; Blinker 0..3; TrafficLight 0..3. Larger values are rejected.
struct SetLight {
    ObjectId object;
    LightKind kind = LightKind::Blue;
    std::uint32_t value = 0;
};
// Switches a light group of the vehicle's sidecar (.oelights.toml) on or off; the game only.
// An empty name with `on` false switches all of them off. A name the sidecar does not have does
// nothing that shows.
struct SetLightGroup {
    ObjectId object;
    std::string group;
    bool on = true;
};
// Changes how a beacon of the vehicle's sidecar turns (BeaconOp; `a` and `b` as that says,
// degrees or turns a minute); "" all of its beacons. The game only.
struct SetBeacon {
    ObjectId object;
    std::string beacon;
    BeaconOp op = BeaconOp::Reset;
    float a = 0;
    float b = 0;
};
// Whether the vehicle's step patterns run from the world clock (all synced ones flash
// together) or from its own random phase; the game only.
struct SetLightSync {
    ObjectId object;
    bool sync = true;
};
// When the map counts as night (seconds after midnight, model::DayCycle): headlights come on by
// themselves then. The map loader sends it; without it there is no night. The game only.
struct SetDayCycle {
    float night_from = 0;
    float night_to = 0;
};
// Enables or disables NPC traffic spawners at runtime (debug HUD / SimSetup::traffic).
struct SetTrafficEnabled {
    bool enabled = true;
};
// Closes roads to whoever `who` names (kRoadTraffic, kRoadUnits): those within `radius` of
// `from`, or with radius 0 those along the way from `from` to `to`. `closure` is the new
// closure's number, above every earlier one (Simulation::next_road_closure). The game only.
struct CloseRoad {
    std::int32_t closure = 0;
    Vec3 from;
    Vec3 to;
    float radius = 0;
    std::uint8_t who = 3;
};
// Opens a closure again. The game only.
struct OpenRoad {
    std::int32_t closure = 0;
};
// Holds a phase of a junction's lights green for `seconds`, going through yellow and all red
// first if another phase is green. The game only.
struct SetSignalPhase {
    std::int32_t signal = 0;
    std::int32_t phase = 0;
    float seconds = 0;
};
// A junction's lights run by themselves (0), stay red all round (1) or are off (2). The game only.
struct SetSignalMode {
    std::int32_t signal = 0;
    std::uint8_t mode = 0;
};

// Switches the lights with this id of an object off or on again (GameObject::SetLightEnabled);
// the game only. A light switched off stays dark whatever its group does.
struct SetLightEnabled {
    ObjectId object;
    std::uint32_t light = 0;
    bool enabled = true;
};
// Action: switches the work light (and a flying unit's searchlight) on or off when its turn
// comes (GameObject::PushActionLightOn); done at once.
struct LightOnAction {
    ObjectId object;
    bool on = true;
    ActionInsert insert = ActionInsert::Append;
};
// A vehicle or the person in its basket does something with its ladder, basket, cannon,
// outriggers or bucket (ladder.hpp): an action (legacy PushActionBasketUp, BasketDown,
// EnterBasket, StopUseCannon, WaterOn, WaterOff, Install, Deinstall, MoveBucket). `target`:
// EnterBasket the vehicle, Install the house (or the vehicle itself), MoveBucket what the bucket
// works at; `point`: where BasketDown walks a person to; `number`: Install's install point (-1
// none); `flag`: MoveBucket raises.
struct PushLadder {
    ObjectId object;
    LadderOp op = LadderOp::BasketUp;
    ObjectId target;
    Vec3 point;
    std::int32_t number = -1;
    bool flag = false;
    ActionInsert insert = ActionInsert::NewList;
};
// --- Water and air (water_air.hpp, docs/sim.md "Water and air"). The actions are the game's. ---
// `object` does a WaterAirKind; `target` and `value` as that kind says.
struct WaterAirAction {
    ObjectId object;
    WaterAirKind kind = WaterAirKind::Dive;
    ObjectId target;
    float value = 0;
    ActionInsert insert = ActionInsert::NewList;
    std::uint32_t bridge_point = 0; // CrossBridge uses a map ID independent of world objects
};
// Changes one value of an object's WaterAirState (WaterAirValue); the game only.
struct SetWaterAir {
    ObjectId object;
    WaterAirValue what = WaterAirValue::InsideWater;
    float value = 0;
};
// Changes one value of an object's physics (PhysicsValue, physics.hpp); the game only (scripts).
// `value` is a flag, a number or seconds, `vec` a velocity or a position, as the value says.
struct SetPhysics {
    ObjectId object;
    PhysicsValue what = PhysicsValue::Enabled;
    float value = 0;
    Vec3 vec;
};
// A force on a body (legacy ApplyForce): at a world point, a zero point meaning the centre of
// mass; an impulse (a change of momentum) or a force over this step.
struct ApplyForce {
    ObjectId object;
    Vec3 force;
    Vec3 point;
    bool impulse = false;
};
// A burst that throws dynamic bodies around the object away (legacy AddExplosionForceField):
// every body within `radius` world units gets up to `speed` world units per second.
struct ExplosionForce {
    ObjectId object;
    float radius = 0;
    float speed = 0;
};
// --- Vehicle bodies and damage (vehicle_body.hpp, docs/sim.md "Vehicle bodies"). The game only.
// Lengths are world units, speeds units per second. A refused command changes nothing.

// Registers the vehicle as a body and stops it. A value <= 0 is worked out from the vehicle.
// `crumple_ends`, `crumple_sides`: how far the front and rear and the two sides give way (0 to 45,
// at most a quarter of the length or width): the rigid body is this much smaller there. With the
// depth of the dents to come, dented vehicles touch.
struct SetVehicleBody {
    ObjectId object;
    float length = 0, width = 0, height = 0, mass = 0, centre_height = 0;
    float crumple_ends = 0, crumple_sides = 0;
};
// Drives straight along its heading, on the ground, at constant speed (0 to 2500), ignoring roads
// and orders, until it is about to touch another vehicle (which is then given a body, whether it
// stands or drives) or something higher than a kerb. It gets a default body if it has none.
struct LaunchVehicle {
    ObjectId object;
    float speed = 0;
};
// How hard the tyres of its rigid body hold, units/s2 (0, 0: not at all).
struct SetVehicleGrip {
    ObjectId object;
    float along = 0, across = 0;
};
// How one vehicle drives. Driving values: 0 is the default, others are kept inside the ranges
// of HandlingValue; a negative or non-finite one is refused.
struct SetVehicleHandling {
    ObjectId object;
    HandlingValue what = HandlingValue::All;
    float value = 0;
};
// Back to ordinary driving, now.
struct ReleaseVehicleBody {
    ObjectId object;
};
// Bends the bodywork: `point` and `direction` (into the vehicle) in the world, for the vehicle as
// it stands now.
struct DentVehicle {
    ObjectId object;
    Vec3 point;
    Vec3 direction;
    float depth = 0;
};
// Drops dents and removed parts.
struct RepairVehicle {
    ObjectId object;
};
// Pieces fly off at `point` towards `out`. `strength`: their change of speed.
struct ThrowDebris {
    ObjectId object;
    Vec3 point;
    Vec3 out;
    float strength = 0;
};
// Effects a script places (effects.hpp, docs/sim.md "Script effects"): looks only. The game only.
// A new effect of `kind` (model::PlacedKind) at `position`, or attached to `object` with
// `position` the offset in the object's frame. `seconds` 0 or less: until stopped.
struct PlaceEffect {
    std::uint8_t kind = 0;
    ObjectId object{};
    Vec3 position;
    Vec3 color;
    bool tinted = false;
    float size = 50;
    float strength = 1;
    float seconds = 0;
};
// `what` 0: put it at the world point `value` (detaching it); 1: strength `value.x`; 2: colour `value`.
struct ChangeEffect {
    std::uint32_t effect = 0;
    std::uint8_t what = 0;
    Vec3 value;
};
// Ends one effect, or with `effect` 0 all attached to `object`.
struct StopEffect {
    std::uint32_t effect = 0;
    ObjectId object{};
};
// Switches the particles of a particle object (its prototype has `isparticle`) on or off:
// StartParticleEffect and StopParticleEffect. They run from the start unless the map or a script
// stops them (docs/sim.md "Particle objects"). The game only.
struct SwitchParticles {
    ObjectId object;
    bool on = true;
};
// The trapped person gets out, visible, on a free spot beside the vehicle.
struct FreeEnclosedPerson {
    ObjectId vehicle;
};

// --- Joint scenes (scene.hpp, docs/sim.md "Joint scenes") ---
// The person takes a free role of the scene on the vehicle that its equipment fits: it walks to
// the role's place and waits for the others. The person's owner or the game.
struct JoinScene {
    ObjectId object; // the person
    std::string scene{};
    ObjectId vehicle{};
};
// Calls off the scene on a vehicle. The game, or whoever commands one of those helping.
struct CancelScene {
    ObjectId vehicle;
};

// --- Script sounds and messages (sounds.hpp, docs/sim.md "Script sounds and messages"). The
// game only. A command naming a sound that has ended changes nothing: scripts keep old handles.

// Starts a sound (Audio::PlaySample, PlaySample3D). The new sound's handle is
// Simulation::next_sound_id() before the command. `length`: seconds of one pass, from the
// file's header. With `object`, the sound follows it from the start (Actor::AttachSound).
struct PlaySound {
    std::string path;
    Vec3 position;
    bool positional = true;
    bool loop = false;
    float length = 0;
    ObjectId object;
};
struct StopSound {
    std::uint32_t sound = 0;
};
// Moves a sound (Audio::UpdatePos). One attached to an object follows the object again.
enum class SoundLoop : std::uint8_t { Keep, Once, Repeat };
struct MoveSound {
    std::uint32_t sound = 0;
    Vec3 position;
    SoundLoop loop = SoundLoop::Keep; // PlaySample3D(handle, ...) also changes looping
};
// GameObject::AttachSound (`attach`): the sound follows the object. UnattachSound: a sound
// attached to this object stops (**likely**; every script also stops it).
struct AttachSound {
    ObjectId object;
    std::uint32_t sound = 0;
    bool attach = true;
};
struct SetSoundVolume {
    std::uint32_t sound = 0;
    float volume = 1;
};
// GameObject::SetRotation: the object's rotation, row by row. A vehicle or person also
// faces where the matrix's x axis points.
struct SetRotation {
    ObjectId object;
    Vec3 row0{1, 0, 0}, row1{0, 1, 0}, row2{0, 0, 1};
};
// Text for the players; with `object`, for that object's player only.
struct ShowMessage {
    MessageKind kind = MessageKind::Ticker;
    ObjectId object;
    std::string text;
    float duration = -1;
    Vec3 color{1, 1, 1};
};

// --- Script data (data.hpp, docs/sim.md "Script data"). The game only. A key is 1 to
// kMaxDataKeyLength bytes; a write beyond a limit is rejected. ---

// Writes a value on an owner, replacing one of any type.
struct SetData {
    DataOwner owner;
    std::string key;
    DataValue value;
};
struct RemoveData {
    DataOwner owner;
    std::string key;
};
// Adds to an int value (a missing one counts as 0), saturating.
struct AddData {
    DataOwner owner;
    std::string key;
    std::int32_t delta = 0;
};
// The key's values are never replicated from now on (OEData::SetPrivate).
struct SetDataPrivate {
    std::string key;
};

// --- Tags (tags.hpp, docs/sim.md "Tags"). The game only; a tag is valid_tag(). ---

struct AddTag {
    ObjectId object;
    std::string tag;
};
struct RemoveTag {
    ObjectId object;
    std::string tag;
};

// --- Timers (timers.hpp, docs/sim.md "Timers"). The game only. ---

// The new timer's id is TimerTable::next_id() from before the command.
struct StartTimer {
    std::uint32_t script = 0; // the script host's number of the calling script
    std::string callback;
    ObjectId object; // none, or the object it dies with
    std::int32_t user = 0;
    float seconds = 0; // to the run, and between runs when it repeats
    float first = -1;  // repeating: to the first run; negative: `seconds`
    bool repeat = false;
};
struct CancelTimer {
    std::uint32_t timer = 0;
};
struct CancelObjectTimers {
    ObjectId object;
};
struct SetTimerPaused {
    std::uint32_t timer = 0;
    bool paused = true;
};

// --- Events (events.hpp, docs/sim.md "Events"). The game only. ---

// The new subscription's id is EventBus::next_id() from before the command.
struct SubscribeEvent {
    std::uint32_t script = 0; // the script host's number of the calling script
    std::string event;
    std::string callback;
    ObjectId filter_object; // none, or only events on this object (dies with it)
    std::string filter_tag; // empty, or only events whose object has this tag
};
struct UnsubscribeEvent {
    std::uint32_t subscription = 0;
};
struct RaiseEvent {
    std::string event;
    ObjectId object;
    ObjectId other;
    std::int32_t user = 0;
    std::int32_t extra = 0;
    float value = 0.0f;
    std::string text;
    float delay_seconds = 0.0f; // > 0 for RaiseLater
};
// The server says who is in the game (OEPlayers, `PlayerJoined`, `PlayerLeft`). System only.
struct JoinPlayer {
    PlayerId player;
    std::string name;
};
struct LeavePlayer {
    PlayerId player;
};

// --- Freeplay (freeplay.hpp, docs/sim.md "Freeplay"). ---

struct SetEventFrequency {
    float factor = 1.0f;
};
// Hooks (hooks.hpp, docs/sim.md "Hooks"): who is asked before the engine decides. System only.
struct SetHook {
    std::uint32_t script = 0;
    HookKind hook{};
    std::string callback;
};
struct ClearHook {
    std::uint32_t script = 0;
    HookKind hook{};
    std::string callback;
};
// Creates an active freeplay event; its id is Simulation::next_freeplay_event_id() before the command.
struct ShowFreeplayEvent {
    std::string key;
    Vec3 position;
    std::string type;
    std::int32_t worth = 0;
};
struct FinishFreeplayEvent {
    std::int32_t id = 0;
    bool success = true;
    std::int32_t score = 0;
};

// --- Missions & triggers (mission.hpp, docs/sim.md "Missions"). The game only. ---

struct AddMissionObjective {
    std::string key;
    std::string comment;
    std::string hint;
    bool play_comment = false;
};
struct RemoveMissionObjective {
    std::string key;
};
struct RemoveAllMissionObjectives {};
struct SetMissionObjectiveState {
    std::string key;
    bool accomplished = false;
    bool failed = false;
};
struct StartMissionTimer {
    std::string name;
    float seconds = 0.0f;
    bool repeat = false;
    bool physics_clock = false;
};
struct StopMissionTimer {
    std::string name;
};
struct SetMissionTimerPaused {
    std::string name;
    bool paused = true;
};
struct StartMissionCountdown {
    std::int32_t seconds = 0;
};
struct StopMissionCountdown {};
struct SetMissionCountdownColor {
    Vec3 color{1.0f, 1.0f, 1.0f};
};
struct IncMissionCounter {
    std::string name;
    std::int32_t delta = 1;
};
struct SetMissionCounter {
    std::string name;
    std::int32_t value = 0;
};
struct SetLiquidActive {
    std::string name;
    bool active = true;
};
struct SetWaitingPointActive {
    std::string name;
    bool active = true;
};
struct SetTriggerActive {
    std::string name;
    bool active = true;
};
struct SetMissionCommentPlaying {
    std::uint32_t ticks = 0;
};
// A mission script starts (or stops) running: the state of the last one is cleared.
struct SetMissionActive {
    bool active = true;
};
struct ResetMissionCounters {};
struct PauseMissionCountdown {
    bool paused = true;
};
// Changes the configured duration by signed seconds without resetting elapsed time.
struct ModifyMissionTimer {
    std::string name;
    float seconds = 0.0f;
};
struct SetMissionCutscene {
    bool running = true;
    PlayerId player = kNoPlayer; // whose camera is in the cut-scene (like the camera commands)
    bool keep_height_limits = true;
};
struct SetMissionBlackBars {
    bool shown = true;
};
// GetMissionState() answered: the mission is over. `result` is a MissionResult.
struct EndMission {
    std::uint8_t result = 1;
    std::string fail_reason;
    std::string comment;
    float rating = 0.0f;
};
struct SetMissionUpdateOnPause {
    bool enabled = true;
};
// A unit a player called has entered the map (OnSquadArrived, OnSquadVehicleArrived).
struct AnnounceSquadArrival {
    ObjectId object;
};
// The free play weather changes to this state of the mode's <climate> (docs/sim.md
// "Freeplay"). The game only.
struct SetAtmosphere {
    float fog = 0;
    Vec3 color{1, 1, 1};
    bool hail = false;
};
struct FlashNow {
    bool active = true;
};
// The server resolves catalogue entries before delivering browser events.
struct MissionInput {
    bool jump = false;
    int service = -1;
    int vehicle_type = -1;
    PlayerId player;
};
struct SetHighlight {
    ObjectId object;
    bool enabled = false;
};
struct SetMessageGroup {
    std::string group;
    ObjectId person{}; // no person changes the map default
    bool use_default = false;
};
struct SetWeather {
    std::string state;
};
// Free play is over: no more events or earnings. The game only. Without `quiet` (the challenge
// lost to chaos) a ticker line says so; a script's OEEconomy::EndFreeplay is quiet.
struct EndFreeplay {
    bool quiet = false;
};
// What scripts ask of the players' cameras and speakers (docs/sim.md "Script camera and
// sound"). All of them are for the game only. The camera commands act on one player,
// `player`: none means the one a script answers, else the host (the mission's player).
// The views move to this pose over `seconds`; with `restore`, back to where they were when
// the cut-scene began. A zero `forward` keeps each view's own. With `report` the mission's
// OnCameraTransitionFinished runs when the time has passed.
struct CameraMove {
    Vec3 eye;
    Vec3 forward;
    float seconds = 0;
    bool restore = false;
    bool report = false;
    PlayerId player = kNoPlayer;
};
// The views stay with an object, turn to one, or (both none) are the player's again.
struct CameraFollow {
    ObjectId follow;
    ObjectId look_at;
    Vec3 offset;
    PlayerId player = kNoPlayer;
};
// The views turn around the point they look at: radians per second (positive
// counter-clockwise) and radians in all.
struct CameraSpin {
    float rate = 0;
    float angle = 0;
    PlayerId player = kNoPlayer;
};
struct CameraShake {
    float strength = 0;
    float seconds = 0;
    PlayerId player = kNoPlayer;
};
struct CameraShakeEnabled {
    bool enabled = true;
    PlayerId player = kNoPlayer;
};
// model::kCameraLock... bits the players lose or get back.
struct CameraLock {
    std::uint8_t locks = 0;
    bool locked = true;
    PlayerId player = kNoPlayer;
};
// model::kInvertWheel... bits: directions of the player's mouse wheel that do the opposite.
struct InvertWheel {
    std::uint8_t directions = 0;
    bool inverted = true;
    PlayerId player = kNoPlayer;
};
// The camera's pitch in degrees; negative: no limit.
struct SetCameraPitchLimit {
    bool upper = false;
    float degrees = -1;
    PlayerId player = kNoPlayer;
};
// Starts a soundtrack of the mod at an intensity; an empty name stops the music.
struct PlayMusic {
    std::string soundtrack;
    float level = 0;
};
struct SetMusicLevel {
    float level = 0;
};
// A map's ambient sound, by the area's name or by its file.
struct SetAmbientVolume {
    std::string name;
    float volume = 1;
    bool by_file = false;
};

// --- Script interface (script_ui.hpp, docs/sim.md "Script interface"). The game only,
// except UiInput, which only players send. ---

// The new element's id is ScriptUiTable::next_id() from before the command.
struct CreateWidget {
    std::uint32_t script = 0; // the script host's number of the calling script
    std::uint32_t parent = 0; // 0: a panel
    std::string callback;     // empty: none
    std::int32_t user = 0;
    PlayerId player; // panels: who sees it (none: everybody)
    ObjectId owner;  // panels: none, or the object it dies with
    model::Widget widget; // id, parent, rows of items and `selected` are not used
    std::uint32_t toggles = 0; // a button: the panel it shows and hides
};
struct SetWidget {
    std::uint32_t widget = 0;
    model::WidgetProperty property = model::WidgetProperty::Text;
    std::int32_t number = 0;
    float value = 0.0f;
    std::string text;
};
struct SetWidgetItem {
    std::uint32_t widget = 0;
    model::WidgetItemOp op = model::WidgetItemOp::Add;
    std::int32_t index = 0;
    std::string text;
    std::string tooltip;
    std::int32_t user = 0;
};
// OEInput (key_bindings.cpp): the game binds a key to an action, a player's client names the
// action when the key is pressed.
struct BindKey {
    std::uint32_t script = 0; // who binds, and whose callback
    std::string action;
    std::string key; // such as "F9" or "Ctrl+K"
    std::string label;
    std::string callback; // empty: none
};
struct UnbindKey {
    std::string action;
};
struct KeyPress {
    std::string action;
};
// An element and everything in it, or (script not 0) everything that script made.
struct DestroyWidget {
    std::uint32_t widget = 0;
    std::uint32_t script = 0;
};
struct UiInput {
    std::uint32_t widget = 0;
    model::UiInputKind kind = model::UiInputKind::Click;
    std::int32_t value = 0;
    std::string text{}; // UiInputKind::Text: the line typed
};
// Documents (ui_documents.cpp, docs/modding/html-ui.md). The game only, except UiAction.
struct SetUiField {
    std::uint32_t document = 0;
    std::string table; // "": the document's plain values
    std::int32_t row = 0;
    model::UiField field;
};
struct RemoveUiRows {
    std::uint32_t document = 0;
    std::string table;
    std::int32_t row = 0;
    bool all = false; // the whole table
};
struct SetUiAction {
    std::uint32_t document = 0;
    std::string name;
    std::string callback; // empty: no longer allowed
};
struct SendUiNote {
    std::uint32_t document = 0;
    PlayerId player;           // none: everybody who sees the document
    std::uint32_t request = 0; // 0: an event, else the answer to that action
    bool ok = true;
    std::string name;
    std::string text;
    std::int32_t value = 0;
};
// A player's page asks for something; `request` is the page's own number for the answer.
struct UiAction {
    std::uint32_t document = 0;
    std::uint32_t request = 0;
    std::string name;
    std::vector<model::UiField> arguments;
};
// Freeplay callouts (callouts.hpp, `namespace OECallout`): only the game and its scripts.
struct RegisterCallout {
    std::uint32_t script = 0;
    std::string name; // the script object with the methods
    std::string category;
    float weight = 1;
    std::int32_t max_active = 1;
};
struct SetCalloutRule {
    CalloutRule rule = CalloutRule::Enabled;
    std::string name; // a category or a type
    std::int32_t count = 0;
    float a = 0, b = 0;
    std::uint32_t script = 0;
};
// A new call of the type now, whatever the limits of random calls.
struct StartCallout {
    std::string name;
};
struct SetCallout {
    std::uint32_t call = 0;
    CalloutValue value = CalloutValue::Reveal;
    ObjectId object;
    Vec3 position;
    std::string text;
    std::int32_t integer = 0;
    float a = 0, b = 0;
};
struct AddObjective {
    std::uint32_t call = 0;
    ObjectiveKind kind = ObjectiveKind::Task;
    ObjectId object;
    float radius = 0;
    std::string text;
};
struct CompleteObjective {
    std::uint32_t objective = 0;
    bool success = true;
};
// The game stands still while a menu a script made asks for it (single-player only: the server
// sends this, only when one player is connected).
struct SetMenuPause {
    bool paused = false;
};

// --- Weather (weather.hpp, docs/sim.md "Weather"). The game only. ---

// The channels of `channels` (WeatherChannel bits) change towards `values` over `seconds`
// (0: at once); the others go on as they are. Intensities 0..1, wind in m/s (WeatherValues).
// Not the free play climate's cmd::SetWeather, which names a state of the mod's <climate>.
struct SetWeatherTarget {
    std::uint8_t channels = kWeatherAll;
    WeatherValues values;
    float seconds = 0;
};

// --- Looks (docs/modding/look.md "Scripts"). The game only. ---

// A script holds the light and colour setting `setting` ("group.name", model::kLookParamInfo) at
// `value` (a number: x), reached over `seconds`. `clear`: lets it go back to the look files over
// `seconds`; with an empty name, every setting. A number that is not one, or an unknown setting, is
// refused; a value outside the setting's range is limited to it.
struct SetLook {
    std::string setting;
    float x = 0, y = 0, z = 0;
    float seconds = 0;
    bool clear = false;
};

// --- Free play's fleet (fleet.hpp, docs/sim.md "Purchase"). ---

// The fleet as free play starts: whether there is one, the base's parking spaces and every unit
// with how many are owned and what buying and selling one costs. Replaces the fleet; vehicles
// already sent in stay counted. The game only.
struct SetFleet {
    Fleet fleet;
};
// Buys one vehicle for the fleet (the purchase panel's +, then Buy in the dialog): its cost price
// leaves the money. Refused without a fleet, for a unit it does not have, when the base has no
// free space or the money is short. Any player: the players share the fleet and the money.
struct BuyUnit {
    std::string unit; // model::UnitEntry::id
};
// Sells one vehicle of the fleet that is not on the map (the panel's -): its sale price goes to the
// money. Refused when every owned one is deployed. Any player.
struct SellUnit {
    std::string unit;
};
// Sets how many of a fleet vehicle the players own, without money. Refused without a fleet, for a
// unit it does not have, a count outside 0..kMaxFleetCount or below the number on the map. It may
// exceed the parking spaces (buying then stays refused). The game only (scripts).
struct SetFleetOwned {
    std::string unit;
    std::int32_t count = 0;
};
// Sets what buying and selling one of a fleet vehicle costs; neither may be negative. The game
// only (scripts).
struct SetFleetPrice {
    std::string unit;
    std::int32_t cost = 0;
    std::int32_t sale = 0;
};
// Takes a unit out of service (no buying, no sending in) or back. With the unit ids known
// (Simulation::set_unit_ids) a name no unit has is refused. The game only (scripts).
struct SetUnitAvailable {
    std::string unit;
    bool available = true;
};
// A value a mod keeps between games (`namespace OEProfile`): int, float, bool or string. `mod` is
// made safe by profile_mod_id. The server writes them to the host's profile files. The game only.
struct SetProfileData {
    std::string mod;
    std::string key;
    DataValue value;
};
struct RemoveProfileData {
    std::string mod;
    std::string key;
};
// `object` is a vehicle of the fleet's `unit` that was just sent in: it counts as deployed until it
// leaves the game. Refused when as many as are owned are on the map already. The game only (the
// server, after it made the vehicle).
struct DeployUnit {
    std::string unit;
    ObjectId object;
};

// OEUI::ShowPart, SetGroupCount and ResetParts: changes which parts of the new interface a
// player sees (model::InterfaceParts). No player: everybody. The game only.
struct SetInterface {
    PlayerId player{};
    std::int32_t part = -1;   // a model::InterfacePart to show or hide, or -1
    bool shown = true;
    std::int32_t groups = -1; // how many unit groups show, or -1
    bool reset = false;       // back to the mods' own; nothing else is looked at
};

// Per-player held state for script input queries, including during delayed actions.
struct SetHeldInput {
    static constexpr std::uint8_t left_shift = 1, right_shift = 2, left_ctrl = 4, right_ctrl = 8;
    static constexpr std::uint8_t left_button = 16, right_button = 32, middle_button = 64;
    std::uint8_t bits = 0;
};

} // namespace cmd

// Unit groups: the digit keys, numbered from 1 (the original has six).
inline constexpr std::int32_t kGroupCount = model::kMaxUnitGroups;

// The alternatives of Command. The order is part of the encoded form: only append.
using CommandTypes = detail::TypeList<

    cmd::MoveTo, cmd::FollowPath, cmd::Wait, cmd::TurnTo, cmd::EnterVehicle, cmd::LeaveVehicle,
    cmd::ClearActions, cmd::SetPosition, cmd::SetHeading, cmd::SetMaxSpeed, cmd::SetHidden,
    cmd::SetCommandable, cmd::SetOwner, cmd::Spawn, cmd::Remove, cmd::SetResponse, cmd::Flee, cmd::MoveGroup,
    cmd::Ignite, cmd::StopBurning, cmd::ExtinguishAll, cmd::Extinguish, cmd::Explode, cmd::ExplodeAt,
    cmd::SetFireValue, cmd::SetWind, cmd::SetFireParam, cmd::SetRule, cmd::ExtinguishAction, cmd::ReceivePersonEnergy,
    cmd::AssignCommand, cmd::RemoveCommand, cmd::EnableCommand, cmd::DisableAllCommands, cmd::FlyTo,
    cmd::EnterHouse, cmd::LeaveHouse, cmd::PutInVehicle, cmd::ReturnToBase, cmd::DeleteOwner, cmd::SwitchAnim,
    cmd::PlaceInRightHand, cmd::SetGameSpeed, cmd::SetMoney, cmd::AddMoney, cmd::SetGroup, cmd::GetEquipment,
    cmd::RemoveEquipment, cmd::SetEquipment, cmd::UseEquipment, cmd::CheckFreeConnector, cmd::ConnectHose,
    cmd::DisconnectHose, cmd::MoveWithHose, cmd::CoolAction, cmd::TurnBase, cmd::SetObjectFlags,
    cmd::HurtPerson, cmd::InjurePerson, cmd::KillPerson, cmd::SetPersonValue, cmd::Contaminate, cmd::Heal,
    cmd::Lift, cmd::UnloadPerson, cmd::SetUserData, cmd::AddPassenger, cmd::SetSelected, cmd::SetSelectable,
    cmd::SetObjectsSelectable, cmd::SetFirePosition, cmd::SetTimeOfDay, cmd::ChangePrototype,
    cmd::ChangeModel, cmd::SetMaxPassengers, cmd::SetMaxTransports, cmd::RemovePassenger, cmd::AddTransport,
    cmd::RemoveTransport, cmd::SetEnclosedPerson, cmd::RemoveEnclosedPerson, cmd::ExecuteCommand,
    cmd::SetHouseState, cmd::ShowCeiling, cmd::Arrest, cmd::Release, cmd::SetPersonResistance,
    cmd::AttachObject, cmd::CallDog, cmd::DogSearch, cmd::SetCarried, cmd::SetPersonBehaviour,
    cmd::StopMovement, cmd::PushOrder, cmd::PushCustomAction, cmd::FinishCustomAction,

    cmd::EquipWeapon, cmd::Shoot, cmd::FistFight, cmd::ThrowAction, cmd::AimAction, cmd::SetCombat,
    cmd::SetLight, cmd::LightOnAction, cmd::SetObjectAnimation, cmd::SetChildEnabled, cmd::PlayDoorAnimation,
    cmd::SetTrainWaggon, cmd::PushLadder, cmd::WaterAirAction, cmd::SetWaterAir, cmd::SetPhysics,
    cmd::ApplyForce, cmd::ExplosionForce, cmd::SetLightEnabled, cmd::SetDayCycle, cmd::SetTrafficEnabled,
    cmd::CloseRoad, cmd::OpenRoad, cmd::SetSignalPhase, cmd::SetSignalMode,
    cmd::PlaySound, cmd::StopSound, cmd::MoveSound, cmd::AttachSound, cmd::SetSoundVolume, cmd::ShowMessage,
    cmd::SetRotation, cmd::ShowHide, cmd::SetCameraLimit, cmd::SetCamera, cmd::ReportCamera,
    cmd::SetVehicleRole, cmd::Pursue, cmd::SetObjectPath, cmd::Escape, cmd::SetData, cmd::RemoveData,
    cmd::AddData, cmd::SetDataPrivate, cmd::AddTag, cmd::RemoveTag, cmd::StartTimer, cmd::CancelTimer,
    cmd::CancelObjectTimers, cmd::SetTimerPaused, cmd::SubscribeEvent, cmd::UnsubscribeEvent,
    cmd::RaiseEvent, cmd::JoinPlayer, cmd::LeavePlayer, cmd::SetEventFrequency, cmd::SetHook,
    cmd::ClearHook, cmd::ShowFreeplayEvent, cmd::FinishFreeplayEvent,
    cmd::SetLightGroup, cmd::SetBeacon, cmd::SetLightSync, cmd::AddMissionObjective,
    cmd::RemoveMissionObjective, cmd::RemoveAllMissionObjectives,
    cmd::SetMissionObjectiveState, cmd::StartMissionTimer, cmd::StopMissionTimer,
    cmd::SetMissionTimerPaused, cmd::StartMissionCountdown, cmd::StopMissionCountdown,
    cmd::SetMissionCountdownColor, cmd::IncMissionCounter, cmd::SetMissionCounter,
    cmd::SetTriggerActive, cmd::SetMissionCommentPlaying, cmd::SetMissionActive, cmd::ResetMissionCounters,
    cmd::PauseMissionCountdown, cmd::ModifyMissionTimer, cmd::SetMissionCutscene, cmd::SetMissionBlackBars,
    cmd::EndMission, cmd::SetMissionUpdateOnPause, cmd::AnnounceSquadArrival, cmd::SetWeather, cmd::EndFreeplay, cmd::CameraMove,
    cmd::CameraFollow, cmd::CameraSpin, cmd::CameraShake, cmd::CameraShakeEnabled, cmd::CameraLock,
    cmd::SetCameraPitchLimit, cmd::PlayMusic, cmd::SetMusicLevel, cmd::SetAmbientVolume,
    cmd::CreateWidget, cmd::SetWidget,
    cmd::SetWidgetItem, cmd::BindKey, cmd::UnbindKey, cmd::KeyPress, cmd::DestroyWidget, cmd::UiInput, cmd::RegisterCallout, cmd::SetCalloutRule, cmd::StartCallout, cmd::SetCallout,
    cmd::AddObjective, cmd::CompleteObjective, cmd::SetMenuPause, cmd::SetWeatherTarget, cmd::MoveToPoint,
    cmd::SetArrestValue, cmd::SetCrowd, cmd::SetFleet, cmd::BuyUnit,
    cmd::SellUnit, cmd::SetFleetOwned, cmd::SetFleetPrice, cmd::SetUnitAvailable,
    cmd::SetProfileData, cmd::RemoveProfileData, cmd::DeployUnit, cmd::SetDaySpeed,
    cmd::SetMoverClass, cmd::SetAreaTerrain, cmd::CreateArea, cmd::RemoveArea,
    cmd::CreatePath, cmd::AddPathPoint, cmd::SetPathLoop, cmd::RemovePath,
    cmd::CreateSpawner, cmd::AddSpawnPrototype, cmd::SetSpawnerInterval, cmd::SetSpawnerLimit,
    cmd::RemoveSpawner, cmd::SetPathOnFinishDeleteObject,
    cmd::RemoveFromRouter, cmd::SetPathPaused,
    cmd::SetSpawnPointEnabled, cmd::WaterOrder, cmd::AerialOrder, cmd::RotateTarget, cmd::SetWaitingPointActive,
    cmd::SetAtmosphere, cmd::FlashNow, cmd::MissionInput, cmd::SetHighlight, cmd::SetMessageGroup,
    cmd::HealPerson, cmd::SetCurrentPathSpeed, cmd::ContaminationArea, cmd::Expose, cmd::ContaminationByObject, cmd::SetLook,
    cmd::InvertWheel,
    cmd::SetVehicleBody, cmd::LaunchVehicle, cmd::SetVehicleGrip, cmd::SetVehicleHandling,
    cmd::ReleaseVehicleBody, cmd::DentVehicle, cmd::RepairVehicle, cmd::ThrowDebris,
    cmd::PlaceEffect, cmd::ChangeEffect, cmd::StopEffect, cmd::FreeEnclosedPerson,
    cmd::JoinScene, cmd::CancelScene, cmd::SetUiField, cmd::RemoveUiRows, cmd::SetUiAction,
    cmd::SendUiNote, cmd::UiAction, cmd::HoseOrder, cmd::SwitchParticles,
    cmd::SetInterface, cmd::HitchVehicle, cmd::SetHitchAxle, cmd::SetLiquidActive, cmd::SetChildTransform,
    cmd::SetFireMaterial, cmd::SetHeldInput>;

// A command: one of the alternatives of CommandTypes. Works like a std::variant of them
// (index(), get_if, holds, get, visit), except that its code lives in commands.cpp.
//
// Why not std::variant: with 190+ alternatives, libc++ instantiates a function per alternative
// for every copy, move, assignment, destruction and visit, and for the recursive storage one per
// (level, alternative): about 80,000 functions, each with the whole type list in its mangled
// name (5 KB). A translation unit that only copied a Command was 620 MB of object file and took
// 25 s to compile; with every test file and source file doing it the build folder reached
// 28 GB and filled the disk. Here copy, move and destroy are one table of tiny
// functions in commands.cpp (docs/performance.md "Build and test time").
//
// What to know when writing code with it:
// - Build one from an alternative: `Command c = cmd::Wait{...};`, `command = cmd::Wait{...};`.
// - `command.get_if<cmd::Wait>()` is a pointer or nullptr; `holds<T>()` asks; `get<T>()` throws
//   std::bad_variant_access on a mismatch; `index()` is the position in CommandTypes.
// - `visit(f)` calls f with the alternative. It instantiates f for every alternative, which
//   costs a little object code each: when only a few alternatives matter, use get_if on them,
//   or a CommandSet (below).
// - Command::kCount, Command::Alternative<I> and Command::index_of<T>() replace
//   std::variant_size_v and its relatives.
class Command {
  public:
    static constexpr std::size_t kCount = detail::list_size<CommandTypes>;
    template <std::size_t I> using Alternative = detail::type_at<I, CommandTypes>;
    template <typename T> static constexpr bool is_alternative = detail::index_of<T, CommandTypes> < kCount;
    // The index of T in CommandTypes, or kCount when it is none of them.
    template <typename T> static constexpr std::size_t index_of() noexcept { return detail::index_of<T, CommandTypes>; }

    Command(); // a MoveTo
    template <typename T, typename D = std::decay_t<T>, typename = std::enable_if_t<is_alternative<D>>>
    Command(T&& value) : index_(index_of<D>()) { // NOLINT: implicit, like std::variant
        ::new (static_cast<void*>(storage_)) D(std::forward<T>(value));
    }
    Command(const Command& other);
    Command(Command&& other) noexcept;
    Command& operator=(const Command& other);
    Command& operator=(Command&& other) noexcept;
    ~Command();

    std::size_t index() const noexcept { return index_; }

    template <typename T> bool holds() const noexcept {
        static_assert(is_alternative<T>, "not a Command alternative");
        return index_ == index_of<T>();
    }
    template <typename T> T* get_if() noexcept {
        static_assert(is_alternative<T>, "not a Command alternative");
        return index_ == index_of<T>() ? std::launder(reinterpret_cast<T*>(storage_)) : nullptr;
    }
    template <typename T> const T* get_if() const noexcept {
        static_assert(is_alternative<T>, "not a Command alternative");
        return index_ == index_of<T>() ? std::launder(reinterpret_cast<const T*>(storage_)) : nullptr;
    }
    template <typename T> T& get() {
        if (T* p = get_if<T>()) {
            return *p;
        }
        throw std::bad_variant_access();
    }
    template <typename T> const T& get() const {
        if (const T* p = get_if<T>()) {
            return *p;
        }
        throw std::bad_variant_access();
    }

    // Calls f(const Alternative&) for the held alternative; every call must return one type.
    template <typename F> decltype(auto) visit(F&& f) const {
        return visit_impl(std::forward<F>(f), std::make_index_sequence<kCount>{});
    }

  private:
    template <typename F, std::size_t... I> decltype(auto) visit_impl(F&& f, std::index_sequence<I...>) const {
        using R = std::invoke_result_t<F&, const Alternative<0>&>;
        static_assert((std::is_same_v<R, std::invoke_result_t<F&, const Alternative<I>&>> && ...),
                      "a visitor must return the same type for every command");
        using Call = R (*)(F&, const void*);
        static constexpr Call kTable[] = {
            [](F& g, const void* p) -> R { return g(*static_cast<const Alternative<I>*>(p)); }...};
        return kTable[index_](f, storage_);
    }

    static constexpr std::size_t kSize = detail::max_size<CommandTypes>;
    static constexpr std::size_t kAlign = detail::max_align<CommandTypes>;

    std::size_t index_;
    alignas(kAlign) unsigned char storage_[kSize];
};

// A set of command alternatives, for code that handles only some of them. `visit` calls
// `f(alternative)` when the command holds one of `Ts...` and returns its result, else
// `otherwise`: a visit over just those alternatives (a smaller function than visit's).
//   using Sounds = CommandSet<cmd::PlaySound, cmd::StopSound>;
//   return Sounds::visit([&](const auto& c) { ... }, command, false);
template <typename... Ts> struct CommandSet {
    template <typename T> static constexpr bool contains = (std::is_same_v<T, Ts> || ...);

    static bool holds(const Command& command) { return (command.holds<Ts>() || ...); }

    template <typename F, typename R> static R visit(F&& f, const Command& command, R otherwise) {
        R result = std::move(otherwise);
        // stops at the first alternative the command holds
        static_cast<void>(((command.holds<Ts>() ? (result = f(*command.get_if<Ts>()), true) : false) || ...));
        return result;
    }
};

// A command and who gave it.
struct CommandMessage {
    PlayerId issuer = kSystemPlayer;
    Command command;
};

// Appends the encoded message to `out`: u8 type, u32 issuer, then the fields in
// declaration order, little-endian (ids u32, floats IEEE 754, bools and enums u8,
// u32 values u32, strings u32 byte count + UTF-8, lists u32 count + items; fire ids u32).
void encode(const CommandMessage& message, Bytes& out);
// Reads one message. Fails on unknown types, enum values out of range, numbers
// that are not finite, strings over 4096 bytes, lists over 4096 items and
// truncated input.
Result<CommandMessage> decode(ByteReader& in);

// Short text for logs and tests, e.g. "MoveTo #12 (100, 200, 0)".
std::string describe(const Command& command);

} // namespace oe::sim
