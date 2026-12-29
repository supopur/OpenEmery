#pragma once
// Simulation: the world, the navigation data and the fixed-tick update.
//
// tick() applies the commands submitted since the last tick, in order, then
// advances every mover by one fixed step (20 ticks per second by default) and
// records events. The class is single-threaded; SimRunner (runner.hpp) runs it on
// a thread of its own and hands snapshots to the renderer.

#include "oe/model/animation.hpp"
#include "oe/model/look.hpp"
#include "oe/model/compat.hpp"
#include "oe/model/script_view.hpp"
#include "oe/model/daylight.hpp"
#include "oe/model/map.hpp"
#include "oe/model/prototype_data.hpp"
#include "oe/model/terrain_types.hpp"
#include "oe/model/jump_pad.hpp"
#include "oe/model/unit.hpp"
#include "oe/sim/aerial.hpp"
#include "oe/sim/arrest.hpp"
#include "oe/sim/callouts.hpp"
#include "oe/sim/commands.hpp"
#include "oe/sim/effects.hpp"
#include "oe/sim/fire.hpp"
#include "oe/sim/freeplay.hpp"
#include "oe/sim/gangsters.hpp"
#include "oe/sim/hooks.hpp"
#include "oe/sim/ladder.hpp"
#include "oe/sim/lights.hpp"
#include "oe/sim/lod.hpp"
#include "oe/sim/mission.hpp"
#include "oe/sim/nav_grid.hpp"
#include "oe/sim/nav_mesh.hpp"
#include "oe/sim/hose.hpp"
#include "oe/sim/obstacles.hpp"
#include "oe/sim/path_trace.hpp"
#include "oe/sim/persons.hpp"
#include "oe/sim/physics.hpp"
#include "oe/sim/queries.hpp"
#include "oe/sim/road_graph.hpp"
#include "oe/sim/scene.hpp"
#include "oe/sim/script_presentation.hpp"
#include "oe/sim/sounds.hpp"
#include "oe/sim/vehicle_body.hpp"
#include "oe/sim/weather.hpp"
#include "oe/sim/world.hpp"

#include <cmath>
#include <algorithm>
#include <array>
#include <map>
#include <memory>
#include <functional>
#include <future>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace oe::sim {

enum class TrafficControl { None, Stop, Left, Right, CenterOut, Closed };
TrafficControl traffic_advisor(std::string_view group);

// Placement searches stop after 128 rings of 25 units even for extreme script inputs.
inline constexpr float kMaxPlacementRadius = 3200;

// Who may command which object (docs/architecture.md, "Multiplayer").
enum class ControlPolicy : std::uint8_t {
    Shared, // any player may command any commandable object
    Owner,  // a player may command only the commandable objects it owns (the original's rule)
};

// How equipment and hoses behave where the original's behaviour is not known yet: one field
// per open question about the original (docs/legacy/behaviour.md, "Equipment and hoses").
// Each default is a placeholder; an answer changes one line here.
struct HoseRules {
    // How far (world units, straight line on the ground) a person can take a connected hose
    // from its hydrant or connector. Still a placeholder: it is not known.
    float hose_length = 3000;
    // At the end of the hose a walking holder stops there and its action fails (true), or
    // the hose comes off and the walk goes on (false).
    bool hose_stops_walk = true;
    // A standing holder loses the hose when its source (a vehicle driving off, if
    // vehicle_drives_with_hoses) is farther than this many hose lengths.
    float hose_pull_off = 1.05f;
    // After taking the hose off a hydrant or connector the person still holds it (true) or
    // holds nothing (false).
    bool keep_hose_after_disconnect = true;
    // Seconds a hand extinguisher sprays before it is empty; 0: never empty. Taking a new
    // one refills it.
    float extinguisher_seconds = 0;
    // How many items of each kind one object hands out; 0: unlimited. Items put away are
    // not given back.
    std::int32_t vehicle_stock = 0;
    // Cooling stops by itself after this many seconds of spraying; 0: only on another
    // order, when the target is gone or the water stops.
    float cool_seconds = 0;
    // A person holding equipment may get into a vehicle and keeps it (true, the project's
    // rule), or cannot get in at all (false). A connected hose comes off. Which equipment the
    // original lets in (a doctor's medibag? a firefighter's hose?) is unknown.
    bool enter_vehicle_with_equipment = true;
    // A vehicle with hoses on its connectors can drive (the hoses come off when it is
    // farther than hose_pull_off hose lengths) (true), or cannot move (false; play
    // observation, 2026-12-15).
    bool vehicle_drives_with_hoses = false;
    // Shape, look, pressure, surge and collisions, which the original has not (hose.hpp).
    HoseTuning line;
};

// How people behave where the original is not known or can be done better (docs/sim.md,
// "Behaviour and fleeing").
struct BehaviourRules {
    // The original sends fleeing civilians along a fixed escape path. false (default): they
    // run away from the danger to a safe spot found on the nav grid (out of the danger's
    // line, beyond the range), then calm down. true (the legacy option): they follow the
    // escape path the script set (SetEscapePath) and fall back to the safe spot without one.
    bool legacy_escape_paths = false;
    // How far a person flees when nothing says (world units; **likely**).
    float flee_range = 1500;
    // Extra distance beyond the range before a fleeing person counts as safe.
    float safe_margin = 150;
    // Context-aware running (decided 2026-12-17): units and NPCs run instead of walk when
    // they fought (shot, were shot at, fist fight) in the last `fight_memory` seconds, when a
    // shot was fired within `shot_alert_range` in the last `shot_alert_time` seconds, when their
    // health is below `low_health` of the most, or near an armed hostile (`danger_range`).
    bool alert_running = true;
    bool squad_always_run = true;  // player squad persons always run unless carrying/leading/injured/shooting
    float run_factor = 2; // ordinary walking uses half the running speed
    float fight_memory = 60;
    float shot_alert_range = 2000; // about 32 m
    float shot_alert_time = 10;
    float low_health = 0.4f;
    float danger_range = 1500;     // about 24 m
    // Idle armed squad police within this distance of a hostile shooter draw their gun (if they
    // have DrawWeapon) and take the shooter on; 0 turns it off.
    float police_respond_range = 3000;
};

struct SimSetup {
    model::JumpPadProfile jump_pad;
    model::PersonActionTimes person_actions;
    bool multiplayer = false; // session mode, even while the host is alone
    // What the original knows by name and the game's files do not say (oe/model/compat.hpp).
    model::CompatRules compat;
    int tick_rate = 20;
    std::string map_asset; // mounted path for map-local metadata
    ControlPolicy policy = ControlPolicy::Shared;
    // The control policy of the session, for players' commands (docs/multiplayer.md): why
    // `player` may not command the object in `slot`, or empty if it may. Unset: `policy`.
    std::function<std::string(PlayerId player, const World& world, std::uint32_t slot)> control;
    const model::TerrainTypes* terrain_types = nullptr; // Specs/terrain.xml, if loaded
    float grid_cell = 64;
    // Movement parameters of a vehicle or person placed on the map; defaults by kind if empty.
    std::function<MoverParams(const model::MapObject&)> mover_params;
    // Vehicles and persons placed on a map path start following it (what the original does).
    bool start_placed_paths = true;
    // A player's vehicle jammed for long drives through vehicles and people until it is clear (D-149).
    // Never through walls or water.
    bool unstuck_player_vehicles = false;
    // Enabling blue lights (legacy EnableBlueLights) sets Response::LightsAndSiren instead of
    // Response::Lights, so legacy mods get yielding, overtaking and junction priority.
    bool blue_lights_full_response = false;
    // NPC traffic: the map's spawn points make vehicles and persons that follow
    // their path and are removed at its end (docs/sim.md, "Traffic").
    bool traffic = false;
    // The long searches of a player's vehicle route (leaving the road, going round what stands
    // on it) run on other threads and are applied a fixed number of ticks later.
    bool async_planning = false;
    // Length (along the heading) and width of vehicle prototypes, keyed by the
    // prototype path in ASCII lower case; the app fills it from the models.
    std::unordered_map<std::string, std::pair<float, float>> vehicle_sizes;
    // Collision shapes of the prototypes the map places, keyed like vehicle_sizes. Buildings and
    // props with none keep their map bounds.
    std::unordered_map<std::string, std::vector<model::CollisionShape>> collision;
    // Prototype-local interior floor/wall meshes for open houses, keyed like vehicle_sizes.
    std::unordered_map<std::string, std::vector<NavMesh::WalkMesh>> interior_meshes;
    std::uint32_t seed = 1; // for the spawners' choices
    std::int32_t money = 0; // what the players start with (free play: StartBudget)
    // Fire: materials, the fire part of prototypes, the map's FireObjects and the
    // parameters (docs/fire.md). Empty: objects have no fires except vehicles and persons.
    FireSetup fire;
    // Unit data of prototypes (type, seats, doors, flying), keyed by the prototype path
    // in ASCII lower case (docs/sim.md, "Unit prototypes"). Missing: 4 seats, no
    // transport places, no doors.
    std::unordered_map<std::string, model::UnitPrototype> units;
    // Reads a prototype that was not preloaded, when a unit is first made from it: scripts
    // name prototypes at run time (BFERF and KH take them from game strings). Called on the
    // simulation thread, once per prototype; it must give the same answer every time, or
    // replays diverge. Unset: such units have no unit data and no commands.
    std::function<model::PrototypeData(const std::string& path)> load_prototype;
    // Per-placement fire child overrides, applied before the first mission check.
    std::vector<model::InitialFire> initial_fires;
    // Traits of a person placed on the map (health, injured, life, drains, gain); the app
    // fills it from the map (codec::legacy::person_traits). Unset or nullopt: defaults.
    std::function<std::optional<model::PersonTraits>(const model::MapObject&)> person_traits;
    // Where units going back to base go before they leave the game (the map's exit).
    // Unset: they leave at once.
    std::optional<Vec3> base;
    // Defaults for simulations without mounted audio.
    std::string crossing_bell = kCrossingBell, gate_motor = kGateMotor, scout_laptop = kScoutLaptop;
    float scout_laptop_seconds = 0;
    using SoundVariants = std::vector<std::pair<std::string, float>>;
    // Path and length in seconds. The server replaces these with the loaded (or overridden) files.
    SoundVariants demonstration_chants{{"mod:Audio/FX/misc/crowd01.wav", 6.f},
                                       {"mod:Audio/FX/misc/crowd02.wav", 6.f}};
    SoundVariants gas_explosions{{"mod:Audio/FX/destruction/explosion05.wav", 5.f},
                                 {"mod:Audio/FX/destruction/explosion06.wav", 5.f}};
    SoundVariants bomb_explosions{{"mod:Audio/FX/destruction/explosion03.wav", 5.f},
                                  {"mod:Audio/FX/destruction/explosion04.wav", 5.f}};
    float crossing_bell_seconds = 6.24f, gate_seconds = 4;
    RotorSamples rotor{7.515f, 7.272f, 5.673f};
    RotorSamples technical_rotor{9.617f, 6.298f, 7.545f};
    // Dedicated departure lanes for ships and aircraft. Use the entry when there is no exit.
    std::optional<Vec3> water_base, air_base;
    // Land entries from spawn to the end of the drive in, including starts inside the playable area.
    std::vector<std::pair<Vec3, Vec3>> entry_lanes;
    // Equipment and hoses where the original is not known yet (placeholders).
    HoseRules hoses;
    BehaviourRules behaviour;
    // Level of detail by distance to the players' cameras and units (lod.hpp; docs/sim.md "Simulation LOD").
    LodSettings lod;
    // The ground's wetness and snow: cell size, rates, firefighting water (weather.hpp, docs/sim.md "Weather").
    WeatherParams weather;
    // True on freeplay maps (legacy Game::IsFreeplay).
    bool freeplay = false;
    std::vector<model::MapCameraView> cameras; // the map's named cameras
    bool challenge = false; // a free play challenge: too much chaos ends it
    // Loaded Specs/fp_params_*.xml for script-less freeplay events and budget/frequency defaults.
    std::optional<model::FreeplayParams> freeplay_params;
    // Shots, fists and thrown things (violence.hpp; docs/sim.md, "Violence").
    CombatRules combat;
    // Arrests, resisting and fist fights (arrest.hpp; docs/sim.md, "Arrests and fights").
    ArrestRules arrest;
    // A player's Move does not cancel a running Shoot, Extinguish or Cool: the person walks and
    // the action goes on (docs/sim.md "Move keeps the action"; an OpenEmery rule). false: the
    // original, where every new order ends what the unit was doing.
    bool move_keeps_action = true;
    // Gangster behaviours, crowds and the active shooter (gangsters.hpp; docs/sim.md "Gangsters and crowds").
    GangsterRules gangsters;
    // Ladders, baskets, outriggers and buckets (ladder.hpp; placeholders).
    LadderRules ladder;
    // Blue light driving and the lights the driving switches (lights.hpp).
    ResponseRules response;
    DrivingLightRules driving_lights;
    // Dying and treatment (persons.hpp). Its bleeding and vest values are replaced by `combat`'s.
    WoundRules wounds;
    // Vehicles with a rigid body (vehicle_body.hpp).
    VehicleBodyRules vehicle_body;
};

struct JumpPad {
    enum class State { Installing, Installed, Deinstalling };
    ObjectId house;
    ObjectId object;
    State state = State::Installed;
    double ready_at = 0;
    ObjectId picker{};
    std::uint64_t pickup_serial = 0;
    ObjectId installer{};
    double retry_at = 0;
    bool check_occupants = false;
};

// A hose from a hydrant or a vehicle's connector to the person holding its nozzle.
struct Hose {
    HoseSize size{};
    Nozzle nozzle{};
    float coupling_seconds = 0;
    float metres = 0;
    std::uint32_t color = 0;
    std::uint32_t id = 0; // never 0 (legacy GetFirehoseID)
    ObjectId holder;
    ObjectId source;             // the hydrant or the vehicle
    std::int32_t connector = -1; // vehicles: the connector's number; hydrants: -1
    // Where it lies: ground points between the source and the holder, as the holder walked.
    // Pulled straighter when the way along them is longer than the hose (HoseRules).
    std::vector<Vec3> path;

    // What mods add (hose.hpp; docs/sim.md "Hose shape, pressure and collisions").
    std::vector<HoseSegment> segments; // path.size() + 1, once Simulation::sync_segments ran
    std::vector<std::pair<std::uint8_t, float>> overrides; // settings of this hose only
    bool manual = false;  // scripts place the points, not the holder's walk
    bool shaped = false;  // scripts or collisions changed the points: they may lie close together
    bool loose = false;   // no holder and no source: it lies between `ends`
    std::array<HoseEnd, 2> ends;
    // What was worked out, so that a hose at rest costs nothing (docs/performance.md "Hoses").
    HoseTuning tuning;       // the rules with `overrides`
    bool part_collides = false; // a segment has collisions switched on
    bool dirty = true;       // points or settings changed: all of it is laid again
    bool restless = true;    // the last pass still moved points
    int tries = 0;           // passes since an end, point or setting last changed
    bool steady = false;     // pressure, flow and shape are as in the last tick
    Vec3 laid_from, laid_to; // the ends when it was laid
    std::size_t settled = 0; // points before this one lie clear of obstacles for good
    Aabb around;             // of its points
    float last_bar = 0, last_flow = 0; // what the steady pressure came from
    std::uint32_t version = 1; // of what clients see besides the ends
    HoseLook look;
    std::vector<HoseSegmentLook> looks; // empty: all plain
    float lost_bar = 0;   // in valves, kinks and losses, not friction
    float flow = 0;       // litres a minute out of the nozzle, this tick
    bool charged = false; // water has reached the end
    bool surging = false; // water is rushing in, or only just did
    float surge_spacing = 0; // mean distance of its points when that began
};

namespace event {
struct ActionFinished {
    ObjectId object;
    Action::Type action = Action::Type::Move;
    bool success = true;
    std::uint8_t order = 0; // Order actions: 1 + the OrderKind; 0 otherwise
    ObjectId other{};       // the action's target, if it has one; server only
};
// A Tag order was reached (legacy PushActionTag; the mission's OnActionTag gets the text).
struct ActionTag {
    ObjectId object;
    std::string tag;
};
struct CommandRejected {
    PlayerId issuer;
    std::uint16_t command = 0; // index of the Command alternative
    std::string reason;
};
struct Spawned {
    ObjectId object;
};
struct Removed {
    ObjectId object;
};
struct EnteredVehicle {
    ObjectId person, vehicle;
};
struct LeftVehicle {
    ObjectId person, vehicle;
};
} // namespace event

using Event = std::variant<event::ActionFinished, event::CommandRejected, event::Spawned, event::Removed,
                           event::EnteredVehicle, event::LeftVehicle, event::Ignited, event::Extinguished,
                           event::BurntOut, event::BurnStatusChanged, event::Exploded, event::Collapsed,
                           event::Flashover, event::FlaredUp, event::Destroyed, event::Endangered,
                           event::Injured, event::PersonInjured, event::PersonDied, event::PersonTreated, event::ActionTag,
                           event::ShotFired, event::ThingThrown, event::FistHit, event::PhysicsEvent,
                           event::Contact, event::AirDrop, event::RotorDust, event::VehicleImpact,
                           event::VehicleAtRest, event::VehicleDebris, event::DamageDone>;

// The player a single-player game is: the first one that joins a server.
inline constexpr PlayerId kHostPlayer{1};

// What a person's pose needs beyond its action (render/person_pose.hpp, docs/legacy/animations.md).
enum PoseBit : std::uint16_t {
    kPoseLed = 1u << 0,     // held by an officer (arrested or linked); `other` is the officer
    kPoseLeading = 1u << 1, // holds a person (`other` unless the front action names someone)
    kPoseAimAt = 1u << 2,   // the upper body points the weapon at `other` (shooting, or aiming by itself)
    kPoseKneel = 1u << 3,   // a rifleman that has taken aim (PrepareAim, CombatState::aiming)
    kPoseHostage = 1u << 4, // a civilian with the hostage behaviour
    kPosePanic = 1u << 5,   // a civilian with the panic behaviour, or fleeing in panic
    kPosePolice = 1u << 6,  // a police squad member (its own fist fight clip)
    kPoseGangster = 1u << 7,
    kPoseLightGun = 1u << 8, // its rifle is a light long gun (LongGun::Smg, Carbine): aims standing
    kPoseStretcher = 1u << 9, // carried lying on a paramedic team's stretcher (Simulation::begin_stretcher)
    kPoseActionClip = 1u << 10, // animation belongs to the current action, overriding the idle pose
    kPoseRunning = 1u << 11, // run even during the first steps below walking speed
};
// Counters only grow (they wrap at 256): a view plays one clip per new shot, blow, hit or throw
// even when it skips snapshots, and restarts a script's clip when the same one is set again.
struct PoseState {
    ObjectId other;          // whom the front action is aimed at (Shoot, FistFight, Arrest, Order, Heal…),
                             // else whom it aims at by itself, else whom it leads or who leads it
    std::uint16_t bits = 0;  // PoseBit
    std::uint8_t mode = 0;   // the front action's mode (Order: OrderKind, Throw: ThrowKind)
    std::uint8_t agent = 0;  // the front action's agent (Halt: HaltType)
    std::uint8_t phase = 0;  // the front action's phase (Action::phase)
    std::uint8_t shots = 0;  // shots it fired
    std::uint8_t blows = 0;  // fist hits it dealt
    std::uint8_t hits = 0;   // shots and fist hits it took
    std::uint8_t throws = 0; // things it threw (counted when they land, the end of the wind-up)
    std::uint8_t anim_serial = 0; // a script started a clip (SwitchAnim, SetAnimation, InterruptAnim)
    bool operator==(const PoseState&) const = default;
};

// State of one moving object at the end of a tick.
struct ObjectState {
    ObjectId id;
    std::uint32_t flags = 0; // ObjectFlag
    Vec3 position;
    float heading = 0;
    float speed = 0;
    Mat3 rotation; // rotation_z(heading) if kUpright is set
    // Persons: health / maximum health, or while injured life / maximum life (kInjured,
    // kDead); vehicles: energy / maximum energy; 1 if the object has neither.
    float health = 1;
    // Persons: the casualty it is treating right now (the infobar shows it beside a
    // selected paramedic or doctor), or the person it carries; none otherwise.
    ObjectId patient;
    // For drawing (the clip a person plays, what it holds): the equipment held
    // (model::Equipment), the last SwitchAnim and the model a script put in its right hand
    // (both indices into Snapshot::animation_names; 0 none), and the action being done:
    // Action::Type + 1, 0 for none.
    std::uint32_t equipment = 0;
    std::uint32_t animation = 0;
    std::uint32_t hand_model = 0;
    std::uint8_t action = 0;
    // Persons in an arrest or a fist fight: a Struggle and the other person of it (none with
    // Struggle::None or GaveUp without a winner). Views pick clips from it (docs/sim.md "Arrests
    // and fights").
    std::uint8_t struggle = 0;
    ObjectId partner;
    // An action kept going while the person walks (Mover::sustained): Action::Type + 1, 0 none.
    std::uint8_t sustained = 0;
    std::int32_t vehicle_type = 0; // selectable vehicles, including script changes, for Shift selection
    PoseState pose; // persons: what the pose needs beyond `action`
};

// An event with a number that only grows (Snapshot::recent_fire_events).
struct NumberedEvent {
    std::uint64_t seq = 0;
    Event event;
};

// Lights of an object whose switches differ from all off (lights.hpp).
struct ObjectLights {
    ObjectId id;
    std::uint16_t groups = 0; // lit groups, light_bit of each
    // The sim time each group was switched on (flash patterns start there).
    std::array<double, model::kLightGroupCount> since{};
    std::vector<std::uint32_t> disabled; // light ids switched off, sorted
    std::vector<std::string> on_groups{};  // light sidecar groups on, sorted
    std::vector<model::BeaconControl> beacons{}; // beacon controls, sorted by name ("" all)
    std::uint8_t sync = 0;                     // LightState::sync
    bool operator==(const ObjectLights&) const = default;
};

// A searchlight that is on.
struct SearchlightState {
    ObjectId id;     // of the unit that carries it
    ObjectId target; // what it follows (kNoObject: nothing)
    bool operator==(const SearchlightState&) const = default;
};

// An empty attachment addresses the object's own open/close morph.
struct DoorMotion {
    std::string attachment;
    float start_pose = 0;
    bool open = false;
    double start = 0;
    float duration = 0;
    float hold = -1; // >= 0: stays open this long, then shuts by itself
    bool operator==(const DoorMotion&) const = default;
    // How far open the door is at a simulation time, and whether it is on its opening way.
    float pose(double now) const {
        const auto part = [this](double since) {
            return duration > 0 ? std::clamp(static_cast<float>(since) / duration, 0.0f, 1.0f) : 1.0f;
        };
        if (!opening(now)) {
            return hold >= 0 ? 1.0f - part(now - start - duration - hold) : std::lerp(start_pose, 0.0f, part(now - start));
        }
        return std::lerp(start_pose, 1.0f, part(now - start));
    }
    bool opening(double now) const { return open && (hold < 0 || now <= start + duration + hold); }
};

// The prototype children a script switched on or off (GameObject::SetChildEnabled), by their
// ID in the prototype's Children list: BFERF's signs on an ambulance (Snapshot::child_states).
// Children not listed are as the prototype or the map makes them.
struct ChildStates {
    ObjectId id;
    std::vector<std::int32_t> on;
    std::vector<std::int32_t> off;
    std::vector<DoorMotion> doors;
    float lift = 0;
    std::vector<JointPose> joints{};
    // Scripted mesh animation. A nonnegative start with an empty name restores the rest pose.
    std::string animation{};
    double started = -1;
    float offset = 0;
    bool playing = true;
    bool operator==(const ChildStates&) const = default;
};

// A person who bleeds or lies in a puddle of blood (Snapshot::blood), for drawing.
struct BloodState {
    ObjectId id;
    float bleeding = 0;  // PersonState::bleeding: health per second, 0 none
    bool puddle = false; // PersonState::blood_puddle (scripts and map traits set it)
    bool operator==(const BloodState&) const = default;
};

// These lists hold nested strings and vectors. A client keeps several ticks alive,
// sharing unchanged lists. Writers request mutable storage only when replacing a list
// or applying changes. A passed-out write reference lasts only until publication.
template <class T> class SnapshotList {
  public:
    const std::vector<T>& read() const {
        static const std::vector<T> empty;
        return items_ ? *items_ : empty;
    }
    auto begin() const { return read().begin(); }
    auto end() const { return read().end(); }
    std::size_t size() const { return read().size(); }
    bool empty() const { return read().empty(); }
    const T& operator[](std::size_t i) const { return read()[i]; }
    const T& front() const { return read().front(); }
    bool operator==(const SnapshotList& other) const {
        return items_ == other.items_ || read() == other.read();
    }
    std::vector<T>& write() {
        if (!items_) {
            items_ = std::make_shared<std::vector<T>>();
        } else if (items_.use_count() > 1) {
            items_ = std::make_shared<std::vector<T>>(*items_);
        }
        return *items_;
    }
    // A producer refilling every entry can reuse uniquely owned capacity without copying.
    std::vector<T>& refill() {
        if (items_.use_count() != 1) items_ = std::make_shared<std::vector<T>>();
        return *items_;
    }

  private:
    std::shared_ptr<std::vector<T>> items_;
};

// Fields inherited by the next delta. Movers are merged separately and events
// are replaced wholesale, so neither needs a preliminary copy.
struct SnapshotBase {
    std::uint64_t tick = 0;
    double time = 0; // simulated seconds
    double time_of_day = 0; // seconds after midnight
    bool night = false;
    float game_speed = 1; // cmd::SetGameSpeed; 0 is paused
    std::int32_t money = 0;
    bool traffic_enabled = false;
    std::optional<float> camera_min_z, camera_max_z; // limits a script set
    // The last Camera::Set of a script; a view moves there when `camera_jump` grows.
    std::uint32_t camera_jump = 0;
    Vec3 camera_jump_eye;
    // Total world objects by ObjectKind (Object, House, OpenHouse, Vehicle, Person).
    std::array<std::uint32_t, 5> kind_counts{};
    // Members of the unit groups 1..kGroupCount (index 0 is group 1).
    std::array<std::vector<ObjectId>, kGroupCount> groups;
    std::vector<ObjectId> selected; // by the player the snapshot is for, sorted
    // Route of the watched object (see Simulation::watch), for debug drawing.
    ObjectId watched;
    std::vector<Vec3> watched_route;
    // Vehicles and persons made while the game runs (traffic, units scripts and players
    // create), with their current prototype: views create and drop what they draw from it.
    // Sorted by id.
    struct Spawned {
        ObjectId id;
        std::string prototype;
        std::string name; // "" for traffic
        bool vehicle = false;
        bool operator==(const Spawned&) const = default;
    };
    SnapshotList<Spawned> spawned;
    // Objects with lights switched on (vehicles, traffic lights), sorted by id.
    SnapshotList<ObjectLights> lights;
    // Searchlights that are on, sorted by id.
    std::vector<SearchlightState> searchlights;
    // Names of ObjectState::animation (index 0 is ""); shared, replaced when one is added.
    std::shared_ptr<const std::vector<std::string>> animation_names;
    // Fire (docs/fire.md, "Logic to graphics and sound"): what burns or smokes,
    // sorted by fire id, and how far objects have burnt, sorted by object id.
    // Explosions and collapses are events.
    std::vector<FireEmitter> fire_emitters;
    std::vector<BurnAmount> burn_amounts;
    std::vector<IgnitionProgress> ignition_progress;
    Vec3 wind_direction{1, 0, 0};
    float wind_speed = 0;
    // The last fire events that a view draws once each (explosions, collapses,
    // flashovers, flare-ups, a thrown molotov), oldest first. `events` holds only the last tick's: a
    // view that draws less often than the simulation ticks would miss most of them, so it keeps
    // the `seq` of the last one it drew.
    std::vector<NumberedEvent> recent_fire_events;
    // The last shots, fist hits, injuries and deaths (ShotFired, FistHit, PersonInjured,
    // PersonDied), numbered like recent_fire_events, for blood, hit effects, muzzle flashes and
    // their sounds (docs/presentation.md "Combat"): a view keeps the `seq` of the last one it
    // showed, so it shows every shot once however often it draws.
    std::vector<NumberedEvent> recent_combat_events; // also VehicleDebris (sparks, glass, pieces)
    // Persons with bleeding > 0 or a blood puddle, sorted by id: pools and trails of blood.
    std::vector<BloodState> blood;
    std::vector<VehicleDents> vehicle_dents; // sorted by id: bent bodywork (docs/sim.md "Vehicle damage")
    // Joint scenes (scene.hpp): parts taken off vehicles and people in a running phase, by id.
    std::vector<VehicleParts> vehicle_parts;
    std::vector<SceneActor> scene_actors;
    SnapshotList<ChildStates> child_states; // sorted by id
    // Agent coming out of hoses, extinguishers and cannons in this tick, for drawing and sound.
    std::vector<AgentJet> agent_jets;
    // Connected hoses, from the hydrant or connector to the holder, sorted by id.
    struct HoseLine {
        std::uint32_t id = 0;
        ObjectId holder, source;
        std::int32_t connector = -1; // Hose::connector: -1 from a hydrant
        Vec3 from, to;
        std::vector<Vec3> path; // Hose::path
        // False while the holder is hidden (a script's stand-in at a splitter) or inside:
        // the end lies at `to` instead of reaching a hand.
        bool in_hand = true;
        HoseSize size{};
        std::uint32_t color = 0;
        HoseLook look{};
        std::vector<HoseSegmentLook> segments{}; // path.size() + 1; empty: all as the hose
        std::uint32_t version = 0; // another one: path, look or segments changed
        // Two states of one hose, without walking through its points.
        bool same(const HoseLine& o) const {
            return id == o.id && version == o.version && holder == o.holder && source == o.source &&
                   connector == o.connector && from == o.from && to == o.to && in_hand == o.in_hand &&
                   size == o.size && color == o.color;
        }
        bool operator==(const HoseLine&) const = default;
    };
    SnapshotList<HoseLine> hoses;
    std::vector<WaterTank> water_tanks;
    FireStats fire_stats;
    // What scripts keep on objects (data.hpp), without server-only keys. The same pointer
    // while nothing changes; null before the first snapshot.
    std::shared_ptr<const DataView> data;
    // Tags of objects (tags.hpp), without server-only ones; their names are data->keys. The
    // same pointer while nothing changes.
    std::shared_ptr<const TagView> tags;
    // The first script timers (timers.hpp), for the debug HUD; clients run none.
    std::shared_ptr<const TimerView> timers;
    // Script event subscriptions and recent events (events.hpp), for the debug HUD; clients run none.
    std::shared_ptr<const EventView> script_events;
    // The interface elements scripts made that the player of this snapshot sees
    // (script_ui.hpp). The same pointer while nothing changes; null before the first snapshot.
    std::shared_ptr<const model::ScriptUiView> script_ui;
    // Mod settings and their values, the same for every player.
    std::shared_ptr<const model::ConfigList> config;
    // The list of freeplay calls (OECallout), the same for every player.
    std::shared_ptr<const CalloutList> callouts;
    // Free play's fleet (fleet.hpp, docs/sim.md "Purchase"), with FleetUnit::deployed filled; the
    // same for every player and the same pointer while nothing changes. Null before the first
    // snapshot.
    std::shared_ptr<const Fleet> fleet;
    // What scripts play (sorted by handle) and the last messages they wrote, oldest first.
    // A view shows the messages whose `seq` it has not seen yet.
    std::vector<ScriptSound> sounds;
    std::vector<TextMessage> messages;
    std::vector<FireSystem::FireInfo> watched_fires;
    float watched_heat_dose = 0;
    float watched_smoke_fed = 0;
    std::optional<FireParams> fire_params;
    float event_frequency_factor = 1.0f;
    bool freeplay = false; // SimSetup::freeplay: the HUD shows the score
    std::int32_t freeplay_score = 0;
    std::vector<ActiveFreeplayEvent> freeplay_events;
    // The free play's tasks for the messages panel, oldest first; the same pointer while nothing
    // changes; null before the first snapshot.
    std::shared_ptr<const FreeplayTaskList> freeplay_tasks;
    bool freeplay_over = false;
    WeatherState weather;
    // The weather that rains and blows (weather.hpp): the values now and what they are changing
    // to, and the wetness and snow of the ground (the same pointer while nothing changed).
    WeatherValues weather_now, weather_target;
    std::shared_ptr<const WeatherGrids> weather_grids;
    // Snow on the roofs of vehicles that stood still while it snowed (weather.hpp), sorted by id;
    // only vehicles with some. The view whitens their up-facing surfaces.
    std::vector<VehicleSnow> vehicle_snow;
    // Light and colour settings scripts hold (cmd::SetLook), by parameter.
    std::vector<model::LookOverride> look_overrides;
    // Effects scripts placed (effects.hpp), those to draw, sorted by id.
    std::vector<ScriptEffect> effects;
    model::ScriptCamera script_camera;
    model::ScriptAudio script_audio;
    std::vector<MissionObjective> mission_objectives;
    MissionCountdown mission_countdown;
    MissionStatus mission;

};

struct Snapshot : SnapshotBase {
    std::vector<ObjectState> objects; // sorted by id
    std::vector<Event> events; // only the last tick
    const ObjectState* find(ObjectId id) const; // binary search
};

// Position and rotation between two states of an object, t from 0 (a) to 1 (b).
void interpolate(const ObjectState& a, const ObjectState& b, float t, Vec3& position, Mat3& rotation);

// The fixed ground a map gives: the terrain, the walk grid with its street decks and the
// road network. The simulation builds it; a view builds its own from its copy of the map,
// for picking and overlays.
struct MapGeometry {
    model::Heightfield terrain;
    NavGrid grid;
    RoadGraph roads;

    static MapGeometry build(const model::Map& map, const model::TerrainTypes* terrain_types, float cell = 64);
    // Ground height at x, y: a bridge's deck (a street well above the terrain) if there is
    // one, else the terrain.
    float ground_height(float x, float y) const;
};

// Cost of the last tick.
// Counted since the simulation started, for checking how well vehicles drive (docs/sim.md
// "Vehicles: local driving").
struct DrivingStats {
    std::uint64_t static_blocks = 0;  // steps refused because a building, prop or kerb was in the way
    std::uint64_t vehicle_blocks = 0; // steps refused because a vehicle was in the way
    std::uint64_t slides = 0;         // steps saved by turning or sliding a little past a corner
    std::uint64_t lane_shifts = 0;    // times the local planner moved the lane sideways
    std::uint64_t yields = 0;         // times a vehicle gave way in a deadlock
    std::uint64_t ghosts = 0;         // times a vehicle passed through another (last resort)
    std::uint64_t phasings = 0;       // times a player vehicle drove through everything (last resort)
};

struct TickStats {
    double total_ms = 0;
    double commands_ms = 0;
    double movement_ms = 0;
    double planning_ms = 0; // part of movement: route searches
    double fire_ms = 0;
    double physics_ms = 0;
    // Quick profile of the running tick (laps; fire_ms_unused is time between phases, ignore it).
    double timers_ms = 0, mission_ms = 0, lod_ms = 0, combat_ms = 0, step_ms = 0, carry_ms = 0,
           equipment_ms = 0, traffic_ms = 0, persons_ms = 0, behaviour_ms = 0, sound_ms = 0,
           events_ms = 0, fire_ms_unused = 0;
    std::uint32_t bodies = 0; // bodies Jolt holds after the tick
    std::uint32_t commands = 0;
    std::uint32_t moving = 0; // movers with an action or speed
    std::uint32_t routes_planned = 0;
    std::uint32_t traffic_spawned = 0, traffic_arrived = 0, traffic_stuck = 0; // this tick
    LodStats lod;
};

// Who a road closure applies to (cmd::CloseRoad, a bit mask).
inline constexpr std::uint8_t kRoadTraffic = 1; // vehicles no player commands
inline constexpr std::uint8_t kRoadUnits = 2;   // the players' units
inline constexpr std::size_t kMaxRoadClosures = 64;
inline constexpr float kMaxClosureRadius = 20000;
// Junction lights (cmd::SetSignalMode), and the longest a phase may be held.
inline constexpr std::uint8_t kSignalModeNormal = 0, kSignalModeAllRed = 1, kSignalModeOff = 2;
inline constexpr float kMaxSignalHold = 3600;

class Simulation {
  public:
    // Builds the world and the navigation data from a map.
    Simulation(const model::Map& map, const SimSetup& setup);
    // An empty world on flat ground without streets (tests).
    explicit Simulation(const SimSetup& setup);

    void submit(CommandMessage message) { pending_.push_back(std::move(message)); }
    void submit(Command command) { pending_.push_back({kSystemPlayer, std::move(command)}); }
    // Applies a command now, between ticks, instead of at the next tick: for scripts,
    // which run on the simulation's thread and read back what they changed
    // (docs/sim.md, "Scripts"). Its events come with the next tick's.
    void execute(const CommandMessage& message);
    void execute(Command command) { execute({kSystemPlayer, std::move(command)}); }
    void tick();
    // Script effects (effects.hpp): the one with this id while it lasts, else null; where it is now
    // (an attached one: on its object); and the id the last accepted cmd::PlaceEffect got.
    const ScriptEffect* effect(std::uint32_t id) const;
    Vec3 effect_position(const ScriptEffect& effect) const;
    std::uint32_t last_effect() const { return last_effect_; }

    // Invoked at the end of a tick's movement phase when an ExecuteCommand action is reached.
    struct ScriptCommandCall {
        ObjectId caller;
        std::string command;
        ObjectId target;
        FireId fire;
        Vec3 target_pos;
        bool has_pos = false;
        std::int32_t child_id = 0;
        bool check_target = true;
        cmd::MapTarget map_target{};
    };
    using CommandHandler = std::function<void(const ScriptCommandCall&)>;
    void set_command_handler(CommandHandler handler) { command_handler_ = std::move(handler); }

    // A timer that is due (timers.hpp), handed out at the start of a tick's simulation.
    struct TimerCall {
        std::uint32_t timer = 0;
        std::uint32_t script = 0;
        std::string callback;
        ObjectId object; // none, or the object the timer belongs to
        std::int32_t user = 0;
        // On the tick's first call: how many more are due and wait for the next tick.
        std::size_t deferred = 0;
    };
    using TimerHandler = std::function<void(const TimerCall&)>;
    void set_timer_handler(TimerHandler handler) { timer_handler_ = std::move(handler); }

    // A mod's own action (custom_action.hpp) started, finished or was cancelled; handed out at
    // the end of a tick, after the events.
    struct CustomActionCall {
        std::shared_ptr<CustomAction> action;
        ObjectId unit; // may be gone
        CustomActionEvent event = CustomActionEvent::Started;
    };
    using CustomActionHandler = std::function<void(const CustomActionCall&)>;
    void set_custom_action_handler(CustomActionHandler handler) { custom_action_handler_ = std::move(handler); }
    // Why the unit cannot be given an action of its own (nullptr: it can). `target` may be none.
    const char* custom_action_refusal(ObjectId unit, const CustomAction& action) const;
    // The action of the unit's own at the front of its queue, or null.
    const Action* current_custom_action(ObjectId unit) const;
    // --- Hooks (hooks.hpp, docs/sim.md "Hooks", D-184) ---
    // Makes one hook's call; set by the script host. It runs on the simulation thread in the
    // middle of the tick and must change nothing the engine is working on.
    using HookHandler = std::function<HookAnswer(const HookCall&)>;
    void set_hook_handler(HookHandler handler) { hook_handler_ = std::move(handler); }
    const HookTable& hooks() const { return hooks_; }
    // A hook's script is running; hook_serial() counts the decisions that asked.
    bool in_hook() const { return in_hook_; }
    std::uint64_t hook_serial() const { return hook_serial_; }
    // A player's order is about to be given; false: a hook drops it.
    bool allow_order(std::string_view command, ObjectId unit, ObjectId target, Vec3 point, PlayerId player);

    // An event matched a subscription (events.hpp), handed out at the end of a tick.
    struct EventCall {
        std::uint32_t subscription = 0;
        std::uint32_t script = 0;
        std::string callback;
        ScriptEvent event;
        // On the tick's first call: how many events overflowed kMaxEventsPerTick and wait.
        std::size_t deferred = 0;
        bool depth_limit_hit = false;
    };
    using EventHandler = std::function<void(const EventCall&)>;
    void set_event_handler(EventHandler handler) { event_handler_ = std::move(handler); }

    // A player's click on an element a script made (script_ui.hpp), handed out after the
    // tick's commands, also while paused, when the element has a callback.
    // A method of a callout type a script registered (callouts.hpp), run inside the tick. The
    // handler returns false only when OnSetup refused the call.
    struct CalloutCall {
        std::uint32_t script = 0;
        std::string type;
        CalloutMethod method = CalloutMethod::OnSetup;
        std::uint32_t call = 0;
        ObjectId unit;        // OnArrived
        bool success = false; // OnEnd
    };
    using CalloutHandler = std::function<bool(const CalloutCall&)>;
    void set_callout_handler(CalloutHandler handler) { callout_handler_ = std::move(handler); }
    const CalloutTable& callouts() const { return callouts_; }
    bool menu_paused() const { return menu_pause_; }

    using UiHandler = std::function<void(const WidgetInput&)>;
    void set_ui_handler(UiHandler handler) { ui_handler_ = std::move(handler); }

    // The settings the mounted mods declare, with the host's saved values: loaded content, set
    // once before any script runs. They do not change while the game runs.
    void declare_config(std::vector<model::ConfigSetting> settings) {
        world_.config().declare(std::move(settings));
    }

    std::uint64_t tick_count() const { return tick_; }

    // Road junctions (three streets or more meet): one vehicle at a time drives
    // through each, so crossing traffic does not lock up.
    // A vehicle in, or coming to, a junction of a road network.
    struct JunctionEntry {
        ObjectId id;
        std::uint64_t seen = 0, arrived = 0;
        std::uint32_t stride = 1;
        std::int32_t arm = -1;
        std::array<Vec3, 28> way{}; // through the junction
        std::size_t points = 0, driven = 0; // and the first one that still counts
        float gone = 0; // of the way, to the vehicle's middle
        float turn = 0; // radians, left positive
        float length = 0, width = 0, eta = 0, wait = 0, speed = 0;
        bool granted = false, stopped = false, siren = false, stuck = false;
        bool resuming = false; // stuck, but it could go on: nobody else enters its way
    };
    struct Junction {
        Vec3 centre;
        float radius = 0;
        ObjectId holder;        // the vehicle allowed in
        std::uint64_t seen = 0; // tick the holder last confirmed its claim
        std::uint32_t stride = 1; // ticks between its confirmations (a vehicle of a lower LOD tier)
        // Of a road network (road_rules.cpp): several at a time, by the right of way.
        bool ruled = false, left_hand = false;
        model::JunctionControl control = model::JunctionControl::None;
        std::vector<model::MapRoadArm> arms;
        std::vector<JunctionEntry> entries;
    };
    // A zebra or signalled crossing.
    struct RoadCrossing {
        struct Person {
            float at, way; // from a, and 1 towards b or -1
        };
        Vec3 a, b, middle;
        float half_length = 0, half_width = 0;
        std::uint32_t node = 0; // the signals' junction
        std::int32_t group = -1;
        bool signals = false;
        std::vector<Person> people; // on it, this tick
    };
    const std::vector<RoadCrossing>& road_crossings() const { return crossings_; }
    const std::vector<Junction>& junctions() const { return junctions_; }
    std::size_t spawners() const {
        return static_cast<std::size_t>(
            std::count_if(spawners_.begin(), spawners_.end(), [](const Spawner& s) { return s.enabled; }));
    }
    std::size_t traffic_alive() const { return traffic_.size(); }
    const std::string& map_asset() const { return setup_.map_asset; }
    double time() const { return static_cast<double>(tick_) * base_dt_; }
    // Time of day in seconds since midnight, in [0, 86400).
    double time_of_day() const { return time_of_day_; }
    float day_speed() const { return day_speed_; }
    // False until a map loader has sent its day cycle (cmd::SetDayCycle).
    bool night() const { return day_cycle_ && day_cycle_->is_night(time_of_day_); }
    bool is_multiplayer() const { return setup_.multiplayer; }
    bool is_freeplay() const { return setup_.freeplay; }
    float event_frequency_factor() const { return freeplay_.event_frequency_factor; }
    std::int32_t freeplay_score() const { return freeplay_.score; }
    const std::vector<ActiveFreeplayEvent>& freeplay_events() const { return freeplay_.active_events; }
    const FreeplayTaskList& freeplay_tasks() const { return freeplay_.tasks; }
    bool freeplay_over() const { return freeplay_.over; }
    // Free play's fleet (fleet.cpp, docs/sim.md "Purchase"); FleetUnit::deployed is not kept here:
    // ask fleet_deployed.
    const Fleet& fleet() const { return fleet_; }
    // How many vehicles of a fleet unit are on the map now.
    std::int32_t fleet_deployed(std::string_view unit) const;
    // The ids of the catalogue's units, which cmd::SetUnitAvailable accepts; none: any name.
    void set_unit_ids(std::vector<std::string> ids) { unit_ids_ = std::move(ids); }
    // Whether the name is a unit's id (ASCII case ignored); true for any name without ids.
    bool is_unit_id(std::string_view name) const;
    // Values kept between games (economy.cpp): the mods that have some, in the order they came,
    // and how often each one's values changed (the server saves when it did).
    std::size_t profile_mod_count() const { return profile_mods_.size(); }
    const std::string& profile_mod_name(std::size_t index) const { return profile_mods_[index].id; }
    std::uint64_t profile_changes(std::size_t index) const { return profile_mods_[index].changes; }
    std::vector<std::pair<std::string, DataValue>> profile_values(std::size_t index) const;
    // Whose values a mod's are in world().data(); id 0 (holds nothing) if it has none.
    DataOwner profile_owner(std::string_view mod) const;
    // The camera state of the player a script answers (the host without one); each player has
    // their own (docs/sim.md "Script camera and sound").
    const model::ScriptCamera& script_camera() const { return view_of(camera_player()).camera; }
    const model::ScriptCamera& script_camera_of(PlayerId player) const { return view_of(player).camera; }
    // Who the camera calls of a script act on, if it named one (OECamera::SetTargetPlayer); else none.
    void set_camera_target(PlayerId player) { camera_target_ = player; }
    PlayerId camera_target() const { return camera_target_; }
    // The player the camera calls of a script act on: the one it named, else the one it answers.
    PlayerId camera_player() const { return camera_target_ != kNoPlayer ? camera_target_ : context_player(); }
    const model::ScriptAudio& script_audio() const { return script_audio_; }
    // The map's named camera (case ignored), else null.
    const model::MapCameraView* map_camera(std::string_view name) const;
    // A CameraMove of a script is still under way.
    bool camera_moving() const {
        const PlayerView& v = view_of(camera_player());
        return v.move_done != v.camera.move;
    }
    const WeatherState& weather() const { return freeplay_.weather; }
    const std::vector<model::LookOverride>& look_overrides() const { return look_overrides_; }
    // The weather of rain, snow, storm and wind and the ground it wets (not the free play climate above).
    const Weather& current_weather() const { return weather_; }
    std::int32_t next_freeplay_event_id() const { return freeplay_.next_event_id; }

    // --- Missions & triggers (mission.hpp, docs/sim.md "Missions") ---
    // The mission script's calls; set by the script host.
    void set_mission_handler(MissionHandler handler) {
        mission_handler_ = std::move(handler);
        fire_.defer_explosions(mission_handler_ && (is_freeplay() || mission_running()));
    }
    const std::string& default_message_group() const { return default_message_group_; }
    // During server setup only. Carry the running campaign into a fresh map.
    void continue_mission_from(Simulation& previous);
    const MissionStatus& mission_status() const { return mission_.status; }
    const std::vector<MissionObjective>& mission_objectives() const { return mission_.objectives; }
    const MissionCountdown& mission_countdown() const { return mission_.countdown; }
    bool has_mission_objective(std::string_view key) const;
    bool is_mission_objective_accomplished(std::string_view key) const;
    bool all_mission_objectives_accomplished() const;
    bool mission_default_logic(bool positive) const;
    bool mission_had_objective() const { return mission_.had_objective; }
    // How often the mission handler was called for this, since the simulation was made.
    std::uint32_t mission_calls_made(MissionCall::Kind kind) const {
        return mission_calls_made_[static_cast<std::size_t>(kind)];
    }
    bool is_mission_timer_started(std::string_view name) const;
    float mission_timer_duration(std::string_view name) const; // -1 when missing
    float mission_timer_left(std::string_view name) const; // seconds; 0: no such timer
    double mission_time() const;                           // seconds since the mission started
    std::int32_t mission_counter(std::string_view name) const;
    bool mission_counter_positive(std::string_view name) const;
    MissionScoring compute_mission_scoring(float rating_multiplier = 1.0f) const;
    bool is_comment_playing() const { return mission_.comment_ticks > 0; }
    bool mission_update_on_pause() const { return mission_.update_on_pause; }
    std::size_t num_triggers() const { return triggers_.size(); }
    std::string_view trigger_name(std::size_t index) const;
    Vec3 trigger_position(std::size_t index) const;
    std::span<const Vec3> trigger_polygon(std::string_view name) const;
    bool is_in_trigger(std::string_view name, Vec3 pos) const;
    bool is_triggering(ObjectId object, std::string_view name) const;
    bool is_trigger_active(std::string_view name) const;
    bool has_trigger(std::string_view name) const;
    // Occupants even when trigger callbacks are disabled. Mask bit i selects ObjectKind i.
    std::vector<ObjectId> trigger_objects(std::string_view name, std::uint32_t kind_mask) const;
    float game_speed() const { return game_speed_; }
    std::int32_t money() const { return money_; }
    // Camera height limits a script set, if any.
    std::optional<float> camera_min_z() const { return camera_min_z_; }
    std::optional<float> camera_max_z() const { return camera_max_z_; }
    // Where the player looks from, as a view reported it or a script set it: the player
    // the running script answers (script_player), else the host.
    // A script that named a camera player (OECamera::SetTargetPlayer) reads that player's.
    bool reported_camera(PlayerId player, Vec3& eye, Vec3& forward, Vec3& up) const {
        const auto& view = view_of(player);
        eye = view.eye;
        forward = view.forward;
        up = view.up;
        return view.reported;
    }
    Vec3 camera_eye() const { return view_of(camera_player()).eye; }
    Vec3 camera_forward() const { return view_of(camera_player()).forward; }
    // Members of the unit group `group` (1..kGroupCount) of that player, else empty.
    std::vector<ObjectId> group(std::int32_t group) const;

    // --- Players (docs/multiplayer.md "Players") ---
    // Who is in the game, as the server told it (cmd::JoinPlayer, cmd::LeavePlayer). One who
    // left keeps its name and is not connected.
    struct PlayerEntry {
        std::string name;
        bool connected = false;
    };
    const std::map<std::uint32_t, PlayerEntry>& players() const { return players_; }
    // The player whose order or question scripts are answering now (none: the game's own
    // scripts, such as timers and the mission). The server sets it around those calls.
    ScriptPresentation& script_presentation() { return script_presentation_; }
    void set_script_player(PlayerId player) { script_player_ = player; }
    PlayerId script_player() const { return script_player_; }
    // Selected by `player`; by anybody with kNoPlayer. kSelected means the latter.
    bool is_selected(ObjectId object, PlayerId player) const;
    // Closed lobbies keep groups for a returning player, including the
    // script-created dispatch panels that cannot be picked on the map.
    void remove_player(PlayerId player, bool keep_groups = false);
    // Drops a player's script data: its number is given to somebody else.
    void clear_player_data(PlayerId player) {
        world_.data().erase(DataOwner::player(player));
        world_.script_ui().destroy_player(player);
    }
    // Whether the control policy lets `player` command the object; why not in `reason`.
    // Orders through command scripts are checked with this alone (the scripts decide what a
    // unit can do); a raw command of a player also needs the object to be commandable.
    bool may_command(PlayerId player, ObjectId object, std::string* reason = nullptr) const;
    // By role alone, independent of ownership and explicit command permissions.
    bool is_squad_unit(ObjectId object) const;
    // One of the players' units: commandable, owned by a player, a squad person or a squad
    // vehicle (VehicleType 1-24, 100-102, 200, 300, 400, 500). Parked cars, traffic,
    // civilians, gangsters, animals and placed objects (a standpipe) are not.
    bool is_player_unit(ObjectId object) const;
    // A player can select a unit it controls, a visible unit with kPublicSelection,
    // or a downed person (to see its health, docs/legacy/behaviour.md).
    // The game itself (kSystemPlayer) may select anything selectable.
    bool selectable_by(PlayerId player, ObjectId object) const;
    // Fills the parts of a snapshot that differ from player to player: groups, selection,
    // the camera a script set, the watched object's route and fires, and the messages
    // for this player.
    void write_player(PlayerId player, ObjectId watched, Snapshot& out) const;
    bool objects_selectable() const { return objects_selectable_; }
    float dt() const { return base_dt_; }
    struct MapPath {
        std::string name;
        std::vector<Vec3> points;
        std::uint8_t mode = 0; // 0 forward, 1 backward, 2 loop, 3 ping-pong (likely, docs/formats/e4m.md)
        bool on_finish_delete_object = false;
        // Right-hand lane displacement at each point. Reversed travel subtracts it.
        std::vector<Vec3> lane;
        float speed = 5.f;
        std::vector<float> limits, passes; // of a road network's routes (model::MapRoadRules)
        bool made = false;    // by OEMap; the others are the map's
        bool removed = false; // stays in the list: indices are ids
        Vec3 vehicle_point(std::size_t i, bool forward) const;
    };
    const std::vector<MapPath>& paths() const { return paths_; }
    // The first path of this name that is there, or null.
    const MapPath* find_map_path(std::string_view name) const;
    const World& world() const { return world_; }
    // For tests and tuning: the spatial index cell size (queries give the same answers at any size).
    void set_spatial_cell_size(float cell) { world_.set_spatial_cell_size(cell); }
    const RoadGraph& roads() const { return roads_; }
    const NavGrid& grid() const { return grid_; }
    const ObstacleSet& static_obstacles() const { return static_obstacles_; } // for tools
    const TickStats& stats() const { return stats_; }
    // How vehicles fared since the start: blocked steps, slides, yields, passing through (`oe-sim drive-check`).
    const DrivingStats& driving_stats() const { return driving_stats_; }
    const FireSystem& fire() const { return fire_; }
    // Health, injuries and carrying of persons (docs/sim.md, "Casualties").
    const PersonSystem& persons() const { return persons_; }
    const BehaviourRules& behaviour_rules() const { return setup_.behaviour; }
    // True while someone treats the person.
    bool being_treated(ObjectId person) const;
    const std::vector<Event>& events() const { return events_; } // of the last tick
    // Why the last refused command was refused, and forgets it ("" if none was).
    std::string take_rejection() { return std::exchange(rejection_, {}); }

    // Records the route searches of this unit for the debug view (none: stop). Another unit
    // drops what was recorded.
    void trace_path(ObjectId unit);
    ObjectId traced_path() const { return traced_; }
    const std::vector<PathPlan>& traced_plans() const { return traced_plans_; }
    // The traced unit now. Not const: it rebuilds the vehicle index.
    PathLive path_live(bool polygons = false);
    // Includes the route of `id` in snapshots.
    void watch(ObjectId id) { watched_ = id; }
    // Includes a copy of FireParams in the next snapshot (cleared after writing).
    void request_fire_params() { fire_params_requested_ = true; }
    // Rules by name (rules.hpp; changed with cmd::SetRule). Empty for an unknown name.
    std::optional<float> rule(std::string_view name) const;
    // What the rule was before the first change: the engine's default plus the mods' files.
    std::optional<float> rule_default(std::string_view name) const;
    // Names of the rules that differ from that.
    std::vector<std::string> changed_rules() const;
    // Writes the movers' states and the last tick's events; reuses the vectors' storage.
    void write_snapshot(Snapshot& out) const;

    // Ground height at x, y: a bridge's deck (a street well above the terrain) if there is
    // one, else the terrain.
    float ground_height(float x, float y) const;
    // The terrain alone, without bridges.
    float terrain_height(float x, float y) const;

    // Default movement parameters of a kind.
    static MoverParams default_params(ObjectKind kind);

    // Unit data of an object's prototype, or nullptr.
    const model::UnitPrototype* unit(ObjectId id) const;
    bool recovery_crane(ObjectId id) const;
    bool crane_can_take(ObjectId crane, ObjectId load) const;
    bool crane_can_drop(ObjectId crane, Vec3 point) const;
    bool is_roadblock(ObjectId id) const noexcept;
    bool has_roadblock() const noexcept;
    std::optional<Vec3> jumppad_target(ObjectId house) const;
    const JumpPad* house_jumppad(ObjectId house) const;
    const JumpPad* jumppad(ObjectId object) const;
    std::optional<Vec3> house_door_point(ObjectId house, int child, float offset) const;
    // Where a person standing at `from` stands to use a door of `object`: `gap` units
    // in front of its nearest door of that use (any use if `use` is None; entrance doors
    // for `entrance`, use the first marked door at its own elevation instead).
    // A negative gap is behind the door, inside.
    // nullopt if the object has no such door.
    std::optional<Vec3> door_point(ObjectId object, model::DoorUse use, Vec3 from, bool entrance = false,
                                   float gap = 60) const;
    // The point `gap` units outside the object's footprint on the side facing `from`,
    // on the ground (vehicles: their length and width; other objects: a small circle).
    Vec3 approach_point(ObjectId object, Vec3 from, float gap) const;
    // Can a ground vehicle enter without overlapping another vehicle? Map entries
    // may lie outside navigation. Loads the prototype dimensions on first use.
    bool entry_clear(const std::string& prototype, Vec3 position, float heading);
    // Parking (parking.cpp; docs/sim.md "Gliding and parking"). Whether `who` may stand at
    // `pos` facing `heading`: its footprint (a vehicle's length and width, else a square
    // around its radius) is on ground of the walk grid it may drive or walk on, and overlaps
    // no building of the map and no other vehicle that collides (UnitPrototype::collision;
    // hidden ones, those inside or on another vehicle and the unit's own waggons do not count).
    // People standing about do not count: they step aside.
    bool place_free(ObjectId who, Vec3 pos, float heading) const;
    // The nearest such place within `max_radius` of `pos` (on the ground), facing `heading`;
    // `pos` itself if it is free; nullopt if there is none or no such unit.
    std::optional<Vec3> nearest_free_place(ObjectId who, Vec3 pos, float heading, float max_radius) const;
    // Gather obstacles once. With rings, stop on the first preferred hit or
    // finish the first usable ring. Unvisited slots stay empty.
    std::vector<std::optional<Vec3>> free_places(ObjectId who, std::span<const Vec3> points, Vec3 centre,
                                                 float heading, float max_radius,
                                                 std::size_t preferred = 0, std::size_t ring_size = 0) const;
    // Name of an animation index (Mover::animation); "" for 0 and unknown indices.
    const std::string& animation_name(std::uint32_t index) const;
    // Whether the shared person animation set (adult_anim.vmo) has a clip of this name.
    bool has_person_clip(std::string_view name) const;
    // A temporary clip supplied by the running action, or zero when it has none.
    static std::uint32_t action_clip(const Mover& m);
    // Flying height above the ground.
    static constexpr float kFlyHeight = 1000;

    // --- Physics (physics.hpp, simulation_physics.cpp; docs/sim.md, "Physics") ---
    const PhysicsSystem& physics() const { return physics_; }
    // --- Vehicle bodies (vehicle_body.hpp, vehicle_body.cpp; docs/sim.md "Vehicle bodies") ---
    bool has_vehicle_body(ObjectId vehicle) const;
    bool vehicle_body_moving(ObjectId vehicle) const; // launched or a rigid body
    // Length, width and height as its body has them or would get them; zero if it is not a vehicle.
    Vec3 vehicle_size(ObjectId vehicle) const;
    // The tyres' grip along and across (units/s2); zeros without a body.
    std::pair<float, float> vehicle_grip(ObjectId vehicle) const;
    // --- Vehicle handling (vehicle_handling.cpp; docs/sim.md "Vehicle handling") ---
    // The value in effect (set or default; ResponseYield: 0 or 1); 0 if it is not a vehicle.
    float handling_value(ObjectId vehicle, HandlingValue what) const;
    // Stopped or nearly so with something in the way, while it has something to do.
    bool vehicle_blocked(ObjectId vehicle) const;
    // The vehicle in the way while it is blocked; none for a wall or when not blocked.
    ObjectId vehicle_blocker(ObjectId vehicle) const;
    // Where the vehicle is driving to; zero when it has nothing to do.
    Vec3 vehicle_destination(ObjectId vehicle) const;
    // --- Vehicle damage (vehicle_damage.cpp; docs/sim.md "Vehicle damage") ---
    const std::vector<VehicleDents>& vehicle_dents() const { return dents_; }
    const std::vector<Dent>* dents(ObjectId vehicle) const; // nullptr: none
    // What the vehicle's dents did to the opening of its first person door; without such a door,
    // push is the deepest dent.
    DoorCrush door_crush(ObjectId vehicle) const;
    // --- Clear runs (clear_run.cpp; docs/sim.md "Clear runs") ---
    // Whether a strip `width` wide from `from` to `to` is free: land without walls, large objects,
    // standing vehicles (but `ignore`), steep slopes or bridge decks.
    bool clear_run(Vec3 from, Vec3 to, float width, ObjectId ignore = {}) const;
    // Road nodes with three or more arms within `radius`, nearest first, at most 64.
    std::vector<Vec3> road_junctions(Vec3 centre, float radius) const;
    // Headings (radians) of the streets leaving the road node nearest to `at`, at most 8.
    std::vector<float> road_arms(Vec3 at) const;
    // --- Joint scenes (scene.hpp, scene.cpp; docs/sim.md "Joint scenes") ---
    void set_scenes(std::vector<model::SceneDef> scenes); // the mods', before the first tick
    const std::vector<model::SceneDef>& scenes() const { return scenes_; }
    const model::SceneDef* find_scene(std::string_view name) const;
    // Why the person cannot join the scene on the vehicle; nullptr: it can.
    const char* scene_refusal(std::string_view scene, ObjectId vehicle, ObjectId person) const;
    const SceneRun* scene_run(ObjectId vehicle) const; // joined or running
    bool scene_done(ObjectId vehicle, std::string_view scene) const;
    const VehicleParts* removed_parts(ObjectId vehicle) const; // nullptr: none came off

    // --- Violence (violence.cpp; docs/sim.md, "Violence") ---
    const CombatRules& combat_rules() const { return setup_.combat; }
    const model::CompatRules& compat_rules() const { return setup_.compat; }
    // What a unit shoots with: its own values (scripts), else its prototype's, else the rules'
    // (the weapon's profile scales the rules' defaults). `range` is the farthest it engages: the
    // legacy rules' range, or in the ballistic rules what it can see within sight_range.
    struct ShotStats {
        float range = 0, power = 0, interval = 0, accuracy = 0;
        WeaponKind weapon = WeaponKind::Pistol;
        float effective_range = 0, falloff = 0, vest_piercing = 0; // the weapon's profile
    };
    ShotStats shot_stats(ObjectId shooter) const;
    // The aim spread (radians) of a shot at `distance`: the accuracy's, growing beyond the
    // weapon's effective range.
    float aim_spread(const ShotStats& stats, float distance) const;
    // Whether `from` can see `to`: no house, big object or hill between their eyes (the coarse
    // line_of_sight plus the terrain). Kept for the scan interval: one sight line per pair.
    bool can_see(ObjectId from, ObjectId to) const;
    // Whom the unit aims at now (shooting, or a target it found by itself); none otherwise.
    ObjectId aim_target(ObjectId shooter) const;
    // A rifleman holds its aim (Person::IsAiming).
    bool is_aiming(ObjectId person) const;
    // Where the person stands to throw at `target`: nullopt if it can throw from where it is.
    std::optional<Vec3> throw_position(ObjectId person, Vec3 target) const;
    // Whether the person holds a pistol or a rifle (or is a gangster, who is always armed).
    bool is_armed(ObjectId person) const;

    // --- Arrests and fights (struggle.cpp; docs/sim.md, "Arrests and fights") ---
    const ArrestRules& arrest_rules() const { return setup_.arrest; }
    // The officer taking hold of `person` right now, or the one walking up to arrest it; none
    // otherwise (OEPolice::GetArrestingOfficer). Leading it does not count (PersonState::led_by).
    ObjectId arresting_officer(ObjectId person) const;
    // What the person does in a struggle now (ObjectState::struggle) and with whom.
    Struggle struggle_of(ObjectId person, ObjectId* partner = nullptr) const;
    // --- Gangsters, crowds, the active shooter (gangsters.cpp, crowds.cpp; docs/sim.md
    // "Gangsters and crowds") ---
    const GangsterRules& gangster_rules() const { return setup_.gangsters; }
    const NpcState& npc() const { return npc_; }
    // The number the next CrowdOp::Create gives.
    std::int32_t next_crowd_id() const { return npc_.next_crowd; }
    // Where a crowd is: its leader, else the middle of its members (none: nullopt).
    std::optional<Vec3> crowd_centre(std::int32_t crowd) const;
    // The person is an active shooter (any state, surrendered too).
    bool is_active_shooter(ObjectId person) const { return npc_.shooter(person) != nullptr; }
    // The person's role is Gangster and its behaviour makes it look for a target by itself.
    bool is_hostile_gangster(const PersonState& p) const;

    // --- Water and air (water_air.cpp; docs/sim.md, "Water and air") ---
    const std::vector<LandingStage>& landing_stages() const { return landing_stages_; }
    const std::vector<BridgePoint>& bridge_points() const { return bridge_points_; }
    // No vehicle stands on the stage / near the bridge point (and no laid bridge on the point).
    bool landing_stage_free(const LandingStage& stage) const;
    // Negative offsets point inland. Positive offsets need navigable water.
    std::optional<Vec3> landing_point(const LandingStage& stage, float factor) const;
    bool bridge_point_free(const BridgePoint& point) const;
    // The nearest stage of the kind to `p` (within its radius plus `reach`), or nullptr.
    const LandingStage* nearest_landing_stage(bool trailer, Vec3 p, float reach, bool free_only) const;
    // A diver may go under at `p` (terrain type "Diver" and the like); whether the map has such a place.
    bool is_submergible(Vec3 p) const;
    bool water_at(Vec3 point) const;
    bool exists_dive_area() const { return dive_area_; }
    // Script sounds (sounds.hpp): what Audio::PlaySample/PlaySample3D started and has not
    // ended or been stopped, sorted by handle.
    const std::vector<ScriptSound>& sounds() const { return sounds_; }
    const ScriptSound* find_sound(std::uint32_t id) const;
    // Looping sounds play until stopped, others for the length of their file (Audio::IsPlaying).
    bool sound_playing(std::uint32_t id) const;
    // Made during the game by a command (a script, a purchase), not placed by the map.
    bool created_by_command(ObjectId id) const {
        return std::find(created_.begin(), created_.end(), id) != created_.end();
    }
    // The handle the next cmd::PlaySound gives.
    std::uint32_t next_sound_id() const { return next_sound_id_; }
    // The last messages scripts wrote (kKeptMessages of them), oldest first.
    const std::vector<TextMessage>& messages() const { return messages_; }
    // Whether the object's footprint touches a virtual object of the map with this name
    // (ASCII case ignored; several may share it). Hidden objects touch nothing.
    bool colliding_with_virtual_object(ObjectId id, std::string_view name) const;
    bool has_virtual_object(std::string_view name) const;
    // Whether the point is inside the area of the virtual object, seen from above.
    bool is_in_virtual_object(std::size_t index, Vec3 point) const;
    // The map's virtual objects in map order: scripts find them by name as actors and
    // place units at them.
    std::size_t num_virtual_objects() const { return virtual_areas_.size(); }
    std::string_view virtual_object_name(std::size_t index) const; // "" past the end
    bool virtual_object_alive(std::size_t index) const; // false once a mod removed it
    std::string_view virtual_object_terrain(std::size_t index) const;

    // Spatial queries that need what the simulation holds (queries.hpp has the rest).
    // Objects touching a virtual object: the one of `index`, or else all of `name`.
    void query_virtual_objects(std::string_view name, std::optional<std::size_t> index,
                               const QueryFilter& filter, std::vector<QueryHit>& out) const;
    // How far a move order to `to` would take the unit, by the streets for a vehicle and
    // over the walk grid for a person; -1 if it cannot get there or cannot move. Answers
    // are remembered until the next tick.
    float driving_distance(ObjectId unit, Vec3 to);
    // driving_distance at the unit's top speed, in seconds; -1 as above.
    float driving_time(ObjectId unit, Vec3 to);
    // The points of the route a move order would plan from where the vehicle is to `to`
    // (empty: not a vehicle, or no way).
    std::vector<Vec3> find_vehicle_route(ObjectId unit, Vec3 to);
    // Road closures (road_closures.cpp, docs/sim.md "Closures and signals").
    std::int32_t next_road_closure() const { return last_closure_ + 1; }
    int road_closure_count() const { return static_cast<int>(closures_.size()); }
    bool road_closed(Vec3 point) const; // the road at the point is closed for somebody
    // Traffic from the map's spawn points is on (cmd::SetTrafficEnabled).
    bool traffic_enabled() const { return setup_.traffic; }
    // Junction traffic lights (traffic_lights.cpp), numbered from 0 in the map's junction order.
    // The getters give -1 for a number that is no signal.
    int signal_count() const { return static_cast<int>(signals_.size()); }
    Vec3 signal_position(int signal) const;
    int nearest_signal(Vec3 position, float radius) const;
    int signal_phase_count(int signal) const;
    int signal_phase(int signal) const;
    int signal_step(int signal) const; // 0 green, 1 yellow, 2 all red; -1 also when off
    int signal_mode(int signal) const; // SignalMode
    // Of the `max_candidates` matching units nearest in a straight line, the one with the
    // shortest way to `to`.
    static constexpr int kMaxRoadCandidates = 64;
    ObjectId nearest_by_road(Vec3 to, QueryFilter filter, int max_candidates);
    // The middle of its polygon's area (**likely** the original's position of it).
    Vec3 virtual_object_position(std::size_t index) const;
    // The map's spawn points (legacy SpawnPoint actors, script-visible): name and position.
    std::size_t num_spawn_points() const { return spawn_points_.size(); }
    std::string_view spawn_point_name(std::size_t index) const; // "" past the end
    Vec3 spawn_point_position(std::size_t index) const;
    bool spawn_point_alive(std::size_t index) const; // false once a mod removed it
    struct SpawnerState {
        bool enabled = false;
        float interval = 0;
        std::int32_t limit = 0;
        std::string_view path;
    };
    // The spawner of a spawn point (the map's or a mod's), or nothing if it has none.
    std::optional<SpawnerState> spawner_state(std::string_view name) const;
    // Squared XY distance from a point for script range searches: to a building's footprint (0
    // inside it), else to the object's position.
    float range_distance_sq(std::uint32_t slot, Vec3 from) const;
    // Whether the point lies within the building's footprint; use the picked actor when bounds are missing.
    bool in_building(ObjectId building, Vec3 point, bool picked = true) const;
    // The open house whose footprint contains `point`, or none.
    ObjectId open_house_at(Vec3 point) const;
    // The object stands in water (as SetInsideWater says, else by its position: a water cell, not on a deck).
    bool inside_water(ObjectId object) const;
    // The legacy vehicle type of the object (0 if not a vehicle with one).
    std::int32_t vehicle_type(ObjectId object) const;
    // A rescue helicopter (VT_THW_FGRT_BH) that has not let its engineer down.
    bool has_engineer_on_board(ObjectId vehicle) const;
    // Whom the helicopter follows now (its current action), or none.
    ObjectId follow_target(ObjectId vehicle) const;
    // Ground, street deck or the highest landing surface below this point.
    float landing_height(Vec3 point) const;
    // The heading in degrees a helicopter may land with at `p`, or a negative number if it may not.
    float valid_landing_angle(ObjectId vehicle, ObjectId clicked, Vec3 p) const;
    // The engineer may be let down at `p`.
    bool valid_engineer_drop(ObjectId vehicle, Vec3 p) const;
    // A bridge layer that carries its bridge (not laid).
    bool bridge_layer_empty(ObjectId vehicle) const;

    // --- Equipment and hoses (equipment.cpp; docs/sim.md, "Equipment and hoses") ---
    // What a person holds (model::Equipment; 0 for anything else).
    std::uint32_t equipment(ObjectId person) const;
    // Equipment others can take from the object (its prototype's OF_HAS_* flags).
    std::uint32_t carried_equipment(ObjectId object) const;
    // Whether an attached child prototype (`attachment` = folded child name, "" = root) is active.
    bool child_active(ObjectId object, std::string_view attachment) const;
    // Siren sound path from the root prototype or an active attached child, or "".
    std::string siren_sound(ObjectId object) const;
    // The object's flags (legacy ObjectFlag bits of its prototype, or as SetObjectFlags set them).
    std::uint32_t object_flags(ObjectId object) const;
    bool has_blocked_person(ObjectId object) const;
    bool is_decontaminating(ObjectId vehicle) const;
    // The person whose equipment location the object is attached to (none: unattached).
    ObjectId attached_to(ObjectId object) const;
    bool is_hydrant(ObjectId object) const;
    bool hydrant_in_use(ObjectId hydrant) const;
    const std::vector<Hose>& hoses() const { return hoses_; }
    const Hose* hose_of(ObjectId holder) const;  // the connected hose the person holds
    const Hose* hose_at(ObjectId source) const;  // the first hose on a hydrant or vehicle
    const Hose* hose(std::uint32_t id) const;    // also loose ones
    std::uint32_t last_hose() const { return last_hose_; } // the last one cmd::HoseOrder made
    float hose_reach(const Hose& hose) const;              // how far it can be taken, world units
    float hose_laid(const Hose& hose) const;               // length along its points
    std::optional<Vec3> hose_end(const Hose& hose) const;  // the holder or a loose hose's far end
    std::size_t connector_count(ObjectId vehicle) const;
    std::size_t used_connectors(ObjectId vehicle) const;
    bool connector_free(ObjectId vehicle, std::int32_t connector) const;
    // The free connector of a vehicle nearest to `near`, or -1.
    std::int32_t free_connector(ObjectId vehicle, Vec3 near) const;
    // Where a connector of a vehicle is in the world, and where a person stands to use it
    // (`gap` units out from the vehicle's side, on the ground).
    std::optional<Vec3> connector_position(ObjectId vehicle, std::int32_t connector) const;
    std::optional<Vec3> connector_stand_point(ObjectId vehicle, std::int32_t connector, float gap) const;
    // Where a hose starts (the hydrant, the connector).
    std::optional<Vec3> hose_start(const Hose& hose) const;
    const AerialState* aerial(ObjectId id) const;
    Vec3 aerial_station(ObjectId id, bool feed) const;
    const WaterTank* water_tank(ObjectId vehicle) const;
    const WaterNetwork& water_network() const { return supply_; }
    int water_outlet(ObjectId vehicle, ObjectId person, HoseSize size) const;
    bool water_available(const Hose& hose) const;
    float hose_length() const { return setup_.hoses.hose_length; }

    // --- Ladders (ladder.cpp; docs/sim.md, "Ladder and basket") ---
    const LadderRules& ladder_rules() const { return setup_.ladder; }
    // The person stands in a ladder's basket (its Mover::vehicle is the ladder).
    bool in_basket(ObjectId person) const;
    // Ground boarding point, even when the basket is still at a window.
    Vec3 basket_base_position(ObjectId ladder) const;
    // Where the basket of a ladder is now: at its base, at the house it is installed at, or
    // between while it moves.
    Vec3 basket_position(ObjectId ladder) const;

  private:
    void apply(const CommandMessage& message);
    // Ladder commands and actions (ladder.cpp); false if the command is another one.
    bool apply_ladder(const CommandMessage& message);
    bool start_ladder(Mover& m, Action& a);
    void ladder_step(Mover& m, Action& a);
    bool in_basket(const Mover& m) const;
    // The person climbs out of the basket where it stands.
    void leave_basket(Mover& m);
    // A ladder whose action was dropped stops where it is (flags of a move in progress end).
    void settle_ladder(ObjectId id);
    // After movement: baskets carry their person, interrupted moves settle, cannon use is noted.
    void update_ladders();
    // Violence commands (violence.cpp); false if the command is another one.
    bool apply_violence(const CommandMessage& message);
    // Physics commands (simulation_physics.cpp); false if the command is another one.
    bool apply_physics(const CommandMessage& message);
    // Vehicle bodies and damage (vehicle_body.cpp, vehicle_damage.cpp); false if the command is
    // another one. The handlers answer why they refused, or nullptr.
    bool apply_vehicle(const CommandMessage& message);
    bool is_vehicle(ObjectId id) const;
    // Why a command cannot act on the object; `on_ground`: it needs a ground vehicle that stands on it.
    const char* vehicle_refusal(ObjectId id, bool on_ground) const;
    const char* set_vehicle_body(const cmd::SetVehicleBody& c);
    const char* launch_vehicle(const cmd::LaunchVehicle& c);
    const char* set_vehicle_grip(const cmd::SetVehicleGrip& c);
    const char* set_vehicle_handling(const cmd::SetVehicleHandling& c);
    // After ChangePrototype: a default acceleration follows the new prototype.
    void refresh_handling(ObjectId vehicle);
    const char* dent_vehicle(const cmd::DentVehicle& c);
    const char* repair_vehicle(const cmd::RepairVehicle& c);
    const char* throw_debris(const cmd::ThrowDebris& c);
    // effects.cpp
    bool apply_effects(const CommandMessage& msg);
    const char* place_effect(const cmd::PlaceEffect& c);
    const char* change_effect(const cmd::ChangeEffect& c);
    const char* stop_effect(const cmd::StopEffect& c);
    bool effect_live(const PlacedScriptEffect& e) const;
    void forget_effects(ObjectId object);
    void write_effects(Snapshot& out) const;
    std::vector<PlacedScriptEffect> effects_; // sorted by id
    std::uint32_t last_effect_ = 0;
    const char* free_enclosed_person(const cmd::FreeEnclosedPerson& c);
    const VehicleBody* find_vehicle_body(ObjectId id) const;
    VehicleBody* find_vehicle_body(ObjectId id);
    VehicleBody make_vehicle_body(const Mover& m, const cmd::SetVehicleBody& size) const;
    VehicleBody& register_vehicle_body(ObjectId id); // with a default body if it has none
    void release_vehicle_body(ObjectId id);          // back to ordinary driving, silently
    void update_vehicle_bodies(); // before the physics step: launched ones drive, hand over to bodies
    // Gives a body to the vehicles, parked or driving, that a launched or rolling one is about to touch.
    template <class Motion> void register_struck_ahead(float horizon, const Motion& motion);
    void take_vehicle_impacts();  // after it: blows, settling
    void make_body_dynamic(VehicleBody& body, Vec3 velocity);
    void add_body_scenery(VehicleBody& body);
    void add_bridge_decks(); // once, before the first rigid body: the terrain has no bridges
    struct BridgeDecks;
    // Whether the square between the centres of four cells, from this one on, is deck.
    bool deck_square(const BridgeDecks& decks, std::int64_t column, std::int64_t row) const;
    // Height of the bridge deck that rigid bodies rest on, if there is one here.
    std::optional<float> bridge_deck_at(float x, float y) const;
    // What a body at `at` rests on: the deck, or the terrain for one that is under the bridge.
    float body_ground(Vec3 at) const;
    void drop_bridge_decks(); // the streets changed: made again for the next crash
    void apply_grip(const VehicleBody& body); // the tyres of a rigid body, for this tick
    void report_impact(const VehicleBody& body, const Impact& impact, float delta_v);
    void carry_enclosed();
    Vec3 spot_beside(const Mover& v) const; // where somebody getting out of a vehicle is put
    // Takes the trapped person out of a vehicle and puts it at `at`, visible.
    void release_enclosed(ObjectId vehicle, Vec3 at);
    // Joint scenes (scene.cpp). What the server keeps of a run besides what it tells.
    struct SceneState {
        SceneRun run{};
        std::vector<std::uint64_t> serials{}; // by role: of the actor's Action::Type::Scene
        std::vector<std::uint32_t> clips{};   // by role: of the current phase (animation_index)
        std::uint32_t skipped = 0;            // parts (bits) that were off when it started
        std::uint32_t mirrored = 0;           // parts (bits) carried to the other end of the vehicle
        std::vector<std::optional<Vec3>> goals{}; // by role: where it walks in this phase, world
        std::uint32_t moved = 0;                  // roles (bits) the current phase moves
    };
    bool apply_scene(const CommandMessage& message); // false if the command is another one
    // Actions of mods (custom_action.cpp).
    static constexpr std::uint8_t kCustomWorking = 2; // Action::phase: 0 walking up, 1 turning
    bool apply_custom_action(const CommandMessage& message);
    void custom_step(Mover& m, Action& a);
    bool custom_unit_fit(ObjectId unit) const;
    bool custom_target_there(ObjectId target) const;
    bool custom_can_drive(const Mover& m) const;
    void dispatch_custom_actions();
    void update_scenes();
    void raise_scene_event(const model::ScenePhase& phase, const SceneRun& run);
    void write_scenes(Snapshot& out) const;
    const model::UnitDoor* scene_door(ObjectId vehicle) const;
    // Whether a part must go to the other end, because something stands where it would be put.
    bool scene_other_end(const model::SceneDef& def, ObjectId vehicle, std::size_t part) const;
    std::optional<Vec3> scene_part_place(ObjectId vehicle, model::ScenePart::Kind kind,
                                         const std::string& child) const;
    const RemovedPart* scene_removed(ObjectId vehicle, const model::ScenePart& part) const;
    bool scene_person_fit(ObjectId person) const;
    bool scene_vehicle_fit(ObjectId vehicle) const;
    bool scene_object_fit(const model::SceneDef& def, ObjectId object) const; // of the kind `def.on`
    float scene_heading(ObjectId object) const;
    int scene_free_role(const model::SceneDef& def, const SceneRun* run, std::uint32_t equipment) const;
    bool scene_holds(const model::SceneDef& def, const SceneState& s) const;
    bool begin_scene_phase(const model::SceneDef& def, SceneState& s, double start);
    void move_scene_part(ObjectId vehicle, const model::ScenePart& part, const model::ScenePhase& phase,
                         double start);
    void carry_scene_actors(const model::SceneDef& def, const SceneState& s, double now);
    // A role's anchored point on the ground, world; nothing if it wants a door and there is none.
    std::optional<Vec3> scene_spot(ObjectId vehicle, const model::SceneRole& role, Vec3 local) const;
    void walk_scene_actors(const model::SceneDef& def, const SceneState& s, double now);
    void turn_scene_actor(ObjectId person, float heading);
    void drop_scene_actions(const SceneState& s, bool success);
    void drop_scene_parts(ObjectId vehicle);
    void cancel_scene(std::size_t index);
    void forget_scene_vehicle(ObjectId vehicle);
    bool start_violence(Mover& m, Action& a);
    void violence_step(Mover& m, Action& a);
    void shoot_step(Mover& m, Action& a);
    void fist_step(Mover& m, Action& a);
    // The victim of a hit turns to the attacker, stops if nobody gives it orders, fights back
    // (ArrestRules::fight_back) and gives up when beaten (struggle.cpp).
    void fist_landed(Mover& attacker, ObjectId victim, bool to_the_end);
    // The person gives up for `seconds` (hands up, its actions dropped); `winner` beat it.
    void give_up(ObjectId person, ObjectId winner, float seconds);
    void throw_step(Mover& m, Action& a);
    // Fires one shot from `origin` at `aim` (the target's place) and applies its hit.
    void fire_shot(ObjectId shooter, Vec3 origin, ObjectId target, Vec3 aim, const ShotStats& stats);
    // A bullet with `power` left hits a person in `zone`: damage, vest and bleeding.
    // Wounds a person hit by a shot; true when a vest stopped the round (no bleeding).
    bool shot_wound(ObjectId person, HitZone zone, float power, const ShotStats& stats);
    // A bullet hits (or goes through) a thing and leaves `power` in it.
    void shot_damage(ObjectId object, float power);
    // A Shoot is done: the target person is down, or the target vehicle destroyed.
    bool target_down(ObjectId target) const;
    // The shooter may fire at the target from here: it sees it (the legacy rules need no sight).
    bool sees_target(ObjectId shooter, ObjectId target) const;
    // Ticks between scans of units that shoot by themselves (CombatRules::scan_interval).
    std::uint64_t scan_ticks() const;
    // Units that fire by themselves: armed people and getaway cars with a rifle.
    void auto_combat();
    // Idle police take on hostile shooters (BehaviourRules::police_respond_range).
    void police_respond();
    // Context-aware running: whether a walking person runs now, and marking who is alert.
    bool runs_now(const Mover& m) const;
    void update_alerts();
    std::vector<std::pair<ObjectId, Vec3>> hostile_fire_; // hostile shots since the last scan
    ObjectId find_hostile(ObjectId shooter, const Mover& m, const ShotStats& stats) const;
    void face(Mover& m, Vec3 at);
    // Puts a pistol in the person's hand unless it holds a weapon already.
    void arm(Mover& m);
    // Water and air commands and actions (water_air.cpp); false if the command is another one.
    bool apply_water_air(const CommandMessage& message);
    bool start_water_air(Mover& m, Action& a);
    void water_air_step(Mover& m, Action& a);
    void build_water_air(const model::Map& map);
    std::vector<LandingStage> landing_stages_;
    std::vector<BridgePoint> bridge_points_;
    bool dive_area_ = false;
    // Equipment and hose commands (equipment.cpp); false if the command is another one.
    bool apply_equipment(const CommandMessage& message);
    bool start_equipment(Mover& m, Action& a);
    JumpPad& ensure_jumppad(ObjectId object);
    void update_jumppads();
    bool jumppad_clear(Vec3 pos, const Mat3& rotation, ObjectId ignore, ObjectId installer = {});
    std::vector<QueryHit> pad_hits_;
    void pickup_jumppad(Mover& m, Action& a, JumpPad& pad);
    void equipment_step(Mover& m, Action& a);
    void cool_step(Mover& m, Action& a);
    // Whether a person may put out fires with what it holds: not with a hose that is not connected.
    // Whether the person delivers water this tick; uses up an extinguisher.
    bool draw_water(Mover& m);
    // Records the agent `m` delivers to `target` this tick (Snapshot::agent_jets).
    void add_jet(const Mover& m, ExtinguishMode mode, Agent agent, float flow, Vec3 target, bool hits_fire);
    // A cannon switched on (WaterOn) with no target: sprays ahead this tick.
    void add_idle_cannons();
    bool connect_hose(ObjectId person, ObjectId source, std::int32_t connector);
    void disconnect_hose(ObjectId person);
    // After movement: hose holders stop where the hose ends; hoses whose holder or source is
    // gone, inside a vehicle or too far come off.
    void update_hoses();
    // The first point that changed, or kNoHosePoint.
    std::size_t lay_hose(Hose& hose, Vec3 start, Vec3 holder, float length);
    // hose.cpp: what mods add to hoses.
    void tune_hose(Hose& hose) const; // after its settings or the rules changed
    void shape_hose(Hose& hose, Vec3 start, Vec3 end, float length);
    static void measure_hose(Hose& hose, Vec3 start, Vec3 end, std::size_t from);
    Vec3 settle_hose(Vec3 was, Vec3 now) const; // moves a point; one on the ground stays on it
    // From point `from` on; true if it moved or added points.
    bool collide_hose(Hose& hose, Vec3 start, Vec3 end, std::size_t from, bool all);
    void hose_obstacles(const Hose& hose, Vec3 a, Vec3 b, bool first, std::vector<Obstacle>& out) const;
    void refresh_hose_vehicles();
    void hose_pressure(Hose& hose);
    float hose_source_bar(const Hose& hose) const;
    void surge_hose(Hose& hose); // the water rushing in opens its bends
    bool update_loose_hose(Hose& hose); // false: an object it hung on is gone
    bool hose_order(const cmd::HoseOrder& c);
    // Water has reached the nozzle with enough pressure (always, without `pressure`).
    bool hose_ready(const Hose& hose) const;
    bool nozzle_ready(const Mover& m) const;
    float nozzle_share(const Mover& m) const; // of the full flow, by the pressure at the nozzle
    static void dress_hose(Hose& hose); // look and looks
    static void sync_segments(Hose& hose);
    static void insert_hose_point(Hose& hose, std::size_t index, Vec3 point);
    static void erase_hose_points(Hose& hose, std::size_t from, std::size_t to);
    static bool drop_corners(Hose& hose, std::size_t from = 0); // whether there were any
    ObstacleSet hose_vehicles_; // standing vehicles, looked at every few ticks
    std::vector<Obstacle> hose_boxes_, hose_near_;
    std::vector<Vec3> surge_points_; // kept for its memory
    std::vector<float> surge_give_;
    mutable SnapshotList<Snapshot::HoseLine> hose_lines_; // the last snapshot's
    // Script data commands (data.cpp); false if the command is another one.
    bool apply_data(const CommandMessage& message);
    // Tag commands (tags.cpp); false if the command is another one.
    bool apply_tags(const CommandMessage& message);
    // Timer commands and the run of the due timers (timers.cpp).
    bool apply_timers(const CommandMessage& message);
    void run_timers();
    // Event bus commands and end-of-tick dispatch (events.cpp).
    bool apply_events(const CommandMessage& message);
    // Hooks (hooks.cpp). `HookAttack` is AutoAttack's Kind().
    enum class HookAttack : std::uint8_t { Shoot = 0, Fists = 1, Throw = 2 };
    struct HookOutcome {
        bool denied = false;
        float amount = 0;
    };
    bool apply_hooks(const CommandMessage& message);
    void refresh_hook_gates();
    bool hooks_open(HookKind kind) const;
    std::uint64_t hook_keep_ticks() const;
    HookOutcome run_hook(HookCall call);
    float hooked_damage(ObjectId object, ObjectId attacker, std::uint8_t cause, float amount, bool continuous,
                        float seconds, Vec3 point);
    bool hook_allows_once(HookCall call, std::uint32_t slot);
    bool hook_allows_collapse(ObjectId person, std::uint8_t reason);
    bool hook_allows_ignite(ObjectId object);
    bool hook_allows_arrest(ObjectId suspect, ObjectId officer);
    bool hook_allows_attack(ObjectId attacker, ObjectId target, HookAttack how);
    HookTable hooks_;
    HookHandler hook_handler_;
    std::uint64_t hook_serial_ = 0;
    int hook_mute_ = 0; // a command is being applied: what a script or player orders asks no hook
    bool in_hook_ = false;
    // Commands of the interface scripts make (script_ui.cpp).
    bool apply_script_ui(const CommandMessage& message);
    // OEInput (key_bindings.cpp): its commands, and the event and callback of a key press.
    bool apply_key_bindings(const CommandMessage& message);
    void run_key_action(const WidgetInput& input);
    bool apply_ui_documents(const CommandMessage& message); // ui_documents.cpp
    // Free play's fleet: buying, selling and sending in (fleet.cpp).
    bool apply_fleet(const CommandMessage& message);
    // Money, the fleet's script commands and profile values (economy.cpp).
    bool apply_economy(const CommandMessage& message);
    void set_money(std::int64_t money); // clamped to int32; raises MoneyChanged
    void raise_economy_event(const char* name, std::int32_t value, std::int32_t change, std::string text,
                             PlayerId player = kSystemPlayer);
    void continue_economy_from(const Simulation& previous);
    void write_fleet(Snapshot& out) const;
    // Freeplay callouts (callouts.cpp).
    bool apply_callouts(const CommandMessage& message);
    void set_callout(const cmd::SetCallout& set);
    void run_callouts();
    void step_callout(std::uint32_t id);
    bool invoke_callout(std::uint32_t id, CalloutMethod method, ObjectId unit);
    void update_objectives(Callout& call, bool may_finish);
    void remove_spawned(std::uint32_t id);
    void hide_callout(Callout& call);
    void show_callout(Callout& call);
    void linked_objects(const Callout& call, std::vector<ObjectId>& out) const;
    void apply_drains(const Callout& call);
    void restore_drains(Callout& call);
    void escalate_callout(Callout& call);
    void update_callout_list();
    ObjectId player_unit_near(Vec3 center, float radius);
    void run_ui_inputs();
    void update_area_events();
    void queue_sim_events();
    void dispatch_events();
    // `Damaged` (events.cpp): lost health is only noted while somebody listens; small steps
    // add up and are reported at most once a second for an object.
    struct PendingDamage {
        ObjectId attacker;
        float amount = 0;
        std::uint8_t cause = 0;
        std::uint64_t since = 0;
    };
    void refresh_damage_report();
    void raise_damaged(ObjectId object, ObjectId attacker, float amount, std::uint8_t cause,
                       std::uint8_t zone, Vec3 point);
    bool flush_damage(ObjectId object);
    std::map<std::uint32_t, PendingDamage> damage_pending_;  // by object id
    std::map<std::uint32_t, std::uint64_t> flare_reported_;  // FlaredUp by fire id: tick
    std::map<std::uint32_t, PlayerEntry> players_;
    // Sound and message commands (sounds.cpp); false if the command is another one.
    bool apply_sounds(const CommandMessage& message);
    // Areas, paths and spawners made at run time (runtime_map.cpp); false if the command is
    // another one.
    bool apply_runtime_map(const CommandMessage& message);
    // The terrain of a made area ("" takes it away); false for an unknown type.
    bool set_made_area_terrain(std::uint32_t area, const std::string& terrain);
    void remove_virtual_area(std::uint32_t area);
    void remove_made_path(std::uint32_t path);
    // Attached sounds follow their objects; ended ones go.
    void update_sounds();
    std::vector<ScriptSound> sounds_;
    std::vector<TextMessage> messages_;
    std::uint32_t next_sound_id_ = 1;
    std::uint64_t message_seq_ = 0;
    // The map's virtual objects: named ground polygons.
    struct VirtualArea {
        std::string name;
        std::vector<Vec3> polygon;
        std::string terrain;
        Vec3 low{}, high{}; // the polygon's bounds on the ground
        bool made = false, removed = false; // as MapPath
    };
    std::vector<VirtualArea> virtual_areas_;
    // By name without case (its hash): scripts ask by name for every object, every tick.
    std::unordered_multimap<std::uint64_t, std::uint32_t> virtual_area_names_;
    void add_virtual_area(std::string name, std::vector<Vec3> polygon, std::string terrain);
    struct SpawnPointInfo {
        std::string name;
        Vec3 position;
        bool removed = false;
    };
    std::vector<SpawnPointInfo> spawn_points_;
    bool is_virtual_object_named(std::size_t index, std::string_view name) const;
    bool touches_area(std::uint32_t slot, std::size_t index) const;
    // Junction traffic lights (traffic_lights.cpp).
    struct SignalLine {
        Vec3 middle, along; // `along` is a unit vector
        float half_length = 0;
    };
    struct SignalGroup {
        std::vector<SignalLine> lines;
        std::vector<ObjectId> lamps;
        std::uint8_t phase = 0;
    };
    struct Signal {
        Vec3 centre;
        float radius = 0; // to the furthest stop line
        std::vector<SignalGroup> groups;
        std::vector<float> green; // seconds, by phase
        float cycle = 0;          // seconds of all phases
        float left = 0;           // seconds of this step
        std::uint8_t phase = 0;
        std::uint8_t step = 0; // green, yellow, all red
        std::uint8_t mode = 0; // SignalMode
        std::int16_t next = -1; // the phase a script asked for (-1: the next in turn)
        float next_green = 0;   // and for how long
        bool road = false;     // of a road network's junction `node`; groups in the order of its arms
        std::uint32_t node = 0;
    };
    static constexpr float kSignalYellow = 3, kSignalAllRed = 3; // seconds; all red: the junction empties
    std::vector<Signal> signals_;
    void build_signals(const model::Map& map);
    void show_signal(const Signal& s);
    void repair_traffic_light(ObjectId id);
    void update_signals();
    bool set_signal_phase(const cmd::SetSignalPhase& c);
    bool set_signal_mode(const cmd::SetSignalMode& c);
    struct RoadClosure {
        std::int32_t id = 0;
        std::uint8_t who = 0;
        std::vector<std::uint32_t> edges;
    };
    std::vector<RoadClosure> closures_;
    std::vector<std::uint8_t> shut_; // by road edge: who it is closed for (empty: nothing is closed)
    std::uint8_t shut_who_ = 0;      // everyone anything is closed for
    std::int32_t last_closure_ = 0;
    bool closures_changed_ = false; // vehicles under way are looked at in the next tick
    std::uint8_t probe_road_user_ = 0; // who a route probe (no mover id) asks for
    bool close_road(const cmd::CloseRoad& c);
    bool open_road(std::int32_t closure);
    void rebuild_shut();
    std::uint8_t road_user(const Mover& m) const;
    // The closures as they apply to a vehicle of `who` standing at `from`: null when none do,
    // shut_, or `scratch` without the closed stretch it stands on (it may leave that).
    const std::vector<std::uint8_t>* closures_for(std::uint8_t who, Vec3 from,
                                                  std::vector<std::uint8_t>& scratch) const;
    bool on_closed_road(Vec3 p, const std::vector<std::uint8_t>& shut, std::uint8_t who,
                        const Vec3* direction = nullptr) const;
    bool drives_closed(Vec3 a, Vec3 b, const std::vector<std::uint8_t>& shut, std::uint8_t who) const;
    bool route_closed(const std::vector<Waypoint>& route, std::size_t next, Vec3 from,
                      const std::vector<std::uint8_t>& shut, std::uint8_t who) const;
    bool closed_road_ahead(const Mover& m, float& ahead) const;
    void replan_for_closures();
    // How far ahead of `nose` the nearest stop line is that shows stop (1e30: none within
    // `reach`); a yellow one nearer than `comfortable` is driven over.
    float red_light_ahead(Vec3 nose, Vec3 forward, float reach, float comfortable) const;
    // The longest wait the lights near `p` can ask for, seconds (0: no lights).
    float signal_wait_at(Vec3 p) const;
    // The route searches of this tick (driving_distance).
    struct RouteKey {
        float from_x = 0, from_y = 0, to_x = 0, to_y = 0;
        MoverClass mover_class = MoverClass::Civilian;
        bool inside = false;
        float heading = 0, speed = 0;
        bool traffic = false, chasing = false;
        std::uint8_t road_user = 0;
        bool operator==(const RouteKey&) const = default;
    };
    struct RouteAnswer {
        RouteKey key;
        float distance = -1;
    };
    std::vector<RouteAnswer> route_cache_;
    std::uint64_t route_cache_tick_ = 0;
    Mover route_probe_;
    std::vector<QueryHit> road_candidates_;
    void write_hoses(SnapshotList<Snapshot::HoseLine>& out) const;
    std::vector<Hose> hoses_;
    // Ordered: iterating them raises script events, whose order must not depend on the compiler.
    std::map<ObjectId, WaterTank> water_tanks_;
    WaterNetwork supply_;
    bool supply_order(const cmd::WaterOrder& c);
    void supply_step();
    bool supply_attack(Mover& m, Action& a, bool walking);
    std::map<ObjectId, cmd::WaterOrder> water_jobs_;
    std::shared_ptr<WaterWorker> water_worker_;
    std::vector<PumpWork> water_work_;
    bool water_pending_ = false;
    std::map<ObjectId, AerialState> aerials_;
    ObstacleSet aerial_obstacles_;
    bool aerial_order(const cmd::AerialOrder& c);
    void update_aerials();
    bool aerial_clear(ObjectId id, const AerialState& state, AerialPose pose) const;
    void monitor_work();
    bool water_order(const cmd::WaterOrder& c);
    void water_step(Mover& m, Action& a);
    void check_water_jobs();
    void clear_water_job(ObjectId person);
    void release_port(const Hose& hose);
    bool water_attack(Mover& m, Action& a, bool walking = false);
    void submit_water();
    void finish_water();
    bool water_safe(Vec3 position) const;
    float nozzle_reach(const Hose& hose) const;
    std::vector<AgentJet> jets_; // this tick's
    std::vector<NumberedEvent> recent_fire_events_;
    std::uint64_t event_seq_ = 0;
    // Remembers this tick's events that Snapshot::recent_fire_events and recent_combat_events
    // carry, drops old ones.
    void remember_fire_events();
    // Counts this tick's shots, fist hits and throws on the movers (Mover::pose_*, PoseState).
    void count_pose_events();
    void write_pose(const Mover& m, ObjectState& s) const;
    void write_person_pose(const PersonState& p, PoseState& pose) const;
    std::vector<NumberedEvent> recent_combat_events_;
    std::uint32_t next_hose_ = 1, last_hose_ = 0;
    std::unordered_map<ObjectId, std::uint32_t> object_flags_;
    std::unordered_map<ObjectId, ObjectId> attached_; // object -> the person whose equipment location it is at
    std::unordered_map<std::uint64_t, std::int32_t> handed_out_; // (object << 32 | item): count // set by SetObjectFlags
    bool allowed(PlayerId issuer, ObjectId object, std::string& reason) const;
    struct PlayerView {
        Vec3 eye, forward{0, 0.766f, -0.643f}; // until a view reports its own
        Vec3 up{0, 0, 1};
        Vec3 jump_eye;                         // where a script moved it last
        bool reported = false;                 // the view told its camera (ReportCamera)
        std::uint32_t jumps = 0;
        model::ScriptCamera camera;            // what scripts asked of this player's camera
        std::uint32_t move_done = 0;           // the last CameraMove whose time has passed
        bool move_report = false;              // the mission is told when the move ends
    };
    PlayerId context_player() const { return script_player_ != kNoPlayer ? script_player_ : kHostPlayer; }
    // Who a command acts for: its issuer, or for the game's the player a script answers.
    PlayerId player_of(PlayerId issuer) const { return issuer != kSystemPlayer ? issuer : context_player(); }
    const PlayerView& view_of(PlayerId player) const;
    PlayerView& edit_view(PlayerId player);
    void set_selected(std::uint32_t slot, PlayerId player, bool selected);
    void deselect_all(std::uint32_t slot);
    ScriptPresentation script_presentation_;
    PlayerId script_player_ = kNoPlayer;
    PlayerView default_view_;
    std::map<std::uint32_t, PlayerView> views_;
    void push_action(ObjectId object, Action action, ActionInsert insert);
    void abort_actions(const Mover& m);
    void remove_finished_action(Mover& m, std::size_t index, bool success);
    void dispatch_action_completions();
    std::uint64_t action_serial_ = 0;
    std::unordered_set<std::uint32_t> newly_placed_vehicles_; // first SetPosition this tick
    // Scripts can alter any queue or remove its owner. Retain identifiers, never references.
    std::vector<std::pair<ObjectId, std::uint64_t>> action_completions_;
    ObjectId executing_command_;
    std::uint64_t deferred_list_ = 0;
    std::uint64_t command_serial_ = 0; // the last action queued before the running script command
    void move_group(const cmd::MoveGroup& c);

    void update(Mover& m);
    bool start_action(Mover& m, Action& a);
    // Moves a flying unit towards a.target; true when there (and landed, if a.land).
    bool fly(Mover& m, Action& a);
    // Gives a new mover of a vehicle its seats and how it moves from SimSetup::units.
    // The commands objects made from this prototype get (SimSetup::units).
    std::vector<std::string> prototype_commands(const std::string& prototype) const;
    void apply_prototype_features(ObjectId id);
    void ensure_prototype(const std::string& prototype);
    void init_unit(Mover& m, const std::string& prototype);
    // ChangePrototype: the new prototype's commands and person role.
    void adopt_prototype(ObjectId id, const std::string& prototype);
    // Where a vehicle's person door is (for getting in and out), on the ground.
    // Where a person gets in or out; `rear`: the rear (Special) door where the vehicle has one,
    // for stretcher teams and the people on stretchers.
    // Somebody got into or out of `v` at `at`: its nearest door there swings open and shuts.
    void swing_door(const Mover& v, Vec3 at, bool rear);
    Vec3 vehicle_door(const Mover& v, Vec3 from, bool rear = false) const;
    bool uses_rear_door(const Mover& person) const;
    ObjectId patient_inside(const Mover& m, ObjectId target) const;
    // Takes an object out of the game: puts down what it carries, forgets its obstacles and
    // reports it and the people inside as removed.
    void remove_object(ObjectId id);
    void remove_doomed();
    void rescue_patient(ObjectId patient);
    void begin_stretcher(ObjectId team);
    void update_stretchers();
    // Interns a name (ASCII case ignored) in the table snapshots share as animation_names:
    // animation names and right-hand model paths. 0 for "".
    std::uint32_t animation_index(const std::string& name);
    std::vector<ObjectId> doomed_; // removed after this tick's movement (DeleteOwner, ReturnToBase)
    std::vector<ObjectId> roadblocks_; // installed spikestrip / roadblock objects
    std::vector<JumpPad> jumppads_;
    // Paramedic teams carrying on their stretcher, with the prototype they had before
    // (begin_stretcher); ordered, so every machine changes them back in the same order.
    struct StretcherTeam {
        std::string prototype;               // its own, to change back to
        std::vector<ObjectCommand> commands; // with those scripts gave it, given back
    };
    std::map<ObjectId, StretcherTeam> stretcher_teams_;
    std::vector<std::string> animations_{std::string{}};
    mutable std::shared_ptr<const std::vector<std::string>> animation_names_; // snapshots' copy of animations_
    void finish_action(Mover& m, bool success);
    bool plan_move(Mover& m, Vec3 target);
    ParkingSlot parking_slot(const Mover& m, const Action& move) const;
    // A person walking to a point where another person stands, or is already walking to, stands
    // beside them: the nearest free spot around the point. None when the point is free or there
    // is no room near it (docs/sim.md, "People: the nav grid").
    std::optional<Vec3> free_stand_spot(const Mover& m, Vec3 target, std::span<const Vec3> extra_spots = {});
    void prepare_walk_batch();
    std::optional<Vec3> road_entry(const Mover& m, Vec3 from) const;
    bool plan_vehicle(Mover& m, Vec3 from, Vec3 target);
    bool plan_walk(Mover& m, Vec3 from, Vec3 target);
    // Leaving the road for what the roads do not reach (vehicle_detour.cpp).
    // What a route search reads of the moving world, taken on the tick's thread. With this the
    // searches touch only what a tick does not change, so they may run beside it.
    struct PlanView {
        Vec3 here;
        ObstacleSet standing;
        std::vector<ObjectId> touched;        // what the vehicle already touches
        std::vector<Obstacle> inside;         // the boxes close around it
        // It stands partly on ground it may not drive on: it may drive off that, never further out.
        bool off_ground = false;
        int on_ground = 0; // how much of it stands on ground it may use (ground_points)
        ObstacleSet vehicles; // lane checks exclude pedestrians
        // Poses the search has tried for this order: it stops looking for other ways when they get many.
        mutable std::uint32_t spent = 0;
        // The last approach to the target that was searched for, for the next road tried.
        struct Approach {
            Vec3 start;
            float heading = 0;
            bool known = false, found = false;
            VehiclePlanResult result;
        };
        mutable Approach approach;
        bool player_unit = false;
        std::uint8_t road_user = 0; // whose road closures apply (0: none)
        bool may_pass = false; // unstuck setting and a player's vehicle: others in the way do not refuse
    };
    PlanView plan_view(const Mover& m) const;
    void detour(Mover& m, Vec3 target, PathPlan* plan, const PlanView& view) const;
    // Where m.route (its first point the vehicle's place) joins the road: moved on to a point
    // ahead that it can drive to. True if it was moved.
    bool join_ahead(Mover& m, const PlanView& view) const;
    // Gives up the road's width on the stretches where the lane would miss a bridge deck over water.
    void centre_over_narrow_decks(std::vector<Waypoint>& route, float lane) const;
    // Takes m.route round what stands on the road. Where it cannot, the place that is in the way.
    std::optional<Vec3> clear_road(Mover& m, PathPlan* plan, const PlanView& view) const;

    // A route being finished on another thread (SimSetup::async_planning).
    struct PlanResult {
        std::vector<Waypoint> route;
        std::uint32_t next = 1;
        bool ok = false;
        bool rerouted = false;
        PathPlan log; // for the debug view
    };
    struct PlanJob {
        ObjectId id;
        std::uint32_t serial = 0;
        std::uint64_t due = 0; // the tick it is applied in, waiting for it if need be
        std::vector<Vec3> input;
        std::uint32_t traced = 0;
        bool recovery = false;
        std::future<PlanResult> result;
    };
    bool plans_in_background(const Mover& m) const;
    struct RoadSearch {
        RouteScratch scratch;
        std::vector<RoutePoint> points;
        std::vector<std::uint32_t> expanded;
    };
    struct RouteWorker;
    bool search_vehicle(Mover& m, Vec3 from, Vec3 target, bool direct_ok, PathPlan* plan,
                        const PlanView& view, RoadSearch& search, bool not_ahead = false) const;
    bool search_open_vehicle(Mover& m, Vec3 from, Vec3 target, bool direct_ok, PathPlan* plan,
                             const PlanView& view, RoadSearch& search, bool not_ahead) const;
    // Out of a jam: back onto the route a little further on; when that has failed before, another
    // way to the target than the street ahead.
    bool search_way_out(Mover& m, PathPlan* plan, const PlanView& view, RoadSearch& search) const;
    bool vehicle_line_passable(MoverClass cls, Vec3 from, Vec3 to) const;
    bool search_manoeuvre(MoverClass cls, VehiclePlanRequest& request, VehiclePlanResult& result,
                          PathPlan* plan) const;
    bool recover_vehicle(Mover& m);
    // `departing`: not stuck, but the route sets off to the side or behind; the turn onto it is planned.
    bool search_recovery(Mover& m, PathPlan* plan, const PlanView& view, bool departing = false) const;
    static void reset_after_recovery(Mover& m);
    void submit_plan(Mover& m, Vec3 target, bool direct_ok, const PathPlan* plan, bool recovery = false);
    void wait_for_routes() const;
    void apply_plans();
    static constexpr float kVehicleLookAhead = 900;
    void gather_standing(const Mover& self, ObstacleSet& out, bool planning,
                         ObstacleSet* vehicles = nullptr) const;
    std::vector<ObjectId> touching(const Mover& m, const ObstacleSet& standing) const;
    bool footprint_free(const Mover& m, Vec3 position, float heading, const ObstacleSet& standing,
                        const std::vector<ObjectId>& ignore, bool any_ground = false) const;
    // Whether the vehicle may take this pose of a planned manoeuvre: free of everything, but near
    // where it stands it may touch what it touches now. How it may move there: step_free.
    bool pose_free(const Mover& m, Vec3 position, float heading, const PlanView& view) const;
    // Between two such poses it goes no deeper into what it touches, as collides() has it.
    // Where the roads are really reached from a place beside them: `nearest`, unless something
    // stands between and another way round leads out to a street.
    RoadGraph::Place access(const Mover& m, Vec3 place, const RoadGraph::Place& nearest,
                            const PlanView& view, PathPlan* plan) const;
    // How many of 15 points spread over the vehicle's footprint are on ground it may drive on.
    int ground_points(const Mover& m, Vec3 position, float heading) const;
    bool step_free(const Mover& m, Vec3 from, float from_heading, Vec3 to, float to_heading,
                   const PlanView& view) const;
    // The lane a vehicle that drives by itself keeps: 0 the middle, 0.5 the right-hand lane.
    // Every road vehicle keeps to its right-hand lane, emergency ones too (Waypoint::lane_distance).
    static constexpr float kUsualLane = 0.5f;
    bool sweep_free(const Mover& m, Vec3 a, Vec3 b, const ObstacleSet& standing,
                    const std::vector<ObjectId>& ignore) const;
    void plan_path(Mover& m, const MapPath& path);
    // The record of this search, or null when the mover is not the traced one (path_trace.cpp).
    PathPlan* begin_plan(const Mover& m, PathPlanner planner, Vec3 from, Vec3 target);
    void end_plan(PathPlan* plan, const Mover& m, bool ok, double milliseconds);
    void sample_explored(PathPlan& plan, const std::vector<std::uint32_t>& expanded, bool cells) const;
    // A boat or ship gives way to the vessel in front of it (for a while: nothing deadlocks).
    bool vessel_must_wait(Mover& m, Vec3 to, float old_heading);
    // Moves along the route; true when the end is reached.
    bool drive(Mover& m);
    // Getting unstuck by driving through others (SimSetup::unstuck_player_vehicles): begins it, or
    // goes on with it until clear of them and on the route.
    void update_phasing(Mover& m, bool on_route);
    // Whether a player's vehicle has stood against walls so long that its order is given up.
    bool stranded(Mover& m);
    // A leg of a route with a gear (three-point turns): the planned line, exactly.
    bool manoeuvre(Mover& m);
    // Level of detail (lod.cpp): the tier of every object, and what a lower tier does.
    void update_lod();
    void step_mover(Mover& m);
    void update_traffic_controls();
    bool accepts_signal(const Mover& officer, ObjectId receiver, MissionCall::Kind kind);
    bool redirect_vehicle(Mover& m, TrafficControl mode, const Mover* source, ObjectId follower = {});
    bool lod_steppable(const Mover& m) const;
    LodTier lod_tier_of(const Mover& m) const { return m.lod; }
    void update_driving_lights();
    std::uint8_t upcoming_turn(const Mover& m) const;
    void write_lights(Snapshot& out) const;
    bool walk(Mover& m, float speed_factor);
    void place(Mover& m, Vec3 position);
    // Keeps kRoofOff on the open houses with a player's unit inside or a ceiling a script opened.
    void update_roofs();
    void set_cutaway(ObjectId house, bool open, bool operate_entrance);
    void initialize_house_doors(ObjectId house);
    void set_house_door(ObjectId house, int child, bool open, bool locked);
    bool reveals_house(const Mover& m) const;
    void cross_house(Mover& m, Action& a);
    std::vector<ObjectId> occupied_houses_;
    std::vector<ObjectId> scouted_houses_; // A scout can reveal a house without operating its entrance.
    std::vector<std::pair<ObjectId, bool>> closing_houses_; // (house, operate its entrance)
    // MoveToPoint (parking.cpp): glide towards the target's place and rotation.
    void glide_step(Mover& m, Action& a);
    // A rectangle on the ground: what parking keeps clear of (parking.cpp).
    struct Footprint {
        float x = 0, y = 0;             // centre
        float half_length = 0, half_width = 0;
        float heading = 0;              // of the length
        ObjectId id;
        bool shaped = false; // a building with collision shapes
    };
    std::vector<Footprint> building_footprints_; // the map's houses, from their bounds
    void add_building_footprint(ObjectId id, const Aabb& bounds, float heading);
    // `ids`: the world id of each of the map's objects.
    void add_obstacles(const model::Map& map, const std::vector<ObjectId>& ids);
    // Takes a hidden or removed object's obstacles out of the pathfinder, or puts them back.
    void set_in_pathfinder(ObjectId object, bool in);
    using WalkRect = NavMesh::WalkRect;
    struct WalkObstacle {
        std::vector<WalkRect> rects;
        Vec3 position{};
        float heading = 0;
        bool in = true;
    };
    void add_walk_obstacle(ObjectId object, WalkRect rect);
    // Whether the prototype's surface type (TerrainNameN) lets every one of `movers` in: its
    // shapes are then no obstacle to them ("Road" on a gate). Unknown types block.
    bool surface_lets_in(const std::string& prototype, std::initializer_list<MoverClass> movers) const;
    std::optional<float> engineer_support(Vec3 point) const;
    bool helicopter_pose_clear(const Mover& m, Vec3 point, float heading, MoverClass cls,
                               float margin = 0) const;
    void add_walk_shapes(ObjectId object, const std::vector<model::CollisionShape>& shapes);
    void move_walk_obstacle(ObjectId object);
    void refresh_dragged_obstacles(const std::vector<ObjectId>& dragged);
    std::vector<ObjectId> stale_obstacles_; // dragged objects whose walk obstacle lags behind
    void refresh_walk_mesh();
    std::unordered_map<std::uint32_t, WalkObstacle> walk_obstacles_; // by object id
    std::unordered_set<std::uint32_t> unrouted_;                     // cmd::RemoveFromRouter
    Footprint footprint_of(const Mover* m, std::uint32_t slot, Vec3 pos, float heading) const;
    struct Gap {
        float distance = 1e30f; // free length ahead to the nearest vehicle in the way
        float heading = 0, speed = 0; // of that vehicle
        ObjectId id;
        bool parked = false; // it has nothing to do
        bool queued = false; // it waits behind something itself (a queue, a junction): never overtaken
        float side = 0;        // its centre to the right (+) or left (-) of my heading line
        float half_extent = 0; // its half size across my heading
    };
    // The lane ahead as a polyline from the vehicle's own lane point (vehicle_local.cpp).
    struct LanePath {
        static constexpr std::size_t kMax = 96;
        std::array<Vec3, kMax> pts;
        std::array<float, kMax> s{}; // distance along the polyline from pts[0]
        std::size_t n = 0;
        void put(Vec3 q);
        float length() const { return n ? s[n - 1] : 0.0f; }
        Vec3 at(float along) const;
        Vec3 direction_at(float along) const; // unit tangent
        // Signed distance of q from the polyline (+ right of it), where along it, and its tangent there.
        float lateral(Vec3 q, float& along, Vec3& tangent) const;
    };
    // What the local planner (vehicle_local.cpp) found on a lane shifted sideways by `shift`.
    struct LaneProbe {
        float hard = 1e30f; // free way before the footprint touches something
        float soft = 1e30f; // free way before it comes within the comfortable margin of something
    };
    LaneProbe probe_lane(const Mover& m, const LanePath& lane, float shift, float reach, bool traffic_too,
                         const std::vector<ObjectId>& touched) const;
    // The sideways shift of the lane that keeps the vehicle clear of what it would touch, within
    // [-left, right] of the lane; sets m.lane_target / m.lane_free.
    void choose_lane_shift(Mover& m, const LanePath& lane, float left, float right, bool traffic_too);
    // A step into a kerb, wall or prop corner: the nearest heading or small sideways slide that is
    // free. False if there is none.
    bool slide_step(const Mover& m, Vec3 pos, float& heading, Vec3& next, float direction, float max_turn) const;
    // Who goes first when two vehicles are in each other's way (higher wins).
    int drive_priority(const Mover& m) const;
    Gap gap_ahead(const Mover& m, const LanePath* lane = nullptr) const;
    float street_block_penalty(Vec3 from, Vec3 to, float half_width, ObjectId ignore) const;
    // Check the whole motion, including the tail swinging out in a turn.
    bool collides(const Mover& m, Vec3 from, Vec3 to, float heading, ObjectId* hit_by = nullptr) const;
    template <typename Fn> void for_each_vehicle_near(Vec3 p, Fn&& fn) const;
    // True if no vehicle comes the other way within `distance` ahead on the road of `m`.
    bool oncoming_clear(const Mover& m, float distance, float half_width, ObjectId ignore) const;
    // Places a vehicle on the ground at `pos` facing `heading`: height and tilt from the
    // surface under its wheels (`road_z`: the street's height there, NaN off the streets).
    void set_on_ground(Mover& m, Vec3 pos, float heading, float road_z, float road_slope);
    void build_vehicle_index();
    // Traffic (SimSetup::traffic).
    struct Spawner {
        std::string name; // the spawn point's
        bool enabled = true;
        std::uint32_t path = 0;
        bool vehicles = false;
        float interval = 0, limit = 0;
        std::vector<model::MapSpawnChoice> choices;
        float total_weight = 0;
        float timer = 0; // seconds to the next spawn
        std::uint32_t alive = 0;
        bool made = false, removed = false; // as MapPath; a made one runs without NPC traffic too
    };
    static constexpr std::uint32_t kNoSpawner = 0xffffffffu; // of traffic the map placed
    struct TrafficObject {
        ObjectId id;
        std::uint32_t spawner = 0;
        std::string prototype;
    };
    void build_spawners(const model::Map& map);
    void hide_event_layouts(const model::Map& map, const std::vector<ObjectId>& ids);
    void reset_accident(AccidentScene scene);
    ObjectId start_breakdown(const model::FreeplayEventDef& def);
    ObjectId start_accident(const model::FreeplayEventDef& def);
    bool accident_finished(const AccidentScene& scene, bool& success);

    void set_path_lanes(std::vector<Waypoint>& route) const;
    void run_spawners();
    void retire_traffic();
    // A police roadblock holds `m`, or a vehicle somewhere ahead in the queue it waits in.
    bool held_by_roadblock(const Mover& m) const;
    float random01();
    MoverParams vehicle_params(const std::string& prototype) const;
    std::vector<Spawner> spawners_;
    std::vector<TrafficObject> traffic_;
    // Vehicles and persons that commands made (not traffic), oldest first.
    std::vector<ObjectId> created_;
    std::unordered_set<std::string> requested_prototypes_; // load_prototype was asked
    std::uint64_t rng_ = 1;
    // Violence: sight lines of this scan interval (key: from << 32 | to), and the things a shot's
    // ray meets (violence.cpp). Neither is game state.
    mutable std::unordered_map<std::uint64_t, bool> sight_cache_;
    mutable std::uint64_t sight_epoch_ = ~std::uint64_t{0};
    struct ShotCandidate {
        float t = 0, lateral = 0;
        std::uint32_t slot = 0;
    };
    std::vector<ShotCandidate> shot_scratch_;
    std::vector<ObjectId> stuck_scratch_;

    static constexpr std::uint32_t kNoJunction = 0xffffffffu;
    void build_junctions(const model::Map& map);
    // The junction whose centre is within `radius_share` of its radius from p, if any.
    std::uint32_t junction_at(Vec3 p, float radius_share) const;
    // Speed limit from the junctions ahead: one vehicle at a time in each.
    // `waits`: it stands there by the rules of the road.
    float junction_limit(Mover& m, Vec3 pos, float free_ahead, bool& waits);
    // Road rules (road_rules.cpp).
    static constexpr float kJunctionReach = 3000; // the largest radius
    void add_junction(Junction j);
    void build_road_rules(const model::Map& map);
    bool goes_before(const Junction& j, const JunctionEntry& other, const JunctionEntry& me) const;
    float ruled_junction_limit(Mover& m, Vec3 pos, float free_ahead, std::uint32_t index, bool& waits);
    float crossing_limit(Mover& m, Vec3 pos, bool& waits);
    void update_crossings();
    float red_left(std::uint32_t node, std::int32_t group) const;
    bool waits_at_kerb(const Mover& m, Vec3 pos) const;
    std::vector<RoadCrossing> crossings_;
    bool has_road_rules_ = false, left_hand_ = false;
    std::int32_t junction_reach_ = 1; // cells around a point to look for junctions in

    bool set_rule(std::string_view name, float value); // false: unknown name or bad value
    void apply_rules();                                // refreshes the parts' copies of rules
    std::map<std::size_t, float> rule_baseline_;       // rule index to its value before a change
    SimSetup setup_;
    float dt_ = 0.05f;      // the step the code now running takes: the tick, or longer for a lower LOD tier
    float base_dt_ = 0.05f; // the tick (1 / tick rate)
    World world_;
    NavGrid grid_;
    NavMesh nav_mesh_;
    std::unordered_set<std::uint64_t> interior_houses_; // open houses with walkable interior meshes
    std::shared_ptr<class WalkBatch> walk_batch_;
    std::unique_ptr<NavMeshScratch> nav_scratch_;
    RoadGraph roads_;
    std::vector<std::uint32_t> evasion_rank_; // static street topology, computed on first escape
    std::vector<std::uint32_t> evasion_knot_;       // per road node: the junction it belongs to
    std::vector<std::uint32_t> evasion_knot_first_; // per junction: its first node in evasion_knot_nodes_
    std::vector<std::uint32_t> evasion_knot_nodes_;
    model::Heightfield terrain_;
    std::vector<MapPath> paths_;
    std::vector<CommandMessage> pending_, applying_;
    std::string rejection_;
    // Keeps the reason of a refusal among events_ from `first_event` on, for take_rejection().
    void note_refusal(std::size_t first_event);
    std::map<std::pair<ObjectId, std::string>, double> moving_doors_;
    std::vector<Event> events_, early_events_; // early: from execute() between ticks
    int execute_depth_ = 0;
    FireSystem fire_;
    PhysicsSystem physics_;
    PhysicsEvents physics_events_;
    struct SceneryBox {
        std::uint32_t handle = 0; // PhysicsSystem::add_static_boxes
        std::uint32_t users = 0;  // bodies near it
    };
    VehicleBodyRules body_rules_;
    std::vector<VehicleBody> bodies_;               // sorted by id
    struct BridgeDecks {
        std::uint32_t handle = 0;  // PhysicsSystem::add_static_mesh, 0: the map has no bridges
        std::vector<float> top;    // per cell of the walk grid: the surface at its centre, NaN: none
        std::vector<bool> raised;  // per cell: the surface is above the terrain
    };
    std::optional<BridgeDecks> bridge_decks_;
    std::map<std::uint32_t, SceneryBox> scenery_;   // by the obstacle's index in static_obstacles_
    std::vector<VehicleDents> dents_;               // sorted by id
    std::vector<model::SceneDef> scenes_;
    std::vector<SceneState> scene_runs_;    // one per vehicle, in the order first joined
    std::vector<VehicleParts> scene_parts_; // sorted by id
    std::vector<std::pair<ObjectId, std::string>> scenes_done_;
    std::vector<FireEvent> fire_events_;
    void take_fire_events();
    PersonSystem persons_;
    std::vector<PersonEvent> person_events_;
    void take_person_events();
    void add_person(ObjectId id, const std::string& prototype, const model::PersonTraits* traits, bool squad);
    // Puts down the person `carrier` carries, in front of it.
    void drop_carried(Mover& carrier);
    // Puts `person` into a transport place of `v` (the caller checked there is room).
    void put_in_transport(Mover& v, ObjectId person);
    void return_getaway_car(FreeplayState::HostageScene& scene);
    bool approach_stalled(Vec3 at, Vec3& progress, double& progress_at) const;
    bool reserved_vehicle(ObjectId vehicle) const; // a free play scene is using it
    // Where a person held by `officer` stands.
    Vec3 hold_point(const Mover& officer) const;
    // The officer lets go of the person it holds; `free_person` ends the arrest too.
    void release_led(Mover& officer, bool free_person);
    // Arrests (struggle.cpp): the action, the resisting, and once per tick the held people, those
    // taken hold of, and those who gave up.
    bool apply_arrest(const CommandMessage& message);
    void arrest_step(Mover& m, Action& a);
    ArrestOutcome roll_resistance(PersonState& suspect, const Action& a);
    void arrest_failed(Mover& officer, ObjectId suspect, ArrestFail why);
    // An officer going down drops its arrest: ArrestFailed (OfficerDown) for the suspect.
    void arrest_interrupted(const Mover& officer);
    void update_struggles();
    void write_struggles(Snapshot& out) const;
    // Move keeps the action (sustained.cpp; docs/sim.md "Move keeps the action").
    static bool sustainable(Action::Type type);
    static bool walking_action(Action::Type type);
    // Before a MoveTo or MoveWithHose of `m` is queued with `insert`: a player's move
    // (`keep`) takes a running sustainable action along; any other new list ends it.
    void prepare_move(Mover& m, bool keep, ActionInsert insert);
    // The kept action ends (PostAction or AbortAction to the mission, an ActionFinished event).
    void end_sustained(Mover& m, bool success);
    // The queue ran empty: the kept action comes back to the front if it can go on from here.
    void resume_sustained(Mover& m);
    void sustained_step(Mover& m);
    // Fleeing, calming down, walking back to the standard path (once per tick).
    void update_behaviour();
    void start_flight(PersonState& p, Mover& m);
    void calm_down(PersonState& p, Mover& m);
    void apply_behaviour(const cmd::SetPersonBehaviour& c);
    // Gangsters, crowds and active shooters (gangsters.cpp, crowds.cpp).
    void apply_crowd(const cmd::SetCrowd& c);
    void update_gangsters();
    void gangster_step(PersonState& p, Mover& m, GangsterMemory& mem, std::uint64_t every);
    void shooter_step(ActiveShooter& s, std::uint64_t every);
    void update_crowds();
    void set_active_shooter(PersonState& p, Mover* m, bool on, float radius);
    void give_crowd_sign(ObjectId person, std::uint32_t sign);
    void release_crowd_sign(ObjectId person);
    void order_riot(ObjectId person, RiotKind kind);
    void make_rioter(ObjectId person, RiotKind kind);
    void calm_rioter(ObjectId person);
    void join_crowd(Crowd& c, ObjectId person);
    void leave_crowds(ObjectId person);
    // Pushes an attack unless one is under way: before what the person does, so a walk resumes.
    void engage(Mover& m, const Action& attack, bool retarget = false);
    // The free play director's demonstrations, riot mobs, brawls, rowdies, gunmen (crowds.cpp):
    // true if it made the event (target and pos set), false for another event type.
    bool spawn_gang_event(const model::FreeplayEventDef& def, ObjectId& target, Vec3& pos);
    void update_freeplay_crowds();
    // Civilians near `at` flee from it (shots, attacking gangsters); `range` from `at`.
    void scare_civilians(Vec3 at, float range, ObjectId source);
    NpcState npc_;
    Vec3 flee_danger(const PersonState& p, Vec3 pos, float heading) const;
    std::optional<Vec3> safe_spot(const Mover& m, Vec3 pos, Vec3 danger, float range) const;
    std::optional<std::uint32_t> find_path_index(const std::string& name, std::uint32_t id = 0) const;
    void heal_step(Mover& m, Action& a);
    void rescue_from_water(PersonState& person);
    void lift_step(Mover& m, Action& a);
    void call_dog_step(Mover& m, Action& a);
    bool dog_is_free(ObjectId dog) const;
    bool may_call_dog(PlayerId player, ObjectId dog) const;
    ObjectId nearest_free_dog(Vec3 from, PlayerId caller) const;
    // Police and carrying orders (Action::Type::Order; orders.cpp).
    bool start_order(Mover& m, Action& a);
    // Towing and carrying (orders.cpp): loads on vehicles, dragged objects, train waggons.
    void follow_tow();
    void couple_waggon(const cmd::SetTrainWaggon& c);
    bool attach_load(Mover& carrier, ObjectId load);
    void detach_load(Mover& carrier, ObjectId load, Vec3 spot);
    bool is_transporter(ObjectId id) const;
    void order_step(Mover& m, Action& a);
    // Pursuits (pursuit.cpp).
    void update_pursuits();
    void pursue_step(Mover& m, Action& a);
    void evade_step(Mover& m, Action& a);
    void plan_chase(Mover& m, Action& a, Vec3 to);
    void plan_evasion(Mover& m);
    bool hit_strip(const Mover& car) const;
    void stop_getaway(Mover& m);
    void bail_out(Mover& m);
    std::unordered_map<std::uint32_t, std::vector<Vec3>> trails_; // by quarry id
    std::vector<ObjectId> hunters_;                               // the vehicles pursuing this tick
    bool can_auto_extinguish(const Mover& m) const;
    void auto_extinguish(Mover& m);
    void extinguish_step(Mover& m, Action& a);
    std::uint64_t tick_ = 0;
    double time_of_day_ = 0; // seconds since midnight [0, 86400)
    float day_speed_ = 1;    // clock seconds per sim second, overridden by freeplay or scripts
    std::optional<model::DayCycle> day_cycle_;
    float game_speed_ = 1;
    std::int32_t money_ = 0;
    // Free play's fleet (fleet.cpp) and the vehicles sent in from it, with their unit (a vehicle
    // that left the game no longer counts, and its entry is dropped at the next fleet command).
    Fleet fleet_;
    std::vector<std::pair<ObjectId, std::string>> fleet_links_;
    std::uint64_t fleet_version_ = 0; // grows when fleet_ changes
    std::vector<std::string> unit_ids_;
    struct ProfileMod {
        std::string id;
        std::uint64_t changes = 0;
    };
    std::vector<ProfileMod> profile_mods_;
    mutable std::shared_ptr<const Fleet> fleet_view_; // the last snapshot's
    mutable std::uint64_t fleet_view_version_ = 0;
    std::optional<float> camera_min_z_, camera_max_z_;
    bool objects_selectable_ = true;
    // Prototype path (as the world stores it) -> its unit type, for is_player_unit without
    // lowering the path every snapshot.
    mutable std::unordered_map<std::string, std::int32_t> unit_type_cache_;
    std::map<std::uint32_t, std::array<std::vector<ObjectId>, kGroupCount>> groups_; // by player
    TickStats stats_;
    DrivingStats driving_stats_;
    LodMap lod_map_;
    LodStats lod_stats_; // what the last refresh found
    bool lod_active_ = false;       // some interest exists and LOD is on
    std::uint64_t lod_refreshed_ = 0; // tick of the last refresh (+1)
    ObjectId watched_;
    ObjectId traced_; // the debug view's unit; not game state
    std::vector<PathPlan> traced_plans_;
    std::uint32_t plan_serial_ = 0;
    ObstacleSet static_obstacles_; // buildings and solid props, as vehicles meet them
    ObstacleSet standing_;         // scratch of detour()
    std::vector<std::uint32_t> expanded_; // scratch: what a traced search expanded
    mutable bool fire_params_requested_ = false;

    RoadSearch road_search_;
    GridSearchScratch grid_scratch_;
    std::vector<Vec3> walk_points_;
    std::vector<Vec3> stand_spots_; // free_stand_spot: where people near the target stand or go
    std::vector<Vec3> walk_batch_spots_;

    // Vehicles by area, rebuilt every tick (cell, mover index), for following distance.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> vehicle_cells_;
    // People by area in the same way, so walkers can step past each other.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> people_cells_;
    // Where a walker at `pos` must head instead of its route point, to get round a vehicle.
    bool walk_clear(const Mover& m, Vec3 from, Vec3 to) const;
    std::optional<Vec3> walk_aim(Mover& m, Vec3 pos);
    // `next`, a walker's next place, moved sideways off a person it would walk through.
    Vec3 past_people(const Mover& m, Vec3 pos, Vec3 next) const;
    // `next` moved out of the vehicles a walker from `from` would overlap.
    Vec3 outside_vehicles(const Mover& m, Vec3 from, Vec3 next) const;

    std::vector<Junction> junctions_;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> junction_cells_; // (cell, junction)
    CommandHandler command_handler_;
    TimerHandler timer_handler_;
    std::vector<std::uint32_t> due_timers_; // scratch of run_timers()
    CustomActionHandler custom_action_handler_;
    std::vector<CustomActionRecord> custom_actions_; // in the order pushed
    EventHandler event_handler_;
    UiHandler ui_handler_;
    CalloutTable callouts_;
    CalloutHandler callout_handler_;
    std::vector<QueryHit> callout_hits_; // scratch of run_callouts()
    std::vector<double> callout_weights_;
    std::vector<std::uint32_t> callout_ids_;
    std::vector<ObjectId> callout_linked_;
    bool menu_pause_ = false; // cmd::SetMenuPause
    double next_callout_list_ = 0;
    std::vector<WidgetInput> pending_ui_; // clicks applied this tick
    std::vector<std::pair<std::string, ObjectId>> area_occupants_; // sorted (area_name, object_id)
    FreeplayState freeplay_;
    std::vector<QueryHit> incident_hits_; // reused by sequential director queries
    std::vector<ObjectId> train_contacts_;
    Weather weather_;
    // cmd::SetLook (simulation_look.cpp).
    bool apply_look(const CommandMessage& msg);
    std::vector<model::LookOverride> look_overrides_; // by parameter
    // cmd::SetWeatherTarget (simulation_weather.cpp).
    bool apply_weather(const CommandMessage& msg);
    // Every tick: the values blend, the ground gets wet or dries, firefighting water lands.
    void update_weather();
    // Snow on vehicle roofs: grows while a vehicle stands still in snow, melts when it drives or burns.
    void update_vehicle_snow(float dt);
    void write_vehicle_snow(Snapshot& out) const;
    std::unordered_map<std::uint32_t, VehicleSnowState> vehicle_snow_; // by object id
    float vehicle_snow_clock_ = 0;
    // The weather's wind is the fire model's wind: pass it on when it changed.
    void sync_wind();
    void init_weather(float min_x, float min_y, float max_x, float max_y, const WeatherValues& start);
    bool apply_freeplay(const CommandMessage& msg);
    float freeplay_chaos_rating(const model::FreeplayRatingWeights& w) const;
    void update_freeplay();
    std::int32_t announce_freeplay_event(const model::FreeplayEventDef& def, ObjectId target, Vec3 pos);
    bool available_getaway(const Mover& m, bool parked) const;
    void start_vehicle_crime(const model::FreeplayEventDef& def);
    void update_car_theft();
    void dispatch_getaway(const model::FreeplayEventDef& def, ObjectId car, ObjectId driver,
                          std::uint32_t path, std::optional<std::uint32_t> foot_path);
    bool getaway_finished(FreeplayState::Getaway& scene, bool& success);
    void start_earthquake(const model::FreeplayEventDef& def);
    void update_earthquake();
    bool earthquake_finished(bool& success);
    void start_electric_shock(const model::FreeplayEventDef& def);
    bool update_electric_shock(bool& success);
    void disarm_electrical_box();
    bool disaster_patients_pending(const std::vector<ObjectId>& people, double& fail_at) const;
    void start_hail(const model::FreeplayEventDef& def);
    void update_hail();
    bool hail_finished(bool& success);
    ObjectId explosion_marker(bool gas);
    bool ignite_charge(ObjectId marker);
    ObjectId nearby_civilian(Vec3 centre, float radius);
    void start_explosion(const model::FreeplayEventDef& def);
    bool try_patient_or_fire_call(const model::FreeplayEventDef& def);
    bool patient_call_finished(FreeplayState::PatientCall& call, bool& success);
    void start_water_rescue(const model::FreeplayEventDef& def);
    void update_water_approach();
    void start_window_rescue(const model::FreeplayEventDef& def);
    void negotiate_window_rescue(ObjectId house);
    void close_window_rescue();
    bool rescue_finished(const ActiveFreeplayEvent& event, bool& success);
    void start_track_rescue(const model::FreeplayEventDef& def);
    void update_track_approach();
    void init_freeplay_trains();
    void update_freeplay_trains();
    void bind_rail_crossings();
    void update_rail_gates(FreeplayState::Train& train, bool running);
    void start_crossing_failure(const model::FreeplayEventDef& def);
    FreeplayState::RailCrossing* failed_crossing(ObjectId arm);
    void restore_crossing(FreeplayState::RailCrossing& crossing);
    std::optional<Vec3> gate_centre(const FreeplayState::RailGate& gate) const;
    float rail_stop_ahead(Vec3 nose, Vec3 forward, float reach) const;
    bool waits_at_crossing(const Mover& m, std::optional<Vec3> entering = {}) const;
    void negotiate_track_rescue(ObjectId person);
    bool track_rescue_finished(bool& success);
    void close_track_rescue();
    bool event_civilian(ObjectId id, ObjectId house = {}) const;
    void start_hostage_taking(const model::FreeplayEventDef& def);
    void update_hostage_entry(std::optional<FreeplayState::HostageScene>& pending);
    void release_hostages(FreeplayState::HostageScene& scene);
    void negotiate_hostages(ObjectId house);
    bool standoff_finished(FreeplayState::HostageScene& scene, bool& success);
    bool remove_dead_after_delay(ObjectId suspect, double& fail_at);
    void start_getaway_route(std::int32_t event, ObjectId car, ObjectId driver, std::uint32_t path,
                             std::optional<std::uint32_t> foot_path);
    void start_pickpocket(const model::FreeplayEventDef& def);
    void update_pickpocket();
    ObjectId start_shoplifting(const model::FreeplayEventDef& def, Vec3& pos);
    std::optional<std::uint32_t> nearest_event_path(Vec3 pos, std::string_view prefix,
                                                    float max_distance, bool strict = false) const;
    void start_thief_escape(ObjectId suspect, GangsterBehaviour behaviour,
                            std::optional<std::uint32_t> path);
    void update_climate(const model::FreeplayParams& params);
    void update_cleanup(const model::FreeplayParams& params);
    // The <timezones> factor of the time of day for a tag ("vehicletraffic"), else 1.
    float freeplay_time_factor(const char* tag) const;
    void spawn_freeplay_event(const model::FreeplayEventDef& def);

    struct MapTrigger {
        std::string name;
        std::vector<Vec3> polygon;
        bool active = true;
        std::string target;
        std::uint32_t filter = 6; // people and vehicles for maps without a filter
        std::optional<Aabb> bounds;
    };
    std::vector<MapTrigger> triggers_;
    bool overlaps_trigger(std::uint32_t slot, const MapTrigger& trigger) const;
    std::vector<model::MapCondition> conditions_;
    std::string default_message_group_;
    // Reply groups by folded name, with the lines their people answer with.
    std::unordered_map<std::string, std::vector<std::string>> reply_groups_;
    void show_reply(const PersonState& person, ObjectId asker);
    void refresh_witness(PersonState& person) const;
    model::LegacyMapScoring legacy_scoring_;
    bool condition_met(const model::MapCondition& condition) const;
    void check_conditions();
    // Simulation-thread candidate lists. Never cache the answer to a predicate:
    // actions and script commands can change it several times in one tick.
    struct MissionCatalog {
        std::uint64_t revision = 0;
        std::size_t prototypes = 0;
        struct Defaults {
            std::uint64_t stamp = 0;
            std::uint32_t flags = 0;
            bool hydrant = false;
        };
        std::vector<Defaults> defaults;
        std::vector<std::uint32_t> vehicles, houses, open_houses, objects, hydrants;
    };
    mutable MissionCatalog mission_catalog_;
    void refresh_mission_catalog() const;
    std::int32_t count_mission(std::string_view name, bool positive_only) const;
    MissionState mission_;
    MissionHandler mission_handler_;
    int call_mission(const MissionCall& call);
    std::array<std::uint32_t, static_cast<std::size_t>(MissionCall::Kind::CameraTransitionFinished) + 1>
        mission_calls_made_{};
    std::vector<MissionCall> mission_calls_;
    bool apply_mission(const CommandMessage& msg);
    model::ScriptAudio script_audio_;
    PlayerId camera_target_ = kNoPlayer;
    bool apply_presentation(const CommandMessage& msg);
    void update_script_camera();
    void release_script_camera(PlayerView& view);
    void end_cutscene_cameras(); // the mission's cut-scene is over for every player
    bool mission_running() const;
    void queue_mission_call(MissionCall call);
    MissionCall action_call(MissionCall::Kind kind, const Mover& m, const Action& a) const;
    void queue_action_call(MissionCall::Kind kind, const Mover& m, const Action& a);
    void dispatch_mission_calls();
    void resolve_explosions();
    void mission_pre_actions();
    void mission_events();
    std::map<ObjectId, cmd::ContaminationArea> contamination_areas_;
    std::vector<QueryHit> exposure_hits_;
    std::map<ObjectId, float> decontamination_elapsed_;
    void expose(ObjectId person, cmd::ContaminationKind kind);
    void expose_nearby(const cmd::ContaminationArea& area);
    void update_contamination();
    void update_decontamination();
    bool is_dekon(ObjectId vehicle) const;
    bool board_dekon(Mover& vehicle, Mover& entrant, const PersonState& person);
    void contamination_step(Mover& emitter, const Action& action);
    void update_idle_doctors();
    void begin_mission_tick();
    void update_mission();
    void update_trigger_events();
    bool touches_polygon(std::uint32_t slot, const std::vector<Vec3>& polygon) const;
    static bool point_in_area(const std::vector<Vec3>& polygon, Vec3 point);

    // Last: their threads read the members above, and are waited for before those go.
    std::uint32_t plan_job_serial_ = 0;
    std::vector<PlanJob> plan_jobs_;
    std::shared_ptr<RouteWorker> route_worker_;
};

} // namespace oe::sim
