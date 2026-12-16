#include "query_bench.hpp"

#include "oe/sim/queries.hpp"
#include "oe/sim/vec.hpp"
#include "oe/sim/world.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <random>
#include <vector>

namespace oe::simtool {
namespace {

using namespace oe;
using Clock = std::chrono::steady_clock;

constexpr int kRounds = 10000;

// Runs fn(i) for i < rounds and prints the mean and the worst time of one call.
template <class Fn> void measure(const char* what, int rounds, Fn&& fn) {
    double total = 0, worst = 0;
    std::uint64_t found = 0;
    for (int i = 0; i < rounds; ++i) {
        const auto t0 = Clock::now();
        found += fn(static_cast<std::size_t>(i));
        const double us = std::chrono::duration<double, std::micro>(Clock::now() - t0).count();
        total += us;
        worst = std::max(worst, us);
    }
    std::printf("  %-34s %8.2f us mean %9.2f us worst %9.1f found\n", what, total / std::max(1, rounds),
                worst, static_cast<double>(found) / std::max(1, rounds));
}

// Queries around the points of `at`, in turn.
void bench_queries(const sim::World& world, const std::vector<Vec3>& at) {
    std::vector<sim::QueryHit> out;
    const sim::QueryFilter all;
    sim::QueryFilter vehicles;
    vehicles.kinds = sim::kQueryVehicles;
    const auto point = [&](std::size_t i) { return at[i % at.size()]; };
    for (const float radius : {500.0f, 2000.0f, 5000.0f}) {
        char what[64];
        std::snprintf(what, sizeof(what), "radius %.0f, every kind", static_cast<double>(radius));
        measure(what, kRounds, [&](std::size_t i) {
            sim::query_radius(world, point(i), radius, all, out);
            return out.size();
        });
    }
    measure("radius 2000, vehicles", kRounds, [&](std::size_t i) {
        sim::query_radius(world, point(i), 2000, vehicles, out);
        return out.size();
    });
    measure("count, radius 2000", kRounds,
            [&](std::size_t i) { return sim::query_count(world, point(i), 2000, all); });
    measure("nearest vehicle", kRounds, [&](std::size_t i) {
        sim::query_nearest(world, point(i), 1e30f, vehicles, 1, out);
        return out.size();
    });
    measure("box 4000 x 4000", kRounds, [&](std::size_t i) {
        const Vec3 p = point(i);
        sim::query_box(world, {p.x - 2000, p.y - 2000, 0}, {p.x + 2000, p.y + 2000, 0}, all, out);
        return out.size();
    });
    measure("line of sight, 3000 apart", kRounds, [&](std::size_t i) {
        const Vec3 p = point(i);
        return static_cast<std::size_t>(sim::line_of_sight(world, p, {p.x + 2400, p.y + 1800, p.z}));
    });
}

} // namespace

int query_bench() {
    sim::World world;
    std::mt19937 random{1};
    const auto coordinate = [&] { return static_cast<float>(random() % 32768) - 16384; };
    constexpr sim::ObjectKind kKinds[] = {
        sim::ObjectKind::Person,  sim::ObjectKind::Person,  sim::ObjectKind::Person, sim::ObjectKind::Person,
        sim::ObjectKind::Vehicle, sim::ObjectKind::Vehicle, sim::ObjectKind::House,  sim::ObjectKind::Object,
        sim::ObjectKind::Object,  sim::ObjectKind::Object};
    std::vector<Vec3> at;
    for (int i = 0; i < 10000; ++i) {
        sim::World::ObjectSpec spec;
        spec.kind = kKinds[static_cast<std::size_t>(i) % 10];
        spec.position = {coordinate(), coordinate(), 0};
        spec.radius = spec.radius_xy = spec.kind == sim::ObjectKind::House ? 300.0f : 40.0f;
        world.create(spec);
        at.push_back({coordinate(), coordinate(), 0});
    }
    std::printf("10000 objects on 32768 x 32768, cells of %.0f:\n",
                static_cast<double>(world.spatial().cell_size()));
    bench_queries(world, at);
    measure("set_position, a short step", kRounds, [&](std::size_t i) {
        const auto s = static_cast<std::uint32_t>(i % world.size());
        const Vec3 p = world.position(s);
        world.set_position(s, {p.x + 25, p.y, p.z});
        return std::size_t{1};
    });
    return 0;
}

int query_bench(sim::Simulation& sim) {
    const sim::World& world = sim.world();
    if (world.size() == 0) {
        std::printf("the map has no objects\n");
        return 1;
    }
    std::vector<Vec3> at;
    for (std::size_t i = 0; i < 1024; ++i) {
        at.push_back(world.position(static_cast<std::uint32_t>((i * 7919) % world.size())));
    }
    std::printf("%zu objects, cells of %.0f:\n", world.size(),
                static_cast<double>(world.spatial().cell_size()));
    bench_queries(world, at);

    std::vector<sim::ObjectId> vehicles;
    for (const auto& m : world.movers()) {
        if (m.vehicle_like()) {
            vehicles.push_back(m.id);
        }
    }
    if (vehicles.empty()) {
        return 0;
    }
    // A tick apart, so that every search is a real one, then the same answers again.
    constexpr int kRoutes = 200;
    const auto unit = [&](std::size_t i) { return vehicles[i % vehicles.size()]; };
    sim.tick();
    measure("driving distance, first time", kRoutes, [&](std::size_t i) {
        return static_cast<std::size_t>(sim.driving_distance(unit(i), at[i % at.size()]) >= 0);
    });
    measure("driving distance, remembered", kRoutes, [&](std::size_t i) {
        return static_cast<std::size_t>(sim.driving_distance(unit(i), at[i % at.size()]) >= 0);
    });
    sim::QueryFilter filter;
    filter.kinds = sim::kQueryVehicles;
    measure("nearest by road, 8 candidates", 50, [&](std::size_t i) {
        sim.tick();
        return static_cast<std::size_t>(sim.nearest_by_road(at[(i * 13) % at.size()], filter, 8) !=
                                        sim::kNoObject);
    });
    return 0;
}

} // namespace oe::simtool
