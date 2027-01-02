#pragma once
// World: the state of the game world, owned by the simulation.
//
// Objects (everything placed on the map or created later) live in flat arrays
// indexed by slot; a hash map finds the slot of a stable ObjectId. Objects that
// move (vehicles, people, and anything a command moved) also have a Mover with
// their speed, heading, action queue and current route. Movers are kept sorted by
// id, so snapshots come out sorted and the renderer can match two of them
// cheaply. Only the simulation changes the world (through commands); everything
// else reads snapshots.

#include "oe/core/math.hpp"
#include "oe/model/terrain_types.hpp"
#include "oe/sim/custom_action.hpp"
#include "oe/sim/mod_config.hpp"
#include "oe/sim/script_ui.hpp"
#include "oe/sim/commands.hpp"
#include "oe/sim/data.hpp"
#include "oe/sim/ids.hpp"
#include "oe/sim/ladder.hpp"
#include "oe/sim/leg_lanes.hpp"
#include "oe/sim/lights.hpp"
#include "oe/sim/lod.hpp"
#include "oe/sim/spatial_index.hpp"
#include "oe/sim/tags.hpp"
#include "oe/sim/timers.hpp"
#include "oe/sim/events.hpp"

#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace oe::sim {

using model::MoverClass;

enum ObjectFlag : std::uint32_t {
    kHidden = 1u << 0,
    kCommandable = 1u << 1,
    kInVehicle = 1u << 2, // a person inside a vehicle (also hidden)
    kUpright = 1u << 3,   // rotation is rotation_z(heading)
    kBusy = 1u << 4,      // in snapshots: a mover with actions to do
    kTraffic = 1u << 5,   // NPC traffic from a spawn point (vehicles leave at the end of their path)
    kInHouse = 1u << 6,   // a person inside a building (Mover::house)
    kAirborne = 1u << 7,  // a flying unit off the ground
    kInjured = 1u << 8,   // in snapshots: a person injured (lying, its life draining), alive
    kDead = 1u << 9,      // in snapshots: a person whose life has run out
    kCarried = 1u << 10,  // in snapshots: a person carried by another (PersonState::carried_by)
    kSelected = 1u << 11,
    kNotSelectable = 1u << 12,
    // In snapshots: one of the players' units (commandable, owned by a player, a squad person or
    // a squad vehicle), what a left click or a selection rectangle may pick
    // (Simulation::is_player_unit).
    kPlayerUnit = 1u << 13,
    // In snapshots: an injured person whose life ran out, still to be revived by a doctor
    // (PersonState::dying); ObjectState::health then holds the share of the life reserve left.
    kDying = 1u << 14,
    // An open house whose roof is not drawn: a script opened its ceiling, or a player's unit is inside.
    kRoofOff = 1u << 15,
    // A unit a script made and has not placed yet (mods keep "virtual" people like KH's and
    // Montana's dispatchers this way): in snapshots it counts as hidden. Scripts still find and
    // select it, and IsHidden is false. SetPosition or leaving a vehicle or house clears it.
    kUnplaced = 1u << 16,
    kFleeingSuspect = 1u << 17, // snapshot only, excludes panicking bystanders
    kSmoking = 1u << 18, // snapshot only, a smoking vehicle without combustion
    // A placed unit with map commands can be inspected by everyone until a script assigns it.
    // This affects selection only. Orders still require control of the unit.
    kPublicSelection = 1u << 19,
    kHighlighted = 1u << 20, // Mission guidance independent of the selected command
    kAnimalCasualty = 1u << 22, // snapshot only, excludes animals and rescue dogs from HUD totals
    kSuspectOnRadar = 1u << 23, // snapshot only, includes suspects who are not fleeing
    kCommandabilitySet = 1u << 21, // SetCommandable overrides the squad default, even when false
};

// A command an object offers (a command script's name, legacy GameObject::AssignCommand)
// or carries as a flag (scripts test names that no script defines). Names compare
// without ASCII case, as in the original (docs/legacy/scripts.md).
struct ObjectCommand {
    std::string name;
    bool enabled = true;
    bool from_child = false; // granted by an attached child prototype, leaves with it
};

// ASCII case-insensitive equality of command names.
bool same_command_name(std::string_view a, std::string_view b);

// One queued action of a mover.
struct Action {
    // Only append: ActionFinished events carry the type.
    enum class Type : std::uint8_t {
        Move,
        FollowPath,
        Wait,
        TurnTo,
        EnterVehicle,
        LeaveVehicle,
        Flee,
        Extinguish,
        Fly,
        EnterHouse,
        LeaveHouse,
        PutInVehicle,
        ReturnToBase,
        DeleteOwner,
        SwitchAnim,
        GetEquipment,
        RemoveEquipment,
        UseEquipment,
        CheckFreeConnector,
        MoveWithHose,
        Cool,
        TurnBase,
        Heal,
        Lift,
        UnloadPerson,
        ExecuteCommand,
        Arrest,
        Release,
        CallDog,   // other: the dog called (none: the nearest free one); value: seconds left; mode 1: dog sent
        DogSearch, // other: the casualty it runs to
        Order, // police and carrying orders; `mode` is the OrderKind
        EquipWeapon,
        Shoot,
        FistFight,
        Throw,
        PrepareAim,
        AimEnd,
        LightOn, // value: 1 on, 0 off
        Ladder, // ladder, basket, cannon, install, bucket; `mode` is the LadderOp
        WaterAir, // `mode` is the WaterAirKind; other: the target; value: seconds left (Dive, hoisting)
        ShowHide, // value: 1 hide, 0 show
        Pursue, // other: the vehicle or person chased; target: where it was; value: seconds it has stood
        Evade,  // a chased getaway car running from its pursuers
        MoveToPoint, // glide to the place and rotation of `other` at `value` units per second
        OperatePump, CoupleHose, UncoupleHose,
        RotateTarget, // other: actor, target: remaining radians, value: seconds left
        ContaminationByObject, // other: source to follow, mode: contamination kind, radius: exposure range
        Scene, // waiting at, or working in, a joint scene (scene.cpp); other: the object worked on
        Custom, // a mod's own action (custom_action.cpp); other: its target; value: seconds left
    };
    Type type = Type::Move;
    Vec3 target;          // Move, MoveWithHose, TurnTo, TurnBase, Fly: the point; Flee: the danger;
                          // Extinguish: the point (Air); UseEquipment: the point without a target
    ObjectId other;       // EnterVehicle, PutInVehicle: the vehicle; Extinguish, Cool: the target;
                          // EnterHouse, LeaveHouse: the house; GetEquipment: the source;
                          // UseEquipment: the target; CheckFreeConnector: the vehicle;
                          // Heal, Lift, Arrest: the person; Order: its target
    ObjectId subject;     // PutInVehicle: the person put in (none: Mover::linked)
    float value = 0;      // Wait, UseEquipment, SwitchAnim mode 1 (InterruptAnim): seconds left; Flee: radius;
                          // Extinguish, Cool: agent units per second;
                          // Fly: fallback landing axis (negative: any)
    FireId fire;          // Extinguish: one fire of the target, if set
    std::uint8_t agent = 0, mode = 0; // Extinguish, Cool: Agent, ExtinguishMode; Heal: mode 1 keeps alive only,
                                      // agent 1 once the patient is at full life;
                                      // Arrest: mode 1 only links (not arrested), agent 1 the
                                      // legacy `fight` flag; FistFight: mode 1 to the end, 2 until
                                      // the target gives up or goes down
                                      // Order: mode is the OrderKind, agent the HaltType (Halt)
    // Move: path is a landing stage id for a trailer and other is a follow target for a vessel.
    // FollowPath: value is the requested speed, mode the cmd::PathDirection.
    // GetEquipment: mode 1 means the script chose the item from its own inventory.
    // ExecuteCommand: mode is the cmd::MapTarget::Kind and path the map target index.
    std::uint32_t path = 0; // FollowPath: index into the simulation's paths; SwitchAnim: animation index;
                            // GetEquipment: the equipment (model::Equipment); Cool: ticks sprayed
    float path_speed_step = 0;
    float path_speed_target = 0;
    bool path_stopped = false; // explicit zero speed, independent of SetPausePath
    bool assigned_track = false; // FollowPath started by SetObjectPath on a rail vehicle
    bool land = false;    // Fly: land at the target
    bool auto_extinguish = false; // yields to any new order
    bool plain_order = false;     // Extinguish: cmd::ExtinguishAction::plain_order
    bool started = false; // the route is planned
    bool has_run = false; // remains true while interrupted, for OnAbortAction
    bool pre_checked = false; // the current turn at the front has passed OnPreAction
    std::uint8_t tries = 0;
    std::uint64_t serial = 0; // stable across insertions and script calls
    std::string command;       // ExecuteCommand: script command name
    std::shared_ptr<CustomAction> custom; // Custom: what it is (custom_action.hpp)
    PlayerId script_player = kNoPlayer; // preserve the initiating player across queued commands
    std::int32_t child_id = 0; // ExecuteCommand: childID argument
    bool has_pos = false;      // ExecuteCommand: target_pos is set (Vector overload)
    bool check_target = true;  // ExecuteCommand: run CheckTarget before PushActions
    // Violence. Shoot, FistFight: other is the target; Throw: target is the point, mode a
    // ThrowKind, power and radius as cmd::ThrowAction; EquipWeapon: mode 1 draws, 0 holsters.
    float timer = 0;           // seconds of aiming, winding up or waiting left
    float power = 0, radius = 0;
    std::uint8_t phase = 0;    // 0: not begun; 1: going on. Arrest: 0 walking up, 1 taking hold,
                               // 2 shoved off; FistFight: 2 in reach (striking)
    std::int32_t rounds = 0;   // FistFight: hits left (to the end: unused); Ladder: the install point
                               // FistFight: `value` is the seconds the target has been out of reach;
                               // a kept Shoot (Mover::sustained): `value` the seconds out of sight;
                               // Arrest: `timer` the seconds of taking hold (or staggering) left,
                               // `rounds` how often the suspect resisted this arrest
                               // (Ladder: other is the target, target the point, agent 1 raises a bucket,
                               // value the seconds left)
};

// The engine's action class of an action, as scripts spell it ("EActionEnterCar"):
// GameObject::IsCurrentAction and the missions' OnPreAction / OnPostAction / OnAbortAction.
std::string_view action_class_name(const Action& action);

// A point of a mover's route.
struct Waypoint {
    Vec3 position;
    float half_width = 0; // road half width from here to the next point; 0 off the road
    bool ground = false;  // the leg to the next point follows the ground (z from terrain or street deck)
    // Manoeuvring: the leg to the next point is driven exactly, forwards (1) or in reverse (-1);
    // 0: steered along the route as usual.
    std::int8_t gear = 0;
    bool divided = false; // a solid centre strip separates the lanes
    // How the body stands here at the end of a leg with a gear (NaN: along the leg). It turns
    // evenly on the way, so the vehicle takes the very poses the search tested.
    float heading = std::numeric_limits<float>::quiet_NaN();

    LegLanes lanes = {}; // of a road network's street or path (road_rules.cpp)

    bool swim_route = false; // walk and swim on one route, sampling height on each side of the bank

    // To the right of the leg. `lane`: a share of the half width, below 0 while overtaking.
    float lane_distance(float lane) const {
        if (lanes.known) return lane > 0 ? lanes.usual : lane < 0 && lanes.can_pass() ? lanes.passing : lanes.usual;
        return half_width * (divided ? 0.5f : lane);
    }
    bool can_overtake() const { return lanes.known ? lanes.can_pass() : !divided && half_width > 0; }
};

// Movement parameters (world units, seconds, radians).
struct MoverParams {
    MoverClass mover_class = MoverClass::Civilian;
    float max_speed = 100; // walking at 2 speed units × 50 world units/s, vehicles set their own
    float acceleration = 400;
    float deceleration = 600;
    float turn_rate = 10;     // people: radians per second
    float turn_radius = 0;    // vehicles: smallest turning circle radius; 0 for people
    float length = 0, width = 0; // vehicles: footprint on the ground
    float center_x = 0, center_y = 0; // local XY offset of the footprint's centre from the origin
};

// How one vehicle drives, as a script set it (vehicle_handling.cpp, docs/sim.md "Vehicle
// handling"). Driving values: world units and seconds, 0: the default. They are written into
// MoverParams when set; these remember which were set.
struct VehicleHandling {
    float acceleration = 0;   // units/s2
    float braking = 0;        // units/s2
    float turning_radius = 0; // units
    float corner_grip = 0;    // sideways acceleration on curves, units/s2; chases multiply it
    float response_approach = -1;    // units; negative: not set
    std::int8_t response_yield = -1; // 0 or 1; negative: not set
    bool driving_set() const { return acceleration > 0 || braking > 0 || turning_radius > 0 || corner_grip > 0; }
};
inline constexpr float kDefaultCornerGrip = 450; // units/s2 (ours)

// A ground Move keeps the original click on the action. Its reserved endpoint can
// change when a vehicle ahead gets another order, even while routing asynchronously.
struct ParkingSlot {
    Vec3 point{};
    Vec3 direction{};
    std::uint64_t serial = 0;
    bool trailing = false;
};

enum class HouseEntry : std::uint8_t { Assigned, Placed, Door };

struct Mover {
    ObjectId id;
    std::uint32_t slot = 0; // of the object
    MoverParams params;
    VehicleHandling handling;
    float default_max_speed = 0;
    float speed = 0;   // current, along the heading (negative: backing up)
    float heading = 0; // radians around +Z, 0 along +X
    Response response = Response::None;
    bool response_approached = false; // dropped from LightsAndSiren on approach; restored on next trip
    // Traffic: pulled over and standing for a siren, and for how long on this stop.
    bool making_way = false;
    float making_way_time = 0;
    // On a siren call (also on its approach): overtakes and plans round moving and queued traffic.
    bool siren_call() const { return response == Response::LightsAndSiren || response_approached; }

    std::vector<Action> actions; // front: the current action
    // An action kept going while the person walks (docs/sim.md "Move keeps the action"): a
    // Shoot, Extinguish or Cool the player's Move did not cancel. It goes on beside the queue's
    // walk and comes back to the front when the queue is empty (sustained.cpp).
    std::optional<Action> sustained;
    std::vector<Waypoint> route;
    std::uint32_t next = 0;  // route point being driven or walked to
    LodTier lod = LodTier::Full; // level of detail (lod.hpp), by distance to the players
    float lane_offset = 0;   // vehicles: sideways shift (world units, + right) to pass something standing
    float lane_target = 0;   // where lane_offset is going
    float lane_hold = 0;     // seconds to keep lane_target
    float lane_check = 0;    // vehicles: seconds until the local planner looks at the lane again
    float lane_free = 1e30f; // vehicles: free way along the chosen lane (local planner), units
    float yield_time = 0;    // vehicles: seconds left giving way to `yield_to` in a deadlock
    ObjectId yield_to;       // vehicles: the vehicle given way to
    std::uint32_t waiting_area = 0; // one-based virtual area at the nose, notified once per stop
    bool ignore_area = false;
    float jam_time = 0;      // vehicles: how long it has hardly moved (backing up included)
    float recovery_delay = 0; // seconds before another local vehicle search
    Vec3 stranded_at{};       // vehicles: where it last got anywhere, and how long ago with nothing
    float stranded_time = 0;  // but walls in its way
    bool rerouted = false;    // it has left a street it could not get along, once for each order
    std::uint8_t recovery_tries = 0; // searches since the last new route or success: each waits longer
    float idle_time = 0;     // seconds without getting 300 units from idle_anchor (traffic: stuck removal)
    Vec3 idle_anchor{};      // where the vehicle was when idle_time started
    ObjectId blocker;        // vehicles: the vehicle last in the way
    float blocked_time = 0;  // vehicles: seconds spent stopped behind another vehicle
    float overtake_time = 0; // vehicles: seconds left in the oncoming lane
    float stuck_time = 0;
    float reverse_time = 0;  // vehicles: seconds left backing up (out of a space, a three-point turn)
    bool backing = false;    // vehicles: driving backwards to a point close behind
    bool queued = false;     // vehicles: held back last tick by what is ahead (a queue, a junction)
    float follow_time = 0;   // vehicles: seconds spent held back behind a slow vehicle
    ObjectId overtaken;      // vehicles: the vehicle being overtaken
    std::int8_t path_direction = 1; // FollowPath: +1 forward, -1 backward
    ObjectId redirect_source;       // ignore this sign until clear of the manoeuvre
    float redirect_retry = 0;       // seconds before checking a blocked diversion again
    float redirect_clearance = 0;   // rear bumper gap needed on the next attempt at a U-turn
    bool traffic_arrived = false;   // the path actually finished, as opposed to a cancelled order
    bool traffic_failed = false;    // the traffic path cannot be driven: the car is removed
    ObjectId ghost_through;         // vehicles: the one vehicle it passes through while ghost_time > 0
    float ghost_time = 0;           // vehicles: seconds left passing through a driving blocker (gridlock)
    float ghost_total = 0;          // vehicles: total seconds spent in the current ghost pass
    float phasing_time = -1;        // player vehicles: seconds driving through others to get unstuck; -1: not
    bool traffic = false;           // civilian traffic from a spawn point
    std::uint32_t planning = 0;     // vehicles: the route search it waits for (PlanJob::serial)
    ParkingSlot parking;
    Vec3 plan_target{};             // where that search goes
    Vec3 avoid{};                   // people: the corner they make for, to get round a vehicle
    bool avoiding = false;
    float avoid_time = 0;           // people: consecutive seconds blocked by vehicle contact
    bool collides = true;           // vehicles: others keep clear of it (UnitPrototype::collision; not
                                    // KH's parking marker, which its own vehicle drives onto)
    float light_speed = 0;          // driving lights: the speed of the last tick
    float brake_hold = 0;           // seconds the brake lights stay on
    float blinker_hold = 0;         // seconds the automatic blinker stays on
    std::uint8_t blinker_side = 0;  // 1 left, 2 right

    ObjectId vehicle;                 // people: the vehicle they are in (a seat or a transport place)
    ObjectId stretcher_patient;      // helicopters: separate from transport seats
    ObjectId enclosed_person;         // vehicles: person trapped inside (SetEnclosedPerson)
    std::vector<ObjectId> passengers; // vehicles: the crew in its seats
    std::uint32_t max_passengers = 0;
    std::vector<ObjectId> transports; // vehicles: people carried in transport places (patients, prisoners)
    std::uint32_t max_transports = 0;
    std::int32_t role = -1; // vehicles: the type a script gave it; -1: the prototype's
    // Pursuits (pursuit.cpp): set every tick for pursuers and the getaway cars they chase.
    bool chasing = false;
    float boost = 1;        // top speed factor while chasing
    bool gave_up = false;   // cornered or crashed: it stands, and its people run
    bool dead_end = false;  // the way it is fleeing ends in one
    std::uint32_t evade_at = 0xffffffffu;   // evaders: road node the route ends on
    std::uint32_t evade_came = 0xffffffffu; // evaders: road edge it reaches that node by
    float chase_time = 0;   // seconds it has been chased
    float stall_time = 0;   // seconds it has hardly moved while chased
    float bail_time = 0;    // seconds until the people in a car that is done for get out
    float slide = 0;        // tail-out angle of a fast turn (drawn only; steering ignores it)
    std::int32_t object_path = -1; // the map path a script gave it (SetObjectPath)
    float object_path_speed = 0;
    bool object_path_forward = true;
    bool initially_parked = false; // Map placement default for Vehicle::IsParking.
    double parked_from = -1; // made at run time: abandoned from this time on, it counts as parked (-1: never)
    bool path_paused = false;      // it stands where it is on the path it follows (SetPathPaused)
    ObjectId house;                   // people: the building they are in
    bool staged_in_building = false; // script position is real even while excluded from spatial queries
    HouseEntry house_entry = HouseEntry::Assigned;
    ObjectId linked;                  // people: the person they lead or carry (PersonState::carrying)
    enum class RotorPhase : std::uint8_t { Idle, Starting, Flying, Stopping };
    RotorPhase rotor = RotorPhase::Idle;
    std::uint32_t rotor_sound = 0; // current positional start, flight loop or shutdown voice
    float rotor_volume = 1;
    bool rotor_muted = false;
    bool rotor_animation = false; // only the rotor controller may replace its own clip
    bool airborne = false;            // flying units: off the ground
    std::uint32_t animation = 0;      // last SwitchAnim (Simulation::animation_name); 0: none
    bool running = false; // chosen gait for the current walk step, including acceleration
    // For drawing (PoseState): counters of shots fired, fist hits dealt, hits taken, things thrown
    // and clips scripts started. They wrap.
    std::uint8_t pose_shots = 0, pose_blows = 0, pose_hits = 0, pose_throws = 0, anim_serial = 0;
    std::uint32_t hand_model = 0;     // PlaceInRightHand model (Simulation::animation_name); 0: none
    bool crowd_sign = false;
    std::uint32_t equipment = 0;      // people: what they hold (model::Equipment, one item)
    float base_heading = 0;           // turntable ladders: where the ladder base points (TurnBase)
    float equipment_used = 0;         // people: seconds the held extinguisher has sprayed
    float halted_time = 0;            // seconds left standing because a policeman halted it
    bool stopped_by_roadblock = false; // vehicles: a policeman stopped it (Vehicle::WasStoppedByRoadblock)
    std::vector<ObjectId> carried_objects; // objects picked up (hidden, riding along); PickUp, Drop;
                                           // a vehicle's load (crane, flatbed, trailer): visible, on top of it
    ObjectId pulling;                 // people: the object they drag behind them (OrderKind::Pull)
    bool auto_spray_held = false;     // a player's Stop: no automatic firefighting until something else
    ObjectId loaded_on;               // the vehicle carrying this object (it cannot act meanwhile)
    std::vector<ObjectId> waggons;    // trains: the waggons coupled behind, in order (SetTrainWaggon)

    bool vehicle_like() const { return params.turn_radius > 0; }
    bool ground_vehicle() const {
        const auto cls = params.mover_class;
        return vehicle_like() && cls != MoverClass::Airplane && cls != MoverClass::Boat && cls != MoverClass::Ship;
    }
    bool moving() const { return speed != 0 || !actions.empty(); }
};

// How far a crane reaches from the middle of its vehicle (OrderKind::LiftWithCrane, DropWithCrane);
// flatbeds and trailers load from as far (OrderKind::LoadUp). **likely**: the original's value is unknown.
inline constexpr float kCraneReach = 1500;

// What changes about an open house while playing (SetHouseState, ShowCeiling). Doors are
// keyed by child ID; a door not listed is closed and unlocked.
struct HouseState {
    bool ceiling_hidden = false; // script override; kRoofOff is the actual visibility
    std::unordered_map<std::int32_t, std::pair<bool, bool>> doors; // door -> (open, locked)
};

// A vehicle door animation (PlayAnimOpenDoor, PlayAnimCloseDoor).
struct DoorAnimation {
    bool open = false;
    float duration = 0;
    double started = 0; // Simulation::time() when it began
    ObjectId person;
    float start_pose = 0; // 0 closed, 1 open
    float hold = -1;      // >= 0: stays open this long, then shuts by itself (somebody got in or out)
};

struct ChildTransform {
    std::int32_t id = 0;
    Vec3 offset{}, rotation{};
    bool operator==(const ChildTransform&) const = default;
};

// What scripts did to an object's animation and children. The viewer plays the animation
// from here; children not listed are as the prototype makes them (UnitChild::instantiate).
struct AnimState {
    std::string animation;       // SetAnimation: the playing one, "" none
    double started = -1;        // simulation time of play/seek, negative until first change
    float time = 0;              // SetAnimationTime: seconds into it
    bool has_time = false;       // time was set
    bool playing = true;         // false: SetAnimationTime(t, false) froze it
    std::map<std::string, ChildTransform> transforms{}; // folded mesh child name
    std::map<std::string, bool> children;        // lower-case name -> enabled (scripted)
    std::map<std::string, DoorAnimation> doors;  // "type:<n>" or lower-case door name
};

class World {
  public:
    static constexpr std::uint32_t kNoSlot = 0xffffffffu;

    struct ObjectSpec {
        ObjectId id; // kNoObject: the next free id
        ObjectKind kind = ObjectKind::Object;
        std::string name;
        std::string prototype;
        Vec3 position;
        Mat3 rotation;
        PlayerId owner = kNoPlayer;
        std::uint32_t flags = 0;
        float radius = 0, radius_xy = 0;
        std::vector<std::string> commands; // as the map lists them; duplicates (any case) dropped
    };

    // Adds an object; fails (returns kNoObject) if the id is taken.
    ObjectId create(const ObjectSpec& spec);
    // Removes an object and its mover. Persons inside a removed vehicle are removed too.
    bool remove(ObjectId id);

    std::size_t size() const { return ids_.size(); }
    std::uint32_t slot(ObjectId id) const;
    bool exists(ObjectId id) const { return slot(id) != kNoSlot; }
    ObjectId next_id() const { return ObjectId{next_id_}; }

    // Per slot.
    ObjectId id(std::uint32_t s) const { return ids_[s]; }
    ObjectKind kind(std::uint32_t s) const { return kinds_[s]; }
    Vec3 position(std::uint32_t s) const { return positions_[s]; }
    const Mat3& rotation(std::uint32_t s) const { return rotations_[s]; }
    std::uint32_t flags(std::uint32_t s) const { return flags_[s]; }
    int user_data(std::uint32_t s) const { return user_data_[s]; }
    float radius(std::uint32_t s) const { return radii_[s]; }
    float radius_xy(std::uint32_t s) const { return radii_xy_[s]; }
    PlayerId owner(std::uint32_t s) const { return owners_[s]; }
    const std::string& name(std::uint32_t s) const { return names_[s]; }
    const std::string& prototype(std::uint32_t s) const { return prototypes_[s]; }
    const std::string& model(std::uint32_t s) const { return models_[s]; }
    std::uint32_t mover_index(std::uint32_t s) const { return movers_of_[s]; }
    const std::vector<ObjectCommand>& commands(std::uint32_t s) const { return commands_[s]; }
    std::vector<ObjectCommand>& commands(std::uint32_t s) { return commands_[s]; }
    // The object's command with this name (ASCII case ignored), or null.
    const ObjectCommand* find_command(std::uint32_t s, std::string_view name) const;
    ObjectCommand* find_command(std::uint32_t s, std::string_view name);

    // Only selected objects have an entry. Each player owns one bit. The game's own
    // scripts (kNoPlayer) see the union, with each selected object visited once.
    static std::uint64_t player_mask(PlayerId player) {
        if (player == kNoPlayer) {
            return ~std::uint64_t{0};
        }
        return player.value <= kMaxPlayerId ? std::uint64_t{1} << player.value : 0;
    }
    std::uint64_t selection_mask(ObjectId id) const {
        const auto it = selected_by_.find(id);
        return it == selected_by_.end() ? 0 : it->second;
    }
    void set_selection_mask(std::uint32_t slot, std::uint64_t mask);
    template <class Fn> void for_each_selected(PlayerId player, Fn&& fn) const {
        const auto bit = player_mask(player);
        for (const auto& [id, mask] : selected_by_) {
            if (mask & bit) {
                fn(id);
            }
        }
    }

    void set_position(std::uint32_t s, Vec3 p) {
        if (positions_[s] == p) {
            return;
        }
        positions_[s] = p;
        spatial_.move(s, p);
        touch_static(s);
    }
    void set_rotation(std::uint32_t s, const Mat3& r) {
        if (rotations_[s] == r) {
            return;
        }
        rotations_[s] = r;
        touch_static(s);
    }
    void set_flags(std::uint32_t s, std::uint32_t f) {
        if (flags_[s] == f) {
            return;
        }
        flags_[s] = f;
        touch_static(s);
    }
    void set_user_data(std::uint32_t s, int v) { user_data_[s] = v; }
    void set_owner(std::uint32_t s, PlayerId p) {
        if (owners_[s] == p) {
            return;
        }
        owners_[s] = p;
        record_change(ids_[s]);
    }
    void set_prototype(std::uint32_t s, std::string p) {
        if (prototypes_[s] == p) {
            return;
        }
        prototypes_[s] = std::move(p);
        prototype_stamps_[s] = ++catalog_revision_;
        record_change(ids_[s]);
    }
    void set_model(std::uint32_t s, std::string m) {
        if (models_[s] == m) {
            return;
        }
        models_[s] = std::move(m);
        record_change(ids_[s]);
    }

    // Stable across movement and flag edits. Stamps follow objects through slot compaction.
    std::uint64_t catalog_revision() const { return catalog_revision_; }
    std::uint64_t prototype_stamp(std::uint32_t slot) const { return prototype_stamps_[slot]; }

    // Grows when anything of the object table changes: an object appears, goes or starts to
    // move, its owner, prototype or model changes, or the place or flags of one that does not
    // move. What replication has to look at again (movers' states go with every snapshot).
    std::uint64_t static_revision() const { return static_revision_; }
    // Changed ids since a reader's revision, possibly repeated. False requests a full
    // rebuild when the reader missed more edits than the bounded journal retains.
    bool static_changes_since(std::uint64_t revision, std::vector<ObjectId>& out) const;

    // The first object with this name (ASCII case ignored, as the legacy API), or kNoObject.
    // ASCII case-insensitive, in slot order. Invalidated by creation or removal.
    std::span<const std::uint32_t> named_slots(std::string_view name) const;
    ObjectId find_by_name(const std::string& name) const;

    // State of an open house; a default state for one never changed.
    const HouseState& house_state(ObjectId id) const;
    HouseState& edit_house_state(ObjectId id) { return houses_[id]; }

    // Scripted animation state; a default state for an object never changed. Sorted by id.
    const AnimState& anim_state(ObjectId id) const;
    AnimState& edit_anim_state(ObjectId id) { return anims_[id]; }
    const std::map<ObjectId, AnimState>& anim_states() const { return anims_; }

    // Combat state (violence.hpp): a default state for an object never changed. Sorted by id,
    // so that anything that walks it is deterministic.
    const CombatState& combat(ObjectId id) const;
    CombatState& edit_combat(ObjectId id) { return combat_[id]; }
    const std::map<ObjectId, CombatState>& combat_states() const { return combat_; }

    // Lights of an object (lights.hpp): all off for one never changed.
    const LightState& lights(ObjectId id) const;
    LightState& edit_lights(ObjectId id) { return lights_[id]; }
    const std::unordered_map<ObjectId, LightState>& light_states() const { return lights_; }
    // Ladder state of a vehicle (ladder.hpp): a default state for one never changed. Sorted by id.
    const LadderState& ladder(ObjectId id) const;
    LadderState& edit_ladder(ObjectId id) { return ladders_[id]; }
    const std::map<ObjectId, LadderState>& ladders() const { return ladders_; }
    // Water and air state (water_air.hpp): a default state for an object never changed.
    const WaterAirState& water_air(ObjectId id) const;
    WaterAirState& edit_water_air(ObjectId id) { return water_air_[id]; }
    // What scripts keep on objects (data.hpp, docs/sim.md "Script data"). Dies with its object.
    DataStore& data() { return data_; }
    const DataStore& data() const { return data_; }

    // Tags of objects (tags.hpp); like data(), written only by commands, and they die with
    // their object. A tag's id is its name's key id in data().
    const TagStore& tags() const { return tags_; }
    TagStatus check_tag(ObjectId object, std::string_view tag) const;
    TagStatus add_tag(ObjectId object, std::string_view tag);
    bool remove_tag(ObjectId object, std::string_view tag); // false: it did not have it
    bool has_tag(ObjectId object, std::string_view tag) const;
    const std::shared_ptr<const TagView>& tag_view() const { return tags_.view(data_); }

    // Script timers (timers.hpp); written only by commands and by the tick that runs them.
    // Those of an object die with it.
    TimerTable& timers() { return timers_; }
    const TimerTable& timers() const { return timers_; }

    // Script event bus (events.hpp); subscriptions are written only by commands and die with
    // their filter object.
    ScriptUiTable& script_ui() { return script_ui_; }
    const ScriptUiTable& script_ui() const { return script_ui_; }
    // Mod settings (mod_config.hpp), written like data().
    ConfigTable& config() { return config_; }
    const ConfigTable& config() const { return config_; }
    EventBus& events() { return events_; }
    const EventBus& events() const { return events_; }

    // Where the objects are, by slot, always up to date (spatial_index.hpp).
    const SpatialIndex& spatial() const { return spatial_; }
    void set_spatial_cell_size(float cell) { spatial_.set_cell_size(cell); }

    // Movers, sorted by id.
    std::vector<Mover>& movers() { return movers_; }
    const std::vector<Mover>& movers() const { return movers_; }
    Mover* mover(ObjectId id);
    const Mover* mover(ObjectId id) const;
    // The object's mover, created with `params` if it has none.
    Mover& ensure_mover(ObjectId id, const MoverParams& params);

  private:
    void reindex_movers(std::size_t from);
    void touch_static(std::uint32_t s) {
        if (movers_of_[s] == kNoSlot) {
            record_change(ids_[s]);
        }
    }
    void record_change(ObjectId id);
    std::uint64_t catalog_revision_ = 1;
    std::uint64_t static_revision_ = 1;
    std::vector<ObjectId> static_changes_;
    std::unordered_map<ObjectId, std::uint64_t> selected_by_;

    std::vector<ObjectId> ids_;
    std::vector<ObjectKind> kinds_;
    std::vector<Vec3> positions_;
    std::vector<Mat3> rotations_;
    std::vector<std::uint32_t> flags_;
    std::vector<int> user_data_;
    std::vector<float> radii_;
    std::vector<float> radii_xy_;
    std::vector<PlayerId> owners_;
    std::vector<std::uint32_t> movers_of_; // index into movers_, or kNoSlot
    std::vector<std::string> names_;
    std::unordered_map<std::string, std::vector<std::uint32_t>> named_slots_;
    std::vector<std::uint64_t> prototype_stamps_;
    std::vector<std::string> prototypes_;
    std::vector<std::string> models_;
    std::vector<std::vector<ObjectCommand>> commands_;
    std::unordered_map<ObjectId, std::uint32_t> slots_;
    std::vector<Mover> movers_;
    std::unordered_map<ObjectId, HouseState> houses_;
    std::map<ObjectId, CombatState> combat_;
    std::unordered_map<ObjectId, LightState> lights_;
    std::map<ObjectId, AnimState> anims_;
    std::map<ObjectId, LadderState> ladders_;
    std::map<ObjectId, WaterAirState> water_air_;
    DataStore data_;
    TagStore tags_;
    TimerTable timers_;
    EventBus events_;
    ScriptUiTable script_ui_;
    ConfigTable config_;
    SpatialIndex spatial_;
    std::uint32_t next_id_ = 1;
};

} // namespace oe::sim
