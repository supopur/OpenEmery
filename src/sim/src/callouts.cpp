// The freeplay callouts scripts write (callouts.hpp; docs/sim.md "Callouts").
#include "oe/sim/callouts.hpp"

#include "oe/sim/freeplay.hpp"
#include "oe/sim/queries.hpp"
#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <cmath>
#include <utility>
#include <variant>

namespace oe::sim {
namespace {

constexpr std::size_t kMaxCalls = 4 * kMaxCallouts; // with the ended ones still cleaning up
constexpr double kProcessSeconds = 1.0;
constexpr double kNeverSeenSeconds = 30.0; // a fire or casualty that never happened counts as done
constexpr float kMaxSeconds = 24.0f * 3600.0f;
constexpr double kListSeconds = 30.0;      // an ended call stays in the list, grey
constexpr double kEscalateSeconds = 30.0;  // at speed 1
constexpr float kSpreadRadius = 800.0f;    // how far the fire of an ignored call catches
constexpr float kOutOfViewRadius = 4000.0f;

bool finite(Vec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

float clamped(float v, float low, float high, float fallback) {
    return std::isfinite(v) ? std::clamp(v, low, high) : fallback;
}

std::string shortened(const std::string& text, std::size_t limit) {
    if (text.size() <= limit) {
        return text;
    }
    std::size_t end = limit; // not inside a UTF-8 sequence
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) {
        --end;
    }
    return text.substr(0, end);
}

bool contains(const std::vector<ObjectId>& ids, ObjectId id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

} // namespace

const char* callout_method_name(CalloutMethod method) {
    switch (method) {
    case CalloutMethod::OnSetup: return "OnSetup";
    case CalloutMethod::OnSpawn: return "OnSpawn";
    case CalloutMethod::OnReveal: return "OnReveal";
    case CalloutMethod::OnArrived: return "OnArrived";
    case CalloutMethod::Process: return "Process";
    case CalloutMethod::OnEnd: return "OnEnd";
    }
    return "";
}

bool CalloutTable::hides(ObjectId id) const {
    return std::any_of(calls_.begin(), calls_.end(),
                       [&](const auto& c) { return contains(c.second.hidden_objects, id); });
}

void CalloutTable::set_view(CalloutList list) {
    if (*view_ != list) {
        view_ = std::make_shared<const CalloutList>(std::move(list));
    }
}

bool CalloutTable::register_type(CalloutType type) {
    if (type.name.empty() || type.name.size() > kMaxCalloutName || type.category.size() > kMaxCalloutName) {
        return false;
    }
    type.weight = clamped(type.weight, 0.0f, 1e6f, 0.0f);
    type.max_active = std::clamp(type.max_active, 0, static_cast<std::int32_t>(kMaxCallouts));
    for (CalloutType& t : types_) {
        if (t.name == type.name) {
            t = std::move(type);
            return true;
        }
    }
    if (types_.size() >= kMaxCalloutTypes) {
        return false;
    }
    types_.push_back(std::move(type));
    return true;
}

void CalloutTable::set_rule(CalloutRule rule, std::string_view name, std::int32_t count, float a, float b,
                            std::uint32_t script) {
    const std::int32_t limit = std::clamp(count, 0, static_cast<std::int32_t>(kMaxCallouts));
    switch (rule) {
    case CalloutRule::Enabled:
        if (rules_.enabled != (count != 0)) {
            rules_.enabled = count != 0;
            next_start = -1;
        }
        break;
    case CalloutRule::Interval:
        rules_.min_gap = clamped(a, 1.0f, kMaxSeconds, rules_.min_gap);
        rules_.max_gap = clamped(b, rules_.min_gap, kMaxSeconds, rules_.min_gap);
        next_start = -1;
        break;
    case CalloutRule::MaxActive:
        rules_.max_active = limit;
        break;
    case CalloutRule::CategoryEnabled: {
        auto& off = rules_.off_categories;
        const auto it = std::find(off.begin(), off.end(), name);
        if (count != 0 && it != off.end()) {
            off.erase(it);
        } else if (count == 0 && it == off.end() && name.size() <= kMaxCalloutName &&
                   off.size() < kMaxCalloutCategories) {
            off.emplace_back(name);
        }
        break;
    }
    case CalloutRule::CategoryLimit: {
        const auto it = rules_.limits.find(name);
        if (it != rules_.limits.end()) {
            it->second = limit;
        } else if (name.size() <= kMaxCalloutName && rules_.limits.size() < kMaxCalloutCategories) {
            rules_.limits.emplace(std::string(name), limit);
        }
        break;
    }
    case CalloutRule::Weight:
        for (CalloutType& t : types_) {
            if (t.name == name) {
                t.weight = clamped(a, 0.0f, 1e6f, t.weight);
            }
        }
        break;
    case CalloutRule::DropScript:
        std::erase_if(types_, [&](const CalloutType& t) { return t.script == script; });
        std::erase_if(calls_, [&](const auto& c) { return c.second.script == script; });
        break;
    }
}

const CalloutType* CalloutTable::type(std::string_view name) const {
    for (const CalloutType& t : types_) {
        if (t.name == name) {
            return &t;
        }
    }
    return nullptr;
}

void CalloutTable::eligible(std::vector<double>& weights) const {
    weights.assign(types_.size(), 0.0);
    for (std::size_t i = 0; i < types_.size(); ++i) {
        const CalloutType& t = types_[i];
        const auto& off = rules_.off_categories;
        if (std::find(off.begin(), off.end(), t.category) != off.end()) {
            continue;
        }
        std::int32_t of_type = 0, of_category = 0;
        for (const auto& [id, call] : calls_) {
            if (call.active()) {
                of_type += call.type == t.name ? 1 : 0;
                of_category += call.category == t.category ? 1 : 0;
            }
        }
        const auto limit = rules_.limits.find(t.category);
        if (of_type >= t.max_active || (limit != rules_.limits.end() && of_category >= limit->second)) {
            continue;
        }
        weights[i] = static_cast<double>(t.weight);
    }
}

std::size_t CalloutTable::active_count() const {
    return static_cast<std::size_t>(
        std::count_if(calls_.begin(), calls_.end(), [](const auto& c) { return c.second.active(); }));
}

std::uint32_t CalloutTable::add(const CalloutType& type, double now) {
    if (active_count() >= kMaxCallouts || calls_.size() >= kMaxCalls) {
        return 0;
    }
    Callout c;
    c.id = next_id_++;
    c.script = type.script;
    c.type = type.name;
    c.category = type.category;
    c.title = type.name;
    c.started = now;
    const std::uint32_t id = c.id;
    calls_.emplace(id, std::move(c));
    return id;
}

bool CalloutTable::add_objective(std::uint32_t call, CalloutObjective objective) {
    Callout* c = find(call);
    if (!c || !c->active() || c->objectives.size() >= kMaxCalloutObjectives) {
        return false;
    }
    objective.id = next_objective_++;
    c->objectives.push_back(std::move(objective));
    return true;
}

CalloutObjective* CalloutTable::objective(std::uint32_t id) {
    for (auto& [_, call] : calls_) {
        for (CalloutObjective& o : call.objectives) {
            if (o.id == id) {
                return &o;
            }
        }
    }
    return nullptr;
}

Callout* CalloutTable::find(std::uint32_t id) {
    const auto it = calls_.find(id);
    return it != calls_.end() ? &it->second : nullptr;
}

const Callout* CalloutTable::find(std::uint32_t id) const {
    const auto it = calls_.find(id);
    return it != calls_.end() ? &it->second : nullptr;
}

bool Simulation::apply_callouts(const CommandMessage& msg) {
    const Command& command = msg.command;
    const auto* reg = std::get_if<cmd::RegisterCallout>(&command);
    const auto* rule = std::get_if<cmd::SetCalloutRule>(&command);
    const auto* start = std::get_if<cmd::StartCallout>(&command);
    const auto* set = std::get_if<cmd::SetCallout>(&command);
    const auto* add = std::get_if<cmd::AddObjective>(&command);
    const auto* complete = std::get_if<cmd::CompleteObjective>(&command);
    if (!reg && !rule && !start && !set && !add && !complete) {
        return false;
    }
    if (msg.issuer != kSystemPlayer) { // the game and its scripts only, never a client
        events_.push_back(event::CommandRejected{msg.issuer, static_cast<std::uint8_t>(command.index()),
                                                 "only the game may do this"});
        return true;
    }
    if (reg) {
        callouts_.register_type(
            {reg->script, reg->name, reg->category, reg->weight, reg->max_active});
    } else if (rule) {
        callouts_.set_rule(rule->rule, rule->name, rule->count, rule->a, rule->b, rule->script);
    } else if (start) {
        if (const CalloutType* type = callouts_.type(start->name)) {
            callouts_.add(*type, time());
        }
    } else if (set) {
        set_callout(*set);
    } else if (add) {
        CalloutObjective o;
        o.kind = add->kind;
        o.object = add->object;
        o.radius = clamped(add->radius, 0.0f, 1e6f, 0.0f);
        o.text = shortened(add->text, kMaxCalloutText);
        o.added = time();
        const bool person = persons_.find(o.object) != nullptr;
        const bool fits = o.kind == ObjectiveKind::Task ||
                          (o.kind == ObjectiveKind::Fire && world_.exists(o.object) &&
                           (fire_.has_fire(o.object) || o.radius > 0)) ||
                          (o.kind != ObjectiveKind::Fire && person);
        if (fits) {
            callouts_.add_objective(add->call, std::move(o));
        }
    } else if (complete) {
        CalloutObjective* o = callouts_.objective(complete->objective);
        if (o && !o->done) {
            o->done = true;
            o->failed = !complete->success;
        }
    }
    return true;
}

void Simulation::set_callout(const cmd::SetCallout& set) {
    Callout* c = callouts_.find(set.call);
    if (!c) {
        return;
    }
    // What still counts after the end: which things are the call's, and removing them.
    if (set.value == CalloutValue::AddObject) {
        if (world_.exists(set.object) && c->objects.size() < kMaxCalloutObjects &&
            !contains(c->objects, set.object)) {
            c->objects.push_back(set.object);
        }
        return;
    }
    if (set.value == CalloutValue::KeepObject) {
        if (world_.exists(set.object) && c->kept.size() < kMaxCalloutObjects) {
            c->kept.push_back(set.object);
        }
        return;
    }
    if (set.value == CalloutValue::RemoveSpawned) {
        c->remove_asked = true;
        c->remove_out_of_view = set.integer != 0;
        c->remove_at = time() + clamped(set.a, 0.0f, kMaxSeconds, 0.0f);
        return;
    }
    if (!c->active()) {
        return;
    }
    switch (set.value) {
    case CalloutValue::Place:
        if (finite(set.position)) {
            c->place = set.position;
            c->has_place = true;
            c->target = kNoObject;
        }
        break;
    case CalloutValue::Target:
        if (world_.exists(set.object)) {
            c->target = set.object;
            c->place = world_.position(world_.slot(set.object));
            c->has_place = true;
        }
        break;
    case CalloutValue::Title:
        c->title = shortened(set.text, kMaxCalloutText);
        break;
    case CalloutValue::Worth:
        c->worth = std::clamp(set.integer, -1'000'000, 1'000'000);
        break;
    case CalloutValue::Hide:
        if (c->phase == CalloutPhase::Setup || c->phase == CalloutPhase::Hidden) {
            c->hidden = true;
            c->hide_delay = clamped(set.a, -1.0f, kMaxSeconds, -1.0f);
            c->hide_radius = clamped(set.b, 0.0f, 1e6f, 0.0f);
        }
        break;
    case CalloutValue::ArrivalRadius:
        c->arrival_radius = clamped(set.a, 0.0f, 1e6f, c->arrival_radius);
        break;
    case CalloutValue::Reveal:
        c->reveal_asked = true;
        break;
    case CalloutValue::End:
        if (!c->end_asked) {
            c->end_asked = true;
            c->success = set.integer != 0;
        }
        break;
    case CalloutValue::Escalation:
        c->escalate = set.integer != 0;
        c->escalation_speed = clamped(set.a, 0.1f, 10.0f, 1.0f);
        // A faster call gets worse sooner from now, not only after the step under way.
        c->next_escalation = std::min(c->next_escalation, time() + kEscalateSeconds / c->escalation_speed);
        apply_drains(*c);
        break;
    case CalloutValue::Urgency:
        c->urgency_override = std::clamp(set.integer, -1, static_cast<std::int32_t>(kCalloutUrgencyCount) - 1);
        break;
    case CalloutValue::AddObject:
    case CalloutValue::KeepObject:
    case CalloutValue::RemoveSpawned:
        break;
    }
}

// Calls a method of the call's type. What the method created is the call's: it is removed
// after it. False if OnSetup refused.
bool Simulation::invoke_callout(std::uint32_t id, CalloutMethod method, ObjectId unit) {
    Callout* c = callouts_.find(id);
    if (!c || !callout_handler_) {
        return true;
    }
    const CalloutCall call{c->script, c->type, method, id, unit, c->success};
    const std::uint32_t before = world_.next_id().value;
    const bool ok = callout_handler_(call);
    const std::uint32_t after = world_.next_id().value;
    c = callouts_.find(id);
    if (c) {
        for (std::uint32_t n = before; n != after && c->objects.size() < kMaxCalloutObjects; ++n) {
            const ObjectId made{n};
            if (world_.exists(made) && !contains(c->objects, made)) {
                c->objects.push_back(made);
            }
        }
    }
    return ok;
}

// A player's unit (a person or a vehicle that shows) within `radius`.
ObjectId Simulation::player_unit_near(Vec3 center, float radius) {
    QueryFilter filter;
    filter.kinds = kQueryPersons | kQueryVehicles;
    query_radius(world_, center, radius, filter, callout_hits_);
    for (const QueryHit& hit : callout_hits_) {
        const std::uint32_t s = world_.slot(hit.id);
        if (s != World::kNoSlot && world_.owner(s) != kNoPlayer) {
            return hit.id;
        }
    }
    return kNoObject;
}

void Simulation::update_objectives(Callout& c, bool may_finish) {
    for (CalloutObjective& o : c.objectives) {
        if (o.done || o.kind == ObjectiveKind::Task) {
            continue;
        }
        const bool exists = world_.exists(o.object);
        const PersonState* p = exists ? persons_.find(o.object) : nullptr;
        bool done = false, failed = false;
        switch (o.kind) {
        case ObjectiveKind::Fire: {
            bool burning = exists && fire_.is_burning(o.object);
            if (!burning && exists && o.radius > 0) {
                QueryFilter filter;
                filter.kinds = kQueryAllKinds | kQueryHidden;
                query_radius(world_, world_.position(world_.slot(o.object)), o.radius, filter, callout_hits_);
                burning = std::any_of(callout_hits_.begin(), callout_hits_.end(),
                                      [&](const QueryHit& h) { return fire_.is_burning(h.id); });
            }
            o.seen = o.seen || burning;
            done = !burning && (o.seen || !exists || time() - o.added >= kNeverSeenSeconds);
            break;
        }
        case ObjectiveKind::Casualty: {
            const bool hurt = p && (p->injured || p->contamination != 0);
            o.seen = o.seen || hurt;
            failed = p && p->dead;
            done = failed || !p || (!hurt && (o.seen || time() - o.added >= kNeverSeenSeconds));
            break;
        }
        case ObjectiveKind::Rescue: {
            bool taken = !exists;
            failed = p && p->dead;
            if (p && !failed) {
                const ObjectId holder = p->carried_by ? p->carried_by : p->led_by;
                const Mover* m = world_.mover(o.object);
                const ObjectId in = m ? m->vehicle : kNoObject;
                for (const ObjectId by : {holder, in}) {
                    const std::uint32_t s = by ? world_.slot(by) : World::kNoSlot;
                    taken = taken || (s != World::kNoSlot && world_.owner(s) != kNoPlayer);
                }
            }
            done = failed || taken;
            break;
        }
        case ObjectiveKind::Arrest:
            // Arrested latches: a prisoner taken away afterwards was arrested.
            done = !p || p->arrested || p->dead;
            failed = !p || (p->dead && !p->arrested);
            break;
        case ObjectiveKind::Task:
            break;
        }
        if (done && may_finish) {
            o.done = true;
            o.failed = failed;
        }
    }
}

// Hides what a not yet revealed call made, and shows it again.
void Simulation::hide_callout(Callout& c) {
    for (const ObjectId object : c.objects) {
        if (!world_.exists(object) || contains(c.hidden_objects, object) ||
            (world_.flags(world_.slot(object)) & kHidden)) {
            continue;
        }
        c.hidden_objects.push_back(object);
        apply(CommandMessage{kSystemPlayer, cmd::SetHidden{object, true}});
    }
}

void Simulation::show_callout(Callout& c) {
    const std::vector<ObjectId> hidden = std::move(c.hidden_objects);
    c.hidden_objects.clear();
    for (const ObjectId object : hidden) {
        if (world_.exists(object) && !(world_.flags(world_.slot(object)) & (kInVehicle | kInHouse))) {
            apply(CommandMessage{kSystemPlayer, cmd::SetHidden{object, false}});
        }
    }
}

// The things of the call that may burn or be hurt: what it made, what it asks to be done with,
// and what its fire spread to. Sorted, without doubles.
void Simulation::linked_objects(const Callout& c, std::vector<ObjectId>& out) const {
    out.assign(c.objects.begin(), c.objects.end());
    out.insert(out.end(), c.spread.begin(), c.spread.end());
    for (const CalloutObjective& o : c.objectives) {
        if (o.object) {
            out.push_back(o.object);
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    std::erase_if(out, [&](ObjectId id) { return !world_.exists(id); });
}

// Sets the life drain of the call's hurt people by its escalation: theirs times the speed,
// none with escalation off.
void Simulation::apply_drains(const Callout& c) {
    for (const auto& [person, own] : c.drains) {
        if (persons_.find(person)) {
            const float drain = c.escalate ? own * c.escalation_speed : 0.0f;
            apply(CommandMessage{kSystemPlayer,
                                 cmd::SetPersonValue{person, PersonValue::InjuredLifeDrain, drain}});
        }
    }
}

// Once a unit is there the call is no longer ignored: people bleed as they would.
void Simulation::restore_drains(Callout& c) {
    for (const auto& [person, own] : c.drains) {
        if (persons_.find(person)) {
            apply(CommandMessage{kSystemPlayer,
                                 cmd::SetPersonValue{person, PersonValue::InjuredLifeDrain, own}});
        }
    }
    c.drains.clear();
}

// An ignored call gets worse.
void Simulation::escalate_callout(Callout& c) {
    linked_objects(c, callout_linked_);
    bool new_hurt = false;
    for (const ObjectId id : callout_linked_) {
        const PersonState* p = persons_.find(id);
        if (p && p->injured && !p->dead && c.drains.size() < kMaxCalloutObjects &&
            std::none_of(c.drains.begin(), c.drains.end(), [&](const auto& d) { return d.first == id; })) {
            c.drains.emplace_back(id, p->injured_drain);
            new_hurt = true;
        }
    }
    if (new_hurt) {
        apply_drains(c);
    }
    if (!c.escalate || time() < c.next_escalation) {
        return;
    }
    c.next_escalation = time() + kEscalateSeconds / c.escalation_speed;
    if (c.spread.size() >= kMaxCalloutObjects) {
        return;
    }
    for (const ObjectId burning : callout_linked_) {
        if (!fire_.is_burning(burning)) {
            continue;
        }
        QueryFilter filter;
        filter.kinds = kQueryAllKinds | kQueryHidden;
        query_radius(world_, world_.position(world_.slot(burning)), kSpreadRadius, filter, callout_hits_);
        for (const QueryHit& hit : callout_hits_) {
            const std::uint32_t s = world_.slot(hit.id);
            // Things, never people: an ignored call must not set its own casualties alight.
            if (world_.kind(s) == ObjectKind::Person || world_.owner(s) != kNoPlayer ||
                !fire_.has_fire(hit.id) || fire_.is_burning(hit.id) ||
                fire_.burn_amount(hit.id) > 0.5f) {
                continue;
            }
            apply(CommandMessage{kSystemPlayer, cmd::Ignite{hit.id, {}, 0.0f}});
            if (fire_.is_burning(hit.id)) {
                c.spread.push_back(hit.id);
                ++c.escalations;
                return;
            }
        }
    }
}

void Simulation::update_callout_list() {
    CalloutList list;
    for (const auto& [id, c] : callouts_.calls()) {
        if (c.reported < 0 || (!c.active() && time() >= c.ended_at + kListSeconds)) {
            continue;
        }
        CalloutInfo info;
        info.id = id;
        info.title = c.title;
        info.place = c.place;
        info.reported = c.reported;
        info.revealed = c.revealed_at >= 0;
        linked_objects(c, callout_linked_);
        std::size_t casualties = 0;
        bool in_danger = false;
        std::vector<ObjectId> burning;
        for (const ObjectId object : callout_linked_) {
            if (fire_.is_burning(object)) {
                burning.push_back(object);
            }
            const PersonState* p = persons_.find(object);
            if (p && !p->dead && (p->injured || p->contamination != 0)) {
                ++casualties;
                in_danger = in_danger || !p->stable;
            }
        }
        for (const CalloutObjective& o : c.objectives) {
            if (o.kind == ObjectiveKind::Fire && o.radius > 0 && world_.exists(o.object)) {
                QueryFilter filter;
                filter.kinds = kQueryAllKinds | kQueryHidden;
                query_radius(world_, world_.position(world_.slot(o.object)), o.radius, filter, callout_hits_);
                for (const QueryHit& hit : callout_hits_) {
                    if (fire_.is_burning(hit.id)) {
                        burning.push_back(hit.id);
                    }
                }
            }
        }
        std::sort(burning.begin(), burning.end());
        burning.erase(std::unique(burning.begin(), burning.end()), burning.end());
        info.casualties = static_cast<std::uint16_t>(std::min<std::size_t>(casualties, 0xffff));
        info.fires = static_cast<std::uint16_t>(std::min<std::size_t>(burning.size(), 0xffff));
        const bool done = !c.active() || (!c.objectives.empty() &&
                                          std::all_of(c.objectives.begin(), c.objectives.end(),
                                                      [](const CalloutObjective& o) { return o.done; }));
        if (c.urgency_override >= 0) {
            info.urgency = static_cast<CalloutUrgency>(c.urgency_override);
        } else if (done) {
            info.urgency = CalloutUrgency::Handled;
        } else if (in_danger || (c.escalations > 0 && info.fires > 0 && c.phase != CalloutPhase::Arrived)) {
            info.urgency = CalloutUrgency::Escalating;
        }
        list.push_back(std::move(info));
    }
    callouts_.set_view(std::move(list));
}

void Simulation::step_callout(std::uint32_t id) {
    Callout* c = callouts_.find(id);
    if (!c) {
        return;
    }
    if (c->phase == CalloutPhase::Setup) {
        const bool ok = invoke_callout(id, CalloutMethod::OnSetup, kNoObject);
        if (ok && callouts_.find(id)) {
            invoke_callout(id, CalloutMethod::OnSpawn, kNoObject);
        }
        c = callouts_.find(id);
        if (!c) {
            return;
        }
        if (!ok || !c->has_place) { // cancelled: what it made goes at once
            const std::vector<ObjectId> made = c->objects;
            callouts_.erase(id);
            for (const ObjectId object : made) {
                if (world_.exists(object)) {
                    apply(CommandMessage{kSystemPlayer, cmd::Remove{object}});
                }
            }
            return;
        }
        // Reported: from now it is in the list and announced.
        c->phase = CalloutPhase::Hidden;
        c->reported = time();
        c->next_escalation = time() + kEscalateSeconds / c->escalation_speed;
        const std::int32_t event = freeplay_.next_event_id;
        apply(CommandMessage{kSystemPlayer, cmd::ShowFreeplayEvent{c->title, c->place, c->type, c->worth}});
        if (freeplay_.next_event_id != event) {
            c->event = event;
        }
    }

    remove_spawned(id);
    c = callouts_.find(id);
    if (!c) {
        return;
    }
    if (c->phase == CalloutPhase::Ended) {
        if (!c->remove_asked && time() >= c->ended_at + kListSeconds) {
            callouts_.erase(id);
        }
        return;
    }

    if (c->target && world_.exists(c->target)) {
        const std::uint32_t s = world_.slot(c->target);
        if (!(world_.flags(s) & (kInVehicle | kInHouse))) {
            c->place = world_.position(s);
        }
    }
    if (c->phase == CalloutPhase::Hidden && !c->end_asked) {
        const bool reveal = !c->hidden || c->reveal_asked ||
                            (c->hide_delay >= 0 && time() - c->reported >= c->hide_delay) ||
                            (c->hide_radius > 0 && player_unit_near(c->place, c->hide_radius));
        if (reveal) {
            c->phase = CalloutPhase::Revealed;
            c->revealed_at = time();
            show_callout(*c);
            invoke_callout(id, CalloutMethod::OnReveal, kNoObject);
        } else {
            hide_callout(*c);
        }
    }
    c = callouts_.find(id);
    if (!c) {
        return;
    }
    if (c->phase == CalloutPhase::Revealed && !c->end_asked && c->arrival_radius > 0) {
        if (const ObjectId unit = player_unit_near(c->place, c->arrival_radius)) {
            c->phase = CalloutPhase::Arrived;
            restore_drains(*c);
            invoke_callout(id, CalloutMethod::OnArrived, unit);
        }
    }
    c = callouts_.find(id);
    if (!c) {
        return;
    }
    if (c->phase != CalloutPhase::Arrived && !c->end_asked) {
        escalate_callout(*c);
    }
    if (!c->end_asked && time() >= c->next_process) {
        c->next_process = time() + kProcessSeconds;
        invoke_callout(id, CalloutMethod::Process, kNoObject);
    }
    c = callouts_.find(id);
    if (!c) {
        return;
    }
    if (c->phase == CalloutPhase::Hidden) {
        hide_callout(*c); // what Process made
    }

    const bool revealed = c->phase != CalloutPhase::Hidden;
    update_objectives(*c, revealed);
    const bool all_done = revealed && !c->objectives.empty() &&
                          std::all_of(c->objectives.begin(), c->objectives.end(),
                                      [](const CalloutObjective& o) { return o.done; });
    if (!c->end_asked && !all_done) {
        return;
    }
    if (!c->end_asked) {
        c->success = std::none_of(c->objectives.begin(), c->objectives.end(),
                                  [](const CalloutObjective& o) { return o.failed; });
    }
    c->phase = CalloutPhase::Ended;
    c->ended_at = time();
    restore_drains(*c);
    show_callout(*c);
    if (c->event != 0) {
        apply(CommandMessage{kSystemPlayer, cmd::FinishFreeplayEvent{c->event, c->success, c->worth}});
    }
    invoke_callout(id, CalloutMethod::OnEnd, kNoObject);
}

// Carries out RemoveSpawned when it is due. A thing a player owns stays; one a player's unit
// holds or carries, or (out of view) is near, waits.
void Simulation::remove_spawned(std::uint32_t id) {
    Callout* c = callouts_.find(id);
    if (!c || !c->remove_asked || time() < c->remove_at) {
        return;
    }
    c->remove_at = time() + 1.0;
    const bool out_of_view = c->remove_out_of_view;
    const auto players = [&](ObjectId by) {
        const std::uint32_t s = by ? world_.slot(by) : World::kNoSlot;
        return s != World::kNoSlot && world_.owner(s) != kNoPlayer;
    };
    const auto held = [&](ObjectId object) {
        if (const PersonState* p = persons_.find(object)) {
            if (players(p->carried_by) || players(p->led_by)) {
                return true;
            }
        }
        if (const Mover* m = world_.mover(object)) {
            if (players(m->vehicle) || players(m->loaded_on) ||
                std::any_of(m->passengers.begin(), m->passengers.end(), players) ||
                std::any_of(m->transports.begin(), m->transports.end(), players)) {
                return true;
            }
        }
        return std::any_of(world_.movers().begin(), world_.movers().end(), [&](const Mover& m) {
            return (m.pulling == object || contains(m.carried_objects, object)) && players(m.id);
        });
    };
    std::vector<ObjectId> waiting;
    const std::vector<ObjectId> objects = c->objects;
    const std::vector<ObjectId> kept = c->kept;
    for (const ObjectId object : objects) {
        if (!world_.exists(object) || contains(kept, object) || players(object)) {
            continue;
        }
        if (held(object) ||
            (out_of_view && player_unit_near(world_.position(world_.slot(object)), kOutOfViewRadius))) {
            waiting.push_back(object);
        } else {
            apply(CommandMessage{kSystemPlayer, cmd::Remove{object}});
        }
    }
    c = callouts_.find(id);
    if (!c) {
        return;
    }
    c->objects = std::move(waiting);
    if (c->objects.empty()) {
        c->remove_asked = false;
    }
}

void Simulation::run_callouts() {
    if (callouts_.empty()) {
        callouts_.set_view({});
        return;
    }
    const double now = time();
    const CalloutRules& rules = callouts_.rules();
    if (rules.enabled && !callouts_.types().empty()) {
        const auto gap = [&] {
            return rules.min_gap + rng_unit(freeplay_.rng) * (rules.max_gap - rules.min_gap);
        };
        if (callouts_.next_start < 0) {
            callouts_.next_start = now + gap();
        } else if (now >= callouts_.next_start) {
            if (callouts_.active_count() < static_cast<std::size_t>(rules.max_active)) {
                callouts_.eligible(callout_weights_);
                if (std::any_of(callout_weights_.begin(), callout_weights_.end(),
                                [](double w) { return w > 0; })) {
                    callouts_.add(callouts_.types()[rng_weighted(freeplay_.rng, callout_weights_)], now);
                }
            }
            callouts_.next_start = now + gap();
        }
    } else {
        callouts_.next_start = -1;
    }
    // Methods may start and end calls: step those there are now.
    callout_ids_.clear();
    for (const auto& [id, call] : callouts_.calls()) {
        callout_ids_.push_back(id);
    }
    for (const std::uint32_t id : callout_ids_) {
        step_callout(id);
    }
    if (time() >= next_callout_list_) {
        next_callout_list_ = time() + 0.5;
        update_callout_list();
    }
}

} // namespace oe::sim
