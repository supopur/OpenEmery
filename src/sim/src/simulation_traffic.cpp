#include "oe/sim/simulation.hpp"
#include "bird_flight.hpp"
#include "simulation_names.hpp"
#include "simulation_placement.hpp"
#include "oe/model/road.hpp"
#include "oe/sim/vec.hpp"
#include "vehicle_geometry.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace oe::sim {

using detail::equal_ci;
using detail::script_can_find;
using detail::assign_radii;

namespace {

constexpr float kTrafficStuck = 30;      // seconds standing before stuck NPC traffic is removed
constexpr float kTrafficBlockedStuck = 60; // the same behind another vehicle: that queue may yet move
constexpr float kStuckGroundVehicle = 800; // this far from the anchor is progress (a wedged car shunts)
constexpr float kStuckGroundPerson = 300;  // the same for a pedestrian
constexpr float kQueueSpeed = 50;          // slower than this behind a roadblock is waiting, not being stuck
constexpr float kDeadlockWait = 12;        // seconds two vehicles block each other before one is removed
constexpr std::size_t kMaxQueueWalk = 256; // vehicles walked to find a queue's head, more than a road holds
constexpr float kSpawnClear = 500;       // a vehicle spawns only with no vehicle this close to the start

} // namespace

void Simulation::build_spawners(const model::Map& map) {
    for (const auto& e : map.entities) {
        if (e.kind != model::MapEntityKind::SpawnPoint) {
            continue;
        }
        const std::string& path_name = e.reference.empty() ? e.name : e.reference;
        const auto it = std::find_if(paths_.begin(), paths_.end(),
                                     [&](const MapPath& p) { return equal_ci(p.name, path_name); });
        if (it == paths_.end() || it->points.size() < 2) {
            continue; // spawn points without a path are for scripts
        }
        Spawner s;
        s.path = static_cast<std::uint32_t>(it - paths_.begin());
        s.vehicles = e.spawn.kind == 1;
        // Spawn speeds use the script scale, not nominal unit speeds. Use the editor's range;
        // zero (including generated road traffic) or invalid data leaves the vehicle alone.
        if (s.vehicles && e.spawn.speed > 0 && e.spawn.speed <= 100) {
            s.vehicle_speed = e.spawn.speed * model::kRoadUnitsPerMetre;
        }
        s.interval = std::max(1.0f, e.spawn.interval);
        s.limit = std::max(1.0f, e.spawn.limit);
        for (const auto& c : e.spawns) {
            if (c.weight > 0 && !c.prototype.empty()) {
                s.choices.push_back(c);
                s.total_weight += c.weight;
            }
        }
        if (s.choices.empty()) {
            continue;
        }
        s.name = e.name;
        s.enabled = e.spawn.active; // inactive ones wait for a script
        if (s.enabled) {
            s.timer = random01() * std::min(s.interval, 10.0f); // the first ones soon, not all at once
        }
        spawners_.push_back(std::move(s));
    }
}

// --- Traffic ----------------------------------------------------------------------

void Simulation::run_spawners() {
    for (std::uint32_t i = 0; i < spawners_.size(); ++i) {
        Spawner& sp = spawners_[i];
        // The map's spawners need NPC traffic switched on; a mod's run whenever it enables them.
        if (!sp.enabled || (!sp.made && !setup_.traffic) || sp.choices.empty() ||
            paths_[sp.path].points.size() < 2) {
            continue;
        }
        sp.timer -= dt_;
        if (sp.timer > 0 || static_cast<float>(sp.alive) >= sp.limit) {
            continue;
        }
        // Free play's time of day thins or thickens the traffic (<timezones>).
        const float busy = sp.made ? 1.0f : freeplay_time_factor(sp.vehicles ? "vehicletraffic" : "persontraffic");
        if (busy <= 0.0f) {
            sp.timer = sp.interval;
            continue;
        }
        const MapPath& path = paths_[sp.path];
        const bool backward = path.mode == 1;
        const std::size_t n = path.points.size();
        const auto point = [&](std::size_t index) {
            return sp.vehicles ? path.vehicle_point(index, !backward) : path.points[index];
        };
        const Vec3 start = point(backward ? n - 1 : 0);
        const Vec3 toward = point(backward ? n - 2 : 1);
        Vec3 at = start;
        if (sp.vehicles && path.lane.empty()) {
            if (const auto on = roads_.nearest(start, false, 400);
                on && on->distance < roads_.edges()[on->edge].half_width * 0.3f) {
                at = start + right_of(start, toward) * (roads_.edges()[on->edge].half_width * 0.5f);
            }
        }
        if (sp.vehicles) {
            bool clear = true;
            // The driving index holds offsets from before remove_doomed(). The live spatial
            // index also sees vehicles added by earlier spawners in this tick.
            const auto check_vehicle = [&](const SpatialIndex::Entry& e) {
                const auto mi = world_.mover_index(e.slot);
                if (!clear || mi == World::kNoSlot || (world_.flags(e.slot) & (kHidden | kInVehicle))) {
                    return;
                }
                const Mover& o = world_.movers()[mi];
                if (o.vehicle_like() && o.collides && !o.loaded_on && !o.vehicle &&
                    distance_sq_xy(world_.position(e.slot), at) < kSpawnClear * kSpawnClear) {
                    clear = false;
                }
            };
            world_.spatial().for_box(SpatialGroup::Vehicle, at.x - kSpawnClear, at.y - kSpawnClear,
                                     at.x + kSpawnClear, at.y + kSpawnClear, check_vehicle);
            if (!clear) {
                sp.timer = 1; // try again in a second
                continue;
            }
        }
        float pick = random01() * sp.total_weight;
        const model::MapSpawnChoice* choice = &sp.choices.back();
        for (const auto& c : sp.choices) {
            if (pick < c.weight) {
                choice = &c;
                break;
            }
            pick -= c.weight;
        }
        World::ObjectSpec spec;
        spec.kind = sp.vehicles ? ObjectKind::Vehicle : ObjectKind::Person;
        spec.prototype = choice->prototype;
        spec.position = at;
        const float heading = heading_to(start, toward);
        spec.rotation = rotation_z(heading);
        spec.flags = kUpright | kTraffic;
        spec.commands = prototype_commands(spec.prototype);
        MoverParams p = sp.vehicles ? vehicle_params(spec.prototype) : default_params(spec.kind);
        if (sp.vehicles) {
            if (sp.vehicle_speed > 0) p.max_speed = sp.vehicle_speed;
            Mover candidate;
            candidate.params = p;
            candidate.heading = heading;
            if (collides(candidate, at, at, heading)) {
                sp.timer = 1;
                continue;
            }
        }
        assign_radii(spec, nullptr, &p);
        const ObjectId id = world_.create(spec);
        if (!id) {
            continue;
        }
        apply_prototype_features(id);
        Mover& m = world_.ensure_mover(id, p);
        m.heading = heading;
        m.traffic = true;
        Action a;
        a.type = Action::Type::FollowPath;
        a.path = sp.path;
        push_action(id, a, ActionInsert::NewList);
        traffic_.push_back({id, i, spec.prototype});
        ++sp.alive;
        ++stats_.traffic_spawned;
        fire_.add_object(world_, id);
        if (!sp.vehicles) {
            add_person(id, spec.prototype, nullptr, false);
            // The first snapshot precedes the first movement tick.
            if (detail::flying_bird(persons_.find(id))) place(m, detail::flight_point(*this, at));
        }
        events_.push_back(event::Spawned{id});
        sp.timer = sp.interval / busy;
    }
}

bool Simulation::held_by_roadblock(const Mover& m) const {
    const Mover* cur = &m;
    // Brent's cycle detection: a ring of blockers is walked about once, not to the bound.
    const Mover* mark = cur;
    std::size_t power = 1, steps = 0;
    for (std::size_t hop = 0; cur && hop < kMaxQueueWalk; ++hop) {
        if (cur->stopped_by_roadblock) return true;
        cur = cur->blocker != cur->id ? world_.mover(cur->blocker) : nullptr;
        if (cur == mark) break;
        if (++steps == power) {
            mark = cur;
            power *= 2;
            steps = 0;
        }
    }
    return false;
}

void Simulation::retire_traffic() {
    // Stuck: not far enough from where it was for kTrafficStuck seconds, so shunting to and
    // fro in a junction counts as standing.
    const auto stuck = [&](Mover& m) {
        const Vec3 pos = world_.position(m.slot);
        // A car wedged against a wall backs off a few lengths now and then: more ground for one.
        // A slow traffic stream may never cover 800 units within the timeout, even at full speed.
        const float progress = m.vehicle_like()
                                   ? std::min(kStuckGroundVehicle, m.params.max_speed * (0.5f * kTrafficStuck))
                                   : kStuckGroundPerson;
        if (m.idle_time <= 0 || distance_xy(pos, m.idle_anchor) > progress) {
            m.idle_anchor = pos;
            m.idle_time = dt_;
            return false;
        }
        // Whoever waits its turn at the junctions of a road network is in a queue, not stuck.
        const bool turn = has_road_rules_ && m.vehicle_like() && m.reverse_time <= 0 && (m.queued || m.speed > kQueueSpeed);
        m.idle_time += turn ? dt_ * 0.25f : dt_;
        const float timeout = m.vehicle_like() && m.blocker ? kTrafficBlockedStuck : kTrafficStuck;
        return m.idle_time > timeout && m.idle_time > timeout + signal_wait_at(pos);
    };
    // Only NPC traffic that is still just that: no owner, and its one action the path it was
    // given. A vehicle a script ordered, pathed or gave to a player is never removed.
    const auto untouched = [&](const Mover& m) {
        return world_.owner(m.slot) == kNoPlayer && m.actions.size() == 1 &&
               m.actions.front().type == Action::Type::FollowPath && m.object_path < 0;
    };
    // Waiting for the police is not being stuck: the time starts over once let go.
    const auto hopeless = [&](Mover& m) {
        if (std::abs(m.speed) < kQueueSpeed && held_by_roadblock(m)) {
            m.idle_time = 0;
            return false;
        }
        return stuck(m);
    };
    // Two crossing streams can each see the other as the next car ahead. Once
    // both have exhausted their chance to back out, remove just one of the pair.
    const auto deadlocked = [&](const Mover& m) {
        if (!m.blocker || m.blocked_time < kDeadlockWait || m.waiting_area || m.making_way || m.halted_time > 0) {
            return false;
        }
        const auto* other = world_.mover(m.blocker);
        // The driver with priority may creep a few units every time it tries again.
        return other && other->traffic && other->blocker == m.id && other->idle_time >= kDeadlockWait &&
               other->blocked_time >= 1 && !other->waiting_area && !other->path_paused && !other->stopped_by_roadblock &&
               other->halted_time <= 0 && untouched(*other);
    };
    auto untrack = [&](std::size_t k) {
        auto& t = traffic_[k];
        if (t.spawner < spawners_.size()) --spawners_[t.spawner].alive;
        if (k + 1 < traffic_.size()) {
            t = std::move(traffic_.back());
        }
        traffic_.pop_back();
    };
    for (std::size_t k = 0; k < traffic_.size();) {
        TrafficObject& t = traffic_[k];
        Mover* m = world_.mover(t.id);
        if (m && freeplay_.breakdowns.contains(t.id)) {
            ++k; // stopped for recovery, not at the end of the traffic path
            continue;
        }
        if (m && !m->vehicle_like()) {
            const auto* person = persons_.find(m->id);
            // Recruits can idle between orders. An injury also clears the pedestrian's
            // route, but the casualty needs to remain in the world for rescue.
            if (person && (person->role == PersonRole::Squad || person->injured)) {
                // Spawned people still need their prototype in client snapshots after leaving traffic.
                if (t.spawner < spawners_.size()) created_.push_back(t.id);
                m->traffic = m->traffic_arrived = m->traffic_failed = false;
                world_.set_flags(m->slot, world_.flags(m->slot) & ~kTraffic);
                untrack(k);
                continue;
            }
            // An interrupted or unreachable route is not a suspect's escape.
            if (person && person->role == PersonRole::Gangster && !m->traffic_arrived) {
                ++k;
                continue;
            }
        }
        // Keep traffic actors through the gap between arrival and the director opening a call.
        if (m && ((freeplay_.car_theft && freeplay_.car_theft->thief == t.id) ||
                  (freeplay_.pickpocket && freeplay_.pickpocket->suspect == t.id) ||
                  (freeplay_.hostage_scene && freeplay_.hostage_scene->suspect == t.id) ||
                  (freeplay_.bank_scene && freeplay_.bank_scene->suspect == t.id) ||
                  freeplay_.reserved_for_rescue(t.id))) {
            ++k;
            continue;
        }
        // A stopped event actor is still needed for arrest, rescue or pursuit resolution.
        if (m && m->actions.empty() && (!freeplay_.active_events.empty()) &&
            (std::ranges::any_of(freeplay_.active_events, [&](const auto& e) { return e.target == t.id; }) ||
             (freeplay_.bank_scene && std::ranges::any_of(freeplay_.bank_scene->residents,
                 [&](const auto& h) { return h.person == t.id; })) ||
             (freeplay_.hostage_scene && std::ranges::any_of(freeplay_.hostage_scene->residents,
                 [&](const auto& h) { return h.person == t.id; })) ||
             std::ranges::any_of(freeplay_.casualties, [&](const auto& group) {
                 return std::ranges::find(group.second, t.id) != group.second.end();
             }))) {
            ++k;
            continue;
        }
        bool drop = m == nullptr; // removed by a command
        if (m && m->actions.empty() && (!m->vehicle_like() || m->traffic_arrived)) {
            drop = true; // the end of its path
            ++stats_.traffic_arrived;
        } else if (m && m->actions.empty() && m->traffic_failed) {
            drop = true; // its path cannot be driven
            ++stats_.traffic_stuck;
        } else if (m && untouched(*m) &&
                   ((!m->path_paused && !m->stopped_by_roadblock && deadlocked(*m)) || hopeless(*m))) {
            // Hopelessly stuck: NPC traffic only, never player units, a script's, or held by a roadblock.
            drop = true;
            ++stats_.traffic_stuck;
        }
        if (!drop) {
            ++k;
            continue;
        }
        remove_object(t.id); // nothing if a command already removed it
        untrack(k);
    }
    // Placed NPC vehicles driving the map path the map gave them go too, when unnamed (a
    // script finds a placed object by its name); never a player's units, never parked ones (no
    // path to follow), never one a script ordered, never one held by a roadblock.
    stuck_scratch_.clear();
    for (auto& m : world_.movers()) {
        if (!m.vehicle_like() || (world_.flags(m.slot) & kTraffic) || !untouched(m)) {
            continue;
        }
        if (script_can_find(world_.name(m.slot))) {
            continue;
        }
        if (hopeless(m)) {
            stuck_scratch_.push_back(m.id);
        }
    }
    for (const ObjectId id : stuck_scratch_) {
        remove_object(id);
        ++stats_.traffic_stuck;
    }
}

} // namespace oe::sim
