#include "fire_tools.hpp"

#include "oe/sim/vec.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <random>
#include <sstream>
#include <unordered_map>

namespace oe::simtool {
namespace {

// Rain from the start (--rain), which wets outdoor fires at once (docs/fire.md "Rain").
sim::cmd::SetWeatherTarget rain_command(float rain) {
    sim::WeatherValues values;
    values.rain = rain;
    return sim::cmd::SetWeatherTarget{sim::kWeatherRain, values, 0.0f};
}

using sim::ObjectId;

struct Tally {
    std::size_t ignited = 0, burnt_out = 0, extinguished = 0, explosions = 0, collapses = 0, destroyed = 0,
                injured = 0, flashovers = 0, flares = 0, half = 0, full = 0;
};

std::string lower_ascii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

sim::ObjectKind infer_kind(std::string_view proto_path, const model::FirePrototype& p) {
    const std::string low = lower_ascii(proto_path);
    if (low.find("openhouse") != std::string::npos) {
        return sim::ObjectKind::OpenHouse;
    }
    if (low.find("vehicle") != std::string::npos || low.find("/car") != std::string::npos) {
        return sim::ObjectKind::Vehicle;
    }
    if (low.find("person") != std::string::npos) {
        return sim::ObjectKind::Person;
    }
    if (low.find("house") != std::string::npos) {
        return sim::ObjectKind::House;
    }
    if (!p.material.empty()) {
        const auto cat = model::classify_material_category(p.material, false);
        if (cat == model::FireCategory::Car || cat == model::FireCategory::Lorry) {
            return sim::ObjectKind::Vehicle;
        }
        if (cat == model::FireCategory::Person) {
            return sim::ObjectKind::Person;
        }
    }
    return p.children.empty() ? sim::ObjectKind::Object : sim::ObjectKind::House;
}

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
        } else if (std::holds_alternative<sim::event::Flashover>(e)) {
            ++t.flashovers;
        } else if (std::holds_alternative<sim::event::FlaredUp>(e)) {
            ++t.flares;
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
    s.execute(rain_command(o.rain));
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
    setup.lod.enabled = !o.no_lod;
    const auto t0 = std::chrono::steady_clock::now();
    sim::Simulation s(map, setup);
    const double build_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    const auto start = pick(s, o, o.ignite_count > 0 ? o.ignite_count : 120);
    if (o.lod_camera) { // the camera stands over the middle of the map
        const auto& t = map.terrain;
        const float k = o.lod_corner ? 0.1f : 0.5f;
        const float cx = t.origin.x + static_cast<float>(t.width - 1) * t.spacing * k;
        const float cy = t.origin.y + static_cast<float>(t.height - 1) * t.spacing * k;
        s.submit({sim::PlayerId{1}, sim::cmd::ReportCamera{{cx, cy - 4000, 5000}, {0, 0.6f, -0.8f}}});
    }
    s.execute(sim::cmd::SetWind{{o.wind_x, o.wind_y, 0}, o.wind_speed});
    s.execute(rain_command(o.rain));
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
    {
        const auto& lod = s.stats().lod;
        std::printf("LOD: %u interests; fires by tier at the last refresh: full %u, reduced %u, coarse %u\n",
                    lod.interests, lod.fire_tier_count[0], lod.fire_tier_count[1], lod.fire_tier_count[2]);
    }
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
    std::string proto_key = "line.e4p";
    sim::ObjectKind kind = sim::ObjectKind::House;
    if (!o.prototype.empty()) {
        proto_key = lower_ascii(o.prototype);
        const auto it = setup.fire.prototypes.find(proto_key);
        if (it == setup.fire.prototypes.end()) {
            std::fprintf(stderr, "prototype '%s' was not loaded\n", o.prototype.c_str());
            return 1;
        }
        kind = infer_kind(proto_key, it->second);
    } else {
        if (!setup.fire.materials || !setup.fire.materials->find(o.material)) {
            std::fprintf(stderr, "no material '%s' in Specs/materials.xml\n", o.material.c_str());
            return 1;
        }
        model::FirePrototype proto;
        model::FireChildSpec child;
        child.name = "FireObject";
        child.material = o.material;
        child.inner_radius = o.inner > 0 ? o.inner : 196.0f;
        child.outer_radius = o.outer > 0 ? o.outer : 350.0f;
        proto.children.push_back(child);
        setup.fire.prototypes = {{proto_key, proto}};
    }

    sim::Simulation s(setup);
    std::vector<ObjectId> ids;
    for (int i = 0; i < o.count; ++i) {
        ids.push_back(s.world().next_id());
        s.execute(sim::cmd::Spawn{kind, proto_key, "", {static_cast<float>(i) * o.spacing, 0, 0}, 0,
                                  sim::kNoPlayer});
    }
    s.execute(sim::cmd::SetWind{{o.wind_x, o.wind_y, 0}, o.wind_speed});
    s.execute(rain_command(o.rain));
    s.execute(sim::cmd::Ignite{ids.front(), {}, 0});

    struct ObjLog {
        double caught = -1.0;
        double flashover = -1.0;
        double whole = -1.0;
        double half = -1.0;
        double full = -1.0;
        double ext = -1.0;
        double overhaul = -1.0;
        double reignited = -1.0;
        float peak_mw = 0.0f;
        bool was_burning = false;
        bool was_out = false;
    };
    std::vector<ObjLog> logs(ids.size());
    logs.front().caught = 0.0;
    logs.front().was_burning = s.fire().is_burning(ids.front());

    const int ticks = static_cast<int>(std::lround(o.seconds / s.dt()));
    const double mpu = s.fire().params().metres_per_unit;
    Tally t;
    std::unordered_map<std::uint32_t, double> dummy_c, dummy_f;

    for (int tick = 1; tick <= ticks; ++tick) {
        const double next_t = static_cast<double>(tick) * s.dt();
        for (const auto& h : o.hoses) {
            if (next_t + 1e-5 < h.start_s) {
                continue;
            }
            const bool cools =
                s.fire().params().agents[static_cast<std::size_t>(h.agent)].cools >= 0.5f;
            if (s.fire().needs_extinguish(ids.front(), {}, cools)) {
                s.execute(sim::cmd::Extinguish{ids.front(), {}, h.agent, h.flow * s.dt(), {}});
            }
        }
        s.tick();
        count(s.events(), t, s.time(), &dummy_c, &dummy_f);

        for (const auto& ev : s.events()) {
            if (const auto* f = std::get_if<sim::event::Flashover>(&ev)) {
                for (std::size_t k = 0; k < ids.size(); ++k) {
                    if (ids[k] == f->object && logs[k].flashover < 0.0) {
                        logs[k].flashover = s.time();
                    }
                }
            } else if (const auto* b = std::get_if<sim::event::BurnStatusChanged>(&ev)) {
                for (std::size_t k = 0; k < ids.size(); ++k) {
                    if (ids[k] == b->object) {
                        if (b->status == sim::BurnStatus::HalfBurned && logs[k].half < 0.0) {
                            logs[k].half = s.time();
                        } else if (b->status == sim::BurnStatus::FullBurned && logs[k].full < 0.0) {
                            logs[k].full = s.time();
                        }
                    }
                }
            }
        }

        for (std::size_t k = 0; k < ids.size(); ++k) {
            const bool burning = s.fire().is_burning(ids[k]);
            const bool smouldering = s.fire().is_smouldering(ids[k]);
            logs[k].peak_mw = std::max(logs[k].peak_mw, s.fire().heat_release(ids[k]));
            if (burning) {
                if (logs[k].caught < 0.0) {
                    logs[k].caught = s.time();
                }
                if (logs[k].was_out && logs[k].reignited < 0.0) {
                    logs[k].reignited = s.time();
                }
                if (logs[k].whole < 0.0 && s.fire().is_completely_burning(ids[k])) {
                    logs[k].whole = s.time();
                }
                logs[k].was_burning = true;
                logs[k].was_out = false;
            } else if (logs[k].was_burning) {
                logs[k].was_out = true;
                if (logs[k].ext < 0.0) {
                    logs[k].ext = s.time();
                }
                if (!smouldering && logs[k].overhaul < 0.0) {
                    logs[k].overhaul = s.time();
                }
            }
        }
    }

    auto fmt_t = [](double v) -> std::string {
        if (v < 0.0) {
            return "-";
        }
        char buf[32];
        std::snprintf(buf, sizeof buf, "%.0fs", v);
        return buf;
    };

    if (!o.prototype.empty()) {
        std::printf("prototype %s (kind %s, %zu fires on #0), %d objects %.0f u (%.1f m) apart\n",
                    o.prototype.c_str(), kind_name(kind),
                    s.fire().num_fire_children(ids.front()) + (s.fire().own_fire(ids.front()) ? 1 : 0),
                    o.count, static_cast<double>(o.spacing), static_cast<double>(o.spacing) * mpu);
    } else {
        const auto* m = setup.fire.materials->find(o.material);
        std::printf("material %s (%s): %d objects %.0f u (%.1f m) apart, wind %.1f m/s along x\n",
                    m->name.c_str(),
                    std::string(model::fire_category_name(s.fire().category(ids.front()))).c_str(),
                    o.count, static_cast<double>(o.spacing), static_cast<double>(o.spacing) * mpu,
                    static_cast<double>(o.wind_speed * o.wind_x));
    }
    if (!o.hoses.empty()) {
        std::printf("hoses on #0:");
        for (const auto& h : o.hoses) {
            std::printf(" %s %.2f L/s @ %.0fs;", std::string(sim::agent_name(h.agent)).c_str(),
                        static_cast<double>(h.flow), static_cast<double>(h.start_s));
        }
        std::printf("\n");
    }
    for (std::size_t k = 0; k < ids.size(); ++k) {
        std::printf("  #%zu (%5.1fm): peak %.2f MW, caught %s, flashover %s, whole %s, ext %s, overhaul %s, reignite %s, "
                    "half %s, full %s\n",
                    k, static_cast<double>(k) * o.spacing * mpu, static_cast<double>(logs[k].peak_mw),
                    fmt_t(logs[k].caught).c_str(), fmt_t(logs[k].flashover).c_str(), fmt_t(logs[k].whole).c_str(),
                    fmt_t(logs[k].ext).c_str(), fmt_t(logs[k].overhaul).c_str(), fmt_t(logs[k].reignited).c_str(),
                    fmt_t(logs[k].half).c_str(), fmt_t(logs[k].full).c_str());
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
