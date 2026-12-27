#pragma once
// Script event bus: engine and custom events queued during a tick and dispatched at one
// fixed point in the tick (`namespace OEEvent`, docs/modding/openemery-api.md; order,
// lifetime and limits: docs/sim.md "Events"). Subscriptions live in the World and are
// changed only by commands (cmd::SubscribeEvent, cmd::UnsubscribeEvent); those bound to
// an object die with it. Handlers run only on the server.

#include "oe/core/math.hpp"
#include "oe/sim/ids.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace oe::sim {

using EventTagTest = std::function<bool(ObjectId, const std::string&)>;

// Limits. A subscription or event beyond one is refused (or deferred for per-tick overflow).
inline constexpr std::size_t kMaxEventSubscriptions = 4096;          // in a world
inline constexpr std::size_t kMaxEventSubscriptionsPerScript = 2048; // of one script
inline constexpr std::size_t kMaxEventNameLength = 128;
inline constexpr std::size_t kMaxEventCallbackLength = 128;
inline constexpr std::size_t kMaxEventTextLength = 256;
inline constexpr std::size_t kMaxEventsPerTick = 1024;    // overflow waits for the next tick
inline constexpr std::uint16_t kMaxEventDepth = 8;        // handler-raised event chain limit
inline constexpr std::size_t kMaxEventViewSubscriptions = 128; // lowest ids first
inline constexpr std::size_t kMaxEventViewRecent = 32;         // newest kept, oldest first

// Why a subscription was refused.
enum class EventSubStatus : std::uint8_t {
    Ok,
    BadEvent,        // empty or over kMaxEventNameLength
    BadCallback,     // empty or over kMaxEventCallbackLength
    BadTag,          // filter tag is over kMaxEventNameLength or contains a comma
    NoObject,        // filter_object is not an object
    TooMany,         // kMaxEventSubscriptions in the world
    TooManyOfScript, // kMaxEventSubscriptionsPerScript
};
const char* event_sub_status_text(EventSubStatus status);

struct EventSubscription {
    std::uint32_t id = 0;
    std::uint32_t script = 0; // whose callback; the simulation only hands it back
    std::string event;
    std::string callback;
    ObjectId filter_object; // none, or only events whose primary object is this (dies with it)
    std::string filter_tag; // empty, or only events whose primary object has this tag
};

struct ScriptEvent {
    std::string name;
    ObjectId object;
    ObjectId other;
    std::int32_t user = 0;
    std::int32_t extra = 0;
    float value = 0.0f;
    std::string text;
    std::uint16_t depth = 0;
    PlayerId player{}; // whose click this is about; handlers run as that player (none: the game)
    Vec3 point{}, direction{}; // VehicleImpact: where and which way, world
};

// One subscription as a view sees it.
struct EventSubEntry {
    std::uint32_t id = 0;
    ObjectId filter_object;
    std::string event;
    std::string callback;
    std::string filter_tag;
    bool operator==(const EventSubEntry&) const = default;
};

// One recently dispatched event as a view sees it.
struct RecentEventEntry {
    std::uint64_t seq = 0;
    std::uint64_t tick = 0;
    ObjectId object;
    std::int32_t user = 0;
    std::string event;
    std::string text;
    bool operator==(const RecentEventEntry&) const = default;
};

// Never changed once shared.
struct EventView {
    std::vector<EventSubEntry> subscriptions; // sorted by id, at most kMaxEventViewSubscriptions
    std::vector<RecentEventEntry> recent;     // oldest first, at most kMaxEventViewRecent
    std::uint32_t total_subscriptions = 0;
    bool operator==(const EventView&) const = default;
};

// Event subscriptions and queue of a world. Subscription ids start at 1 and are never reused.
// Subscriptions to the same event run in subscription id order (registration order).
class EventBus {
  public:
    std::uint32_t next_id() const { return next_id_; }
    EventSubStatus check(std::uint32_t script, std::string_view event, std::string_view callback,
                         std::string_view filter_tag) const;
    // The caller check()ed.
    std::uint32_t subscribe(EventSubscription sub);
    bool unsubscribe(std::uint32_t id);
    // Drops subscriptions bound to `object` (when deleted); returns how many.
    std::size_t unsubscribe_object(ObjectId object);

    const EventSubscription* find(std::uint32_t id) const;
    std::size_t subscription_count() const { return subs_.size(); }
    std::size_t subscription_count(ObjectId object) const;
    bool has_subscribers(std::string_view event) const;

    // Queues an event. If called while dispatch() is running, queues for the next tick with
    // depth = current_depth + 1; returns false and sets depth_limit_hit() if >= kMaxEventDepth.
    bool raise(ScriptEvent event);
    void raise_later(std::uint64_t due_tick, ScriptEvent event);

    bool depth_limit_hit() const { return depth_limit_hit_; }
    void clear_depth_limit_hit() { depth_limit_hit_ = false; }

    std::size_t queue_size() const { return queue_.size(); }
    std::size_t delayed_size() const { return delayed_.size(); }

    // Dispatches due delayed events + up to kMaxEventsPerTick queued events in raise order.
    // Returns the number of events deferred to the next tick due to kMaxEventsPerTick.
    std::size_t dispatch(std::uint64_t now, const EventTagTest& has_tag,
                         const std::function<void(const EventSubscription&, const ScriptEvent&)>& fn);

    // What views see: the same pointer while nothing they are shown changed.
    const std::shared_ptr<const EventView>& view() const;

  private:
    using Subs = std::map<std::uint32_t, EventSubscription>;
    void erase(Subs::iterator it);
    void changed_sub(std::uint32_t id);
    void record_recent(std::uint64_t tick, const ScriptEvent& ev);

    Subs subs_;
    std::unordered_map<std::string, std::vector<std::uint32_t>> by_event_;
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> by_object_;
    std::unordered_map<std::uint32_t, std::size_t> per_script_;
    std::uint32_t next_id_ = 1;

    std::deque<ScriptEvent> queue_;
    std::deque<ScriptEvent> next_tick_;
    std::map<std::pair<std::uint64_t, std::uint64_t>, ScriptEvent> delayed_;
    std::uint64_t next_seq_ = 1;
    bool dispatching_ = false;
    std::uint16_t current_depth_ = 0;
    bool depth_limit_hit_ = false;

    std::deque<RecentEventEntry> recent_;
    std::uint64_t recent_seq_ = 0;
    mutable std::shared_ptr<const EventView> view_; // null: stale
};

} // namespace oe::sim
