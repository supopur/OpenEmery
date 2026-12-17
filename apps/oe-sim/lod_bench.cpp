// oe-sim lod-bench: the cost of a tick on a large synthetic map with and without simulation LOD.
#include "lod_bench.hpp"

#include "oe/model/map.hpp"
#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <numeric>
#include <random>
#include <unordered_set>
#include <vector>

namespace oe::simtool {
namespace {

using namespace oe;

struct Result {
    double avg = 0, median = 0, p99 = 0, max = 0;
    double movement = 0, fire = 0;
    double moving = 0;
    std::uint32_t tiers[3] = {0, 0, 0};
    std::uint32_t fire_tiers[3] = {0, 0, 0};
    std::size_t arrived = 0, spawned_trips = 0;
    std::uint32_t burning = 0, active = 0;
    double build_ms = 0;
    std::size_t objects = 0;
};

model::Map make_map(int size) {
    model::Map m;
    const float side = 32768.0f * static_cast<float>(size);
    const float spacing = 1024;
    const auto n = static_cast<std::uint32_t>(side / spacing) + 1;
    m.terrain.width = n;
    m.terrain.height = n;
    m.terrain.spacing = spacing;
    m.terrain.origin = {-side / 2, -side / 2};
    m.terrain.heights.assign(static_cast<std::size_t>(n) * n, 0.0f);
    // A street grid every 4,096 units, a point at every crossing.
    const int lines = static_cast<int>(side / 4096) + 1;
    const float step = (side - 2) / static_cast<float>(lines - 1);
    std::uint32_t id = 1000;
    for (int dir = 0; dir < 2; ++dir) {
        for (int l = 0; l < lines; ++l) {
            model::MapEntity e;
            e.kind = model::MapEntityKind::Street;
            e.id = id++;
            e.name = "street";
            const float c = -side / 2 + 1 + static_cast<float>(l) * step;
            for (int k = 0; k < lines; ++k) {
                const float v = -side / 2 + 1 + static_cast<float>(k) * step;
                e.points.push_back(dir == 0 ? Vec3{v, c, 0} : Vec3{c, v, 0});
            }
            e.widths.assign(e.points.size(), 300);
            e.widths.back() = 0;
            m.entities.push_back(std::move(e));
        }
    }
    return m;
}

Result run(const LodBenchOptions& o, bool lod) {
    Result r;
    const model::Map map = make_map(o.size);
    static const model::FireMaterials materials = [] {
        model::FireMaterial wood;
        wood.name = "WoodCrate";
        wood.ignition_heat = 2000;
        wood.heat_output = 1000;
        wood.burn_time = 60;
        wood.growth_time = 10;
        wood.cooling = 20;
        return model::FireMaterials{{wood}};
    }();
    sim::SimSetup setup;
    setup.lod.enabled = lod;
    setup.vehicle_sizes["car.e4p"] = {300.0f, 120.0f};
    setup.fire.materials = &materials;
    model::FirePrototype crate;
    model::FireChildSpec c;
    c.name = "FireObject";
    c.inner_radius = 60;
    c.outer_radius = 600;
    c.material = "WoodCrate";
    crate.children.push_back(c);
    setup.fire.prototypes["crate.e4p"] = crate;

    const auto t0 = std::chrono::steady_clock::now();
    sim::Simulation s(map, setup);
    r.build_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();

    std::mt19937 rng(o.seed);
    const float half = 32768.0f * static_cast<float>(o.size) / 2 - 2000;
    std::uniform_real_distribution<float> any(-half, half);
    const auto& nodes = s.roads().nodes();
    const auto node = [&] { return nodes[rng() % nodes.size()]; };
    // The players: a camera in the middle of the map, and units owned apart from it.
    s.submit({sim::PlayerId{1}, sim::cmd::ReportCamera{{0, 0, 4000}, {0, 0.6f, -0.8f}}});
    for (int i = 0; i < o.units; ++i) {
        s.submit(sim::cmd::Spawn{sim::ObjectKind::Person, "squad.e4p", "", {any(rng), any(rng), 0}, 0, sim::PlayerId{1}});
    }
    std::unordered_set<std::uint32_t> traffic;
    for (int i = 0; i < o.vehicles; ++i) {
        const sim::ObjectId id = s.world().next_id();
        const Vec3 at = node();
        s.execute(sim::cmd::Spawn{sim::ObjectKind::Vehicle, "car.e4p", "", at, 0, sim::kNoPlayer});
        s.execute(sim::cmd::MoveTo{id, node()});
        traffic.insert(id.value);
    }
    for (int i = 0; i < o.persons; ++i) {
        const sim::ObjectId id = s.world().next_id();
        const Vec3 at{any(rng), any(rng), 0};
        s.execute(sim::cmd::Spawn{sim::ObjectKind::Person, "civil.e4p", "", at, 0, sim::kNoPlayer});
        s.execute(sim::cmd::MoveTo{id, {at.x + any(rng) * 0.05f, at.y + any(rng) * 0.05f, 0}});
        traffic.insert(id.value);
    }
    std::vector<sim::ObjectId> crates;
    for (int i = 0; i < o.fires; ++i) {
        const sim::ObjectId id = s.world().next_id();
        s.execute(sim::cmd::Spawn{sim::ObjectKind::Object, "crate.e4p", "", {any(rng), any(rng), 0}, 0, sim::kNoPlayer});
        crates.push_back(id);
    }
    for (std::size_t i = 0; i < crates.size(); i += 10) {
        s.execute(sim::cmd::Ignite{crates[i], {}, 0});
    }
    r.objects = s.world().size();

    std::vector<double> total;
    double movement = 0, fire = 0, moving = 0;
    for (int i = 0; i < o.ticks; ++i) {
        s.tick();
        const auto& st = s.stats();
        for (const auto& e : s.events()) {
            if (const auto* f = std::get_if<sim::event::ActionFinished>(&e); f && traffic.count(f->object.value)) {
                r.arrived += f->success ? 1 : 0;
                // Another trip: the cars keep driving, the people keep walking.
                if (const sim::Mover* m = s.world().mover(f->object)) {
                    const Vec3 here = s.world().position(m->slot);
                    s.submit(sim::cmd::MoveTo{f->object, m->vehicle_like() ? node()
                                                                            : Vec3{here.x + any(rng) * 0.05f,
                                                                                   here.y + any(rng) * 0.05f, 0}});
                    ++r.spawned_trips;
                }
            }
        }
        if (i < 40) {
            continue; // the first routes are planned in these
        }
        total.push_back(st.total_ms);
        movement += st.movement_ms;
        fire += st.fire_ms;
        moving += st.moving;
        r.burning = std::max(r.burning, s.fire().stats().burning);
        r.active = std::max(r.active, s.fire().stats().active);
        for (int t = 0; t < 3; ++t) {
            r.tiers[t] = st.lod.tier_count[t];
            r.fire_tiers[t] = st.lod.fire_tier_count[t];
        }
    }
    std::sort(total.begin(), total.end());
    const double n = static_cast<double>(total.size());
    r.avg = std::accumulate(total.begin(), total.end(), 0.0) / n;
    r.median = total[total.size() / 2];
    r.p99 = total[static_cast<std::size_t>(0.99 * n)];
    r.max = total.back();
    r.movement = movement / n;
    r.fire = fire / n;
    r.moving = moving / n;
    return r;
}

void print(const char* name, const Result& r) {
    std::printf("%-8s per tick: avg %.3f ms, median %.3f, p99 %.3f, max %.3f | movement %.3f ms, fire %.3f ms | "
                "moving %.0f | arrived %zu\n",
                name, r.avg, r.median, r.p99, r.max, r.movement, r.fire, r.moving, r.arrived);
}

} // namespace

int lod_bench(const LodBenchOptions& o) {
    std::printf("map %d x %d (units of 32,768), %d vehicles, %d persons, %d crates (a tenth lit), %d player units, "
                "%d ticks\n",
                o.size, o.size, o.vehicles, o.persons, o.fires, o.units, o.ticks);
    Result off;
    if (!o.only_on) {
        off = run(o, false);
    }
    const Result on = run(o, true);
    std::printf("built %zu objects in %.0f ms\n", on.objects, on.build_ms);
    if (!o.only_on) {
        print("LOD off", off);
    }
    print("LOD on", on);
    std::printf("movers by tier at the end: full %u, reduced %u, coarse %u; fires by tier at the last refresh: "
                "full %u, reduced %u, coarse %u (up to %u burning, %u active)\n",
                on.tiers[0], on.tiers[1], on.tiers[2], on.fire_tiers[0], on.fire_tiers[1], on.fire_tiers[2],
                on.burning, on.active);
    if (!o.only_on && on.avg > 0) {
        std::printf("saving: %.2fx per tick on average (%.2fx movement, %.2fx fire), p99 %.2fx\n", off.avg / on.avg,
                    on.movement > 0 ? off.movement / on.movement : 0.0, on.fire > 0 ? off.fire / on.fire : 0.0,
                    on.p99 > 0 ? off.p99 / on.p99 : 0.0);
    }
    return 0;
}

} // namespace oe::simtool
