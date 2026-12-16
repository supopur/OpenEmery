#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <string_view>
#include <variant>

namespace oe::sim {
namespace {

bool same_ci(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               const auto fold = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
               return fold(x) == fold(y);
           });
}

bool point_in_poly(std::span<const Vec3> poly, float x, float y) {
    bool in = false;
    for (std::size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        const Vec3 a = poly[i], b = poly[j];
        if ((a.y > y) != (b.y > y) && x < (b.x - a.x) * (y - a.y) / (b.y - a.y) + a.x) {
            in = !in;
        }
    }
    return in;
}

float side2d(Vec3 a, Vec3 b, Vec3 p) {
    return (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
}

bool cross2d(Vec3 a, Vec3 b, Vec3 c, Vec3 d) {
    return side2d(a, b, c) * side2d(a, b, d) < 0 && side2d(c, d, a) * side2d(c, d, b) < 0;
}

float dist_sq2d(Vec3 p, Vec3 a, Vec3 b) {
    const float dx = b.x - a.x, dy = b.y - a.y, len = dx * dx + dy * dy;
    const float t = len > 0 ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / len, 0.0f, 1.0f) : 0.0f;
    const float ex = a.x + t * dx - p.x, ey = a.y + t * dy - p.y;
    return ex * ex + ey * ey;
}

bool poly_touches_box(std::span<const Vec3> poly, const std::array<Vec3, 4>& box) {
    for (const Vec3& p : box) {
        if (point_in_poly(poly, p.x, p.y)) return true;
    }
    for (std::size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        if (point_in_poly(box, poly[i].x, poly[i].y)) return true;
        for (std::size_t k = 0, l = box.size() - 1; k < box.size(); l = k++) {
            if (cross2d(poly[j], poly[i], box[l], box[k])) return true;
        }
    }
    return false;
}

bool poly_touches_circle(std::span<const Vec3> poly, Vec3 centre, float radius) {
    if (point_in_poly(poly, centre.x, centre.y)) return true;
    for (std::size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        if (dist_sq2d(centre, poly[j], poly[i]) <= radius * radius) return true;
    }
    return false;
}

bool object_in_polygon(const World& world, std::uint32_t slot, std::span<const Vec3> poly) {
    if ((world.flags(slot) & kHidden) != 0) {
        return false;
    }
    const Vec3 pos = world.position(slot);
    if (const Mover* m = world.mover(world.id(slot)); m && m->vehicle_like()) {
        const float hl = std::max(1.0f, m->params.half_length);
        const float hw = std::max(1.0f, m->params.half_width);
        const float c = std::cos(m->heading), sn = std::sin(m->heading);
        const Vec3 fwd{c * hl, sn * hl, 0.0f};
        const Vec3 right{-sn * hw, c * hw, 0.0f};
        const std::array<Vec3, 4> box{pos + fwd + right, pos + fwd - right, pos - fwd - right, pos - fwd + right};
        return poly_touches_box(poly, box);
    }
    return poly_touches_circle(poly, pos, 20.0f);
}

std::uint32_t kind_bit(ObjectKind k) {
    switch (k) {
    case ObjectKind::Object: return 1u << 0;
    case ObjectKind::House:
    case ObjectKind::OpenHouse: return 1u << 1;
    case ObjectKind::Vehicle: return 1u << 2;
    case ObjectKind::Person: return 1u << 3;
    }
    return 0;
}

} // namespace

bool Simulation::apply_mission(const CommandMessage& msg) {
    if (const auto* c = std::get_if<cmd::AddMissionObjective>(&msg.command)) {
        if (c->key.empty()) return true;
        auto it = std::find_if(mission_.objectives.begin(), mission_.objectives.end(),
                               [&](const MissionObjective& o) { return o.key == c->key; });
        if (it == mission_.objectives.end()) {
            mission_.objectives.push_back(MissionObjective{c->key, c->comment, c->hint, false, false});
        } else {
            it->comment = c->comment;
            it->hint = c->hint;
            it->accomplished = false;
            it->failed = false;
        }
        if (c->play_comment && !c->comment.empty()) {
            push_message(MessageKind::Ticker, kNoObject, c->comment, -1.0f, {1, 1, 1});
        }
        return true;
    }
    if (const auto* c = std::get_if<cmd::RemoveMissionObjective>(&msg.command)) {
        std::erase_if(mission_.objectives, [&](const MissionObjective& o) { return o.key == c->key; });
        return true;
    }
    if (std::holds_alternative<cmd::RemoveAllMissionObjectives>(msg.command)) {
        mission_.objectives.clear();
        return true;
    }
    if (const auto* c = std::get_if<cmd::SetMissionObjectiveState>(&msg.command)) {
        for (MissionObjective& o : mission_.objectives) {
            if (o.key == c->key) {
                o.accomplished = c->accomplished;
                o.failed = c->failed;
                break;
            }
        }
        return true;
    }
    if (const auto* c = std::get_if<cmd::StartMissionTimer>(&msg.command)) {
        if (c->name.empty() || !std::isfinite(c->seconds) || c->seconds < 0.0f) return true;
        const std::uint64_t ticks = std::max<std::uint64_t>(1, static_cast<std::uint64_t>(std::ceil(c->seconds / dt_)));
        std::erase_if(mission_.timers, [&](const MissionTimer& t) { return t.name == c->name; });
        MissionTimer t;
        t.name = c->name;
        t.duration_seconds = c->seconds;
        t.interval_ticks = c->repeat ? static_cast<std::uint32_t>(ticks) : 0u;
        t.paused = c->start_paused;
        t.due_tick = tick_ + ticks;
        t.paused_remaining_ticks = c->start_paused ? ticks : 0;
        mission_.timers.push_back(std::move(t));
        return true;
    }
    if (const auto* c = std::get_if<cmd::StopMissionTimer>(&msg.command)) {
        std::erase_if(mission_.timers, [&](const MissionTimer& t) { return t.name == c->name; });
        return true;
    }
    if (const auto* c = std::get_if<cmd::SetMissionTimerPaused>(&msg.command)) {
        for (MissionTimer& t : mission_.timers) {
            if (t.name != c->name) continue;
            if (c->paused && !t.paused) {
                t.paused_remaining_ticks = t.due_tick > tick_ ? t.due_tick - tick_ : 1;
                t.paused = true;
            } else if (!c->paused && t.paused) {
                t.due_tick = tick_ + std::max<std::uint64_t>(1, t.paused_remaining_ticks);
                t.paused = false;
            }
        }
        return true;
    }
    if (const auto* c = std::get_if<cmd::StartMissionCountdown>(&msg.command)) {
        mission_.countdown.active = c->seconds > 0;
        mission_.countdown.remaining_seconds = std::max<std::int32_t>(0, c->seconds);
        mission_.countdown.tick_accum = 0;
        return true;
    }
    if (std::holds_alternative<cmd::StopMissionCountdown>(msg.command)) {
        mission_.countdown.active = false;
        mission_.countdown.tick_accum = 0;
        return true;
    }
    if (const auto* c = std::get_if<cmd::SetMissionCountdownColor>(&msg.command)) {
        mission_.countdown.color = c->color;
        return true;
    }
    if (const auto* c = std::get_if<cmd::IncMissionCounter>(&msg.command)) {
        if (!c->name.empty()) {
            mission_.counter_offsets[c->name] += c->delta;
        }
        return true;
    }
    if (const auto* c = std::get_if<cmd::SetMissionCounter>(&msg.command)) {
        if (!c->name.empty()) {
            mission_.counter_overrides[c->name] = c->value;
            mission_.counter_offsets.erase(c->name);
        }
        return true;
    }
    if (const auto* c = std::get_if<cmd::SetTriggerActive>(&msg.command)) {
        for (MapTrigger& t : triggers_) {
            if (same_ci(t.name, c->name)) {
                t.active = c->active;
            }
        }
        return true;
    }
    if (const auto* c = std::get_if<cmd::SetMissionCommentPlaying>(&msg.command)) {
        mission_.comment_ticks = c->ticks;
        return true;
    }
    return false;
}

bool Simulation::has_mission_objective(std::string_view key) const {
    return std::any_of(mission_.objectives.begin(), mission_.objectives.end(),
                       [&](const MissionObjective& o) { return o.key == key; });
}

bool Simulation::is_mission_objective_accomplished(std::string_view key) const {
    for (const MissionObjective& o : mission_.objectives) {
        if (o.key == key) return o.accomplished;
    }
    return false;
}

bool Simulation::all_mission_objectives_accomplished() const {
    if (mission_.objectives.empty()) return true;
    return std::all_of(mission_.objectives.begin(), mission_.objectives.end(),
                       [](const MissionObjective& o) { return o.accomplished; });
}

bool Simulation::is_mission_timer_started(std::string_view name) const {
    return std::any_of(mission_.timers.begin(), mission_.timers.end(),
                       [&](const MissionTimer& t) { return t.name == name; });
}

std::int32_t Simulation::mission_counter(std::string_view name) const {
    const std::string key(name);
    if (const auto it = mission_.counter_overrides.find(key); it != mission_.counter_overrides.end()) {
        return it->second;
    }
    std::int32_t base = 0;
    if (name == "Burning Objects") {
        for (std::uint32_t s = 0; s < world_.size(); ++s) {
            const ObjectKind k = world_.kind(s);
            if (k != ObjectKind::House && k != ObjectKind::OpenHouse && fire_.is_burning(world_.id(s))) ++base;
        }
    } else if (name == "Burning Houses") {
        for (std::uint32_t s = 0; s < world_.size(); ++s) {
            const ObjectKind k = world_.kind(s);
            if ((k == ObjectKind::House || k == ObjectKind::OpenHouse) && fire_.is_burning(world_.id(s))) ++base;
        }
    } else if (name == "Burnt Houses" || name == "Burnt Objects" || name == "Burnt Vehicles") {
        for (std::uint32_t s = 0; s < world_.size(); ++s) {
            const ObjectId id = world_.id(s);
            const ObjectKind k = world_.kind(s);
            const bool match = (name == "Burnt Houses" && (k == ObjectKind::House || k == ObjectKind::OpenHouse)) ||
                               (name == "Burnt Vehicles" && k == ObjectKind::Vehicle) ||
                               (name == "Burnt Objects" && k == ObjectKind::Object);
            if (match && fire_.max_energy(id) > 0.0f && fire_.energy(id) <= 0.0f) ++base;
        }
    } else if (name == "Injured Persons" || name == "Person injuries" || name == "Injured Civils" ||
               name == "Injured Squads" || name == "Injured Gangsters") {
        for (const PersonState& p : persons_.all()) {
            if (!p.injured || p.dead) continue;
            if (name == "Injured Squads" && !p.squad) continue;
            if (name == "Injured Civils" && p.squad) continue;
            ++base;
        }
    } else if (name == "Dead Persons" || name == "Person deaths" || name == "Civil deaths" ||
               name == "Dead Civils" || name == "Dead Gangsters" || name == "Squad deaths") {
        for (const PersonState& p : persons_.all()) {
            if (!p.dead) continue;
            if (name == "Squad deaths" && !p.squad) continue;
            if ((name == "Civil deaths" || name == "Dead Civils") && p.squad) continue;
            ++base;
        }
    } else if (name == "Contaminated Persons") {
        for (const PersonState& p : persons_.all()) {
            if (p.contaminated > 0) ++base;
        }
    } else if (name == "Drowning") {
        for (const PersonState& p : persons_.all()) {
            if (p.drowning) ++base;
        }
    }

    if (const auto it = mission_.counter_offsets.find(key); it != mission_.counter_offsets.end()) {
        base += it->second;
    }
    return base;
}

bool Simulation::is_in_trigger(std::string_view name, Vec3 pos) const {
    for (const MapTrigger& t : triggers_) {
        if (t.active && same_ci(t.name, name) && point_in_poly(t.polygon, pos.x, pos.y)) {
            return true;
        }
    }
    return false;
}

bool Simulation::is_trigger_active(std::string_view name) const {
    for (const MapTrigger& t : triggers_) {
        if (same_ci(t.name, name) && t.active) {
            return true;
        }
    }
    return false;
}

std::vector<ObjectId> Simulation::trigger_objects(std::string_view name, std::uint32_t kind_mask) const {
    std::vector<ObjectId> out;
    for (const MapTrigger& t : triggers_) {
        if (!t.active || !same_ci(t.name, name)) continue;
        for (std::uint32_t s = 0; s < world_.size(); ++s) {
            if ((kind_bit(world_.kind(s)) & kind_mask) == 0) continue;
            const ObjectId id = world_.id(s);
            if (object_in_polygon(world_, s, t.polygon) &&
                std::find(out.begin(), out.end(), id) == out.end()) {
                out.push_back(id);
            }
        }
    }
    return out;
}

void Simulation::update_mission() {
    if (mission_.comment_ticks > 0) {
        --mission_.comment_ticks;
    }

    // Fire due mission timers in deterministic order.
    std::vector<std::pair<std::string, float>> fired;
    for (std::size_t i = 0; i < mission_.timers.size();) {
        MissionTimer& t = mission_.timers[i];
        if (!t.paused && tick_ >= t.due_tick) {
            fired.emplace_back(t.name, t.duration_seconds);
            if (t.interval_ticks > 0) {
                t.due_tick = tick_ + t.interval_ticks;
                ++i;
            } else {
                mission_.timers.erase(mission_.timers.begin() + static_cast<std::ptrdiff_t>(i));
            }
        } else {
            ++i;
        }
    }
    if (mission_handler_) {
        for (const auto& [name, dur] : fired) {
            mission_handler_(MissionCallback{MissionCallback::Kind::Timer, name, dur, kNoObject});
        }
    }

    // Advance countdown.
    if (mission_.countdown.active) {
        const std::uint32_t ticks_per_sec = static_cast<std::uint32_t>(std::max(1, setup_.tick_rate));
        ++mission_.countdown.tick_accum;
        if (mission_.countdown.tick_accum >= ticks_per_sec) {
            mission_.countdown.tick_accum = 0;
            --mission_.countdown.remaining_seconds;
            if (mission_.countdown.remaining_seconds <= 0) {
                mission_.countdown.remaining_seconds = 0;
                mission_.countdown.active = false;
                if (mission_handler_) {
                    mission_handler_(MissionCallback{MissionCallback::Kind::CountDownEnded, {}, 0.0f, kNoObject});
                }
            }
        }
    }
}

void Simulation::update_trigger_events() {
    if (triggers_.empty()) {
        trigger_occupants_.clear();
        return;
    }
    std::vector<std::pair<std::string, ObjectId>> current;
    for (const MapTrigger& t : triggers_) {
        if (!t.active) continue;
        for (std::uint32_t s = 0; s < world_.size(); ++s) {
            if (object_in_polygon(world_, s, t.polygon)) {
                current.emplace_back(t.name, world_.id(s));
            }
        }
    }
    auto less_occ = [](const auto& a, const auto& b) {
        return a.first < b.first || (a.first == b.first && a.second < b.second);
    };
    std::sort(current.begin(), current.end(), less_occ);
    current.erase(std::unique(current.begin(), current.end()), current.end());

    std::vector<std::pair<std::string, ObjectId>> entered;
    std::set_difference(current.begin(), current.end(), trigger_occupants_.begin(), trigger_occupants_.end(),
                        std::back_inserter(entered), less_occ);
    trigger_occupants_ = std::move(current);

    if (mission_handler_) {
        for (const auto& [name, id] : entered) {
            mission_handler_(MissionCallback{MissionCallback::Kind::Trigger, name, 0.0f, id});
        }
    }
}

} // namespace oe::sim
