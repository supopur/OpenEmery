// Timers (oe/sim/timers.hpp): the table, the timer commands and running what is due.
#include "oe/sim/timers.hpp"

#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace oe::sim {

namespace {

// Whole ticks that last at least `seconds`, at least one. The slack forgives that the tick
// length is not exact: 1 s is 20 ticks of 0.05 s, not 21.
std::uint32_t ticks_of(float seconds, float tick_seconds) {
    const double ticks = std::ceil(static_cast<double>(seconds) / static_cast<double>(tick_seconds) - 1e-3);
    return static_cast<std::uint32_t>(std::max(1.0, ticks));
}

bool valid_time(float seconds) {
    return std::isfinite(seconds) && seconds >= 0 && seconds <= kMaxTimerSeconds;
}

} // namespace

const char* timer_status_text(TimerStatus status) {
    switch (status) {
    case TimerStatus::Ok:
        return "ok";
    case TimerStatus::BadTime:
        return "the time must be a number from 0 to a million seconds";
    case TimerStatus::BadCallback:
        return "the callback's name is empty or too long";
    case TimerStatus::NoObject:
        return "no such object";
    case TimerStatus::TooMany:
        return "too many timers in the game";
    case TimerStatus::TooManyOfScript:
        return "too many timers of this script";
    }
    return "refused";
}

TimerStatus TimerTable::check(std::uint32_t script, std::string_view callback) const {
    if (callback.empty() || callback.size() > kMaxTimerCallbackLength) {
        return TimerStatus::BadCallback;
    }
    // Ids are handed to scripts as int.
    if (timers_.size() >= kMaxTimers ||
        next_id_ >= static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max())) {
        return TimerStatus::TooMany;
    }
    const auto it = per_script_.find(script);
    if (it != per_script_.end() && it->second >= kMaxTimersPerScript) {
        return TimerStatus::TooManyOfScript;
    }
    return TimerStatus::Ok;
}

std::uint32_t TimerTable::add(Timer timer) {
    const std::uint32_t id = next_id_++;
    due_.emplace(timer.due, id);
    if (timer.object) {
        by_object_[timer.object.value].push_back(id);
    }
    ++per_script_[timer.script];
    timer.paused = false;
    timers_.emplace(id, std::move(timer));
    changed(id);
    return id;
}

void TimerTable::erase(Timers::iterator it) {
    const std::uint32_t id = it->first;
    const Timer& timer = it->second;
    if (!timer.paused) {
        due_.erase({timer.due, id});
    }
    if (timer.object) {
        if (const auto of = by_object_.find(timer.object.value); of != by_object_.end()) {
            std::erase(of->second, id);
            if (of->second.empty()) {
                by_object_.erase(of);
            }
        }
    }
    if (const auto n = per_script_.find(timer.script); n != per_script_.end() && --n->second == 0) {
        per_script_.erase(n);
    }
    timers_.erase(it);
    changed(id);
}

bool TimerTable::cancel(std::uint32_t id) {
    const auto it = timers_.find(id);
    if (it == timers_.end()) {
        return false;
    }
    erase(it);
    return true;
}

std::size_t TimerTable::cancel_object(ObjectId object) {
    const auto of = by_object_.find(object.value);
    if (of == by_object_.end()) {
        return 0;
    }
    const std::vector<std::uint32_t> ids = of->second; // erase() edits the list
    for (const std::uint32_t id : ids) {
        cancel(id);
    }
    return ids.size();
}

bool TimerTable::set_paused(std::uint32_t id, bool paused, std::uint64_t now) {
    const auto it = timers_.find(id);
    if (it == timers_.end()) {
        return false;
    }
    Timer& timer = it->second;
    if (timer.paused == paused) {
        return true;
    }
    if (paused) {
        due_.erase({timer.due, id});
        timer.due = timer.due > now ? timer.due - now : 0;
    } else {
        timer.due = now + std::max<std::uint64_t>(1, timer.due);
        due_.emplace(timer.due, id);
    }
    timer.paused = paused;
    changed(id);
    return true;
}

const Timer* TimerTable::find(std::uint32_t id) const {
    const auto it = timers_.find(id);
    return it == timers_.end() ? nullptr : &it->second;
}

std::uint64_t TimerTable::ticks_left(std::uint32_t id, std::uint64_t now) const {
    const Timer* timer = find(id);
    if (!timer) {
        return 0;
    }
    if (timer->paused) {
        return timer->due;
    }
    return timer->due > now ? timer->due - now : 0;
}

std::size_t TimerTable::size(ObjectId object) const {
    const auto of = by_object_.find(object.value);
    return of == by_object_.end() ? 0 : of->second.size();
}

std::size_t TimerTable::due(std::uint64_t now, std::size_t limit, std::vector<std::uint32_t>& out) const {
    std::size_t taken = 0, more = 0;
    for (const auto& [tick, id] : due_) {
        if (tick > now) {
            break;
        }
        if (taken < limit) {
            out.push_back(id);
            ++taken;
        } else {
            ++more;
        }
    }
    return more;
}

void TimerTable::advance(std::uint32_t id, std::uint64_t now) {
    const auto it = timers_.find(id);
    if (it == timers_.end() || it->second.paused) {
        return;
    }
    Timer& timer = it->second;
    if (timer.interval == 0) {
        erase(it);
        return;
    }
    auto node = due_.extract({timer.due, id}); // moved without a new allocation
    timer.due = std::max(timer.due + timer.interval, now + 1);
    if (node) {
        node.value() = {timer.due, id};
        due_.insert(std::move(node));
    }
    changed(id);
}

void TimerTable::changed(std::uint32_t id) {
    if (view_ && (view_->total != timers_.size() || view_->entries.size() < kMaxTimerViewEntries ||
                  id <= view_->entries.back().id)) {
        view_.reset();
    }
}

const std::shared_ptr<const TimerView>& TimerTable::view(float tick_seconds) const {
    if (!view_ || view_->tick_seconds != tick_seconds) {
        auto view = std::make_shared<TimerView>();
        view->total = static_cast<std::uint32_t>(timers_.size());
        view->tick_seconds = tick_seconds;
        view->entries.reserve(std::min(timers_.size(), kMaxTimerViewEntries));
        for (const auto& [id, timer] : timers_) {
            if (view->entries.size() == kMaxTimerViewEntries) {
                break;
            }
            view->entries.push_back(
                {id, timer.object, timer.due, timer.interval, timer.paused, timer.callback});
        }
        view_ = std::move(view);
    }
    return view_;
}

bool Simulation::apply_timers(const CommandMessage& msg) {
    const auto reject = [&](std::string why) {
        events_.push_back(event::CommandRejected{msg.issuer, static_cast<std::uint8_t>(msg.command.index()),
                                                 std::move(why)});
    };
    const auto* start = std::get_if<cmd::StartTimer>(&msg.command);
    const auto* cancel = std::get_if<cmd::CancelTimer>(&msg.command);
    const auto* cancel_object = std::get_if<cmd::CancelObjectTimers>(&msg.command);
    const auto* pause = std::get_if<cmd::SetTimerPaused>(&msg.command);
    if (!start && !cancel && !cancel_object && !pause) {
        return false;
    }
    TimerTable& timers = world_.timers();
    if (msg.issuer != kSystemPlayer) {
        reject("only the game may do this");
    } else if (start) {
        TimerStatus status = timers.check(start->script, start->callback);
        if (!valid_time(start->seconds) || !std::isfinite(start->first) || start->first > kMaxTimerSeconds) {
            status = TimerStatus::BadTime;
        } else if (start->object && !world_.exists(start->object)) {
            status = TimerStatus::NoObject;
        }
        if (status != TimerStatus::Ok) {
            reject("timer '" + start->callback.substr(0, kMaxTimerCallbackLength) +
                   "': " + timer_status_text(status));
        } else {
            const std::uint32_t every = ticks_of(start->seconds, dt_);
            const std::uint32_t first =
                start->repeat && start->first >= 0 ? ticks_of(start->first, dt_) : every;
            timers.add({start->script, start->callback, start->object, start->user,
                        start->repeat ? every : 0u, tick_ + first, false});
        }
    } else if (cancel) {
        timers.cancel(cancel->timer); // it may have run already: not an error
    } else if (cancel_object) {
        timers.cancel_object(cancel_object->object);
    } else {
        timers.set_paused(pause->timer, pause->paused, tick_);
    }
    return true;
}

void Simulation::run_timers() {
    TimerTable& timers = world_.timers();
    if (timers.size() == 0) {
        return;
    }
    due_timers_.clear();
    // Taken before any runs: what a callback starts waits for a later tick.
    std::size_t deferred = timers.due(tick_, kMaxTimersFiredPerTick, due_timers_);
    for (const std::uint32_t id : due_timers_) {
        const Timer* timer = timers.find(id);
        if (!timer || timer->paused || timer->due > tick_) {
            continue; // an earlier callback cancelled, paused or restarted it
        }
        TimerCall call{id, timer->script, timer->callback, timer->object, timer->user, deferred};
        timers.advance(id, tick_); // before the call, which may cancel or pause it
        deferred = 0;
        if (timer_handler_) {
            timer_handler_(call);
        }
    }
}

} // namespace oe::sim
