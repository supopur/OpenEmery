#include "oe/net/client.hpp"

#include "oe/net/replay.hpp"

#include <algorithm>
#include <cmath>

namespace oe::net {
namespace {

// The playout delay, in ticks: the least that hides a tick that arrives a little late, and the
// most it grows to when states keep arriving late (jitter is added on top of the least).
constexpr double kMinDelayTicks = 2.0;
constexpr double kMaxDelayTicks = 6.0;
// ... and never more than this in real time (a game run slowly has few ticks a second).
constexpr double kMaxDelaySeconds = 0.35;
// A gap longer than the ticks it covers counts as jitter up to this many ticks; the peak
// fades by this much for every tick that passes (half-life about 7 s at 20 ticks a second).
constexpr double kMaxJitterTicks = 4.0;
constexpr double kJitterDecay = 0.995;
// The clock follows its target by running faster or slower, up to this much; so a late tick
// shows as a short slow-down, not a jump.
constexpr double kClockGain = 0.2;
constexpr double kClockSlowest = 0.5, kClockFastest = 1.5;
// Further off than this (ticks) it jumps to the target instead (a pause, a debugger).
constexpr double kSnapTicks = 8.0;
// With no newer state, the picture goes on this far past the newest (ticks), then holds.
constexpr double kExtrapolateTicks = 0.5;
// States kept (the delay is at most a few ticks; the rest is room for a slow frame).
constexpr std::size_t kHistory = 12;
// ... and while the picture is held (10 s at 20 ticks a second).
constexpr std::size_t kHeldStates = 200;
constexpr double kWindowSeconds = 1.0;

double seconds_between(std::chrono::steady_clock::time_point from, std::chrono::steady_clock::time_point to) {
    return std::chrono::duration<double>(to - from).count();
}

// Adds the ids of the objects that differ between two sorted lists, or are in only one of them.
void add_differences(const ObjectList& from, const ObjectList& to, std::vector<sim::ObjectId>& out) {
    auto a = from.begin();
    auto b = to.begin();
    while (a != from.end() || b != to.end()) {
        if (b == to.end() || (a != from.end() && a->id < b->id)) {
            out.push_back((a++)->id);
        } else if (a == from.end() || b->id < a->id) {
            out.push_back((b++)->id);
        } else {
            if (!(*a == *b)) {
                out.push_back(a->id);
            }
            ++a;
            ++b;
        }
    }
}

} // namespace

GameClient::GameClient(std::unique_ptr<Connection> connection, std::string name)
    : connection_(std::move(connection)) {
    send(Hello{kProtocolVersion, std::move(name)});
}

void GameClient::reconnect(std::unique_ptr<Connection> connection, std::string name) {
    connection_ = std::move(connection);
    failed_.clear();
    welcomed_ = joined_ = false;
    reported_buttons_ = {};
    reconnecting_ = true;
    orders_.clear();
    set_look_ahead();
    connection_->send(encode(ClientMessage{Hello{kProtocolVersion, std::move(name)}}));
}

void GameClient::set_exact_clock(bool on) {
    if (on == exact_) {
        return;
    }
    exact_ = on;
    clock_valid_ = false;
    set_look_ahead();
}

// The exact clock needs the state after the current time too.
void GameClient::set_look_ahead() {
    if (auto* replay = dynamic_cast<ReplayConnection*>(connection_.get())) {
        replay->set_look_ahead(exact_);
    }
}

void GameClient::report_buttons(sim::MouseButtons buttons) {
    if (!joined_ || reported_buttons_ == buttons) return;
    reported_buttons_ = buttons;
    send(buttons);
}

void GameClient::send(const ClientMessage& message) {
    if (!reconnecting_ && failed_.empty()) {
        connection_->send(encode(message));
    }
}

Result<void> GameClient::update(Time now) {
    const std::uint64_t states_before = timeline_.states;
    while (failed_.empty()) {
        auto delivery = connection_->receive();
        if (!delivery) {
            if (!connection_->open()) {
                failed_ = "the server closed the connection";
            }
            break;
        }
        if (auto handled = handle(*delivery); !handled) {
            failed_ = handled.error().message;
            connection_->close();
        }
    }
    if (const auto taken = static_cast<std::uint32_t>(timeline_.states - states_before); taken > 0) {
        ++window_.updates;
        window_.per_update_sum += taken;
        window_.per_update_max = std::max(window_.per_update_max, taken);
        // A replay's seek applies many states at once: each changed object once.
        if (exact_ && taken > 1) {
            std::sort(changed_.begin(), changed_.end());
            changed_.erase(std::unique(changed_.begin(), changed_.end()), changed_.end());
        }
    }
    advance_clock(now);
    if (!failed_.empty()) {
        return make_error(failed_);
    }
    return {};
}

std::shared_ptr<sim::Snapshot> GameClient::free_snapshot() {
    // A pooled snapshot nobody else holds (not the latest two, not a reader's copy).
    for (auto& s : pool_) {
        if (s.use_count() == 1) {
            return s;
        }
    }
    pool_.push_back(std::make_shared<sim::Snapshot>());
    return pool_.back();
}

const std::vector<CameraMarker>& GameClient::cameras(const sim::Snapshot& snapshot) const {
    for (const Held& kept : kept_) {
        if (kept.entry.snapshot.get() == &snapshot) return kept.entry.cameras;
    }
    for (auto it = history_.rbegin(); it != history_.rend(); ++it) {
        if (it->snapshot.get() == &snapshot) return it->cameras;
    }
    static const std::vector<CameraMarker> empty;
    return empty;
}

Result<void> GameClient::handle(Delivery& delivery) {
    bytes_received_ += delivery.data.size();
    auto message = decode_server(delivery.data);
    if (!message) {
        return message.error();
    }
    if (auto* welcome = std::get_if<Welcome>(&*message)) {
        if (welcome->protocol != kProtocolVersion) {
            return make_error("the server speaks protocol " + std::to_string(welcome->protocol));
        }
        if (welcome->teams.size() > kMaxLobbySeats ||
            (!welcome->teams.empty() && (!welcome->player.value || welcome->player.value > welcome->teams.size())) ||
            std::any_of(welcome->teams.begin(), welcome->teams.end(),
                        [](auto team) { return team > kMaxLobbySeats; }))
            return make_error("invalid control team roster");
        welcome_ = std::move(*welcome);
        welcomed_ = true;
    } else if (auto* refused = std::get_if<Refused>(&*message)) {
        return make_error("refused: " + refused->reason);
    } else if (auto* state = std::get_if<State>(&*message)) {
        if (!welcomed_ || (!state->full && !joined_)) {
            return make_error("state before the join");
        }
        auto snapshot = free_snapshot();
        const bool delta = !history_.empty() && !state->full;
        const auto* base = delta ? history_.back().snapshot.get() : nullptr;
        // The shared state's snapshot is the one being made.
        std::swap(state_.snapshot, *snapshot);
        // While held the objects shown do not change; hold(false) and step_held() report them.
        auto applied = read_state(state->payload, state->full, state_, navigator_,
                                  holding_ ? nullptr : &changed_, base);
        std::swap(state_.snapshot, *snapshot);
        if (!applied) {
            return applied.error();
        }
        paused_ = state->paused;
        time_scale_ = state->time_scale;
        stats_ = state->stats;
        joined_ = true;
        reconnecting_ = false;
        const bool restarted = !delta || snapshot->tick < history_.back().snapshot->tick;
        if (restarted) {
            resume_floor_.reset();
            history_.clear(); // a join, or the server started over: a new timeline
            clock_valid_ = false;
        } else {
            note_arrival(snapshot->tick, delivery.arrived);
            // With the exact clock both stay: they were sent at different times.
            if (!exact_ && snapshot->tick == history_.back().snapshot->tick) {
                history_.pop_back(); // a state without a tick (a pause, a speed change): it replaces
            }
        }
        history_.push_back({std::move(snapshot), std::move(state->cameras), delivery.arrived, state->paused,
                            state->time_scale});
        while (history_.size() > kHistory) {
            history_.pop_front();
        }
        if (holding_) {
            keep(history_.back(), restarted);
        }
        ++timeline_.states;
    } else if (auto* bar = std::get_if<CommandBar>(&*message)) {
        bar_ = std::move(*bar);
        ++bar_serial_;
    } else if (auto* pointer = std::get_if<Pointer>(&*message)) {
        pointer_ = std::move(*pointer);
        ++pointer_serial_;
    } else if (auto* done = std::get_if<OrderDone>(&*message)) {
        orders_.push_back(std::move(*done));
    } else if (auto* squad = std::get_if<SquadSpawned>(&*message)) {
        squad_ = std::move(*squad);
    } else if (auto* details = std::get_if<Details>(&*message)) {
        details_ = std::move(*details);
    } else if (auto* path = std::get_if<PathDebug>(&*message)) {
        path_debug_ = std::move(*path);
        ++path_debug_serial_;
    } else if (auto* targets = std::get_if<Targets>(&*message)) {
        targets_ = std::move(*targets);
        ++targets_serial_;
    } else if (auto* log = std::get_if<ScriptLog>(&*message)) {
        script_log_ = std::move(log->text);
        ++script_log_serial_;
    }
    return {};
}

void GameClient::keep(const Entry& entry, bool restarted) {
    if (restarted) {
        held_restarted_ = true;
        kept_.erase(kept_.begin() + 2, kept_.end());
    } else if (kept_.size() > 2 && kept_.back().entry.snapshot->tick == entry.snapshot->tick) {
        restarted = kept_.back().restarted; // a state without a tick replaces, as in the history
        kept_.pop_back();
    }
    kept_.push_back({entry, state_.objects, restarted});
    while (kept_.size() > kHeldStates) {
        if (kept_[2].restarted) {
            kept_[3].restarted = true;
        }
        kept_.erase(kept_.begin() + 2);
    }
}

void GameClient::hold(bool on) {
    if (on == holding_) {
        return;
    }
    if (on) {
        if (!view_.latest) {
            return;
        }
        std::size_t previous = 0, latest = 0;
        for (std::size_t i = 0; i < history_.size(); ++i) {
            if (history_[i].snapshot == view_.previous) previous = i;
            if (history_[i].snapshot == view_.latest) latest = i;
        }
        held_objects_ = state_.objects;
        held_restarted_ = false;
        kept_.push_back({history_[previous], held_objects_, false});
        for (std::size_t i = latest; i < history_.size(); ++i) {
            kept_.push_back({history_[i], held_objects_, false});
        }
        view_.newest = view_.latest;
        holding_ = true;
        return;
    }
    add_differences(*held_objects_, *state_.objects, changed_);
    const double from = static_cast<double>(view_.previous->tick);
    const double to = static_cast<double>(view_.latest->tick);
    // A new timeline has ticks of its own: nothing to hold the clock back to.
    resume_floor_ = held_restarted_ ? 0.0 : from + (to - from) * static_cast<double>(view_.alpha);
    holding_ = false;
    clock_valid_ = false;
    updated_ = false;
    starved_ = false;
    window_ = {};
    kept_.clear();
    held_objects_.reset();
    // Lets go of the snapshots the hold made.
    for (auto it = pool_.begin(); it != pool_.end() && pool_.size() > kHistory + 4;) {
        it = it->use_count() == 1 ? pool_.erase(it) : it + 1;
    }
}

bool GameClient::step_held() {
    if (!holding_) {
        return false;
    }
    // Between two states: first on to the later one.
    if (view_.alpha < 1 && view_.previous != view_.latest) {
        view_.alpha = 1;
        return true;
    }
    while (kept_.size() > 2 && !kept_[2].restarted && kept_[2].entry.snapshot->tick <= view_.latest->tick) {
        kept_.erase(kept_.begin() + 2);
    }
    if (kept_.size() <= 2) {
        return false;
    }
    kept_.pop_front();
    const Held& next = kept_[1];
    view_.previous = next.restarted ? next.entry.snapshot : kept_[0].entry.snapshot;
    view_.latest = view_.newest = next.entry.snapshot;
    view_.alpha = 1;
    add_differences(*held_objects_, *next.objects, changed_);
    held_objects_ = next.objects;
    return true;
}

double GameClient::ticks_per_second() const {
    const double speed = history_.empty() ? 1.0 : history_.back().snapshot->game_speed;
    // The server's pace: game speed 0 (paused in game) still ticks at the normal rate.
    return static_cast<double>(std::max<std::uint32_t>(1, welcome_.tick_rate)) * std::max(time_scale_, 0.001) *
           (speed > 0 ? speed : 1.0);
}

double GameClient::delay_ticks() const {
    const double most = std::max(1.0, std::min(kMaxDelayTicks, kMaxDelaySeconds * ticks_per_second()));
    return std::clamp(kMinDelayTicks + jitter_, std::min(kMinDelayTicks, most), most);
}

// A state of tick `tick` came in: how late was it, by the server's own send times?
void GameClient::note_arrival(std::uint64_t tick, Time arrived) {
    const Entry& newest = history_.back();
    if (tick <= newest.snapshot->tick) {
        return;
    }
    const double ticks = static_cast<double>(tick - newest.snapshot->tick);
    const double gap = std::max(0.0, seconds_between(newest.arrived, arrived));
    const double late = gap * ticks_per_second() - ticks; // ticks, over what the state should have taken
    jitter_ = std::max(std::min(std::max(late, 0.0), kMaxJitterTicks), jitter_ * std::pow(kJitterDecay, ticks));
    window_.interval_sum += gap * 1000.0 / ticks;
    window_.interval_max = std::max(window_.interval_max, gap * 1000.0);
    ++window_.intervals;
}

// Moves the playout clock to `now`. It runs at the server's pace and follows a target: the newest
// tick, as the server's clock would have it by now, less the playout delay. Its speed changes a
// little to close the gap, so what is shown never jumps or goes back.
void GameClient::advance_clock(Time now) {
    TimelineStats& t = timeline_;
    ++t.frames;
    if (holding_) {
        return;
    }
    if (history_.empty()) {
        view_ = {};
        return;
    }
    if (exact_) {
        exact_clock(now);
        return;
    }
    const double dt = updated_ ? std::clamp(seconds_between(last_update_, now), 0.0, 0.25) : 0.0;
    updated_ = true;
    last_update_ = now;

    const Entry& newest = history_.back();
    const double newest_tick = static_cast<double>(newest.snapshot->tick);
    const double oldest_tick = static_cast<double>(history_.front().snapshot->tick);
    const double rate = ticks_per_second();
    const double delay = delay_ticks();
    bool starved = false;
    if (paused_ || history_.size() < 2) {
        // Nothing moves: show the newest state as it is. When it runs again the clock is ahead of
        // its target and slows until the delay is back, so the picture never goes backwards.
        render_tick_ = newest_tick;
        clock_valid_ = true;
    } else {
        const double since = std::clamp(seconds_between(newest.arrived, now), 0.0, 1.0);
        const double target = newest_tick - delay + since * rate;
        if (!clock_valid_) {
            // After a hold straight to the target; else at least the whole delay behind.
            render_tick_ = std::min(resume_floor_ ? newest_tick : newest_tick - delay, target);
            clock_valid_ = true;
        } else if (std::abs(target - render_tick_) > kSnapTicks) {
            render_tick_ = std::min(target, newest_tick);
            ++t.resets;
        } else {
            const double factor =
                std::clamp(1.0 + kClockGain * (target - render_tick_), kClockSlowest, kClockFastest);
            render_tick_ += dt * rate * factor;
        }
        starved = render_tick_ >= newest_tick;
        render_tick_ = std::clamp(render_tick_, oldest_tick, newest_tick + kExtrapolateTicks);
    }
    if (resume_floor_) { // never back behind what was held
        render_tick_ = std::clamp(std::max(render_tick_, *resume_floor_), oldest_tick,
                                  newest_tick + kExtrapolateTicks);
        resume_floor_.reset();
    }
    if (starved) {
        ++t.starved_frames;
        if (!starved_) {
            ++t.starved_runs;
        }
    }
    starved_ = starved;

    // The pair the clock lies between.
    View v;
    v.newest = newest.snapshot;
    const std::size_t n = history_.size();
    if (n == 1) {
        v.previous = v.latest = newest.snapshot;
        v.alpha = 1;
    } else if (render_tick_ >= newest_tick) {
        const double span = std::max(1.0, newest_tick - static_cast<double>(history_[n - 2].snapshot->tick));
        v.previous = history_[n - 2].snapshot;
        v.latest = newest.snapshot;
        v.alpha = static_cast<float>(1.0 + (render_tick_ - newest_tick) / span);
    } else {
        std::size_t i = 0; // the last state at or before the clock
        while (i + 2 < n && static_cast<double>(history_[i + 1].snapshot->tick) <= render_tick_) {
            ++i;
        }
        const double from = static_cast<double>(history_[i].snapshot->tick);
        const double to = static_cast<double>(history_[i + 1].snapshot->tick);
        v.previous = history_[i].snapshot;
        v.latest = history_[i + 1].snapshot;
        v.alpha = static_cast<float>(std::clamp((render_tick_ - from) / std::max(1.0, to - from), 0.0, 1.0));
    }
    view_ = std::move(v);

    t.delay_ticks = delay;
    t.delay_ms = delay / rate * 1000.0;
    t.jitter_ticks = jitter_;
    t.lag_ticks = newest_tick - render_tick_;
    t.buffered = static_cast<std::uint32_t>(n);

    // The averages of the last window.
    if (!window_.started) {
        window_.started = true;
        window_.start = now;
    } else if (seconds_between(window_.start, now) >= kWindowSeconds) {
        t.interval_avg_ms = window_.intervals ? window_.interval_sum / window_.intervals : 0.0;
        t.interval_max_ms = window_.interval_max;
        t.per_update_avg = window_.updates ? static_cast<double>(window_.per_update_sum) / window_.updates : 0.0;
        t.per_update_max = window_.per_update_max;
        window_ = {};
        window_.started = true;
        window_.start = now;
    }
}

// The two states sent around `now`, and where between them it lies. Depends on nothing but the
// states and `now`.
void GameClient::exact_clock(Time now) {
    const std::size_t n = history_.size();
    const Time limit = now + std::chrono::microseconds(1); // rounding of the times
    std::size_t i = n - 1;                                 // the last state at or before `now`
    while (i > 0 && history_[i].arrived > limit) {
        --i;
    }
    View v;
    v.newest = history_[i].snapshot;
    if (i + 1 < n) {
        v.previous = history_[i].snapshot;
        v.latest = history_[i + 1].snapshot;
        const double span = seconds_between(history_[i].arrived, history_[i + 1].arrived);
        // A paused state holds until the next one.
        v.alpha = history_[i].paused || span <= 0
                      ? 0.0f
                      : static_cast<float>(std::clamp(seconds_between(history_[i].arrived, now) / span, 0.0, 1.0));
    } else {
        v.previous = history_[n > 1 ? n - 2 : i].snapshot;
        v.latest = history_[i].snapshot;
        v.alpha = 1;
    }
    paused_ = history_[i].paused;
    time_scale_ = history_[i].time_scale;
    render_tick_ = static_cast<double>(v.previous->tick) +
                   static_cast<double>(v.alpha) * (static_cast<double>(v.latest->tick) -
                                                   static_cast<double>(v.previous->tick));
    clock_valid_ = false; // the followed clock starts over if the mode is left
    resume_floor_.reset();
    view_ = std::move(v);
    timeline_.delay_ticks = timeline_.delay_ms = timeline_.lag_ticks = 0;
    timeline_.buffered = static_cast<std::uint32_t>(n);
}

const WorldObject* GameClient::object(sim::ObjectId id) const {
    const ObjectList& list = *shown_objects();
    const auto it = std::lower_bound(list.begin(), list.end(), id,
                                     [](const WorldObject& o, sim::ObjectId v) { return o.id < v; });
    return it != list.end() && it->id == id ? &*it : nullptr;
}

} // namespace oe::net
