#pragma once
// Campaign mission state: objectives, named timers, countdown, world counters, cut-scene
// flags, the result and map triggers (docs/sim.md "Missions"). All state lives in
// Simulation and changes only through sim commands. Callbacks to the MissionScript are
// queued during a tick and handed out at fixed points of it.

#include "oe/sim/ids.hpp"
#include "oe/sim/vec.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace oe::sim {

struct MissionObjective {
    std::string key;
    std::string comment;
    std::string hint;
    bool accomplished = false;
    bool failed = false;
    bool operator==(const MissionObjective&) const = default;
};

struct MissionTimer {
    std::string name;
    float duration_seconds = 0.0f;
    std::uint64_t elapsed_ms = 0;
    std::uint64_t physics_start_ms = 0;
    std::uint64_t sampled_tick = 0;

    std::uint64_t duration_ms() const { return static_cast<std::uint64_t>(duration_seconds * 1000.f); }
    bool repeat = false;
    bool physics_clock = false;
    bool firing = false;
    bool paused = false;
    bool held_by_scene = false;
    PlayerId player{}; // preserve the initiating player for delayed script input

    bool suspended() const { return paused || held_by_scene; }
};

struct MissionScoring {
    float person_result = 1.0f;
    float things_result = 1.0f;
    float budget_result = 1.0f;
    float time_result = 1.0f;
    float efficiency = 1.0f;
};

struct MissionCountdown {
    bool active = false;
    bool paused = false;
    std::int32_t remaining_seconds = 0;
    std::uint32_t tick_accum = 0;
    Vec3 color{1.0f, 1.0f, 1.0f};
    bool operator==(const MissionCountdown&) const = default;
};

// Legacy MissionState: what the script's GetMissionState() returns.
enum class MissionResult : std::uint8_t { Running = 0, Succeeded = 1, Failed = 2 };
inline constexpr std::uint8_t kMissionResultCount = 3;

// What a view shows of the mission besides objectives and countdown.
struct MissionStatus {
    bool active = false; // a mission script runs
    MissionResult result = MissionResult::Running;
    bool cutscene = false;   // Mission::StartCutScene: the interface hides, input is not taken
    bool black_bars = false; // Mission::ShowBlackBars
    std::string fail_reason; // keys of the script (fail.xml, supervisor comments)
    std::string comment;
    float rating = 0;
    bool operator==(const MissionStatus&) const = default;
};

// The groups Mission::GetCounter counts casualties in.
enum class CasualtyGroup : std::uint8_t { Civilians, Squads, Gangsters, Animals };
inline constexpr std::size_t kCasualtyGroupCount = 4;

struct MissionState {
    MissionStatus status;
    std::vector<MissionObjective> objectives;
    bool had_objective = false; // one was ever added (IsDefaultLogicPositive)
    bool opening_cutscene = false; // started on the mission activation tick
    std::vector<MissionTimer> timers;
    std::optional<float> saved_speed;
    bool restore_height_limits = false;
    std::optional<float> saved_min_z, saved_max_z;
    MissionCountdown countdown;
    // Mission::IncCounter and SetCounter, by folded counter name: added to the live count.
    std::map<std::string, std::int32_t, std::less<>> counter_offsets;
    std::int32_t pickable_animals = 0; // last tick's recount, shared by mission and command queries
    // Running totals since the mission started ("Person injuries", "Civil deaths").
    std::array<std::int32_t, kCasualtyGroupCount> injuries{};
    std::array<std::int32_t, kCasualtyGroupCount> deaths{};
    std::uint32_t comment_ticks = 0;
    std::uint64_t started_tick = 0;
    bool update_on_pause = false; // Game::EnableUpdateMissionOnPause
    struct PoliceSignal {
        std::uint64_t serial = 0; // the officer's action
        std::uint64_t seen = 0;
        bool accepted = false;
    };
    std::map<std::pair<ObjectId, ObjectId>, PoliceSignal> police_signals;
    std::set<ObjectId> burning;   // objects OnStartBurning was raised for
};

// A call of the MissionScript the simulation asks for. Objects and names mean what the
// callback of the kind takes (docs/legacy/scripts.md "Mission callbacks").
struct MissionCall {
    enum class Kind : std::uint8_t {
        Update,         // every tick
        State,          // poll GetMissionState every running tick
        Timer,          // name, value (the timer's seconds)
        CountDownEnded,
        CheckMoveCollision, // object, params[0] is the one-based virtual area id
        Trigger,        // name, object
        StartBurning,   // object
        StopBurning,    // object
        FullBurned,     // object
        Explode,        // object
        PersonInjured,  // object
        PersonKilled,   // object
        ActionTag,      // name (the tag), object
        Hit,            // object (the victim), other (the attacker), position
        Collision,      // object, other
        PhysicsEvent,   // object
        PreAction,      // name (EAction...), object (the owner), params; may answer "skip"
        PostAction,     // the same
        AbortAction,    // the same
        PathFinished,   // name (the path), object
        SquadArrived,   // object (a person a player called)
        SquadVehicleArrived,
        BrowserOpened,  // params[0] is the service
        BrowserClicked, // params[0] is the vehicle type
        JumpToEntry,
        UnitSelected,   // object, returns 1 to refuse selection
        MissionLeft,    // object: it leaves the map (it is removed right after)
        Halt,           // object (officer), other (person or car), returns 1 to refuse
        RedirectVehicle, // object (officer), other (car), returns 1 to refuse
        HeliReachedFollowTarget, // object (helicopter), other (target)
        CameraTransitionFinished,
    };
    Kind kind = Kind::Update;
    PlayerId player; // UI callbacks run for the reporting client
    std::string name;
    mutable float value = 0.0f; // timer seconds, or writable Use duration during PreAction
    ObjectId object;
    ObjectId other;
    Vec3 position;
    // ActionCallback::Parameters of the action calls: [0] and [3] the target object's id
    // (0: none), [1] the person put somewhere, [2] the equipment.
    std::array<std::int32_t, 5> params{};
};

// PreAction: 1 skips this action, 2 clears the list. PostAction: 1 retains the completed action.
// Explode: 1 vetoes the blast.
using MissionHandler = std::function<int(const MissionCall&)>;

} // namespace oe::sim
