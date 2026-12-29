#include "hose_bench.hpp"

#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <vector>

namespace oe::simtool {
namespace {

using namespace oe::sim; // operators of Vec3
using Clock = std::chrono::steady_clock;

// Median and worst time of a tick and of the snapshot after it.
void measure(sim::Simulation& sim, const char* what, const std::function<void(int)>& before) {
    std::vector<double> ticks, snapshots;
    sim::Snapshot out;
    for (int i = 0; i < 400; ++i) {
        before(i);
        const auto a = Clock::now();
        sim.tick();
        const auto b = Clock::now();
        sim.write_snapshot(out);
        const auto c = Clock::now();
        ticks.push_back(std::chrono::duration<double, std::micro>(b - a).count());
        snapshots.push_back(std::chrono::duration<double, std::micro>(c - b).count());
    }
    std::ranges::sort(ticks);
    std::ranges::sort(snapshots);
    std::printf("  %-34s tick %8.1f us median %8.1f us worst, snapshot %7.1f us\n", what, ticks[ticks.size() / 2],
                ticks.back(), snapshots[snapshots.size() / 2]);
}

void scene(int hoses, bool features) {
    sim::SimSetup setup;
    setup.vehicle_sizes["car.e4p"] = {400, 160};
    setup.hoses.line.collide = features;
    setup.hoses.line.pressure = features;
    sim::Simulation sim(setup);
    for (int i = 0; i < 400; ++i) {
        sim.execute(sim::cmd::Spawn{sim::ObjectKind::Vehicle, "car.e4p", "",
                                    {static_cast<float>(i % 20) * 700, static_cast<float>(i / 20) * 700, 0}, 0,
                                    sim::kNoPlayer});
    }
    std::vector<std::uint32_t> ids;
    std::vector<Vec3> ends;
    for (int h = 0; h < hoses; ++h) {
        const float y = static_cast<float>(h) * 14000 / static_cast<float>(std::max(hoses, 1));
        sim::cmd::HoseOrder order;
        order.operation = sim::HoseOperation::Create;
        order.point = {-200, y, 0};
        order.other = {12500, y, 0};
        sim.execute(order);
        ids.push_back(sim.last_hose());
        ends.push_back(order.other);
        order.operation = sim::HoseOperation::AddPoint;
        order.hose = ids.back();
        for (int k = 0; k < 104; ++k) {
            const float x = static_cast<float>(k) * 120;
            order.point = {x, y + std::sin(x * 0.004f + static_cast<float>(h)) * 90, 0};
            sim.execute(order);
        }
    }
    float length = 0;
    std::size_t points = 0;
    for (int i = 0; i < 400; ++i) sim.tick(); // filled
    for (const auto& h : sim.hoses()) {
        length += sim.hose_laid(h);
        points += h.path.size();
    }
    std::printf("%d hoses, %.1f km, %zu points, pressure and collisions %s\n", hoses,
                static_cast<double>(length) * 0.016 / 1000, points, features ? "on" : "off");
    measure(sim, "at rest", [](int) {});
    if (hoses == 0) return;
    const auto move = [&](int count, int tick) {
        for (std::size_t h = 0; h < std::min(ids.size(), static_cast<std::size_t>(count)); ++h) {
            sim::cmd::HoseOrder order;
            order.operation = sim::HoseOperation::Anchor;
            order.hose = ids[h];
            order.index = 1;
            order.point = ends[h] + Vec3{std::sin(static_cast<float>(tick) * 0.1f) * 60, 0, 0};
            sim.execute(order);
        }
    };
    measure(sim, "20 hoses laid again every tick", [&](int i) { move(20, i); });
    measure(sim, "every hose laid again every tick", [&](int i) { move(hoses, i); });
}

// Hoses that keep filling and emptying, so that the water surges in many of them at once.
void surge_scene(int hoses) {
    sim::SimSetup setup;
    setup.hoses.line.pressure = setup.hoses.line.surge = setup.hoses.line.collide = true;
    setup.hoses.line.drain_seconds = 0;
    sim::Simulation sim(setup);
    std::vector<std::uint32_t> ids;
    for (int h = 0; h < hoses; ++h) {
        const float y = static_cast<float>(h) * 400;
        sim::cmd::HoseOrder order;
        order.operation = sim::HoseOperation::Create;
        order.point = {0, y, 0};
        order.other = {6300, y, 0};
        sim.execute(order);
        ids.push_back(order.hose = sim.last_hose());
        order.operation = sim::HoseOperation::AddPoint;
        for (int k = 1; k < 105; ++k) {
            order.point = {static_cast<float>(k) * 60, y + (k / 2 % 2 ? 60.0f : -60.0f), 0};
            sim.execute(order);
        }
    }
    std::printf("%d hoses of 104 points, water rushing in\n", hoses);
    measure(sim, "filling, emptied every 5 s", [&](int i) {
        if (i % 100 != 0 && i % 100 != 98) return;
        for (const std::uint32_t id : ids) {
            sim::cmd::HoseOrder order;
            order.operation = sim::HoseOperation::Set;
            order.hose = id;
            order.name = "source_bar";
            order.value = i % 100 == 0 ? 8.0f : 0.0f;
            sim.execute(order);
        }
    });
}

} // namespace

int hose_bench() {
    scene(0, true);
    scene(50, false);
    scene(50, true);
    scene(200, true);
    surge_scene(1);
    surge_scene(20);
    return 0;
}

} // namespace oe::simtool
