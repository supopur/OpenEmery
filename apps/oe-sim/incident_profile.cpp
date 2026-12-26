// Allocation and tick cost of active incidents. See docs/performance.md.
#include "query_bench.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

namespace oe::simtool {

std::size_t allocation_count();

namespace {
using namespace oe::sim;
using Clock = std::chrono::steady_clock;

double elapsed_us(Clock::time_point start) {
    return std::chrono::duration<double, std::micro>(Clock::now() - start).count();
}

bool sample(Simulation& sim, const char* label, int ticks, bool need_call = false) {
    std::vector<double> times;
    times.reserve(ticks);
    double total = 0;
    std::size_t count = 0;
    for (int i = 0; i < ticks; ++i) {
        if (need_call && sim.freeplay_events().empty()) break;
        const auto before = allocation_count();
        const auto start = Clock::now();
        sim.tick();
        const auto us = elapsed_us(start);
        count += allocation_count() - before;
        total += us;
        times.push_back(us);
    }
    const auto n = times.size();
    if (n != static_cast<std::size_t>(ticks)) {
        std::printf("%s: only %zu of %d active ticks, no result\n", label, n, ticks);
        return false;
    }
    std::ranges::sort(times);
    const auto divisor = static_cast<double>(n);
    std::printf("%s: %zu ticks, mean %.3f us, median %.3f us, p99 %.3f us, %.5f allocations/tick\n",
                label, n, total / divisor, times[n / 2], times[n * 99 / 100], static_cast<double>(count) / divisor);
    return true;
}

bool pad_profile(bool blocked) {
    SimSetup setup;
    setup.compat.deployed_jumppad = "pad";
    setup.units["house"].jumppad_target = Vec3{};
    setup.jump_pad.put_down = 0.1;
    setup.jump_pad.inflate = 0.15;
    auto& shape = setup.jump_pad.shapes.emplace_back();
    shape.centre = {40, 0, 30};
    shape.half = {60, 15, 25};
    Simulation sim(setup);
    const auto spawn = [&](ObjectKind kind, const char* prototype, Vec3 at) {
        const auto id = sim.world().next_id();
        sim.execute(cmd::Spawn{kind, prototype, "", at, 0, kHostPlayer});
        return id;
    };
    const auto house = spawn(ObjectKind::OpenHouse, "house", {});
    const auto installer = spawn(ObjectKind::Person, "rescuer", {30, 0, 0});
    constexpr auto vehicle = "mod:Prototypes/Vehicles/custom/long-prototype-path";
    const auto car = spawn(ObjectKind::Vehicle, vehicle, {1200, 0, 0});
    for (int i = 0; i < 500; ++i) {
        const auto x = static_cast<float>(2000 + (i % 25) * 500);
        const auto y = static_cast<float>(2000 + (i / 25) * 500);
        spawn(ObjectKind::Vehicle, vehicle, {x, y, 0});
    }
    sim.execute(cmd::SetEquipment{installer, model::kEquipJumppad});
    sim.execute(cmd::UseEquipment{installer, house, 0, {}, 20});
    for (int i = 0; i < 3; ++i) sim.tick();
    if (blocked) sim.execute(cmd::SetPosition{car, {70, 0, 0}});
    for (int i = 0; i < 20; ++i) sim.tick();
    const auto expected = [&] {
        const auto* pad = sim.house_jumppad(house);
        return pad && (blocked ? pad->state == JumpPad::State::Installing && pad->ready_at == 0
                               : pad->state == JumpPad::State::Installed);
    };
    if (!expected() || !sample(sim, blocked ? "blocked pad" : "installed pad", 600) || !expected()) {
        std::puts("pad not in the expected state");
        return false;
    }
    return true;
}

bool refresh_profile(Simulation& sim) {
    double total = 0;
    std::size_t count = 0;
    constexpr int rounds = 500;
    for (int i = 0; i < rounds; ++i) {
        const auto id = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Object, "bench", "", {}, 0, kNoPlayer});
        if (!sim.world().exists(id)) return false;
        const auto before = allocation_count();
        const auto start = Clock::now();
        const bool present = sim.mission_counter_positive("Vehicles");
        total += elapsed_us(start);
        count += allocation_count() - before;
        sim.execute(cmd::Remove{id});
        if (!present) {
            std::puts("counter profile needs a map with vehicles");
            return false;
        }
    }
    std::printf("vehicle query after spawn: %.3f us, %.5f allocations/query\n",
                total / rounds, static_cast<double>(count) / rounds);
    return true;
}

bool map_profile(model::Map map, SimSetup setup, const std::string& event) {
    setup.freeplay = true;
    setup.seed = 1;
    auto& params = setup.freeplay_params.emplace();
    params.initial_event_wait_duration = 0;
    params.rating.upper_limit_hard = 100000;
    params.train_cycle = 100000;
    if (!event.empty()) {
        auto& def = params.events.emplace_back();
        def.name = event;
        def.enabled = true;
        def.average_frequency = 100000;
        def.params["MaxPathDistance"] = "50000";
    }
    constexpr auto lane = "amokdrivepath_benchmark";
    if (event == "EFPAmokDrive") {
        auto& drive = map.entities.emplace_back();
        drive.kind = model::MapEntityKind::Path;
        drive.name = lane;
        drive.points = {{0, 0, 0}, {8000, 0, 0}, {8000, 8000, 0}};
        auto& escape = map.entities.emplace_back();
        escape.kind = model::MapEntityKind::Path;
        escape.name = "escapepath_benchmark";
        escape.points = {{0, 0, 0}, {500, 1000, 0}};
    }
    Simulation sim(map, setup);
    if (event == "EFPElectricShock") {
        sim.execute(cmd::Spawn{ObjectKind::Object, "", "EBox01", {}, 0, kNoPlayer});
    } else if (event == "EFPAmokDrive") {
        const auto car = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car", "", {}, 0, kNoPlayer});
        sim.execute(cmd::FollowPath{car, lane});
    }
    sim.tick();
    if (event.empty() || event == "EFPEventSuicideTrack") sim.execute(cmd::SetEventFrequency{0});
    if (!event.empty()) {
        for (int i = 1; i < 1600 && sim.freeplay_events().empty(); ++i) sim.tick();
    }
    sim.execute(cmd::SetEventFrequency{0});
    for (int i = 0; i < 8; ++i) sim.tick();
    if (event.empty()) return sample(sim, "no call", 240) && refresh_profile(sim);
    return sample(sim, event.c_str(), 240, true);
}
} // namespace

int incident_profile(const model::Map& map, const sim::SimSetup& setup) {
    bool ok = pad_profile(false);
    ok &= pad_profile(true);
    for (const auto* event : {"", "EFPElectricShock", "EFPEventSuicideTrack", "EFPAmokDrive"})
        ok &= map_profile(map, setup, event);
    return ok ? 0 : 1;
}

} // namespace oe::simtool
