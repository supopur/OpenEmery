#pragma once
// Script-less freeplay director and active event tracking (docs/sim.md "Freeplay").

#include "oe/model/freeplay.hpp"
#include "oe/model/person.hpp"
#include "oe/sim/world.hpp"
#include "oe/sim/ids.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace oe::sim {

// std::uniform_*_distribution gives different numbers on libc++, libstdc++ and MSVC; the
// engines of std::mt19937 do not. Map the raw output ourselves so a seed means the same
// everywhere. Shared by the director and the script callouts (callouts.hpp).
inline double rng_unit(std::mt19937& rng) {
    return static_cast<double>(rng()) / 4294967296.0; // [0, 1)
}
inline std::size_t rng_index(std::mt19937& rng, std::size_t count) {
    return std::min(count - 1, static_cast<std::size_t>(rng_unit(rng) * static_cast<double>(count)));
}
// An index picked by its weight (all >= 0, their sum > 0; `weights` not empty).
inline std::size_t rng_weighted(std::mt19937& rng, std::span<const double> weights) {
    double total = 0;
    for (const double w : weights) {
        total += w;
    }
    double r = rng_unit(rng) * total;
    for (std::size_t i = 0; i < weights.size(); ++i) {
        r -= weights[i];
        if (r <= 0.0 && weights[i] > 0) {
            return i;
        }
    }
    return weights.size() - 1;
}

struct ActiveFreeplayEvent {
    std::int32_t id = 0;
    std::string key;
    Vec3 position;
    std::string type;
    ObjectId target; // primary world object for auto-completion; kNoObject for script ShowEvent
    std::int32_t worth = 0;
    bool operator==(const ActiveFreeplayEvent&) const = default;
};

// A task of the free play as the messages panel lists it (docs/legacy/ui.md "Messages panel"):
// an event from its start, kept after it is over with its points and state.
enum class TaskState : std::uint8_t { Open, Complete, Failed };
struct FreeplayTask {
    std::int32_t id = 0; // ActiveFreeplayEvent::id
    std::string type;    // the event's name ("EFPEventCivilcarDefect"); empty for a script's ShowEvent
    std::string key;     // its text (a string table id or a text), what the ticker showed
    double started = 0;  // the time of day it began, seconds after midnight
    std::int32_t points = 0; // what finishing it gave (negative: what failing it cost)
    TaskState state = TaskState::Open;
    // Where it happens, for the camera when the player clicks its row: the event's place, and its
    // main object (the casualty, the burning car) when it has one; kNoObject for a script's.
    Vec3 position;
    ObjectId target;
    bool operator==(const FreeplayTask&) const = default;
};
using FreeplayTaskList = std::vector<FreeplayTask>;
// The tasks kept: past this the oldest that is over is dropped (**unknown** whether the
// original keeps them all).
inline constexpr std::size_t kKeptTasks = 64;

// The free play weather as clients see it: the state the mode's <climate> is in or changing
// to, over `change_seconds`. An empty name: no weather is modelled.
struct WeatherState {
    std::string name;
    float fog = 0;
    float fog_red = 1, fog_green = 1, fog_blue = 1;
    float rain = 0;
    float storm = 0;
    float storm_speed = 0;
    float flash = 0;
    float change_seconds = 0;
    bool hail = false;
    double flash_until = 0;
    bool operator==(const WeatherState&) const = default;
};

struct AccidentScene {
    struct Wreck {
        ObjectId id;
        std::string linked_person;
        std::uint32_t flags;
    };
    // Keep only the initial placement, never a mover's running orders or a patient's
    // changing life. The current id changes each time a recovered object is replaced.
    struct Placement {
        ObjectId current;
        World::ObjectSpec spec;
        MoverParams params;
        std::optional<model::PersonTraits> traits;
        bool blocked_person = false;
    };
    std::string key;
    std::vector<Placement> placements;
    ObjectId primary;
    std::vector<Wreck> wrecks;
    std::vector<ObjectId> people;
    std::vector<ObjectId> props;
};

struct FreeplayState {
    std::map<std::string, AccidentScene> layouts; // available, by map suffix (including leading zeros)
    std::map<std::int32_t, AccidentScene> accidents; // active, by event id
    // Fires saved on hidden incident props start on the first reveal, not at map load.
    std::map<ObjectId, std::vector<FireId>> pending_fires;
    // One placement check per patient after scripts finish staging this tick's incidents.
    // True for a known accident or extraction; otherwise require an overlapping wreck.
    std::map<ObjectId, bool> casualty_placements;
    struct Breakdown {
        std::optional<double> explode_at; // simulation time, disarmed by suppression or explosion
        bool recovered = false;           // the tow vehicle reached base with this load
    };
    std::map<ObjectId, Breakdown> breakdowns;
    std::set<ObjectId> wrecks; // reserved for recovery while a call is open
    // The dispatcher hears of a pickpocket only after the approach and turn.
    struct Pickpocket {
        ObjectId suspect, victim;
        model::FreeplayEventDef definition;
        double deadline;
        std::uint64_t action = 0;
        bool turning = false;
    };
    std::optional<Pickpocket> pickpocket;
    struct CarTheft {
        ObjectId car, thief;
        model::FreeplayEventDef definition;
        std::uint32_t path, seats;
        std::uint64_t boarding;
        double deadline;
    };
    std::optional<CarTheft> car_theft;
    struct TheftParking {
        World::ObjectSpec spec;
        MoverParams params;
        std::uint32_t seats = 0;
        double restore_at = -1;
    };
    std::map<ObjectId, TheftParking> theft_parking;
    std::set<ObjectId> temporary_people; // only actors generated for a single call
    struct Getaway {
        ObjectId car, driver;
        std::optional<std::uint32_t> foot_path; // only amok drivers have a designated exit
        std::uint64_t route; // serial of this scene's driving or pedestrian escape order
        bool captured = false;
        bool on_foot = false;
        std::vector<ObjectId> casualties;
        double fail_at = -1;
    };
    std::map<std::int32_t, Getaway> getaways;
    struct TrackRescue {
        ObjectId person;
        std::uint32_t path;
        std::uint64_t approach;
        model::FreeplayEventDef definition;
        std::int32_t previous_behaviour;
        std::int32_t event = 0; // zero during the walk to the rails
        double leave_at = 0;
        Vec3 progress{};          // where the walker last got somewhere, and when
        double progress_at = -1;  // negative: not watched yet
    };
    std::optional<TrackRescue> track;
    struct WaterRescue {
        ObjectId person;
        Vec3 landing;
        std::uint64_t approach;
        model::FreeplayEventDef definition;
        std::int32_t event = 0;
        double fail_at = -1;
        Vec3 progress{};
        double progress_at = -1;
        bool jumping = false;
    };
    std::optional<WaterRescue> water;
    bool reserved_for_rescue(ObjectId person) const {
        return (window && window->person == person) || (track && track->person == person) ||
               (water && water->person == person) ||
               (pickpocket && (pickpocket->suspect == person || pickpocket->victim == person)) ||
               (car_theft && car_theft->thief == person) ||
               (hostage_scene && hostage_scene->suspect == person) ||
               (bank_scene && bank_scene->suspect == person);
    }
    struct WindowRescue {
        ObjectId person, house;
        std::int32_t event;
        float chance, extension;
        double deadline;
        bool added_megaphone;
        double leave_at = 0, fail_at = -1;
    };
    std::optional<WindowRescue> window;
    std::vector<ObjectId> window_markers;
    struct RailGate {
        ObjectId arm, lamp;
        std::optional<std::uint32_t> area;
        std::optional<Vec3> centre;
        std::string terrain;
        bool closed = false;
    };
    struct RailCrossing {
        RailGate sides[2];
        std::vector<std::size_t> triggers;
        std::int32_t event = 0;
        bool repaired = false;
    };
    struct Train {
        std::uint32_t path = 0;
        std::vector<ObjectId> cars; // first placement leads
        std::vector<RailCrossing> crossings;
        Vec3 exit;
        std::uint64_t run = 0; // serial of this departure's path action
        std::uint64_t stopped = 0;
    };
    std::vector<Train> trains;
    std::mt19937 rng{1};
    double last_event_time = 0.0;
    float next_min_gap = 0.0f;
    double last_finish_time = 0.0;
    bool attempted_event = false;
    unsigned open_limit = 1; // 1, 2, 3, then unrestricted
    std::int32_t next_event_id = 1;
    float event_frequency_factor = 1.0f;
    std::int32_t score = 0;
    std::vector<ActiveFreeplayEvent> active_events;
    FreeplayTaskList tasks;
    // A copy of `tasks` for snapshots, made again when they change.
    std::shared_ptr<const FreeplayTaskList> tasks_view = std::make_shared<const FreeplayTaskList>();
    bool over = false; // a challenge is lost
    WeatherState weather;
    // Server-only interpolation. Clients already receive the atmosphere, live weather and sounds.
    struct ClimateBlend {
        float remaining = 0;
        float fog = 0;
        Vec3 color{1, 1, 1};
        bool fog_override = false;
        std::uint8_t startup_channels = 0;
        bool owns_snow = false;
        bool retry_sounds = false; // script sound table was full at the transition
        struct Loop {
            std::uint32_t id;
            bool fading_out;
        };
        std::vector<Loop> loops; // at most two incoming and two outgoing
    } climate_blend;
    double weather_until = 0.0;               // sim time of the next change
    std::map<ObjectId, double> cleanup_due;   // wrecks and bodies: when they may be removed
    // Casualty events: the people each director event must get rescued (by event id), who
    // left the map alive in a vehicle sent home, and who of them died (docs/sim.md
    // "Free play casualties"). Kept by the server only.
    struct TimedIncident {
        double due = 0;
        float interval = 0, radius = 0;
        ObjectId charge;
        float previous_resistance = 0;
        bool added_shootable = false;
    };
    std::map<std::int32_t, TimedIncident> incidents;
    struct Earthquake {
        model::FreeplayEventDef definition;
        int people_left = 0, fires_left = 0;
        double end = 0, next_person = 0, next_fire = 0;
        std::vector<ObjectId> people, buildings;
        std::int32_t event = 0;
        double fail_at = -1;
    };
    struct ElectricalBox {
        ObjectId box;
        std::int32_t event = 0;
        float radius = 0;
        double next_spark = 0, fail_at = -1;
        bool repaired = false;
        std::vector<ObjectId> patients;
    };
    std::optional<Earthquake> earthquake;
    std::optional<ElectricalBox> electrical;
    struct Hail {
        model::FreeplayEventDef definition;
        int people_left = 0, cars_left = 0;
        double next_person = 0, next_car = 0;
        std::vector<ObjectId> people, cars;
        std::int32_t event = 0; // announced on the first vehicle hit, or at the end of the storm
        double fail_at = -1;
    };
    std::optional<Hail> hail;
    double hail_until = 0;
    struct Hostage {
        ObjectId person;
        std::int32_t previous_behaviour = 0;
    };
    // What a confiscated police car was, to give it back.
    struct VehicleBefore {
        PlayerId owner = kNoPlayer;
        std::uint32_t seats = 0;
        std::int32_t role = 0;
        bool commandable = true, rifle = false, auto_shoot = false;
    };
    struct HostageScene {
        ObjectId suspect, house;
        model::FreeplayEventDef definition;
        double deadline = 0;
        std::uint64_t approach = 0, entry = 0;
        std::int32_t event = 0; // zero until the suspect has entered
        std::vector<Hostage> residents;
        bool added_megaphone = false;
        ObjectId getaway;
        VehicleBefore getaway_before{};
        std::uint64_t escape_route = 0;
        bool escaped = false;
        bool negotiated = false;
        double board_until = 0, retry_at = 0;
        double fail_at = -1;
    };
    std::optional<HostageScene> hostage_scene, bank_scene;
    struct PatientCall {
        ObjectId patient;
        ObjectId fire; // short circuits may need both medical and fire crews
        double fail_at = -1;
        bool blast_marker = false;
    };
    std::map<std::int32_t, PatientCall> patients;
    std::map<std::int32_t, std::vector<ObjectId>> flash_fires;
    std::map<std::int32_t, std::vector<ObjectId>> casualties;
    std::set<ObjectId> rescued;
    std::set<ObjectId> died;
    // Fires (by event id): which have been seen burning, and when each opened.
    // An event is over when its fire is out, never because it did not burn in the first place
    // (docs/sim.md "Free play calls close only when they are over"). Kept by the server only.
    std::set<std::int32_t> burn_seen;
    std::map<std::int32_t, double> opened;
    std::map<ObjectId, std::int32_t> failed_traffic_lights; // lamp -> event id

    void init(const model::FreeplayParams& params, std::uint32_t fallback_seed) {
        rng.seed(params.seed != 0 ? params.seed : (fallback_seed != 0 ? fallback_seed : 1u));
        event_frequency_factor = params.global_event_frequency_factor;
        last_event_time = 0.0;
        next_min_gap = 0.0f;
        last_finish_time = 0.0;
        attempted_event = false;
        open_limit = 1;
        next_event_id = 1;
        score = 0;
        active_events.clear();
        tasks.clear();
        tasks_view = std::make_shared<const FreeplayTaskList>();
        over = false;
        weather = {};
        weather_until = 0.0;
        cleanup_due.clear();
        theft_parking.clear();
        temporary_people.clear();
        layouts.clear();
        accidents.clear();
        casualty_placements.clear();
        wrecks.clear();
        breakdowns.clear();
        pickpocket.reset();
        car_theft.reset();
        getaways.clear();
        track.reset();
        water.reset();
        window.reset();
        window_markers.clear();
        trains.clear();
        incidents.clear();
        earthquake.reset();
        electrical.reset();
        hail.reset();
        hail_until = 0;
        patients.clear();
        flash_fires.clear();
        hostage_scene.reset();
        bank_scene.reset();
        casualties.clear();
        rescued.clear();
        died.clear();
        burn_seen.clear();
        opened.clear();
        failed_traffic_lights.clear();
    }
};

} // namespace oe::sim
