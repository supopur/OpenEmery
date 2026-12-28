// `oe-sim trip-check`: a player's vehicle is put on a street or beside one and sent somewhere, as a
// right click does. Each trip is compared with the shortest way along the streets at top speed.
// Run it before and after a change to routes or driving (docs/sim.md "Debugging traffic").
#include "trip_check.hpp"

#include "oe/sim/path_trace.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <random>
#include <string>
#include <unordered_set>
#include <vector>

namespace oe::simtool {

using namespace oe::sim;

namespace {

constexpr float kArrived = 400;     // the end this close to the target counts as there
constexpr float kSpeedShare = 0.5f; // of the top speed: what a good trip averages, stops and corners included

double d(float v) { return static_cast<double>(v); }

struct Trip {
    float distance = 0, reversed = 0, seconds = 0, standing = 0, off_road = 0, crawling = 0;
    int shunts = 0; // changes between forwards and backwards
    int plans = 0;
    float end = 0;  // from the target when it stopped
    float ideal = 0; // the shortest way, in units
    bool finished = false;
};

// The unit vector to the right of the way from a to b.
Vec3 right_of(Vec3 a, Vec3 b) {
    const float length = std::max(1e-3f, distance_xy(a, b));
    return {(b.y - a.y) / length, -(b.x - a.x) / length, 0};
}

float median(std::vector<float> v) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

} // namespace

int trip_check(const model::Map& map, sim::SimSetup setup, const TripCheckOptions& o) {
    std::vector<std::string> prototypes;
    if (!o.vehicle.empty()) {
        prototypes.push_back(o.vehicle);
    } else {
        for (const auto& object : map.objects) {
            if (object.kind == model::MapObjectKind::Vehicle &&
                std::find(prototypes.begin(), prototypes.end(), object.prototype) == prototypes.end()) {
                prototypes.push_back(object.prototype);
            }
        }
    }
    setup.traffic = o.traffic;
    setup.seed = o.seed;
    setup.unstuck_player_vehicles = !o.strict; // the game's default
    Simulation s(map, setup);
    // Callout scenes stand on the streets under names until a mod's scripts, which do not run
    // here, hide them.
    for (std::uint32_t slot = 0; slot < s.world().size(); ++slot) {
        const std::string& name = s.world().name(slot);
        const auto kind = s.world().kind(slot);
        if (!name.empty() && name != "Unnamed" && (kind == ObjectKind::Vehicle || kind == ObjectKind::Person)) {
            s.submit(cmd::SetHidden{s.world().id(slot), true});
        }
    }
    s.tick();
    const auto& edges = s.roads().edges();
    const auto& nodes = s.roads().nodes();
    if (edges.empty() || prototypes.empty()) {
        std::fprintf(stderr, "trip-check: the map has no roads or no vehicles (give --vehicle)\n");
        return 1;
    }
    if (o.traffic) {
        for (int i = 0; i < static_cast<int>(60 / s.dt()); ++i) s.tick(); // let the streets fill
    }
    std::mt19937 rng(o.seed);
    const auto random = [&](float low, float high) { return std::uniform_real_distribution<float>(low, high)(rng); };
    // A place where the vehicle fits: in the right-hand lane of a street, or up to 1,200 beside one.
    const auto pick = [&](ObjectId who, bool beside, Vec3& at, float& heading) {
        for (int attempt = 0; attempt < 3000; ++attempt) {
            const auto& e = edges[std::uniform_int_distribution<std::size_t>(0, edges.size() - 1)(rng)];
            const float t = random(0.1f, 0.9f), side = random(-1, 1), turn = random(-kPi, kPi);
            if (e.water || e.length < 200 || e.half_width < 60) continue;
            Vec3 a = nodes[e.a], b = nodes[e.b];
            if (side < 0) std::swap(a, b);
            const Vec3 right = right_of(a, b);
            at = lerp(a, b, t) + right * (beside ? e.half_width + 100 + std::abs(side) * 1100 : e.half_width * 0.5f);
            heading = beside ? turn : heading_to(a, b);
            at.z = s.ground_height(at.x, at.y);
            if (s.place_free(who, at, heading)) return true;
        }
        return false;
    };
    // Whether a vehicle can drive between a place and a street at all: an exhaustive search over
    // arcs, using nothing of the planner. Yards without a gate must not count as failed trips.
    const auto connected = [&](ObjectId who, Vec3 place, float heading, float radius) {
        constexpr int kHeadings = 24;
        constexpr float kCell = 40;
        const float turn = 2 * kPi / kHeadings, step = std::max(70.f, radius * turn);
        std::vector<std::pair<Vec3, int>> open{{place, 0}};
        std::unordered_set<std::uint64_t> seen;
        for (std::size_t i = 0; i < open.size() && i < 60000; ++i) {
            const auto [p, h] = open[i];
            const float facing = heading + static_cast<float>(h) * turn;
            if (const auto road = s.roads().nearest(p, false, 1000)) {
                const auto& e = edges[road->edge];
                if (road->distance < e.half_width * 0.6f &&
                    std::abs(std::cos(heading_to(nodes[e.a], nodes[e.b]) - facing)) > 0.8f) return true;
            }
            for (const float gear : {1.f, -1.f}) {
                for (const int bend : {0, 1, -1}) {
                    const float mid = facing + static_cast<float>(bend) * turn * 0.5f;
                    Vec3 q = p + Vec3{std::cos(mid), std::sin(mid), 0} * (step * gear);
                    const int k = (h + bend + kHeadings) % kHeadings;
                    const auto key = (static_cast<std::uint64_t>(static_cast<std::int64_t>(q.x / kCell) + 100000) << 32) |
                                     (static_cast<std::uint64_t>(static_cast<std::int64_t>(q.y / kCell) + 100000) << 8) |
                                     static_cast<std::uint64_t>(k);
                    if (!seen.insert(key).second) continue;
                    q.z = s.ground_height(q.x, q.y);
                    if (s.place_free(who, lerp(p, q, 0.5f), mid) &&
                        s.place_free(who, q, heading + static_cast<float>(k) * turn)) open.emplace_back(q, k);
                }
            }
        }
        return false;
    };
    std::vector<Trip> trips;
    std::vector<float> planning; // ms, of each order
    int refused = 0, short_of = 0, stuck = 0, arrived = 0;
    RouteScratch scratch;
    std::vector<RoutePoint> points;
    const DrivingStats before = s.driving_stats();
    for (int n = 0; n < o.trips; ++n) {
        const std::string& prototype = prototypes[static_cast<std::size_t>(rng()) % prototypes.size()];
        const ObjectId id = s.world().next_id();
        s.submit(cmd::Spawn{ObjectKind::Vehicle, prototype, "trip", {}, 0, PlayerId{1}});
        s.tick();
        const Mover* m = s.world().mover(id);
        if (!m || !m->ground_vehicle()) {
            s.submit(cmd::Remove{id});
            s.tick();
            continue;
        }
        Vec3 from{}, to{};
        float heading = 0, unused = 0;
        const bool from_beside = rng() % 2 != 0, to_beside = rng() % 2 != 0;
        const float radius = std::max(120.f, m->params.turn_radius);
        const auto pick_open = [&](bool beside, Vec3& at, float& facing) {
            for (int attempt = 0; attempt < 50; ++attempt) {
                if (!pick(id, beside, at, facing)) return false;
                if (connected(id, at, facing, radius)) return true;
            }
            return false;
        };
        if (!pick_open(from_beside, from, heading) || !pick_open(to_beside, to, unused) ||
            (o.only >= 0 && n != o.only)) {
            s.submit(cmd::Remove{id});
            s.tick();
            continue;
        }
        s.submit(cmd::Remove{id});
        const ObjectId car = s.world().next_id();
        s.submit(cmd::Spawn{ObjectKind::Vehicle, prototype, "trip", from, heading, PlayerId{1}});
        s.tick();
        Trip trip;
        const auto a = s.roads().nearest(from, false, 1e9f), b = s.roads().nearest(to, false, 1e9f);
        trip.ideal = distance_xy(from, to);
        if (a && b && s.roads().find_route(*a, *b, scratch, points)) {
            float along = a->distance + b->distance;
            for (std::size_t i = 0; i + 1 < points.size(); ++i) {
                along += distance_xy(points[i].position, points[i + 1].position);
            }
            trip.ideal = std::max(trip.ideal, along);
        }
        if (o.siren) s.submit(cmd::SetResponse{car, Response::LightsAndSiren});
        if (o.only >= 0) s.trace_path(car);
        s.submit(cmd::MoveTo{car, to});
        const double planned = s.stats().planning_ms;
        s.tick();
        planning.push_back(static_cast<float>(s.stats().planning_ms - planned));
        m = s.world().mover(car);
        const float top = m ? std::max(100.0f, m->params.max_speed) : 100.0f;
        const float limit = 60 + 4 * trip.ideal / (top * kSpeedShare);
        const float dt = s.dt();
        Vec3 last = from;
        int gear = 0;
        std::uint32_t serial = 0;
        const auto print_plans = [&] {
            for (const PathPlan& plan : s.traced_plans()) {
                if (o.only < 0 || plan.serial <= serial) continue;
                serial = plan.serial;
                std::printf("  t %5.1f plan %u %s, %zu points, %.1f ms\n", d(trip.seconds), plan.serial,
                            plan.ok ? "ok" : "FAILED", plan.route.size(), d(static_cast<float>(plan.milliseconds)));
                for (const auto& line : plan.log) std::printf("      %s\n", line.c_str());
            }
        };
        print_plans();
        ObjectId blocker{};
        for (int i = 0; m && !m->actions.empty() && trip.seconds < limit; ++i) {
            s.tick();
            trip.seconds += dt;
            m = s.world().mover(car);
            if (!m) break;
            const Vec3 p = s.world().position(m->slot);
            const float moved = distance_xy(p, last);
            trip.distance += moved;
            if (std::abs(m->speed) < 20) trip.standing += dt;
            if (std::abs(m->speed) < top / 3) trip.crawling += dt; // held up: traffic, corners, ends
            if (m->speed < -5) trip.reversed += moved;
            const int now = m->speed > 5 ? 1 : m->speed < -5 ? -1 : 0;
            if (now != 0 && gear != 0 && now != gear) ++trip.shunts;
            if (now != 0) gear = now;
            if (const auto road = s.roads().nearest(p, false, 3000);
                !road || road->distance > edges[road->edge].half_width + 20) {
                trip.off_road += dt;
            }
            last = p;
            print_plans();
            if (m->blocker) blocker = m->blocker;
            if (o.verbose && o.only >= 0 && i % 10 == 0) {
                std::printf("  t %5.1f (%6.0f %6.0f) h %5.2f v %4.0f next %u/%zu lane %4.0f free %5.0f jam %4.1f "
                            "blocked %4.1f rev %3.1f blocker %u",
                            d(trip.seconds), d(p.x), d(p.y), d(m->heading), d(m->speed), m->next, m->route.size(),
                            d(m->lane_offset), d(std::min(m->lane_free, 99999.f)), d(m->jam_time), d(m->blocked_time),
                            d(m->reverse_time), m->blocker.value);
                if (m->next < m->route.size()) {
                    const auto& w = m->route[m->next];
                    std::printf(" to (%6.0f %6.0f) gear %d", d(w.position.x), d(w.position.y),
                                static_cast<int>(m->route[m->next ? m->next - 1 : 0].gear));
                }
                std::printf("\n");
            }
        }
        trip.finished = m && m->actions.empty();
        trip.end = distance_xy(last, to);
        const float ideal_time = trip.ideal / (top * kSpeedShare);
        const char* what = "arrived";
        if (!trip.finished) {
            what = "STUCK";
            ++stuck;
        } else if (trip.end <= kArrived) {
            ++arrived;
            trips.push_back(trip);
        } else if (trip.distance < 100) {
            what = "REFUSED";
            ++refused;
        } else {
            what = "SHORT";
            ++short_of;
        }
        std::printf("trip %3d %-8s %-28.28s (%.0f,%.0f,%.0f)%s -> (%.0f,%.0f)%s: way %.0f, drove %.0f (%.2fx) in %.0f s "
                    "(%.1fx), stood %.0f s, reversed %.0f, %d shunts, off road %.0f s, ends %.0f away, planned in %.0f ms\n",
                    n, what, prototype.substr(prototype.find_last_of('/') + 1).c_str(), d(from.x), d(from.y),
                    d(heading * 180 / kPi), from_beside ? "*" : "", d(to.x), d(to.y), to_beside ? "*" : "",
                    d(trip.ideal), d(trip.distance), d(trip.distance / std::max(1.f, trip.ideal)), d(trip.seconds),
                    d(trip.seconds / std::max(1.f, ideal_time)), d(trip.standing), d(trip.reversed), trip.shunts,
                    d(trip.off_road), d(trip.end), d(planning.back()));
        if (const auto slot = s.world().slot(blocker); !trip.finished && slot != World::kNoSlot) {
            const Vec3 p = s.world().position(slot);
            const Mover* other = s.world().mover(blocker);
            std::printf("     last blocker #%u kind %d '%s' at (%.0f,%.0f), %.0f away, speed %.0f\n", blocker.value,
                        static_cast<int>(s.world().kind(slot)), s.world().name(slot).c_str(), d(p.x), d(p.y),
                        d(distance_xy(p, last)), d(other ? other->speed : 0));
        }
        std::fflush(stdout);
        s.submit(cmd::Remove{car});
        s.tick();
    }
    std::vector<float> detours, slowness;
    float crawled = 0, stood = 0, seconds = 0, reversed = 0, distance = 0;
    int shunts = 0;
    for (const Trip& t : trips) {
        detours.push_back(t.distance / std::max(1.f, t.ideal));
        slowness.push_back(t.ideal / std::max(1.f, t.seconds));
        stood += t.standing;
        crawled += t.crawling;
        seconds += t.seconds;
        reversed += t.reversed;
        distance += t.distance;
        shunts += t.shunts;
    }
    const int total = arrived + refused + short_of + stuck;
    const auto& st = s.driving_stats();
    std::printf("\n%d trips: %d arrived, %d stopped short, %d refused, %d stuck\n", total, arrived, short_of, refused, stuck);
    std::printf("arrived: median way %.2fx the shortest, %.0f units/s made good, stood %.1f%%, below a third of top speed %.1f%%, reversed %.1f%%, "
                "%.2f shunts a trip\n",
                d(median(detours)), d(median(slowness)), d(100 * stood / std::max(1.f, seconds)), d(100 * crawled / std::max(1.f, seconds)),
                d(100 * reversed / std::max(1.f, distance)),
                static_cast<double>(shunts) / std::max<double>(1, static_cast<double>(trips.size())));
    if (!planning.empty()) {
        auto sorted = planning;
        std::sort(sorted.begin(), sorted.end());
        std::printf("planning an order: median %.1f ms, 9 of 10 within %.0f ms, worst %.0f ms\n",
                    d(sorted[sorted.size() / 2]), d(sorted[sorted.size() * 9 / 10]), d(sorted.back()));
    }
    std::printf("steps refused: walls/props %llu, vehicles %llu; slides %llu, lane shifts %llu, phasings %llu\n",
                static_cast<unsigned long long>(st.static_blocks - before.static_blocks),
                static_cast<unsigned long long>(st.vehicle_blocks - before.vehicle_blocks),
                static_cast<unsigned long long>(st.slides - before.slides),
                static_cast<unsigned long long>(st.lane_shifts - before.lane_shifts),
                static_cast<unsigned long long>(st.phasings - before.phasings));
    return 0;
}

} // namespace oe::simtool
