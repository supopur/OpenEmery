#pragma once
// The freeplay callouts scripts write (`namespace OECallout`; docs/sim.md "Callouts"): their
// types, the running calls, what each has to do and what to remove afterwards. Part of the
// World, changed only by commands; Simulation::run_callouts (callouts.cpp) drives it and asks
// the script host to call the type's methods.

#include "oe/sim/ids.hpp"
#include "oe/sim/vec.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace oe::sim {

inline constexpr std::size_t kMaxCalloutTypes = 256;
inline constexpr std::size_t kMaxCallouts = 64;          // running at once
inline constexpr std::size_t kMaxCalloutObjectives = 64; // of one call
inline constexpr std::size_t kMaxCalloutObjects = 256;   // removed after one call
inline constexpr std::size_t kMaxCalloutName = 64;       // type, category and method owner
inline constexpr std::size_t kMaxCalloutText = 256;      // titles and task texts
inline constexpr std::size_t kMaxCalloutCategories = 64; // switched off or limited

// Setup: chosen, being made. Hidden: reported (in the callout list) but not to be seen.
// Revealed: to be seen. Arrived: a player's unit reached it. Ended.
enum class CalloutPhase : std::uint8_t { Setup, Hidden, Revealed, Arrived, Ended };
// The colour of a call in the list: grey, orange, red.
enum class CalloutUrgency : std::uint8_t { Handled, Active, Escalating };
inline constexpr std::uint8_t kCalloutUrgencyCount = 3;
// The methods of a callout type, all optional but OnSetup, which must give a place.
enum class CalloutMethod : std::uint8_t { OnSetup, OnSpawn, OnReveal, OnArrived, Process, OnEnd };
const char* callout_method_name(CalloutMethod method);
enum class ObjectiveKind : std::uint8_t { Task, Fire, Casualty, Rescue, Arrest };
inline constexpr std::uint8_t kObjectiveKindCount = 5;

// What cmd::SetCalloutRule changes: how random calls come.
enum class CalloutRule : std::uint8_t {
    Enabled,         // count: 0 or 1
    Interval,        // seconds between random calls: a .. b
    MaxActive,       // count
    CategoryEnabled, // name; count: 0 or 1
    CategoryLimit,   // name; count
    Weight,          // name: a type; a
    DropScript,      // script: forgets its types and calls (it is no longer loaded)
};
inline constexpr std::uint8_t kCalloutRuleCount = 7;

// What cmd::SetCallout changes of one call.
enum class CalloutValue : std::uint8_t {
    Place,         // position
    Target,        // object: the place follows it
    Title,         // text
    Worth,         // integer
    Hide,          // a: seconds until revealed (< 0: none); b: radius (0: none)
    ArrivalRadius, // a
    Reveal,
    End,           // integer: 1 success
    AddObject,     // object: the call's, as if its methods had made it
    KeepObject,    // object: never removed with the call
    RemoveSpawned, // a: seconds from now; integer: 1 only while no player's unit is near
    Escalation,    // integer: 0 off, 1 on; a: speed (1 normal)
    Urgency,       // integer: a CalloutUrgency, -1 the engine's
};
inline constexpr std::uint8_t kCalloutValueCount = 13;

struct CalloutType {
    std::uint32_t script = 0;
    std::string name; // the script object with the methods
    std::string category;
    float weight = 1;
    std::int32_t max_active = 1;
};

struct CalloutObjective {
    std::uint32_t id = 0;
    ObjectiveKind kind = ObjectiveKind::Task;
    ObjectId object;
    float radius = 0; // fire: around the object too
    std::string text;
    double added = 0; // sim time
    bool seen = false; // the thing to undo was there (burning, injured)
    bool done = false;
    bool failed = false;
};

// A call in the list every player sees (Snapshot::callouts).
struct CalloutInfo {
    std::uint32_t id = 0;
    std::string title;
    Vec3 place;
    double reported = 0; // sim time
    std::uint16_t casualties = 0; // hurt people linked to it
    std::uint16_t fires = 0;      // burning things linked to it
    CalloutUrgency urgency = CalloutUrgency::Active;
    bool revealed = false;
    bool operator==(const CalloutInfo&) const = default;
};
using CalloutList = std::vector<CalloutInfo>;

struct Callout {
    std::uint32_t id = 0;
    std::uint32_t script = 0;
    std::string type;
    std::string category;
    CalloutPhase phase = CalloutPhase::Setup;
    Vec3 place;
    bool has_place = false;
    ObjectId target;
    std::string title;
    std::int32_t worth = 0;
    bool hidden = false; // Hide was called
    float hide_delay = -1;
    float hide_radius = 0;
    bool reveal_asked = false;
    float arrival_radius = 1500;
    double started = 0;
    double reported = -1;
    double revealed_at = -1;
    double ended_at = 0;
    double next_process = 0;
    bool remove_asked = false; // RemoveSpawned
    bool remove_out_of_view = false;
    double remove_at = 0;
    bool escalate = true;
    float escalation_speed = 1;
    double next_escalation = 0;
    std::uint32_t escalations = 0;              // times it made things worse
    std::vector<std::pair<ObjectId, float>> drains; // hurt people and their own life drain
    std::vector<ObjectId> spread;               // fires the escalation started
    std::vector<ObjectId> hidden_objects;       // hidden until revealed
    std::int32_t urgency_override = -1;
    bool end_asked = false;
    bool success = false; // of the end asked for, then of the call
    std::int32_t event = 0; // the freeplay event shown (FreeplayState), 0: none
    std::vector<CalloutObjective> objectives;
    std::vector<ObjectId> objects; // removed after the call
    std::vector<ObjectId> kept;

    bool active() const { return phase != CalloutPhase::Ended; }
};

struct CalloutRules {
    bool enabled = true;
    float min_gap = 60, max_gap = 180; // seconds
    std::int32_t max_active = 3;
    std::vector<std::string> off_categories;
    std::map<std::string, std::int32_t, std::less<>> limits; // by category
};

class CalloutTable {
  public:
    // Replaces a type of the same name. False if the name is empty or too long, or the table full.
    bool register_type(CalloutType type);
    void set_rule(CalloutRule rule, std::string_view name, std::int32_t count, float a, float b,
                  std::uint32_t script);

    const std::vector<CalloutType>& types() const { return types_; }
    const CalloutType* type(std::string_view name) const;
    const CalloutRules& rules() const { return rules_; }

    // The type a random call would take now, by weight: those whose category is on and whose
    // limits are not reached. `weights` gets one entry per type (0: not now).
    void eligible(std::vector<double>& weights) const;
    std::size_t active_count() const;

    // A new call of `type` in phase Setup, or 0 (too many).
    std::uint32_t add(const CalloutType& type, double now);
    // The id the next add() returns.
    std::uint32_t next_id() const { return next_id_; }
    std::uint32_t next_objective_id() const { return next_objective_; }
    // False if the call is unknown or full.
    bool add_objective(std::uint32_t call, CalloutObjective objective);
    CalloutObjective* objective(std::uint32_t id);
    const CalloutObjective* objective(std::uint32_t id) const {
        return const_cast<CalloutTable*>(this)->objective(id);
    }

    Callout* find(std::uint32_t id);
    const Callout* find(std::uint32_t id) const;
    void erase(std::uint32_t id) { calls_.erase(id); }
    const std::map<std::uint32_t, Callout>& calls() const { return calls_; }

    bool empty() const { return types_.empty() && calls_.empty(); }
    // True for a thing a call holds back until it is revealed.
    bool hides(ObjectId id) const;
    // The callout list players see; the same pointer while nothing in it changed.
    const std::shared_ptr<const CalloutList>& view() const { return view_; }
    void set_view(CalloutList list);
    double next_start = -1; // sim time of the next random call; < 0: not drawn yet

  private:
    std::vector<CalloutType> types_;
    std::map<std::uint32_t, Callout> calls_;
    CalloutRules rules_;
    std::uint32_t next_id_ = 1;
    std::uint32_t next_objective_ = 1;
    std::shared_ptr<const CalloutList> view_ = std::make_shared<const CalloutList>();
};

} // namespace oe::sim
