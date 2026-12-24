// `oe-sim drive-check`: a car on the run and a police car after it, started on random streets of
// a map, and what their driving looks like in numbers: kerb, wall and prop hits, slides past
// corners, stalls, time with the middle of the car off the road, and weaving (the steering
// changing sides). Run it before and after a change to the driving (docs/sim.md "Debugging traffic").
#include "drive_check.hpp"

#include "oe/sim/path_trace.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <random>
#include <string>
#include <vector>

namespace oe::simtool {

using namespace oe::sim;

namespace {

std::string lower(std::string s) {
    for (char& c : s) {
        c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    }
    return s;
}

// A prototype the map places as a vehicle whose path contains one of `words`.
std::string placed_vehicle(const model::Map& map, std::initializer_list<const char*> words) {
    for (const auto& o : map.objects) {
        if (o.kind != model::MapObjectKind::Vehicle) {
            continue;
        }
        const std::string p = lower(o.prototype);
        for (const char* w : words) {
            if (p.find(w) != std::string::npos) {
                return o.prototype;
            }
        }
    }
    return {};
}

struct Track {
    float distance = 0;   // driven
    float driving = 0;    // seconds with somewhere to go
    float stalled = 0;    // seconds of those hardly moving
    float off_road = 0;   // seconds with the middle of the car beyond the road's edge
    int weaves = 0;       // the steering changing sides while going straight on
    float last_turn = 0;  // last heading change per second
    Vec3 last{};
    float last_heading = 0;
    bool started = false;

    void step(const sim::Simulation& s, const sim::Mover& m, float dt, bool active) {
        const Vec3 p = s.world().position(m.slot);
        if (started && active) {
            distance += sim::distance_xy(p, last);
            driving += dt;
            if (std::abs(m.speed) < 50) {
                stalled += dt;
            }
            if (const auto road = s.roads().nearest(p, false, 3000); road) {
                const float hw = s.roads().edges()[road->edge].half_width;
                if (road->distance > hw + 20) {
                    off_road += dt;
                }
            }
            const float turn = sim::wrap_angle(m.heading - last_heading) / dt;
            // A swing to the other side above 0.25 rad/s counts once.
            if (std::abs(turn) > 0.25f && std::abs(last_turn) > 0.25f && (turn > 0) != (last_turn > 0) &&
                std::abs(m.speed) > 200) {
                ++weaves;
            }
            if (std::abs(turn) > 0.25f) {
                last_turn = turn;
            }
        }
        last = p;
        last_heading = m.heading;
        started = true;
    }
};

} // namespace

int drive_check(const model::Map& map, sim::SimSetup setup, const DriveCheckOptions& o) {
    const std::string getaway = !o.getaway.empty() ? o.getaway : placed_vehicle(map, {"civil", "ziv", "car"});
    std::string police = !o.police.empty() ? o.police : placed_vehicle(map, {"polic", "polizei", "pol_"});
    if (police.empty()) {
        police = getaway;
    }
    if (getaway.empty()) {
        std::fprintf(stderr, "drive-check: no vehicle prototype (give --getaway)\n");
        return 1;
    }
    std::printf("getaway %s, police %s\n", getaway.c_str(), police.c_str());
    setup.traffic = o.traffic;
    std::mt19937 rng(o.seed);
    Track total_car, total_police;
    sim::DrivingStats total_stats;
    int caught = 0, runs = 0;
    const int run_count = o.at.empty() ? o.runs : 1;
    for (int run = 0; run < run_count; ++run) {
        setup.seed = o.seed + static_cast<std::uint32_t>(run);
        sim::Simulation s(map, setup);
        const auto& edges = s.roads().edges();
        const auto& nodes = s.roads().nodes();
        if (edges.empty()) {
            std::fprintf(stderr, "drive-check: the map has no roads\n");
            return 1;
        }
        // A street long and wide enough, in the playable part of the map.
        Vec3 start{}, dir{1, 0, 0};
        bool found = false;
        for (int attempt = 0; attempt < 500 && !found; ++attempt) {
            const auto& e = edges[std::uniform_int_distribution<std::size_t>(0, edges.size() - 1)(rng)];
            if (e.water || e.length < 900 || e.half_width < 80) {
                continue;
            }
            const Vec3 a = nodes[e.a], b = nodes[e.b];
            dir = (b - a) * (1 / std::max(1.0f, sim::distance_xy(a, b)));
            start = sim::lerp(a, b, 0.7f) + Vec3{dir.y, -dir.x, 0} * (e.half_width * 0.5f);
            const Vec3 behind = start - dir * 650;
            found = s.grid().passable(sim::MoverClass::Car, start.x, start.y) &&
                    s.grid().passable(sim::MoverClass::Car, behind.x, behind.y);
        }
        if (!found || (o.only >= 0 && run != o.only)) {
            continue;
        }
        float heading = std::atan2(dir.y, dir.x);
        Vec3 police_start = start - dir * 650;
        float police_heading = heading;
        const auto pose = [](const std::string& text, Vec3& p, float& h) {
            float x = 0, y = 0, degrees = 0;
            if (std::sscanf(text.c_str(), "%f,%f,%f", &x, &y, &degrees) != 3) {
                return false;
            }
            p = {x, y, 0};
            h = degrees * std::numbers::pi_v<float> / 180;
            return true;
        };
        if (!o.at.empty()) {
            if (!pose(o.at, start, heading)) {
                std::fprintf(stderr, "drive-check: --at wants x,y,degrees\n");
                return 1;
            }
            dir = {std::cos(heading), std::sin(heading), 0};
            police_start = start - dir * 650;
            police_heading = heading;
            if (!o.police_at.empty() && !pose(o.police_at, police_start, police_heading)) {
                std::fprintf(stderr, "drive-check: --police-at wants x,y,degrees\n");
                return 1;
            }
        }
        const sim::ObjectId car = s.world().next_id();
        s.submit(sim::cmd::Spawn{sim::ObjectKind::Vehicle, getaway, "getaway", start, heading, sim::kNoPlayer});
        s.tick();
        const sim::ObjectId cop = s.world().next_id();
        s.submit(sim::cmd::Spawn{sim::ObjectKind::Vehicle, police, "police", police_start, police_heading,
                                 sim::PlayerId{1}});
        s.tick();
        if (!s.world().mover(car) || !s.world().mover(cop)) {
            std::fprintf(stderr, "drive-check: could not spawn the vehicles\n");
            return 1;
        }
        s.submit(sim::cmd::SetVehicleRole{car, 28}); // VT_GANGSTER_GETAWAY
        s.submit(sim::cmd::Escape{car, 3});
        const int ticks = static_cast<int>(o.seconds / s.dt());
        const sim::ObjectId traced = o.trace == "car" ? car : o.trace == "police" ? cop : sim::ObjectId{};
        if (traced) {
            s.trace_path(traced);
        }
        std::uint32_t last_plan = 0;
        float standing = 0;
        Track t_car, t_cop;
        bool pursuing = false;
        float done_at = -1;
        for (int i = 0; i < ticks; ++i) {
            if (!pursuing && static_cast<float>(i) * s.dt() >= 2) {
                s.submit(sim::cmd::Pursue{cop, car});
                pursuing = true;
            }
            s.tick();
            const sim::Mover* mc = s.world().mover(car);
            const sim::Mover* mp = s.world().mover(cop);
            if (!mc || !mp) {
                break;
            }
            const bool running = !mc->gave_up;
            if (traced) {
                const double now = static_cast<double>(i) * static_cast<double>(s.dt());
                for (const sim::PathPlan& plan : s.traced_plans()) {
                    if (plan.serial <= last_plan) {
                        continue;
                    }
                    last_plan = plan.serial;
                    std::printf("  t %5.1f plan %u %s from (%.0f %.0f) to (%.0f %.0f), %zu points:\n", now, plan.serial,
                                plan.ok ? "ok" : "FAILED", static_cast<double>(plan.from.x),
                                static_cast<double>(plan.from.y), static_cast<double>(plan.target.x),
                                static_cast<double>(plan.target.y), plan.route.size());
                    for (const std::string& line : plan.log) {
                        std::printf("      %s\n", line.c_str());
                    }
                }
                const sim::Mover* tm = s.world().mover(traced);
                standing = std::abs(tm->speed) < 5 ? standing + s.dt() : 0;
                if (standing >= 1 && standing < 1 + s.dt() * 0.5f) {
                    const sim::PathLive live = s.path_live();
                    std::printf("  t %5.1f %s stands at (%.0f %.0f) heading %.2f, %.0f x %.0f; blocked %.1f s, jam %.1f s,"
                                " blocker %u (kind %d, speed %.0f), gap %.0f, lane offset %.0f, recovery in %.1f s\n",
                                now, o.trace.c_str(), static_cast<double>(live.position.x),
                                static_cast<double>(live.position.y), static_cast<double>(live.heading),
                                static_cast<double>(live.length), static_cast<double>(live.width),
                                static_cast<double>(live.blocked_time), static_cast<double>(live.jam_time),
                                live.blocker.value,
                                s.world().mover(live.blocker)
                                    ? static_cast<int>(s.world().kind(s.world().slot(live.blocker)))
                                    : -1,
                                s.world().mover(live.blocker)
                                    ? static_cast<double>(s.world().mover(live.blocker)->speed)
                                    : 0.0,
                                static_cast<double>(live.gap),
                                static_cast<double>(live.lane_offset), static_cast<double>(tm->recovery_delay));
                    if (const sim::Mover* b = s.world().mover(live.blocker)) {
                        const Vec3 at = s.world().position(b->slot);
                        std::printf("      blocker '%s' at (%.0f %.0f %.0f), the car at height %.0f\n",
                                    s.world().prototype(b->slot).c_str(), static_cast<double>(at.x),
                                    static_cast<double>(at.y), static_cast<double>(at.z),
                                    static_cast<double>(live.position.z));
                    }
                    for (std::size_t k = live.next > 0 ? live.next - 1 : 0; k < live.route.size() && k < live.next + 4; ++k) {
                        std::printf("      route %zu%s (%.0f %.0f) gear %d\n", k, k == live.next ? " next" : "",
                                    static_cast<double>(live.route[k].x), static_cast<double>(live.route[k].y),
                                    k < tm->route.size() ? static_cast<int>(tm->route[k].gear) : 0);
                    }
                    const float c = std::cos(live.heading), sn = std::sin(live.heading);
                    for (const sim::PathBox& b : live.obstacles) {
                        const Vec3 rel = b.position - live.position;
                        const float ahead = rel.x * c + rel.y * sn, side = rel.x * sn - rel.y * c;
                        if (std::abs(ahead) < live.length + b.length && std::abs(side) < live.width + b.width + 100) {
                            std::printf("      obstacle %u: %.0f ahead, %.0f right, %.0f x %.0f, heading %.2f\n",
                                        b.id.value, static_cast<double>(ahead), static_cast<double>(side),
                                        static_cast<double>(b.length), static_cast<double>(b.width),
                                        static_cast<double>(b.heading));
                        }
                    }
                    std::size_t cells = 0;
                    for (const Vec3& cell : live.blocked_cells) {
                        cells += sim::distance_xy(cell, live.position) < live.length ? 1 : 0;
                    }
                    std::printf("      blocked grid cells within its length: %zu\n", cells);
                }
            }
            t_car.step(s, *mc, s.dt(), running);
            t_cop.step(s, *mp, s.dt(), running && pursuing);
            if (!running && done_at < 0) {
                done_at = static_cast<float>(i) * s.dt();
            }
            if (o.verbose && i % (o.only >= 0 ? 4 : static_cast<int>(1 / s.dt())) == 0) {
                const Vec3 pc = s.world().position(mc->slot), pp = s.world().position(mp->slot);
                std::printf("  t %5.1f car (%7.0f %7.0f) h %5.2f v %4.0f off %5.1f free %5.0f jam %4.1f rev %3.1f next %u/%zu"
                            " | police (%7.0f %7.0f) v %4.0f free %5.0f jam %4.1f rev %3.1f gap %5.0f | walls %llu slides %llu\n",
                            static_cast<double>(i) * static_cast<double>(s.dt()), static_cast<double>(pc.x),
                            static_cast<double>(pc.y), static_cast<double>(mc->heading), static_cast<double>(mc->speed),
                            static_cast<double>(mc->lane_offset), static_cast<double>(std::min(mc->lane_free, 99999.0f)),
                            static_cast<double>(mc->jam_time), static_cast<double>(mc->reverse_time), mc->next,
                            mc->route.size(), static_cast<double>(pp.x), static_cast<double>(pp.y),
                            static_cast<double>(mp->speed), static_cast<double>(std::min(mp->lane_free, 99999.0f)),
                            static_cast<double>(mp->jam_time), static_cast<double>(mp->reverse_time),
                            static_cast<double>(sim::distance_xy(pc, pp)),
                            static_cast<unsigned long long>(s.driving_stats().static_blocks),
                            static_cast<unsigned long long>(s.driving_stats().slides));
                // With --trace: the traced vehicle's route from the leg it drives, to see where it heads.
                if (const sim::Mover* tm = traced ? s.world().mover(traced) : nullptr; tm && tm->next > 0) {
                    std::printf("      route of %zu:", tm->route.size());
                    for (std::size_t k = tm->next - 1; k < tm->route.size() && k < tm->next + 5; ++k) {
                        std::printf(" (%.0f %.0f%s)", static_cast<double>(tm->route[k].position.x),
                                    static_cast<double>(tm->route[k].position.y),
                                    tm->route[k].gear > 0 ? " fwd" : tm->route[k].gear < 0 ? " rev" : "");
                    }
                    std::printf("\n");
                }
            }
        }
        const auto& st = s.driving_stats();
        std::printf("run %d at (%.0f %.0f): car %.0f units in %.0f s, stalled %.1f s, off road %.1f s, %d weaves; "
                    "police %.0f units, stalled %.1f s, off road %.1f s, %d weaves; walls %llu, vehicles %llu, "
                    "slides %llu, shifts %llu, yields %llu, ghosts %llu, phasings %llu; %s\n",
                    run, static_cast<double>(start.x), static_cast<double>(start.y),
                    static_cast<double>(t_car.distance), static_cast<double>(t_car.driving),
                    static_cast<double>(t_car.stalled), static_cast<double>(t_car.off_road), t_car.weaves,
                    static_cast<double>(t_cop.distance), static_cast<double>(t_cop.stalled),
                    static_cast<double>(t_cop.off_road), t_cop.weaves,
                    static_cast<unsigned long long>(st.static_blocks), static_cast<unsigned long long>(st.vehicle_blocks),
                    static_cast<unsigned long long>(st.slides), static_cast<unsigned long long>(st.lane_shifts),
                    static_cast<unsigned long long>(st.yields), static_cast<unsigned long long>(st.ghosts),
                    static_cast<unsigned long long>(st.phasings),
                    done_at >= 0 ? ("done for after " + std::to_string(static_cast<int>(done_at)) + " s").c_str()
                                 : "still running");
        ++runs;
        caught += done_at >= 0 ? 1 : 0;
        for (Track* pair : {&total_car, &total_police}) {
            const Track& t = pair == &total_car ? t_car : t_cop;
            pair->distance += t.distance;
            pair->driving += t.driving;
            pair->stalled += t.stalled;
            pair->off_road += t.off_road;
            pair->weaves += t.weaves;
        }
        total_stats.static_blocks += st.static_blocks;
        total_stats.vehicle_blocks += st.vehicle_blocks;
        total_stats.slides += st.slides;
        total_stats.lane_shifts += st.lane_shifts;
        total_stats.yields += st.yields;
        total_stats.ghosts += st.ghosts;
        total_stats.phasings += st.phasings;
    }
    const auto per_km = [](int n, float d) { return d > 0 ? static_cast<double>(n) * 100000.0 / static_cast<double>(d) : 0.0; };
    std::printf("\n%d runs, %d ended with the car done for\n", runs, caught);
    std::printf("car:    %.0f units, avg %.0f u/s, stalled %.1f%%, off road %.1f%%, weaves %.1f per 100k units\n",
                static_cast<double>(total_car.distance),
                static_cast<double>(total_car.distance / std::max(1.0f, total_car.driving)),
                static_cast<double>(100 * total_car.stalled / std::max(1.0f, total_car.driving)),
                static_cast<double>(100 * total_car.off_road / std::max(1.0f, total_car.driving)),
                per_km(total_car.weaves, total_car.distance));
    std::printf("police: %.0f units, avg %.0f u/s, stalled %.1f%%, off road %.1f%%, weaves %.1f per 100k units\n",
                static_cast<double>(total_police.distance),
                static_cast<double>(total_police.distance / std::max(1.0f, total_police.driving)),
                static_cast<double>(100 * total_police.stalled / std::max(1.0f, total_police.driving)),
                static_cast<double>(100 * total_police.off_road / std::max(1.0f, total_police.driving)),
                per_km(total_police.weaves, total_police.distance));
    std::printf("steps refused: walls/props %llu, vehicles %llu; slides %llu, lane shifts %llu, yields %llu, "
                "ghosts %llu, phasings %llu\n",
                static_cast<unsigned long long>(total_stats.static_blocks),
                static_cast<unsigned long long>(total_stats.vehicle_blocks),
                static_cast<unsigned long long>(total_stats.slides),
                static_cast<unsigned long long>(total_stats.lane_shifts),
                static_cast<unsigned long long>(total_stats.yields), static_cast<unsigned long long>(total_stats.ghosts),
                static_cast<unsigned long long>(total_stats.phasings));
    return 0;
}

} // namespace oe::simtool
