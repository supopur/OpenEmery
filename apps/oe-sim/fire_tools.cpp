#include "fire_tools.hpp"

#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <random>
#include <sstream>
#include <unordered_map>

namespace oe::simtool {
namespace {

using sim::ObjectId;

struct Tally {
    std::size_t ignited = 0, burnt_out = 0, extinguished = 0, explosions = 0, collapses = 0, destroyed = 0,
                injured = 0, half = 0, full = 0;
};

void count(const std::vector<sim::Event>& events, Tally& t, double now,
           std::unordered_map<std::uint32_t, double>* first_burning,
           std::unordered_map<std::uint32_t, double>* full_burned) {
    for (const auto& e : events) {
        if (const auto* i = std::get_if<sim::event::Ignited>(&e)) {
            ++t.ignited;
            if (first_burning && i->object) {
                first_burning->emplace(i->object.value, now);
            }
        } else if (std::holds_alternative<sim::event::BurntOut>(e)) {
            ++t.burnt_out;
        } else if (std::holds_alternative<sim::event::Extinguished>(e)) {
            ++t.extinguished;
        } else if (std::holds_alternative<sim::event::Exploded>(e)) {
            ++t.explosions;
        } else if (std::holds_alternative<sim::event::Collapsed>(e)) {
            ++t.collapses;
        } else if (std::holds_alternative<sim::event::Destroyed>(e)) {
            ++t.destroyed;
        } else if (std::holds_alternative<sim::event::Injured>(e)) {
            ++t.injured;
        } else if (const auto* s = std::get_if<sim::event::BurnStatusChanged>(&e)) {
            if (s->status == sim::BurnStatus::HalfBurned) {
                ++t.half;
            } else if (s->status == sim::BurnStatus::FullBurned) {
                ++t.full;
                if (full_burned) {
                    full_burned->emplace(s->object.value, now);
                }
            }
        }
    }
}

std::vector<ObjectId> pick(const sim::Simulation& s, const FireOptions& o, int how_many) {
    std::vector<ObjectId> out;
    for (const auto& name : o.ignite) {
        const ObjectId id = s.world().find_by_name(name);
        if (!id) {
            std::fprintf(stderr, "no object named '%s'\n", name.c_str());
        } else if (!s.fire().has_fire(id)) {
            std::fprintf(stderr, "'%s' cannot burn (no fire children or material)\n", name.c_str());
        } else {
            out.push_back(id);
        }
    }
    std::vector<ObjectId> candidates;
    for (std::uint32_t slot = 0; slot < s.world().size(); ++slot) {
        const ObjectId id = s.world().id(slot);
        const auto kind = s.world().kind(slot);
        if (kind == sim::ObjectKind::Person || kind == sim::ObjectKind::Vehicle) {
            continue;
        }
        if (o.houses_only && kind != sim::ObjectKind::House && kind != sim::ObjectKind::OpenHouse) {
            continue;
        }
        if (s.fire().num_fire_children(id) > 0) {
            candidates.push_back(id);
        }
    }
    std::mt19937 rng(o.seed);
    std::shuffle(candidates.begin(), candidates.end(), rng);
    for (int i = 0; i < how_many && i < static_cast<int>(candidates.size()); ++i) {
        out.push_back(candidates[static_cast<std::size_t>(i)]);
    }
    return out;
}

const char* kind_name(sim::ObjectKind k) {
    switch (k) {
    case sim::ObjectKind::Object: return "object";
    case sim::ObjectKind::House: return "house";
    case sim::ObjectKind::OpenHouse: return "open house";
    case sim::ObjectKind::Vehicle: return "vehicle";
    case sim::ObjectKind::Person: return "person";
    }
    return "?";
}

double percentile(std::vector<double> v, double p) {
    if (v.empty()) {
        return 0;
    }
    std::sort(v.begin(), v.end());
    return v[std::min(v.size() - 1, static_cast<std::size_t>(p * static_cast<double>(v.size())))];
}

} // namespace

bool apply_fire_params(sim::SimSetup& setup, const FireOptions& o) {
    if (!o.params_file.empty()) {
        std::ifstream in(o.params_file);
        if (!in) {
            std::fprintf(stderr, "cannot read %s\n", o.params_file.c_str());
            return false;
        }
        std::stringstream ss;
        ss << in.rdbuf();
        const auto r = setup.fire.params.read_text(ss.str());
        if (!r) {
            std::fprintf(stderr, "%s: %s\n", o.params_file.c_str(), r.error().message.c_str());
            return false;
        }
    }
    for (const auto& p : o.params) {
        const auto eq = p.find('=');
        if (eq == std::string::npos) {
            std::fprintf(stderr, "--param needs name=value, got '%s'\n", p.c_str());
            return false;
        }
        char* end = nullptr;
        const std::string value = p.substr(eq + 1);
        const float v = std::strtof(value.c_str(), &end);
        if (value.empty() || *end != 0 || !setup.fire.params.set(p.substr(0, eq), v)) {
            std::fprintf(stderr, "bad parameter '%s'\n", p.c_str());
            return false;
        }
    }
    return true;
}

int fire_run(const model::Map& map, sim::SimSetup setup, const FireOptions& o) {
    if (!apply_fire_params(setup, o)) {
        return 2;
    }
    setup.traffic = o.traffic;
    sim::Simulation s(map, setup);
    std::size_t houses = 0, objects = 0;
    for (std::uint32_t slot = 0; slot < s.world().size(); ++slot) {
        const ObjectId id = s.world().id(slot);
        if (s.fire().num_fire_children(id) > 0) {
            ++objects;
            const auto k = s.world().kind(slot);
            houses += k == sim::ObjectKind::House || k == sim::ObjectKind::OpenHouse;
        }
    }
    std::printf("%zu fires; %zu objects with fire children (%zu houses); %zu map fires\n", s.fire().size(), objects,
                houses, s.fire().map_fires().size());
    const auto start = pick(s, o, o.ignite.empty() && o.ignite_count == 0 ? 1 : o.ignite_count);
    if (start.empty()) {
        std::fprintf(stderr, "nothing to set burning\n");
        return 1;
    }
    s.execute(sim::cmd::SetWind{{o.wind_x, o.wind_y, 0}, o.wind_speed});
    for (const ObjectId id : start) {
        const std::uint32_t slot = s.world().slot(id);
        const Vec3 p = s.world().position(slot);
        std::printf("set burning: #%u %s '%s' (%s), %zu fire children, at (%.0f, %.0f)\n", id.value,
                    kind_name(s.world().kind(slot)), s.world().name(slot).c_str(), s.world().prototype(slot).c_str(),
                    s.fire().num_fire_children(id), static_cast<double>(p.x), static_cast<double>(p.y));
        s.execute(sim::cmd::Ignite{id, {}, 0});
    }
    Tally t;
    std::unordered_map<std::uint32_t, double> first_burning, full_burned;
    for (const ObjectId id : start) {
        first_burning.emplace(id.value, 0.0);
    }
    const int ticks = static_cast<int>(std::lround(o.seconds / s.dt()));
    const int report_every = std::max(1, static_cast<int>(std::lround(o.report / s.dt())));
    double fire_ms = 0, fire_max = 0;
    std::printf("%8s %8s %8s %8s %8s %8s %8s %8s %10s\n", "time", "burning", "fires", "caught", "half", "full",
                "explode", "injured", "fire ms");
    for (int i = 1; i <= ticks; ++i) {
        s.tick();
        count(s.events(), t, s.time(), &first_burning, &full_burned);
        fire_ms += s.stats().fire_ms;
        fire_max = std::max(fire_max, s.stats().fire_ms);
        if (i % report_every == 0 || i == ticks) {
            std::printf("%7.0fs %8zu %8u %8zu %8zu %8zu %8zu %8zu %10.4f\n", s.time(), s.fire().num_burning_objects(),
                        s.fire().stats().burning, first_burning.size() - start.size(), t.half, t.full, t.explosions,
                        t.injured, fire_ms / i);
        }
    }
    // How the fire spread: objects caught, by distance from the nearest start.
    std::map<int, std::pair<int, double>> by_distance; // 1000-unit band -> (count, mean time)
    for (const auto& [id, when] : first_burning) {
        const std::uint32_t slot = s.world().slot(ObjectId{id});
        if (slot == sim::World::kNoSlot || std::find(start.begin(), start.end(), ObjectId{id}) != start.end()) {
            continue;
        }
        float d = 1e30f;
        for (const ObjectId st : start) {
            d = std::min(d, sim::distance_xy(s.world().position(slot), s.world().position(s.world().slot(st))));
        }
        auto& b = by_distance[static_cast<int>(d / 1000)];
        b.second = (b.second * b.first + when) / (b.first + 1);
        ++b.first;
    }
    std::map<std::string, int> by_prototype;
    for (const auto& [id, when] : first_burning) {
        const std::uint32_t slot = s.world().slot(ObjectId{id});
        if (slot != sim::World::kNoSlot) {
            ++by_prototype[std::string(kind_name(s.world().kind(slot))) + " " + s.world().prototype(slot)];
        }
    }
    std::vector<std::pair<int, std::string>> top;
    for (const auto& [p, n] : by_prototype) {
        top.emplace_back(n, p);
    }
    std::sort(top.rbegin(), top.rend());
    std::printf("\ncaught fire, by prototype:\n");
    for (std::size_t i = 0; i < top.size() && i < 12; ++i) {
        std::printf("  %4d %s\n", top[i].first, top[i].second.c_str());
    }
    std::printf("\ncaught fire, by distance from the nearest fire set:\n");
    for (const auto& [band, v] : by_distance) {
        std::printf("  %5d-%5d units: %4d objects, after %.0f s on average\n", band * 1000, band * 1000 + 999, v.first,
                    v.second);
    }
    for (const ObjectId id : start) {
        const auto it = full_burned.find(id.value);
        std::printf("#%u: %s\n", id.value,
                    it == full_burned.end() ? "not fully burned" : ("fully burned after " +
                                                                    std::to_string(static_cast<int>(it->second)) + " s")
                                                                       .c_str());
    }
    std::printf("events: %zu fires caught, %zu burnt out, %zu explosions, %zu collapses, %zu vehicles destroyed, "
                "%zu persons injured\nfire cost per tick: %.4f ms average, %.4f ms max\n",
                t.ignited, t.burnt_out, t.explosions, t.collapses, t.destroyed, t.injured, fire_ms / ticks, fire_max);
    return 0;
}

int fire_bench(const model::Map& map, sim::SimSetup setup, const FireOptions& o) {
    if (!apply_fire_params(setup, o)) {
        return 2;
    }
    setup.traffic = o.traffic;
    const auto t0 = std::chrono::steady_clock::now();
    sim::Simulation s(map, setup);
    const double build_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    const auto start = pick(s, o, o.ignite_count > 0 ? o.ignite_count : 120);
    s.execute(sim::cmd::SetWind{{o.wind_x, o.wind_y, 0}, o.wind_speed});
    for (const ObjectId id : start) {
        s.execute(sim::cmd::Ignite{id, {}, 0});
    }
    std::vector<double> fire, total, spread, objects;
    std::uint32_t max_burning = 0, max_active = 0, max_pairs = 0;
    const int ticks = static_cast<int>(std::lround(o.seconds / s.dt()));
    sim::Snapshot snap;
    double snap_ms = 0;
    for (int i = 0; i < ticks; ++i) {
        s.tick();
        fire.push_back(s.stats().fire_ms);
        spread.push_back(s.fire().stats().spread_ms);
        objects.push_back(s.fire().stats().objects_ms);
        total.push_back(s.stats().total_ms);
        max_burning = std::max(max_burning, s.fire().stats().burning);
        max_active = std::max(max_active, s.fire().stats().active);
        max_pairs = std::max(max_pairs, s.fire().stats().spread_pairs);
        const auto ts = std::chrono::steady_clock::now();
        s.write_snapshot(snap);
        snap_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - ts).count();
    }
    double sum = 0;
    for (const double v : fire) {
        sum += v;
    }
    std::printf("fires: %zu (objects set burning: %zu), build %.1f ms\n", s.fire().size(), start.size(), build_ms);
    std::printf("burning fires: up to %u, active (burning, heated or smoking): up to %u, pairs per spread pass: up "
                "to %u\n",
                max_burning, max_active, max_pairs);
    std::printf("fire per tick: average %.4f ms, p99 %.4f ms, max %.4f ms (whole tick: average %.4f ms)\n",
                sum / static_cast<double>(fire.size()), percentile(fire, 0.99), percentile(fire, 1.0),
                [&] {
                    double a = 0;
                    for (const double v : total) {
                        a += v;
                    }
                    return a / static_cast<double>(total.size());
                }());
    std::printf("  ticks over 1 ms: %zu, over 2 ms: %zu of %zu; slowest at %.1f s\n",
                static_cast<std::size_t>(std::count_if(fire.begin(), fire.end(), [](double v) { return v > 1; })),
                static_cast<std::size_t>(std::count_if(fire.begin(), fire.end(), [](double v) { return v > 2; })),
                fire.size(),
                static_cast<double>(std::max_element(fire.begin(), fire.end()) - fire.begin()) * s.dt());
    std::printf("  of which spread: p99 %.4f ms, max %.4f ms; damage and status: p99 %.4f ms, max %.4f ms\n",
                percentile(spread, 0.99), percentile(spread, 1.0), percentile(objects, 0.99),
                percentile(objects, 1.0));
    std::printf("snapshot write: %.4f ms average; %zu emitters at the end\n", snap_ms / ticks,
                snap.fire_emitters.size());
    return 0;
}

int fire_line(sim::SimSetup setup, const FireOptions& o) {
    if (!apply_fire_params(setup, o)) {
        return 2;
    }
    if (!setup.fire.materials || !setup.fire.materials->find(o.material)) {
        std::fprintf(stderr, "no material '%s' in Specs/materials.xml\n", o.material.c_str());
        return 1;
    }
    model::FirePrototype proto;
    model::FireChildSpec child;
    child.name = "FireObject";
    child.material = o.material;
    child.inner_radius = o.inner > 0 ? o.inner : 1000; // a typical house's fire child
    child.outer_radius = o.outer > 0 ? o.outer : 1400;
    proto.children.push_back(child);
    setup.fire.prototypes = {{"line.e4p", proto}};
    sim::Simulation s(setup);
    std::vector<ObjectId> ids;
    for (int i = 0; i < o.count; ++i) {
        ids.push_back(s.world().next_id());
        s.execute(sim::cmd::Spawn{sim::ObjectKind::House, "line.e4p", "", {static_cast<float>(i) * o.spacing, 0, 0},
                                  0, sim::kNoPlayer});
    }
    s.execute(sim::cmd::SetWind{{o.wind_x, o.wind_y, 0}, o.wind_speed});
    s.execute(sim::cmd::Ignite{ids.front(), {}, 0});
    std::unordered_map<std::uint32_t, double> caught, full;
    caught.emplace(ids.front().value, 0.0);
    Tally t;
    const int ticks = static_cast<int>(std::lround(o.seconds / s.dt()));
    for (int i = 0; i < ticks; ++i) {
        s.tick();
        count(s.events(), t, s.time(), &caught, &full);
    }
    const auto* m = setup.fire.materials->find(o.material);
    std::printf("material %s: ignition %g, output %g/s, burn %g s, growth %g s, cooling %g/s, resistance %g/s\n",
                m->name.c_str(), static_cast<double>(m->ignition_heat), static_cast<double>(m->heat_output),
                static_cast<double>(m->burn_time), static_cast<double>(m->growth_time),
                static_cast<double>(m->cooling), static_cast<double>(m->heat_resistance));
    std::printf("%d objects %.0f units apart (fire child inner %.0f, outer %.0f), wind %.1f m/s along x\n", o.count,
                static_cast<double>(o.spacing), static_cast<double>(child.inner_radius),
                static_cast<double>(child.outer_radius), static_cast<double>(o.wind_speed * o.wind_x));
    for (std::size_t i = 0; i < ids.size(); ++i) {
        const auto c = caught.find(ids[i].value);
        const auto f = full.find(ids[i].value);
        std::printf("  #%zu at %6.0f: caught %s, fully burned %s\n", i, static_cast<double>(i) * o.spacing,
                    c == caught.end() ? "never" : (std::to_string(static_cast<int>(c->second)) + " s").c_str(),
                    f == full.end() ? "no" : (std::to_string(static_cast<int>(f->second)) + " s").c_str());
    }
    return 0;
}

int fire_params(bool markdown) {
    const sim::FireParams p;
    if (!markdown) {
        std::fputs(p.write_text().c_str(), stdout);
        return 0;
    }
    std::printf("| Parameter | Default | Unit | Meaning |\n|---|---|---|---|\n");
    for (const auto& i : sim::FireParams::table()) {
        std::printf("| `%s` | %g | %s | %s |\n", i.name.c_str(), static_cast<double>(*p.get(i.name)), i.unit.c_str(),
                    i.doc.c_str());
    }
    return 0;
}

} // namespace oe::simtool
