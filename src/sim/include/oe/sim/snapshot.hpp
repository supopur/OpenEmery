#pragma once
// State and events shared by the server, replication and presentation.

#include "oe/model/interface.hpp"
#include "oe/model/look.hpp"
#include "oe/model/script_view.hpp"
#include "oe/model/unit.hpp"
#include "oe/sim/aerial.hpp"
#include "oe/sim/callouts.hpp"
#include "oe/sim/commands.hpp"
#include "oe/sim/effects.hpp"
#include "oe/sim/fire.hpp"
#include "oe/sim/freeplay.hpp"
#include "oe/sim/gangsters.hpp"
#include "oe/sim/lights.hpp"
#include "oe/sim/lod.hpp"
#include "oe/sim/mission.hpp"
#include "oe/sim/hose.hpp"
#include "oe/sim/persons.hpp"
#include "oe/sim/physics.hpp"
#include "oe/sim/scene.hpp"
#include "oe/sim/script_presentation.hpp"
#include "oe/sim/sounds.hpp"
#include "oe/sim/vehicle_body.hpp"
#include "oe/sim/weather.hpp"
#include "oe/sim/world.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace oe::sim {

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
    kPoseSwimming = 1u << 12,
    kPoseDiver = 1u << 13,
    kPoseDrowning = 1u << 14,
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
    std::vector<ChildTransform> transforms{};
    bool operator==(const ChildStates&) const = default;
};

// A person who bleeds or lies in a puddle of blood (Snapshot::blood), for drawing.
struct BloodState {
    ObjectId id;
    float bleeding = 0;  // PersonState::bleeding: health per second, 0 none
    bool puddle = false; // PersonState::blood_puddle (scripts and map traits set it)
    bool operator==(const BloodState&) const = default;
};

// A contaminated person (Snapshot::contaminated): the icon, the cough and the lying pose.
struct ContaminationState {
    ObjectId id;
    std::uint8_t kinds = 0; // kContamAtomic | kContamChemical | kContamBiological
    bool operator==(const ContaminationState&) const = default;
};

// A decontamination vehicle at work (Snapshot::decontaminating), for its countdown bar and sound.
struct DecontaminationState {
    ObjectId vehicle;
    float left = 1; // share of the time still to go, 1..0
    bool operator==(const DecontaminationState&) const = default;
};

// A particle object the map or a script switched (cmd::SwitchParticles).
struct ParticleSwitch {
    ObjectId id;
    bool on = true;
    bool operator==(const ParticleSwitch&) const = default;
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
    std::vector<ContaminationState> contaminated;      // sorted by id
    std::vector<DecontaminationState> decontaminating; // sorted by vehicle
    std::vector<ParticleSwitch> particle_switches;     // sorted by id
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
    // The parts of the new interface a script set for this player (OEUI::ShowPart), or nothing
    // while the mods' own count.
    std::optional<model::InterfaceParts> interface_parts;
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
    // Entity indices in the map shared by server and client, sorted for delta replication.
    std::vector<std::uint32_t> inactive_liquids;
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


// Cost of the last tick.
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

} // namespace oe::sim
