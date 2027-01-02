#include "oe/sim/queries.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace oe::sim {
namespace {
constexpr float working_distance_m = 2;
constexpr float coupling_clearance_m = 0.6f;
constexpr float nominal_bar = 6;
constexpr float maximum_spread = 120;
using Operation = WaterOperation;
using Type = Action::Type;
Type job_type(Operation op) {
    if (op == Operation::Operate)
        return Type::OperatePump;
    return op == Operation::Connect ? Type::CoupleHose : Type::UncoupleHose;
}
Vec3 rotate_z(float heading, Vec3 v) {
    const float c = std::cos(heading), s = std::sin(heading);
    return {v.x * c - v.y * s, v.x * s + v.y * c, v.z};
}
bool fit(const PersonState* p) {
    return p && !p->dead && !p->injured && p->dying == 0 && !p->carried_by && !p->carrying && !p->arrested &&
           !p->led_by;
}
Vec3 port_position(const World& world, ObjectId id, Vec3 local) {
    auto slot = world.slot(id);
    return world.position(slot) + rotate_z(world.mover(id)->heading, local);
}
} // namespace
const WaterTank* Simulation::water_tank(ObjectId id) const {
    auto it = water_tanks_.find(id);
    return it == water_tanks_.end() ? nullptr : &it->second;
}
int Simulation::water_outlet(ObjectId id, ObjectId person, HoseSize size) const {
    auto* t = water_tank(id);
    if (!t || !world_.mover(id) || !world_.mover(person) || size == HoseSize::None)
        return -1;
    int best = -1;
    float distance = 0;
    for (size_t i = 0; i < t->ports.size(); ++i) {
        auto& p = t->ports[i];
        if (p.size != size || p.direction == PortDirection::Input || p.pending || p.holder)
            continue;
        float d = distance_xy(world_.position(world_.slot(person)), port_position(world_, id, p.local));
        if (best < 0 || d < distance) {
            best = static_cast<int>(i);
            distance = d;
        }
    }
    return best;
}
bool Simulation::water_available(const Hose& h) const {
    if (h.size == HoseSize::None) {
        auto it = supply_.nodes.find(h.source);
        if (it == supply_.nodes.end())
            return true;
        auto stream = supply_.streams.find(h.holder);
        return it->second.charged && stream != supply_.streams.end() && stream->second.source == h.source;
    }
    const auto* t = water_tank(h.source);
    return t && t->attendant && t->litres > 0 && h.connector >= 0 &&
           static_cast<size_t>(h.connector) < t->ports.size() && t->ports[h.connector].open;
}
void Simulation::release_port(const Hose& h) {
    if (h.size == HoseSize::None) {
        if (supply_.nodes.contains(h.source))
            supply_.unlink(h.source, h.holder);
        return;
    }
    const auto it = water_tanks_.find(h.source);
    if (it == water_tanks_.end() || h.connector < 0 ||
        static_cast<size_t>(h.connector) >= it->second.ports.size())
        return;
    auto& p = it->second.ports[h.connector];
    p.holder = {};
    world_.events().raise({"HoseDisconnected", h.source, h.holder, h.connector, 0, 0, p.name, 0});
}
bool Simulation::water_order(const cmd::WaterOrder& c) {
    if (c.operation >= Operation::Supply) {
        return supply_order(c);
    }
    const auto id = c.vehicle;
    if (supply_.nodes.contains(id))
        return false;
    auto* v = world_.mover(id);
    if (!v || !v->vehicle_like() || !may_command(c.player, id))
        return false;
    if (c.operation == Operation::Configure) {
        if (water_tank(id) || !(c.capacity > 0 && c.foam >= 0 && c.flow > 0 && c.pressure > 0))
            return false;
        auto& t = water_tanks_[id];
        t.vehicle = id;
        t.capacity = t.litres = c.capacity;
        t.foam_capacity = t.foam = c.foam;
        t.rated_flow = c.flow;
        t.pressure = c.pressure;
        return true;
    }
    if (!water_tank(id))
        return false;
    auto& t = water_tanks_.at(id);
    if (c.operation == Operation::AddPort) {
        if (c.name.empty() || c.size == HoseSize::None ||
            std::ranges::any_of(t.ports, [&](auto& p) { return p.name == c.name; }))
            return false;
        t.ports.push_back({c.name, c.position, c.size, c.direction});
        return true;
    }
    if (c.operation == Operation::Refill) {
        if (!t.attendant && !hose_at(id) && v->speed == 0) {
            t.litres = t.capacity;
            t.foam = t.foam_capacity;
            world_.events().raise({"TankRefilled", id, {}, 0, 0, t.litres, {}, 0});
            return true;
        }
        return false;
    }
    if (c.operation == Operation::Valve) {
        if (c.port < 0 || static_cast<size_t>(c.port) >= t.ports.size())
            return false;
        auto& p = t.ports[c.port];
        if (p.open == c.open)
            return true;
        p.open = c.open;
        world_.events().raise({"ValveChanged", id, p.holder, c.port, c.open, 0, p.name, 0});
        return true;
    }
    auto* m = world_.mover(c.person);
    if (!m || !may_command(c.player, c.person) || !fit(persons_.find(c.person)) || m->vehicle || m->house ||
        v->speed != 0)
        return false;
    if (c.operation == Operation::Nozzle) {
        bool found = false;
        for (auto& h : hoses_)
            if (h.source == id && h.holder == c.person && h.size != HoseSize::None) {
                h.nozzle.bar = std::clamp(c.pressure, 1.f, nominal_bar);
                h.nozzle.spread = std::clamp(c.spread, 0.f, maximum_spread);
                h.nozzle.automatic = c.automatic;
                found = true;
            }
        return found;
    }
    check_water_jobs();
    if (water_jobs_.contains(c.person))
        return false;
    Action a{};
    a.type = job_type(c.operation);
    a.other = id;
    a.timer = c.seconds;
    a.target = c.position;
    if (c.operation == Operation::Operate) {
        if (std::ranges::any_of(aerials_, [&](const auto& rig) { return rig.second.attendant == c.person; }))
            return false;
        if (t.attendant || std::ranges::any_of(water_jobs_, [&](auto& j) {
                return j.second.vehicle == id && j.second.operation == Operation::Operate;
            }))
            return false;
        a.path = animation_index(c.name);
    } else {
        if (c.port < 0 || static_cast<size_t>(c.port) >= t.ports.size())
            return false;
        auto& p = t.ports[c.port];
        if (c.operation == Operation::Connect) {
            if (!(m->equipment & model::kEquipFireHose) || hose_of(c.person) ||
                !(c.length > 0 && c.flow > 0) || water_outlet(id, c.person, c.size) != c.port)
                return false;
            p.pending = c.person;
        } else if (c.operation != Operation::Disconnect || p.holder != c.person)
            return false;
        auto local = p.local;
        local.z = 0;
        local.y = std::copysign(std::max(std::abs(local.y), v->params.width / 2) +
                                    coupling_clearance_m / fire_.params().metres_per_unit,
                                local.y);
        a.target = port_position(world_, id, local);
        a.target.z = ground_height(a.target.x, a.target.y);
    }
    auto& job = water_jobs_.emplace(c.person, c).first->second;
    // Script continuations may run in the system context. Keep the person's owner for the job.
    if (job.player == kSystemPlayer && world_.owner(m->slot) != kNoPlayer)
        job.player = world_.owner(m->slot);
    push_action(c.person, a, ActionInsert::Append);
    return true;
}
void Simulation::clear_water_job(ObjectId person) {
    auto node = water_jobs_.extract(person);
    if (!node || !water_tank(node.mapped().vehicle))
        return;
    auto& t = water_tanks_.at(node.mapped().vehicle);
    for (auto& p : t.ports)
        if (p.pending == person)
            p.pending = {};
    if (t.attendant == person) {
        t.attendant = {};
        if (t.flow > 0) {
            t.flow = 0;
            for (auto& port : t.ports)
                port.flow = port.pressure = 0;
            world_.events().raise({"WaterFlowChanged", t.vehicle, {}, 0, 0, 0, {}, 0});
        }
        world_.events().raise({"PumpStopped", t.vehicle, person, 0, 0, 0, {}, 0});
    }
}
void Simulation::check_water_jobs() {
    for (auto it = water_jobs_.begin(); it != water_jobs_.end();) {
        auto& c = (it++)->second;
        auto* m = world_.mover(c.person);
        auto* v = world_.mover(c.vehicle);
        auto* t = water_tank(c.vehicle);
        bool valid = m && v && t && !fire_.destroyed(c.vehicle) &&
                     fit(persons_.find(c.person)) && !m->vehicle && !m->house && v->speed == 0 &&
                     !((world_.flags(m->slot) | world_.flags(v->slot)) & kHidden) &&
                     may_command(c.player, c.person) && may_command(c.player, c.vehicle);
        if (valid) {
            auto job = std::ranges::find_if(
                m->actions, [&](auto& a) { return a.type == job_type(c.operation) && a.other == c.vehicle; });
            valid = job != m->actions.end() &&
                    (t->attendant != m->id ||
                     (job == m->actions.begin() &&
                      distance_xy(world_.position(m->slot), t->station) * fire_.params().metres_per_unit <=
                          working_distance_m));
        }
        if (!valid)
            clear_water_job(c.person);
    }
    std::erase_if(water_tanks_, [&](auto& entry) { return !world_.exists(entry.first); });
}
void Simulation::water_step(Mover& m, Action& a) {
    auto fail = [&] {
        clear_water_job(m.id);
        finish_action(m, false);
    };
    if (!water_jobs_.contains(m.id)) {
        fail();
        return;
    }
    auto& c = water_jobs_.at(m.id);
    if (c.vehicle != a.other || job_type(c.operation) != a.type || !water_tank(a.other)) {
        fail();
        return;
    }
    auto& t = water_tanks_.at(a.other);
    if (t.attendant == m.id)
        return;
    const float scale = fire_.params().metres_per_unit;
    if (a.type != Type::OperatePump && !a.phase) {
        a.phase = 1;
        if (distance_xy(world_.position(m.slot), a.target) * scale > coupling_clearance_m &&
            !plan_move(m, a.target)) {
            fail();
            return;
        }
    }
    if (m.next < m.route.size() && !walk(m, 1))
        return;
    const Vec3 at = world_.position(m.slot);
    if (distance_xy(at, a.target) * scale > working_distance_m) {
        fail();
        return;
    }
    m.speed = 0;
    if (a.type == Type::OperatePump) {
        m.heading = c.heading;
        world_.set_rotation(m.slot, rotation_z(m.heading));
        t.station = a.target;
        t.attendant = m.id;
        world_.events().raise({"PumpStarted", a.other, m.id, 0, 0, 0, {}, 0});
        return;
    }
    auto& p = t.ports[c.port];
    auto point = port_position(world_, a.other, p.local);
    if (distance_xy(at, point) * scale > working_distance_m) {
        fail();
        return;
    }
    m.heading = heading_to(at, point);
    world_.set_rotation(m.slot, rotation_z(m.heading));
    if ((a.timer -= dt_) > 0)
        return;
    if (a.type == Type::UncoupleHose) {
        disconnect_hose(m.id);
    } else {
        if (!(m.equipment & model::kEquipFireHose) || hose_of(m.id) || p.pending != m.id) {
            fail();
            return;
        }
        Hose h;
        h.id = next_hose_++;
        if (!next_hose_)
            ++next_hose_;
        h.size = c.size;
        h.coupling_seconds = c.seconds;
        h.color = c.color;
        h.metres = c.length;
        h.nozzle = {c.flow, nominal_bar, 0, true};
        h.source = a.other;
        h.holder = m.id;
        h.connector = c.port;
        tune_hose(h);
        hoses_.push_back(std::move(h));
        p.holder = m.id;
        world_.events().raise({"HoseConnected", a.other, m.id, c.port, 0, 0, p.name, 0});
    }
    clear_water_job(m.id);
    finish_action(m, true);
}

namespace {
// Rated straight-stream reach at six bar. The cone shortens the useful throw.
float throw_metres(HoseSize size, float bar, float degrees) {
    constexpr float c_throw = 39, d_throw = 20;
    return (size == HoseSize::D ? d_throw : c_throw) * std::sqrt(bar / nominal_bar) *
           (1 - 0.8f * degrees / maximum_spread);
}
} // namespace
float Simulation::nozzle_reach(const Hose& h) const {
    return throw_metres(h.size, h.nozzle.automatic ? nominal_bar : h.nozzle.bar,
                        h.nozzle.automatic ? 0 : h.nozzle.spread) /
           fire_.params().metres_per_unit;
}
bool Simulation::water_safe(Vec3 pos) const {
    const auto& params = fire_.params();
    const float exposure = fire_.radiant_flux(pos);
    constexpr float dense_smoke_extinction = 0.5f;
    return exposure <= params.person_heat_dose_threshold && fire_.smoke_at(pos) < dense_smoke_extinction;
}
bool Simulation::water_attack(Mover& m, Action& a, bool walking) {
    if (!supply_.nodes.empty() && supply_attack(m, a, walking))
        return true;
    const auto* h = hose_of(m.id);
    if (!h || h->size == HoseSize::None)
        return false;
    auto stop = [&](bool success) {
        if (walking)
            end_sustained(m, success);
        else
            finish_action(m, success);
        return true;
    };
    if (!fit(persons_.find(m.id)) || !world_.exists(a.other) || !hose_start(*h))
        return stop(false);
    const bool cooling = a.type == Type::Cool;
    if (!cooling && !fire_.needs_extinguish(a.fire ? kNoObject : a.other, a.fire, true))
        return stop(true);
    if (cooling && setup_.hoses.cool_seconds > 0 &&
        static_cast<float>(a.path) * dt_ >= setup_.hoses.cool_seconds)
        return stop(true);
    const Vec3 at = world_.position(m.slot);
    Vec3 goal = world_.position(world_.slot(a.other));
    constexpr float sweep_dwell_seconds = 1.0f;
    FireId aimed = a.fire;
    if (!cooling && !aimed) {
        const auto pass = static_cast<std::uint64_t>(a.timer / sweep_dwell_seconds);
        aimed = fire_.sweep_target(a.other, pass);
    }
    if (aimed) {
        auto f = fire_.fire(aimed);
        if (!f)
            return stop(true);
        goal = f->position;
    }
    const float scale = fire_.params().metres_per_unit;
    const auto origin = *hose_start(*h);
    const auto* t = water_tank(h->source);
    if (!t || h->connector < 0 || static_cast<size_t>(h->connector) >= t->ports.size())
        return stop(false);
    const auto& port = t->ports[h->connector];
    float reach = nozzle_reach(*h);
    if (port.flow > 0 && port.pressure > 0 && !h->nozzle.automatic && port.pressure < h->nozzle.bar)
        reach = std::min(
            reach, throw_metres(h->size, port.pressure, h->nozzle.automatic ? 0 : h->nozzle.spread) / scale);
    auto viable = [&](Vec3 p) {
        return distance_xy(p, goal) <= reach && distance_xy(p, origin) * scale <= h->metres &&
               line_of_sight(world_, p, goal) && water_safe(p) && can_extinguish_at(m, p, a.other, aimed);
    };
    if (!can_extinguish_at(m, at, a.other, aimed))
        return stop(false);
    if (!water_available(*h) && water_safe(at))
        return stop(false);
    if (!viable(at)) {
        if (walking)
            return stop(false);
        if (m.next < m.route.size() &&
            (a.phase == 2 ? water_safe(m.route.back().position) : viable(m.route.back().position))) {
            if (!walk(m, 1))
                return true;
            m.route.clear();
            m.next = 0;
            if (a.phase == 2)
                return stop(false);
            return true;
        }
        m.route.clear();
        m.next = 0;
        // Test the route the navigation grid actually chose. A blocked endpoint can snap to a
        // different cell. A retreat may start in danger but must not cross into it again.
        const bool exposed = !water_safe(at);
        auto route_to = [&](Vec3 p, bool retreat) {
            if (!grid_.passable(m.params.mover_class, p.x, p.y) || !plan_move(m, p) || m.route.empty())
                return false;
            const auto destination = m.route.back().position;
            if (retreat ? !water_safe(destination) : !viable(destination))
                return false;
            bool clear = !exposed;
            Vec3 previous = at;
            constexpr float sample_metres = 1;
            for (const auto& step : m.route) {
                if (distance_xy(origin, step.position) * scale > h->metres)
                    return false;
                const auto samples =
                    std::max(1, static_cast<int>(
                                    std::ceil(distance_xy(previous, step.position) * scale / sample_metres)));
                for (int i = 1; i <= samples; ++i) {
                    const auto point =
                        lerp(previous, step.position, static_cast<float>(i) / static_cast<float>(samples));
                    if (water_safe(point))
                        clear = true;
                    else if (clear)
                        return false;
                }
                previous = step.position;
            }
            return true;
        };
        // Rank by walking distance before expensive visibility, heat and path queries.
        std::vector<Vec3> choices;
        constexpr int sectors = 16;
        for (float fraction : {0.9f, 0.65f, 0.4f, 0.2f})
            for (int i = 0; i < sectors; ++i) {
                const float angle = heading_to(goal, at) + 2 * kPi * static_cast<float>(i) / sectors;
                Vec3 p = goal + rotate_z(angle, {reach * fraction, 0, 0});
                p.z = ground_height(p.x, p.y);
                if (distance_xy(p, origin) * scale <= h->metres)
                    choices.push_back(p);
            }
        std::stable_sort(choices.begin(), choices.end(),
                         [&](Vec3 x, Vec3 y) { return distance_sq_xy(at, x) < distance_sq_xy(at, y); });
        for (auto p : choices)
            if (viable(p) && route_to(p, false)) {
                a.phase = 1;
                return true;
            }
        if (exposed) {
            // Try the way back first, then any safe point inside the tether, even without sight.
            a.phase = 2;
            for (auto p : h->path)
                if (water_safe(p) && route_to(p, true))
                    return true;
            for (float fraction : {0.25f, 0.5f, 0.9f}) {
                for (int i = 0; i < sectors; ++i) {
                    const float angle = heading_to(goal, origin) + 2 * kPi * static_cast<float>(i) / sectors;
                    auto p = origin + rotate_z(angle, {h->metres * fraction / scale, 0, 0});
                    p.z = ground_height(p.x, p.y);
                    if (water_safe(p) && route_to(p, true))
                        return true;
                }
            }
        }
        return stop(false);
    }
    if (!walking) {
        m.route.clear();
        m.next = 0;
        m.speed = 0;
    }
    if (!water_available(*h))
        return stop(false);
    if (!hose_ready(*h))
        return true; // the water is still on its way through the hose
    Nozzle n = h->nozzle;
    const float distance = distance_xy(at, goal) * scale;
    if (n.automatic) {
        constexpr float attack_cone = 30;
        n.spread = distance < throw_metres(h->size, nominal_bar, attack_cone) ? attack_cone : 0;
        const float ratio = distance / throw_metres(h->size, nominal_bar, n.spread);
        n.bar = std::clamp(nominal_bar * ratio * ratio * 1.25f, 2.f, nominal_bar);
    }
    n.litres_per_minute *= std::sqrt(n.bar / nominal_bar);
    if (!walking) {
        m.heading = heading_to(at, goal);
        world_.set_rotation(m.slot, rotation_z(m.heading));
        world_.set_flags(m.slot, world_.flags(m.slot) | kUpright);
    }
    auto job = std::ranges::find(water_work_, h->source, &PumpWork::vehicle);
    if (job == water_work_.end()) {
        water_work_.push_back({h->source, t->litres, t->capacity, 0, t->rated_flow, t->pressure, dt_, {}});
        job = std::prev(water_work_.end());
    }
    const float diameter = h->size == HoseSize::B ? 0.075f : h->size == HoseSize::D ? 0.025f : 0.042f;
    job->requests.push_back({h->source, m.id, a.other, aimed, goal, cooling, h->metres,
                             (at.z - origin.z) * scale, diameter, n, 0, 0, h->lost_bar});
    if (!cooling)
        a.timer += dt_;
    if (cooling)
        ++a.path;
    return true;
}
void Simulation::monitor_work() {
    // The dry riser is a demand on the source pump. It shares that pump's
    // throughput, available litres and head with every other open line.
    for (auto& [id, a] : aerials_) {
        if (!a.fire) continue;
        const auto* h = hose_of(id);
        if (!a.ready() || !h || h->size != HoseSize::B || !water_available(*h) ||
            !world_.exists(a.fire) || !fire_.is_burning(a.fire)) {
            a.fire = {};
            if (a.status == "monitor") a.status = "holding";
            continue;
        }
        const auto source = hose_start(*h);
        const auto* tank = water_tank(h->source);
        if (!source || !tank || !hose_ready(*h)) continue;
        auto job = std::ranges::find(water_work_, h->source, &PumpWork::vehicle);
        if (job == water_work_.end()) {
            water_work_.push_back({h->source, tank->litres, tank->capacity, 0,
                                   tank->rated_flow, tank->pressure, dt_, {}});
            job = std::prev(water_work_.end());
        }
        const auto aimed = fire_.sweep_target(a.fire, tick_ / 20);
        const auto emitter = aimed ? fire_.fire(aimed) : std::nullopt;
        const auto point = emitter ? emitter->position : world_.position(world_.slot(a.fire));
        const auto& r = a.rig;
        const float scale = fire_.params().metres_per_unit;
        const float pipe = (r.boom + r.extension * a.pose.extension + std::hypot(r.jib, r.bend)) * scale;
        job->requests.push_back({h->source, id, a.fire, aimed, point, false, h->metres + pipe,
                                 (a.nozzle.z - source->z) * scale, .075f,
                                 {r.monitor_flow, tank->pressure, 0, false}, 0, 0, h->lost_bar});
    }
}
bool Simulation::supply_order(const cmd::WaterOrder& c) {
    const auto id = c.vehicle;
    if (!may_command(c.player, id) || !std::isfinite(c.flow) || !std::isfinite(c.capacity) ||
        !std::isfinite(c.foam) || !std::isfinite(c.pressure))
        return false;
    // Bound script inputs before adding flows or converting to per-minute rates.
    constexpr float max_rating = 1.e9f;
    if (c.flow > max_rating || c.pressure > max_rating || c.foam > max_rating || c.capacity > max_rating)
        return false;
    const auto within = [&](ObjectId other, float reach) {
        if (!world_.exists(other)) return false;
        const auto a = world_.slot(id), b = world_.slot(other);
        const auto from = world_.position(a), to = world_.position(b);
        return !(world_.flags(b) & (kHidden | kUnplaced)) &&
               std::hypot(distance_xy(from, to), from.z - to.z) <= reach;
    };
    if (c.operation == Operation::Supply) {
        if (water_tank(id) || c.capacity < 0 || c.foam < 0 || c.flow <= 0 || c.pressure <= 0 ||
            c.port < 0 || c.port > 2)
            return false;
        auto& t = water_tanks_[id];
        t.vehicle = id;
        t.capacity = t.litres = c.capacity;
        t.foam_capacity = t.foam = c.foam;
        t.rated_flow = c.flow;
        t.pressure = c.pressure;
        auto& n = supply_.nodes[id];
        n.type = static_cast<SupplyType>(c.port);
        n.enabled = n.type != SupplyType::Pump;
        return true;
    }
    if (!supply_.nodes.contains(id))
        return false;
    auto& t = water_tanks_.at(id);
    auto& n = supply_.nodes.at(id);
    switch (c.operation) {
    case Operation::RunPump:
        if (c.open && c.person &&
            (!may_command(c.player, c.person) || !fit(persons_.find(c.person)) ||
             !within(c.person, world_.radius_xy(world_.slot(id)) +
                               working_distance_m / fire_.params().metres_per_unit)))
            return false;
        n.enabled = c.open;
        n.feed = c.open ? std::max(0.f, c.flow) : 0;
        if (c.open && c.person && c.person != t.attendant)
            t.station = world_.position(world_.slot(c.person));
        t.attendant = c.open ? c.person : kNoObject;
        if (!c.open)
            n.charged = false;
        break;
    case Operation::SetLevels:
        t.litres = std::clamp(c.capacity, 0.f, t.capacity);
        t.foam = std::clamp(c.foam, 0.f, t.foam_capacity);
        n.water_error = n.foam_error = 0;
        break;
    case Operation::Feed:
        return within(c.person, hose_length()) && supply_.link(id, c.person, c.flow);
    case Operation::Stream:
        if (c.port >= 1 && c.port <= 3 && c.flow > 0 && c.foam >= 0 && c.foam <= 1) {
            auto& stream = supply_.streams[c.person];
            stream.demand = {};
            stream.source = id;
            stream.type = static_cast<StreamType>(c.port);
            stream.rating = c.flow;
            stream.mixture = c.foam / (1.f + c.foam); // concentrate per litre of water to solution fraction
            stream.class_b = c.open;
            return true;
        }
        return false;
    case Operation::Unlink:
        supply_.unlink(id, c.person);
        break;
    case Operation::RemoveSupply:
        supply_.remove(id);
        water_tanks_.erase(id);
        break;
    default:
        return false;
    }
    return true;
}

bool Simulation::supply_attack(Mover& m, Action& a, bool walking) {
    auto it = supply_.streams.find(m.id);
    const auto* hose = hose_of(m.id);
    auto stop = [&](bool ok) {
        if (walking)
            end_sustained(m, ok);
        else
            finish_action(m, ok);
        return true;
    };
    if (it == supply_.streams.end()) {
        // A connected but closed outlet must never fall through to unlimited water.
        if (supply_.nodes.contains(m.id) || (hose && supply_.nodes.contains(hose->source)))
            return stop(false);
        return false;
    }
    auto& stream = it->second;
    const auto source = stream.source;
    const bool hand = stream.type == StreamType::Hand;
    if (!world_.exists(source) || !world_.exists(a.other) || !supply_.nodes.at(source).charged ||
        (hand && (!fit(persons_.find(m.id)) || !hose || hose->source != source)) ||
        (stream.mixture > 0 && water_tanks_.at(source).foam <= 0))
        return stop(false);
    if (!hand && !m.vehicle_like()) {
        const auto& ladder = world_.ladder(source);
        if (!fit(persons_.find(m.id)) || !ladder.installed || !ladder.basket_up ||
            ladder.basket_moving || ladder.basket_person != m.id)
            return stop(false);
    }
    if (!walking && m.next < m.route.size()) {
        if (!(m.vehicle_like() ? drive(m) : walk(m, 1)))
            return true;
        m.route.clear();
        m.next = 0;
    }
    const bool cooling = a.type == Type::Cool;
    if (cooling && setup_.hoses.cool_seconds > 0 && static_cast<float>(a.path) * dt_ >= setup_.hoses.cool_seconds)
        return stop(true);
    if (!cooling && !fire_.needs_extinguish(a.fire ? kNoObject : a.other, a.fire, true))
        return stop(true);
    auto point = world_.position(world_.slot(a.other));
    auto aimed = a.fire;
    if (!cooling && !aimed)
        aimed = fire_.sweep_target(a.other, static_cast<std::uint64_t>(a.timer));
    if (aimed) {
        auto f = fire_.fire(aimed);
        if (!f)
            return stop(true);
        point = f->position;
    }
    const auto at = world_.position(m.slot);
    if (!can_extinguish_at(m, at, a.other, aimed))
        return stop(false);
    const auto origin = world_.position(world_.slot(source));
    const auto scale = fire_.params().metres_per_unit;
    float length = 0;
    auto last = origin;
    if (hand && hose)
        for (auto p : hose->path) {
            length += distance_xy(last, p);
            last = p;
        }
    length += distance_xy(last, at);
    if (hand) {
        const float tether = hose->metres > 0 ? hose->metres : hose_length() * scale;
        if (std::hypot(length, at.z - origin.z) * scale > tether || !line_of_sight(world_, at, point))
            return stop(false);
    }
    Nozzle nozzle{stream.rating, nominal_bar, 0, hand};
    if (hand) {
        const float distance = distance_xy(at, point) * scale;
        nozzle.spread = distance < throw_metres(HoseSize::C, nominal_bar, 30) ? 30.0f : 0.0f;
        const float ratio = distance / throw_metres(HoseSize::C, nominal_bar, nozzle.spread);
        nozzle.bar = std::clamp(nominal_bar * ratio * ratio * 1.25f, 2.f, nominal_bar);
        nozzle.litres_per_minute *= std::sqrt(nozzle.bar / nominal_bar);
        if (!walking) {
            m.heading = heading_to(at, point);
            world_.set_rotation(m.slot, rotation_z(m.heading));
            world_.set_flags(m.slot, world_.flags(m.slot) | kUpright);
        }
    }
    if (!walking)
        m.speed = 0;
    if (hand && !hose_ready(*hose))
        return true;
    stream.demand = {source, m.id, a.other, aimed, point, cooling, length * scale,
                     (at.z - origin.z) * scale, hand ? .042f : .075f, nozzle, 0, 0,
                     hand ? hose->lost_bar : 0};
    if (cooling)
        ++a.path;
    else
        a.timer += dt_;
    return true;
}

void Simulation::supply_step() {
    const float scale = fire_.params().metres_per_unit;
    for (auto it = supply_.nodes.begin(); it != supply_.nodes.end();) {
        auto id = (it++)->first;
        if (!world_.exists(id)) {
            supply_.remove(id);
            water_tanks_.erase(id);
        }
    }
    for (auto& [id, n] : supply_.nodes) {
        auto& t = water_tanks_.at(id);
        const auto slot = world_.slot(id);
        const auto at = world_.position(slot);
        const bool destroyed = fire_.destroyed(id);
        n.blocked = destroyed || (world_.flags(slot) & (kHidden | kUnplaced));
        if (destroyed || (n.blocked && n.type == SupplyType::Pump)) {
            t.attendant = {};
            n.enabled = false;
            n.feed = 0;
        }
        if (t.attendant) {
            auto* p = world_.mover(t.attendant);
            if (!p || !fit(persons_.find(t.attendant)) || p->vehicle || p->house ||
                (world_.flags(p->slot) & (kHidden | kUnplaced)) ||
                distance_xy(world_.position(p->slot), t.station) * scale > working_distance_m ||
                distance_xy(world_.position(p->slot), at) > world_.radius_xy(slot) + working_distance_m / scale) {
                t.attendant = {};
                n.enabled = false;
                n.feed = 0;
            }
        }
        for (auto& f : n.inputs) {
            auto origin = world_.position(world_.slot(f.source));
            f.rise = (at.z - origin.z) * scale;
            f.length = std::hypot(distance_xy(at, origin) * scale, f.rise);
        }
        const float limit = hose_length() * scale;
        const auto removed = std::erase_if(n.inputs, [limit](const auto& f) { return f.length > limit; });
        if (removed) supply_.order.clear();
    }
    std::erase_if(supply_.streams, [&](auto& p) { return !world_.exists(p.first); });
    for (auto& [id, stream] : supply_.streams) {
        const auto slot = world_.slot(id);
        const auto flags = world_.flags(slot);
        const bool basket = (flags & kHidden) && world_.ladder(stream.source).basket_person == id;
        if (fire_.destroyed(id) || (flags & kUnplaced) || ((flags & kHidden) && !basket)) {
            stream.demand = {};
            continue;
        }
        auto& demand = stream.demand;
        if (stream.type != StreamType::Continuous || demand.target) continue;
        const auto at = world_.position(slot);
        const auto source = world_.position(world_.slot(stream.source));
        const auto length = std::hypot(distance_xy(at, source), at.z - source.z);
        if (length > hose_length()) continue;
        const auto heading = heading_of(world_.rotation(slot));
        const auto direction = Vec3{std::cos(heading), std::sin(heading), 0};
        float reach = throw_metres(HoseSize::B, nominal_bar, 0) / scale;
        demand = {stream.source, id, {}, {}, at + direction * reach, false, length * scale,
                  (at.z - source.z) * scale, .075f, {stream.rating, nominal_bar, 0, false}};
        // Without an explicit attack order the outlet sprays along its own axis.
        fire_.for_each_burning([&](FireId fire, ObjectId owner, Vec3 point) {
            const auto delta = point - at;
            const float along = delta.x * direction.x + delta.y * direction.y;
            if (along <= 0 || along > reach || std::abs(delta.x * direction.y - delta.y * direction.x) > 30 ||
                !line_of_sight(world_, at, point)) return;
            reach = along;
            demand.target = owner;
            demand.fire = fire;
            demand.point = point;
        });
    }
    supply_.solve(water_tanks_, dt_);
    for (auto& [id, s] : supply_.streams) {
        auto r = std::exchange(s.demand, {});
        auto* m = world_.mover(id);
        if (!(r.delivered > 0) || (r.target && !world_.exists(r.target))) continue;
        const auto at = world_.position(world_.slot(id));
        const bool hand = s.type == StreamType::Hand;
        const float range = throw_metres(hand ? HoseSize::C : HoseSize::B, r.pressure, r.nozzle.spread) / scale;
        const float distance = std::hypot(distance_xy(at, r.point), at.z - r.point.z);
        const bool hit = distance <= range;
        auto point = hit ? r.point : lerp(at, r.point, range / distance);
        const auto agent = s.mixture > 0 ? (s.class_b ? Agent::FoamB : Agent::FoamA)
                                         : (r.nozzle.spread > 0 ? Agent::WaterSpray : Agent::WaterJet);
        float rate = r.delivered / 60;
        const bool burning = hit && (r.fire || (r.target && fire_.is_burning(r.target)));
        if (m)
            add_jet(*m, hand ? ExtinguishMode::Hand : ExtinguishMode::Cannon, agent, rate, point, burning);
        else
            jets_.push_back({id, at, point, agent, ExtinguishMode::Cannon, rate, burning, {}, false});
        jets_.back().cone_degrees = r.nozzle.spread;
        if (!r.target && !r.fire) continue;
        if (hit && r.cooling)
            fire_.cool(r.target, kNoFire, agent, rate * dt_, &at, id, fire_events_);
        else if (hit)
            fire_.extinguish(r.fire ? kNoObject : r.target, r.fire, agent, rate * dt_, &at, id, fire_events_);
    }
}

void Simulation::submit_water() {
    if (!supply_.nodes.empty())
        supply_step();
    monitor_work();
    for (auto& [id, t] : water_tanks_) {
        if (t.flow == 0 || supply_.nodes.contains(id))
            continue;
        if (std::ranges::find(water_work_, id, &PumpWork::vehicle) == water_work_.end())
            world_.events().raise({"WaterFlowChanged", id, {}, 0, 0, 0, {}, 0});
        t.flow = 0;
        for (auto& p : t.ports) {
            p.flow = 0;
            p.pressure = 0;
        }
    }
    if (water_work_.empty())
        return;
    if (!water_worker_)
        water_worker_ = std::make_shared<WaterWorker>();
    water_worker_->submit(std::move(water_work_));
    water_work_.clear();
    water_pending_ = true;
}
void Simulation::finish_water() {
    if (!water_pending_)
        return;
    water_pending_ = false;
    for (const auto& pump : water_worker_->collect()) {
        if (!water_tank(pump.vehicle))
            continue;
        auto& t = water_tanks_.at(pump.vehicle);
        if (!t.attendant)
            continue;
        const float before = t.litres;
        for (auto& r : pump.requests) {
            auto* m = world_.mover(r.holder);
            auto* h = hose_of(r.holder);
            const auto* monitor = aerial(r.holder);
            if (!m || !h || h->source != pump.vehicle || !water_available(*h) || r.delivered <= 0 ||
                h->connector < 0 || static_cast<size_t>(h->connector) >= t.ports.size() ||
                (monitor ? monitor->fire != r.target || !monitor->ready() : !fit(persons_.find(m->id))))
                continue;
            auto& port = t.ports[h->connector];
            port.flow = r.delivered;
            port.pressure = r.pressure;
            t.flow += r.delivered;
            const float rate = r.delivered / 60;
            Vec3 at = monitor ? monitor->nozzle : world_.position(m->slot);
            const auto agent = r.nozzle.spread > 0 ? Agent::WaterSpray : Agent::WaterJet;
            const float range =
                throw_metres(h->size, r.pressure, r.nozzle.spread) / fire_.params().metres_per_unit;
            const float distance = monitor ? std::hypot(distance_xy(at, r.point), at.z - r.point.z)
                                           : distance_xy(at, r.point);
            const bool hit = distance <= range;
            auto point = hit ? r.point : lerp(at, r.point, range / distance);
            if (monitor)
                jets_.push_back({m->id, at, point, agent, ExtinguishMode::Cannon, rate, hit, {}});
            else
                add_jet(*m, ExtinguishMode::Hand, agent, rate, point, hit && fire_.is_burning(r.target));
            jets_.back().cone_degrees = r.nozzle.spread;
            if (!hit)
                continue;
            if (r.cooling)
                fire_.cool(r.target, kNoFire, agent, rate * dt_, &at, m->id, fire_events_);
            else
                fire_.extinguish(r.fire ? kNoObject : r.target, r.fire, agent, rate * dt_, &at, m->id,
                                 fire_events_);
        }
        t.litres = t.flow == pump.delivered ? pump.litres : std::max(0.f, before - t.flow * dt_ / 60);
        if (before != t.litres && (t.litres == 0 || std::round(before) != std::round(t.litres)))
            world_.events().raise({"TankLevelChanged", t.vehicle, {}, 0, 0, t.litres, {}, 0});
    }
}
} // namespace oe::sim
