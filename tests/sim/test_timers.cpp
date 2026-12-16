// Timers (oe/sim/timers.hpp): order, game time, cancelling, objects that die, overflow,
// limits and what views get.
#include "oe/sim/simulation.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

using namespace oe;
using namespace oe::sim;

namespace {

// A simulation whose due timers are written down, with the tick they ran in.
struct Timed {
    Simulation sim{SimSetup{}};
    std::vector<std::pair<std::uint64_t, std::uint32_t>> calls; // (tick, timer)
    std::vector<std::size_t> deferred;                          // the calls' `deferred`
    std::function<void(const Simulation::TimerCall&)> then;

    Timed() {
        sim.set_timer_handler([this](const Simulation::TimerCall& call) {
            calls.emplace_back(sim.tick_count(), call.timer);
            deferred.push_back(call.deferred);
            if (then) {
                then(call);
            }
        });
    }

    std::uint32_t start(float seconds, bool repeat = false, ObjectId object = {}, float first = -1,
                        std::uint32_t script = 1) {
        const std::uint32_t id = sim.world().timers().next_id();
        sim.execute(cmd::StartTimer{script, "F", object, 0, seconds, first, repeat});
        return sim.world().timers().find(id) ? id : 0;
    }

    void run(int ticks) {
        for (int i = 0; i < ticks; ++i) {
            sim.tick();
        }
    }

    ObjectId spawn() {
        const ObjectId id = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Object, "x.e4p", "o", {0, 0, 0}, 0, PlayerId{1}});
        return id;
    }
};

std::size_t rejections(Simulation& sim) {
    sim.tick();
    return static_cast<std::size_t>(
        std::count_if(sim.events().begin(), sim.events().end(),
                      [](const Event& e) { return std::holds_alternative<event::CommandRejected>(e); }));
}

using Calls = std::vector<std::pair<std::uint64_t, std::uint32_t>>;

} // namespace

TEST_CASE("sim timers: due order, ties in the order they were started") {
    Timed t; // 20 ticks a second
    const auto late = t.start(2), a = t.start(1), b = t.start(1), now = t.start(0);
    CHECK(t.sim.world().timers().ticks_left(a, 0) == 20);
    t.run(20);
    CHECK(t.calls == Calls{{1, now}});
    t.run(1);
    CHECK(t.calls == Calls{{1, now}, {20, a}, {20, b}});
    t.run(20);
    CHECK(t.calls == Calls{{1, now}, {20, a}, {20, b}, {40, late}});
    CHECK(t.sim.world().timers().size() == 0);
}

TEST_CASE("sim timers: a repeating one keeps its beat, with its own first run") {
    Timed t;
    const auto plain = t.start(0.5f, true);
    const auto soon = t.start(0.5f, true, {}, 0);
    t.run(31);
    CHECK(t.calls == Calls{{1, soon}, {10, plain}, {11, soon}, {20, plain}, {21, soon}, {30, plain}});
    CHECK(t.sim.world().timers().find(plain) != nullptr);
}

TEST_CASE("sim timers: game time only, so a paused game and a paused timer wait") {
    Timed t;
    const auto a = t.start(0.5f), b = t.start(0.5f);
    t.sim.execute(cmd::SetGameSpeed{0});
    t.run(100);
    CHECK(t.calls.empty());
    // A faster game runs more ticks a second (the server paces them), not fewer to a timer.
    t.sim.execute(cmd::SetGameSpeed{3});
    t.run(4);
    t.sim.execute(cmd::SetTimerPaused{b, true});
    CHECK(t.sim.world().timers().find(b)->paused);
    CHECK(t.sim.world().timers().ticks_left(b, t.sim.tick_count()) == 6);
    t.run(50);
    CHECK(t.calls == Calls{{10, a}});
    CHECK(t.sim.world().timers().ticks_left(b, t.sim.tick_count()) == 6);
    t.sim.execute(cmd::SetTimerPaused{b, false});
    const std::uint64_t resumed = t.sim.tick_count();
    t.run(7);
    CHECK(t.calls == Calls{{10, a}, {resumed + 6, b}});
}

TEST_CASE("sim timers: a callback may cancel and start timers") {
    Timed t;
    const auto first = t.start(0.1f, true), second = t.start(0.1f);
    std::uint32_t started = 0;
    t.then = [&](const Simulation::TimerCall& call) {
        if (call.timer == first) {
            t.sim.execute(cmd::CancelTimer{second}); // due in this same tick
            t.sim.execute(cmd::CancelTimer{first});  // itself
            started = t.start(0);
        }
    };
    t.run(3);
    CHECK(t.calls == Calls{{2, first}});
    t.run(1);
    CHECK(t.calls == Calls{{2, first}, {3, started}}); // not the tick it was started in
    CHECK(t.sim.world().timers().size() == 0);
}

TEST_CASE("sim timers: those of an object die with it and survive a new prototype") {
    Timed t;
    const ObjectId gone = t.spawn(), kept = t.spawn();
    t.start(0.1f, false, gone);
    t.start(0.1f, true, gone);
    const auto stays = t.start(0.1f, false, kept);
    CHECK(t.sim.world().timers().size(gone) == 2);
    t.sim.execute(cmd::ChangePrototype{kept, "other.e4p"});
    t.sim.execute(cmd::Remove{gone});
    CHECK(t.sim.world().timers().size() == 1);
    t.run(5);
    CHECK(t.calls == Calls{{2, stays}});

    // Removed by the callback of a timer due in the same tick.
    const ObjectId victim = t.spawn();
    const auto killer = t.start(0);
    t.start(0, false, victim);
    t.calls.clear();
    t.then = [&](const Simulation::TimerCall&) { t.sim.execute(cmd::Remove{victim}); };
    t.run(3);
    REQUIRE(t.calls.size() == 1);
    CHECK(t.calls.front().second == killer);

    const ObjectId other = t.spawn();
    t.start(5, false, other);
    t.sim.execute(cmd::CancelObjectTimers{other});
    CHECK(t.sim.world().timers().size() == 0);
    CHECK(t.sim.world().exists(other));
}

TEST_CASE("sim timers: more due than a tick runs wait for the next one") {
    Timed t;
    std::vector<std::uint32_t> ids;
    for (std::size_t i = 0; i < kMaxTimersFiredPerTick + 44; ++i) {
        ids.push_back(t.start(0));
    }
    t.run(2);
    CHECK(t.calls.size() == kMaxTimersFiredPerTick);
    CHECK(t.deferred.front() == 44);
    CHECK(std::count(t.deferred.begin(), t.deferred.end(), 0u) ==
          static_cast<std::ptrdiff_t>(kMaxTimersFiredPerTick) - 1);
    t.run(1);
    REQUIRE(t.calls.size() == ids.size());
    for (std::size_t i = 0; i < ids.size(); ++i) {
        CHECK(t.calls[i].second == ids[i]);
    }
    CHECK(t.sim.world().timers().size() == 0);
}

TEST_CASE("sim timers: limits, bad times and who may write") {
    Timed t;
    CHECK(t.start(-1) == 0);
    CHECK(t.start(2 * kMaxTimerSeconds) == 0);
    CHECK(t.start(1, true, {}, 2 * kMaxTimerSeconds) == 0);
    CHECK(t.start(1, false, ObjectId{9999}) == 0);
    t.sim.execute({PlayerId{1}, cmd::StartTimer{1, "F", {}, 0, 1, -1, false}});
    t.sim.execute(cmd::StartTimer{1, "", {}, 0, 1, -1, false});
    CHECK(rejections(t.sim) == 6);
    CHECK(t.sim.world().timers().size() == 0);

    const auto a = t.start(100);
    t.sim.execute({PlayerId{1}, cmd::CancelTimer{a}});
    CHECK(rejections(t.sim) == 1);
    t.sim.execute(cmd::CancelTimer{12345}); // gone already: not an error
    CHECK(rejections(t.sim) == 0);
    t.sim.execute(cmd::CancelTimer{a});

    for (std::size_t i = 0; i < kMaxTimersPerScript; ++i) {
        REQUIRE(t.start(100) != 0);
    }
    CHECK(t.start(100) == 0);
    CHECK(t.sim.world().timers().check(1, "F") == TimerStatus::TooManyOfScript);
    for (std::size_t i = 0; i < kMaxTimers - kMaxTimersPerScript; ++i) {
        REQUIRE(t.start(100, false, {}, -1, 2) != 0);
    }
    CHECK(t.sim.world().timers().check(3, "F") == TimerStatus::TooMany);
    CHECK(t.start(100, false, {}, -1, 3) == 0);
}

TEST_CASE("sim timers: views get the first ones and keep their pointer while those rest") {
    Timed t;
    const auto first = t.start(1, true);
    for (std::size_t i = 1; i < kMaxTimerViewEntries + 10; ++i) {
        t.start(100);
    }
    const TimerTable& timers = t.sim.world().timers();
    const auto view = timers.view(t.sim.dt());
    CHECK(view->entries.size() == kMaxTimerViewEntries);
    CHECK(view->total == kMaxTimerViewEntries + 10);
    CHECK(view->tick_seconds == doctest::Approx(0.05f));
    CHECK(view->entries.front().id == first);
    CHECK(view->entries.front().due == 20);
    CHECK(view->entries.front().interval == 20);
    CHECK(view->entries.front().callback == "F");
    t.run(1);
    CHECK(timers.view(t.sim.dt()) == view);
    t.run(20); // the first one ran and moved on
    CHECK(timers.view(t.sim.dt()) != view);
    CHECK(timers.view(t.sim.dt())->entries.front().due == 40);
    const auto before = timers.view(t.sim.dt());
    t.sim.execute(cmd::CancelTimer{static_cast<std::uint32_t>(kMaxTimerViewEntries) + 5}); // not shown
    CHECK(timers.view(t.sim.dt()) != before);                                              // but the total is
    CHECK(timers.view(t.sim.dt())->total == kMaxTimerViewEntries + 9);
}
