#pragma once
// Timers: script callbacks that run after a time, once or again and again
// (`namespace OETimer`, docs/modding/openemery-api.md; order, lifetime and limits:
// docs/sim.md "Timers"). Part of the World: written only by commands (cmd::StartTimer,
// CancelTimer, CancelObjectTimers, SetTimerPaused), fired by Simulation::tick, and run only
// where the scripts run, on the server. Time is counted in ticks, so pause and the game
// speed apply. Views get the first few timers for the debug HUD (TimerView).

#include "oe/sim/ids.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace oe::sim {

// Limits. A timer beyond one is refused.
inline constexpr std::size_t kMaxTimers = 4096;          // in a world
inline constexpr std::size_t kMaxTimersPerScript = 2048; // of one script
inline constexpr std::size_t kMaxTimerCallbackLength = 128;
inline constexpr float kMaxTimerSeconds = 1.0e6f;
// More due in one tick wait for the next one.
inline constexpr std::size_t kMaxTimersFiredPerTick = 256;
// How many timers views are told about, lowest ids first.
inline constexpr std::size_t kMaxTimerViewEntries = 128;

// Why a timer was refused.
enum class TimerStatus : std::uint8_t {
    Ok,
    BadTime,        // not a number, negative or over kMaxTimerSeconds
    BadCallback,    // empty or over kMaxTimerCallbackLength
    NoObject,       // there is no such object
    TooMany,        // kMaxTimers in the world
    TooManyOfScript // kMaxTimersPerScript
};
const char* timer_status_text(TimerStatus status);

struct Timer {
    std::uint32_t script = 0; // whose callback; the simulation only hands it back
    std::string callback;
    ObjectId object; // none, or the object the timer belongs to and dies with
    std::int32_t user = 0;
    std::uint32_t interval = 0; // ticks between runs; 0: it runs once
    std::uint64_t due = 0;      // the tick it runs at; while paused, the ticks it has left
    bool paused = false;
};

// One timer as a view sees it.
struct TimerEntry {
    std::uint32_t id = 0;
    ObjectId object;
    std::uint64_t due = 0; // Timer::due
    std::uint32_t interval = 0;
    bool paused = false;
    std::string callback;
    bool operator==(const TimerEntry&) const = default;
};

// Never changed once shared.
struct TimerView {
    std::vector<TimerEntry> entries; // sorted by id, at most kMaxTimerViewEntries
    std::uint32_t total = 0;         // timers in the world
    float tick_seconds = 0;          // what one tick of `due` and `interval` is worth
    bool operator==(const TimerView&) const = default;
};

// The timers of a world. Ids start at 1 and are never used again, so an old one stays dead.
// Running ones are kept in the order they are due, ties by id: the order they were started.
class TimerTable {
  public:
    // The id the next add() returns.
    std::uint32_t next_id() const { return next_id_; }
    // Whether another timer of `script` with this callback may be added.
    TimerStatus check(std::uint32_t script, std::string_view callback) const;
    // The caller check()ed; `timer.due` is the tick (not paused).
    std::uint32_t add(Timer timer);
    bool cancel(std::uint32_t id);
    // Drops the timers of an object (a deleted one, or on request); how many.
    std::size_t cancel_object(ObjectId object);
    // Stops or restarts the count; `now` is the current tick. False if there is no such timer.
    bool set_paused(std::uint32_t id, bool paused, std::uint64_t now);

    const Timer* find(std::uint32_t id) const;
    // Ticks until it runs; 0 if there is no such timer or it is due.
    std::uint64_t ticks_left(std::uint32_t id, std::uint64_t now) const;
    std::size_t size() const { return timers_.size(); }
    std::size_t size(ObjectId object) const;

    // Appends the ids due at `now`, earliest first, at most `limit`; returns how many more are
    // due. Changes nothing: advance() each one before running it.
    std::size_t due(std::uint64_t now, std::size_t limit, std::vector<std::uint32_t>& out) const;
    // The timer runs at `now`: a single one is removed, a repeating one moves on by its
    // interval (never to `now` or before, so it runs at most once a tick).
    void advance(std::uint32_t id, std::uint64_t now);

    // What views see: the same pointer while nothing they are shown changed.
    const std::shared_ptr<const TimerView>& view(float tick_seconds) const;

  private:
    using Timers = std::map<std::uint32_t, Timer>;
    // Unhooks a timer from everything but `timers_`, then erases it.
    void erase(Timers::iterator it);
    // The view must be rebuilt if it shows `id` or would.
    void changed(std::uint32_t id);

    Timers timers_;
    std::set<std::pair<std::uint64_t, std::uint32_t>> due_; // (tick, id) of the running ones
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> by_object_;
    std::unordered_map<std::uint32_t, std::size_t> per_script_;
    std::uint32_t next_id_ = 1;
    mutable std::shared_ptr<const TimerView> view_; // null: stale
};

} // namespace oe::sim
