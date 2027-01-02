#include "oe/sim/simulation.hpp"
#include "simulation_names.hpp"
#include "simulation_placement.hpp"
#include "movement_rules.hpp"
#include "oe/sim/hand_reach.hpp"
#include "oe/sim/treatment.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>
#include <utility>

namespace oe::sim {

using detail::update_walk_grid;
using detail::lower_ascii;
using detail::footprint;
using detail::kBlockedPerson;
using detail::kPersonReach;
using detail::kPutDown;

namespace {

// A compat.toml list names a part of this prototype path (ASCII, case ignored).
bool contains_listed(const model::CompatRules& compat, const char* key, std::string_view prototype) {
    const auto list = compat.lists.find(key);
    if (list == compat.lists.end()) return false;
    const auto same = [](char x, char y) {
        const auto fold = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
        return fold(x) == fold(y);
    };
    return std::ranges::any_of(list->second, [&](const std::string& part) {
        return !part.empty() && !std::ranges::search(prototype, part, same).empty();
    });
}

constexpr std::int32_t kDoctorPersonType = 12; // legacy PersonType of the emergency doctor

} // namespace

bool Simulation::can_extinguish_at(const Mover& m, Vec3 pos, ObjectId target, FireId fire) const {
    if (m.vehicle_like() || in_basket(m)) {
        return true;
    }
    const ObjectId building = m.house ? m.house : open_house_at(pos);
    if (!building) {
        return true;
    }
    if (fire) {
        const auto f = fire_.fire(fire);
        return f && f->inside && (f->object == building || in_building(building, f->position, false));
    }
    if (target == building) {
        return fire_.is_burning_inside(building);
    }
    const std::uint32_t ts = world_.slot(target);
    if (ts == World::kNoSlot) {
        return false;
    }
    if (const Mover* tm = world_.mover(target)) {
        return tm->house == building;
    }
    return in_building(building, world_.position(ts), false);
}

void Simulation::extinguish_step(Mover& m, Action& a) {
    if (in_basket(m) && !aim_ladder(m.vehicle, a.target)) return; // the ladder is still turning
    if (a.auto_extinguish) {
        const Hose* hose = m.vehicle_like() ? nullptr : hose_of(m.id);
        const float reach = m.vehicle_like() ? fire_.params().cannon_range
                            : hose && hose->size != HoseSize::None ? nozzle_reach(*hose)
                                                                  : hand_reach(fire_.params(), hose);
        const auto fire = fire_.fire(a.fire);
        const Vec3 at = world_.position(m.slot);
        if (!can_auto_extinguish(m) || !fire || !fire->burning || !world_.exists(a.other) ||
            (world_.flags(world_.slot(a.other)) & kHidden) ||
            distance_xy(at, fire->position) > reach ||
            !line_of_sight(world_, at, fire->position) ||
            !can_extinguish_at(m, at, a.other, a.fire)) {
            finish_action(m, true);
            return;
        }
        a.target = fire->position;
    }
    if (static_cast<ExtinguishMode>(a.mode) == ExtinguishMode::Air) {
        if (!fly(m, a)) return;
    } else {
        if (!can_extinguish_at(m, world_.position(m.slot), a.other, a.fire)) {
            finish_action(m, false);
            return;
        }
        if (water_attack(m, a)) {
            return;
        }
    }
    // Still on the way into reach.
    if (m.next < m.route.size()) {
        const bool there = m.vehicle_like() ? drive(m) : walk(m, 1);
        if (!there) {
            return;
        }
        m.route.clear();
        m.next = 0;
    }
    const auto mode = static_cast<ExtinguishMode>(a.mode);
    const auto agent = static_cast<Agent>(std::min<std::uint8_t>(a.agent, kAgentCount - 1));
    const Vec3 pos = world_.position(m.slot);
    if (mode == ExtinguishMode::Air) {
        events_.push_back(event::AirDrop{a.target});
        const float drop = a.value > 0.0f ? a.value : fire_.params().air_drop_litres;
        fire_.extinguish_area(a.target, fire_.params().air_radius, agent, drop, fire_events_);
        if (fire_.params().agents_enabled < 0.5f || fire_.params().agents[static_cast<std::size_t>(agent)].cools >= 0.5f) {
            weather_.wet_area(a.target.x, a.target.y, fire_.params().air_radius, drop); // a load of water
        }
        finish_action(m, true);
        return;
    }
    if (!a.fire && !world_.exists(a.other)) {
        finish_action(m, false);
        return;
    }
    // Keep cooling what was put out but could flare up again. When agents are off,
    // every agent behaves as cooling Class-A water.
    const bool agent_cools =
        fire_.params().agents_enabled < 0.5f || fire_.params().agents[static_cast<std::size_t>(agent)].cools >= 0.5f;
    const bool need = fire_.needs_extinguish(a.fire ? kNoObject : a.other, a.fire, agent_cools);
    if (!need) {
        finish_action(m, true);
        return;
    }
    // A hose that is not connected gives no water.
    if (!draw_water(m)) {
        finish_action(m, false);
        return;
    }
    // Face the fire, then deliver.
    if (!m.vehicle_like()) {
        m.heading = heading_to(pos, a.target);
        world_.set_rotation(m.slot, rotation_z(m.heading));
        world_.set_flags(m.slot, world_.flags(m.slot) | kUpright);
    }
    m.speed = 0;
    const float energy = mode == ExtinguishMode::Cannon ? 25.0f
                       : fire_.original() && (m.equipment & model::kEquipFireExtinguisher) ? 12.5f
                                                                                          : 20.0f;
    const float fallback = mode == ExtinguishMode::Cannon && !fire_.original()
                               ? fire_.params().legacy_cannon_flow
                               : energy * fire_.params().legacy_flow_per_energy;
    if (!nozzle_ready(m)) return; // the water is still on its way through the hose
    const float rate = (a.value > 0.0f ? a.value : fallback) * nozzle_share(m);
    bool burning = a.fire ? fire_.fire(a.fire).value_or(FireSystem::FireInfo{}).heat_release > 0.0f
                          : fire_.is_burning(a.other);
    add_jet(m, mode, agent, rate, a.target, burning);
    fire_.extinguish(a.fire ? kNoObject : a.other, a.fire, agent, rate * dt_, &pos, m.id, fire_events_);
}

void Simulation::take_fire_events() {
    for (auto& e : fire_events_) {
        // A destroyed vehicle stops moving, turns off its lights and ejects/injures anyone inside.
        if (const auto* dest = std::get_if<event::Destroyed>(&e)) {
            const std::uint32_t vs = world_.slot(dest->object);
            if (vs != World::kNoSlot && world_.kind(vs) == ObjectKind::Vehicle) {
                world_.edit_lights(dest->object) = LightState{};
                if (Mover* m = world_.mover(dest->object)) {
                    if (m->sustained) {
                        end_sustained(*m, false);
                    }
                    m->actions.clear();
                    m->route.clear();
                    m->next = 0;
                    m->speed = 0;
                    const Vec3 vpos = world_.position(vs);
                    std::vector<ObjectId> inside;
                    inside.insert(inside.end(), m->passengers.begin(), m->passengers.end());
                    inside.insert(inside.end(), m->transports.begin(), m->transports.end());
                    m->passengers.clear();
                    m->transports.clear();
                    if (m->stretcher_patient) {
                        inside.push_back(m->stretcher_patient);
                        m->stretcher_patient = kNoObject;
                    }
                    for (const ObjectId pid : inside) {
                        if (Mover* pm = world_.mover(pid)) {
                            pm->vehicle = kNoObject;
                            world_.set_flags(pm->slot, world_.flags(pm->slot) & ~(kHidden | kInVehicle | kUnplaced));
                            Vec3 spot = grid_.nearest_passable(pm->params.mover_class, vpos, 200).value_or(vpos);
                            spot.z = ground_height(spot.x, spot.y);
                            world_.set_position(pm->slot, spot);
                            events_.push_back(event::LeftVehicle{pid, dest->object});
                        }
                        persons_.damage_source() = {true, {}, static_cast<std::uint8_t>(DamageCause::Fire)};
                        persons_.injure(pid, InjuryReason::Fire, person_events_);
                        persons_.damage_source() = {};
                    }
                }
            }
        }
        // A collapsed building loses its standing walls. Separately placed
        // rubble owns its own footprint and can be cleared independently.
        if (const auto* collapse = std::get_if<event::Collapsed>(&e)) {
            auto obstacle = walk_obstacles_.extract(collapse->object.value);
            if (obstacle && obstacle.mapped().in) {
                wait_for_routes();
                for (const auto& r : obstacle.mapped().rects) {
                    update_walk_grid(grid_, r, false);
                    nav_mesh_.remove_obstacle(r);
                }
            }
        }
        // A person the fire system brings down is injured (life drains from now on).
        if (const auto* inj = std::get_if<event::Injured>(&e)) {
            const InjuryReason reason = inj->cause == InjuryCause::Shock || inj->cause == InjuryCause::Blast
                                            ? InjuryReason::Energy
                                            : InjuryReason::Fire;
            constexpr std::array<DamageCause, 4> kCauses{DamageCause::Fire, DamageCause::Smoke, DamageCause::Shock,
                                                         DamageCause::Blast}; // by InjuryCause
            DamageSource source = fire_.harm(inj->object);
            source.hit = true;
            source.continuous = false;
            source.cause = static_cast<std::uint8_t>(kCauses[static_cast<std::size_t>(inj->cause)]);
            persons_.damage_source() = source;
            persons_.injure(inj->object, reason, person_events_);
            persons_.damage_source() = {};
            if (hooks_.has(HookKind::Injure)) {
                if (const PersonState* p = persons_.find(inj->object); p && !p->injured) {
                    fire_.stand_up(inj->object); // a hook kept them on their feet
                    continue;
                }
            }
        }
        std::visit([&](auto& ev) { events_.push_back(ev); }, e);
    }
    fire_events_.clear();
    take_person_events();
}

void Simulation::take_person_events() {
    if (!person_events_.empty()) check_water_jobs();
    for (auto& e : person_events_) {
        // Who goes down stops what it was doing and lets go of whom it carried.
        if (const auto* inj = std::get_if<event::PersonInjured>(&e)) {
            if (Mover* m = world_.mover(inj->object)) {
                arrest_interrupted(*m);
                if (m->sustained) {
                    end_sustained(*m, false);
                }
                if (!m->vehicle) {
                    // A hide or show that was due at once still happens: BFERF's patient transports
                    // queue it and injure the patient in the same call.
                    for (const auto& a : m->actions) leave_dive(*m, a);
                    const bool showing = !m->actions.empty() && m->actions.front().type == Action::Type::ShowHide;
                    m->actions.erase(m->actions.begin() + (showing ? 1 : 0), m->actions.end());
                    m->route.clear();
                    m->next = 0;
                    m->speed = 0;
                }
                drop_carried(*m);
            }
        }
        std::visit([&](auto& ev) { events_.push_back(ev); }, e);
    }
    person_events_.clear();
}

// --- Casualties -------------------------------------------------------------------

void Simulation::add_person(ObjectId id, const std::string& prototype, const model::PersonTraits* traits,
                            bool squad) {
    const auto it = setup_.units.find(lower_ascii(prototype));
    const model::PersonPrototype* proto =
        it != setup_.units.end() && it->second.person ? &*it->second.person : nullptr;
    persons_.add(id, proto, traits, squad);
    if (auto* person = persons_.find(id)) {
        if (traits) person->message_group = traits->message_group;
        refresh_witness(*person);
    }
    if (proto && !proto->paramedic_team && !proto->rescue_dog &&
        (it->second.type == kDoctorPersonType || world_.find_command(world_.slot(id), "Heal") ||
         contains_listed(setup_.compat, "person_doctor_prototypes", prototype))) {
        if (auto* p = persons_.find(id); p && p->role == PersonRole::Squad) {
            p->auto_heal_distance = kPersonReach;
        }
    }
}

bool Simulation::being_treated(ObjectId person) const {
    const PersonState* p = persons_.find(person);
    return p && persons_.being_treated(*p, tick_);
}

void Simulation::drop_carried(Mover& carrier) {
    PersonState* me = persons_.find(carrier.id);
    if (!me || !me->carrying) {
        return;
    }
    const ObjectId pid = me->carrying;
    me->carrying = kNoObject;
    if (carrier.linked == pid) {
        carrier.linked = kNoObject;
    }
    PersonState* p = persons_.find(pid);
    const std::uint32_t ps = world_.slot(pid);
    if (!p || ps == World::kNoSlot) {
        return;
    }
    p->carried_by = kNoObject;
    world_.set_flags(ps, world_.flags(ps) & ~kCarried);
    if (carrier.vehicle) {
        return; // inside a vehicle the patient stays in its place there
    }
    const Vec3 at = world_.position(carrier.slot);
    Vec3 spot = at + Vec3{std::cos(carrier.heading), std::sin(carrier.heading), 0} * kPutDown;
    if (Mover* pm = world_.mover(pid)) {
        if (auto q = grid_.nearest_passable(pm->params.mover_class, spot, 200)) {
            spot = *q;
        }
        pm->heading = carrier.heading;
        if (Mover* v = world_.mover(pm->vehicle)) {
            std::erase(v->passengers, pid);
            std::erase(v->transports, pid);
        }
        pm->vehicle = kNoObject;
    }
    spot.z = ground_height(spot.x, spot.y);
    world_.set_position(ps, spot);
    world_.set_rotation(ps, rotation_z(carrier.heading));
    world_.set_flags(ps, world_.flags(ps) & ~(kHidden | kInVehicle | kUnplaced));
}

void Simulation::put_in_transport(Mover& v, ObjectId person) {
    Mover* p = world_.mover(person);
    const std::uint32_t ps = world_.slot(person);
    if (!p || ps == World::kNoSlot) {
        return;
    }
    if (PersonState* st = persons_.find(person); st && st->carried_by) {
        if (PersonState* carrier = persons_.find(st->carried_by)) {
            carrier->carrying = kNoObject;
        }
        if (Mover* cm = world_.mover(st->carried_by); cm && cm->linked == person) {
            cm->linked = kNoObject;
        }
        st->carried_by = kNoObject;
    }
    if (PersonState* st = persons_.find(person); st && st->led_by) {
        if (Mover* om = world_.mover(st->led_by)) {
            release_led(*om, false); // stays arrested, sits in the car
        }
    }
    v.transports.push_back(person);
    p->vehicle = v.id;
    p->house = kNoObject;
    p->actions.clear();
    p->route.clear();
    p->next = 0;
    p->speed = 0;
    world_.set_flags(ps, (world_.flags(ps) | kHidden | kInVehicle) & ~(kInHouse | kCarried));
    world_.set_position(ps, world_.position(v.slot));
    events_.push_back(event::EnteredVehicle{person, v.id});
}

void Simulation::heal_step(Mover& m, Action& a) {
    if (m.next < m.route.size()) { // still walking up
        if (!walk(m, 1)) {
            return;
        }
        m.route.clear();
        m.next = 0;
    }
    PersonState* t = persons_.find(a.other);
    const Mover* tm = world_.mover(a.other);
    const std::uint32_t ts = world_.slot(a.other);
    // In the same vehicle: the patient on its stretcher, the doctor beside it.
    const bool together = tm && m.vehicle && tm->vehicle == m.vehicle;
    if (!t || ts == World::kNoSlot || t->dead || t->contamination || (!together && (t->carried_by || (tm && tm->vehicle)))) {
        finish_action(m, false);
        return;
    }
    const bool keep_alive = a.mode != 0;
    if ((!t->injured && !t->wounded_squad() && t->bleeding <= 0) || (t->injured && t->stable && !keep_alive)) {
        // A casualty lying there at full life keeps its medic until another order comes or it is
        // picked up. Missions hear once that the treatment is done (the tutorial waits for it).
        if (!t->injured || together || m.actions.size() > 1) {
            finish_action(m, true); // done: back to full life (or health), the bleeding stopped
            return;
        }
        if (!a.agent) {
            a.agent = 1;
            queue_action_call(MissionCall::Kind::PostAction, m, a);
        }
    }
    if (together) {
        persons_.treat(*t, m.id, keep_alive, tick_);
        return;
    }
    const Vec3 pos = world_.position(m.slot), tp = world_.position(ts);
    if (distance_xy(pos, tp) > kPersonReach * 1.5f) {
        if (++a.tries > 3) {
            finish_action(m, false);
        } else {
            a.started = false; // walk up again
            a.phase = 0;
            a.path = 0;
            a.timer = 0;
        }
        return;
    }
    m.speed = 0;
    m.heading = heading_to(pos, tp);
    world_.set_rotation(m.slot, rotation_z(m.heading));
    world_.set_flags(m.slot, world_.flags(m.slot) | kUpright);
    persons_.treat(*t, m.id, keep_alive, tick_);

    // The clips run alongside treatment. Neither putting the case down nor taking
    // it back should stall healing, pickup, a new order or a mission callback.
    using Phase = TreatmentPhase;
    const auto phase = static_cast<Phase>(a.phase);
    const auto& times = setup_.person_actions;
    const auto play = [&](Phase next, const char* clip, float length = 0) {
        a.phase = static_cast<std::uint8_t>(next);
        a.path = animation_index(clip);
        ++m.anim_serial;
        a.timer = length;
        if (length > 0) {
            if (const auto it = times.clip_seconds.find(clip); it != times.clip_seconds.end())
                a.timer = it->second;
        }
    };
    if (!t->injured) {
        if (phase != Phase::StandingTreatment) play(Phase::StandingTreatment, "treatinjured2");
    } else if (m.equipment != model::kEquipEmergencyCase || m.hand_model) {
        // A prop chosen by a script has its own grip and may be unrelated to the case.
        a.phase = 0;
        a.path = 0;
        a.timer = 0;
    } else if (a.timer <= 0 || (a.timer -= dt_) <= 0.00001f) {
        switch (phase) {
        case Phase::StandingTreatment:
        case Phase::Approach: play(Phase::Lower, "putobj", times.put_toolbag); break;
        case Phase::Lower: play(Phase::Release, "putobj_b", times.lift_toolbag); break;
        case Phase::Release: play(Phase::Kneel, "kneeldown", 2.333f); break;
        case Phase::Kneel: play(Phase::Treat, "treatinjured1"); break;
        case Phase::Treat:
            if (a.agent) play(Phase::Stand, "standup", 2.333f);
            break;
        case Phase::Stand: play(Phase::Reach, "putobj", times.put_toolbag); break;
        case Phase::Reach: play(Phase::Lift, "putobj_b", times.lift_toolbag); break;
        case Phase::Lift: play(Phase::Ready, "idleequipped"); break;
        case Phase::ScriptedCase: // the mod owns the case until this treatment ends
        case Phase::Ready: break;
        }
    }
}

bool Simulation::has_blocked_person(ObjectId object) const {
    const auto slot = world_.slot(object);
    if (slot == World::kNoSlot || (world_.flags(slot) & (kHidden | kUnplaced))) return false;
    const auto center = world_.position(slot);
    const float radius = world_.radius_xy(slot);
    if (radius <= 0) return false;
    QueryFilter filter;
    filter.kinds = kQueryPersons;
    filter.exclude = object;
    std::vector<QueryHit> hits;
    query_radius(world_, center, radius, filter, hits);
    for (const auto& hit : hits) {
        if (!(object_flags(hit.id) & kBlockedPerson)) continue;
        const auto* p = persons_.find(hit.id);
        const auto* mover = world_.mover(hit.id);
        if (p && !p->carried_by && mover && !mover->vehicle &&
            std::abs(world_.position(mover->slot).z - center.z) <= world_.radius(slot)) {
            return true;
        }
    }
    return false;
}

void Simulation::update_idle_doctors() {
    const auto interval = static_cast<std::uint32_t>(std::lround(12.0f / base_dt_));
    QueryFilter filter;
    filter.kinds = kQueryPersons;
    filter.movers_only = true;
    std::vector<QueryHit> nearby;
    std::vector<ObjectId> assigned;
    for (auto& doctor : persons_.all()) {
        if (doctor.auto_heal_distance <= 0) continue;
        const auto* mover = world_.mover(doctor.id);
        // Staying with a patient at full life counts as idle: others may need the doctor.
        const bool holding = mover && mover->actions.size() == 1 &&
                             mover->actions.front().type == Action::Type::Heal && mover->actions.front().agent;
        if (!mover || doctor.injured || doctor.carried_by || doctor.carrying || doctor.led_by ||
            doctor.arrested || mover->vehicle || !(mover->actions.empty() || holding) ||
            (world_.flags(mover->slot) & (kHidden | kUnplaced))) {
            doctor.idle_ticks = 0;
            continue;
        }
        if (++doctor.idle_ticks < interval) continue;
        doctor.idle_ticks = 0;
        if (const auto* heal = world_.find_command(mover->slot, "Heal"); heal && !heal->enabled) continue;
        query_radius(world_, world_.position(mover->slot), doctor.auto_heal_distance, filter, nearby);
        for (const auto& hit : nearby) {
            const auto* p = persons_.find(hit.id);
            if (!p || !p->injured || p->dead || p->contamination || p->stable || p->carried_by || p->led_by ||
                persons_.being_treated(*p, tick_)) continue;
            const auto* target = world_.mover(hit.id);
            if (!target || target->vehicle || target->house != mover->house) continue;
            if (std::find(assigned.begin(), assigned.end(), hit.id) != assigned.end()) continue;
            apply(CommandMessage{kSystemPlayer, cmd::Heal{doctor.id, hit.id, false, ActionInsert::Append}});
            assigned.push_back(hit.id);
            break;
        }
    }
}

bool Simulation::may_call_dog(PlayerId player, ObjectId dog) const {
    const auto slot = world_.slot(dog);
    return slot != World::kNoSlot &&
           (world_.owner(slot) == kNoPlayer || may_command(player, dog));
}

bool Simulation::dog_is_free(ObjectId dog) const {
    const PersonState* p = dog ? persons_.find(dog) : nullptr;
    const Mover* dm = p ? world_.mover(dog) : nullptr;
    constexpr std::uint32_t kHiddenObject = 1u << 13;
    return p && p->rescue_dog && !p->injured && !p->dead && !p->carried_by && !p->arrested && !p->led_by &&
           dm && !dm->vehicle && !(world_.flags(dm->slot) & (kHidden | kUnplaced)) &&
           !(object_flags(dog) & kHiddenObject);
}

ObjectId Simulation::nearest_free_dog(Vec3 from, PlayerId caller) const {
    ObjectId best;
    float best_d = 0;
    for (const PersonState& p : persons_.all()) {
        if (!p.rescue_dog || !dog_is_free(p.id) || !may_call_dog(caller, p.id)) {
            continue;
        }
        const float d = distance_xy(from, world_.position(world_.slot(p.id)));
        if (!best || d < best_d) {
            best = p.id;
            best_d = d;
        }
    }
    return best;
}

ObjectId Simulation::attached_to(ObjectId object) const {
    const auto it = attached_.find(object);
    return it == attached_.end() ? kNoObject : it->second;
}

// The caller whistles: a free rescue dog runs to it and is linked once it is there.
void Simulation::call_dog_step(Mover& m, Action& a) {
    const Vec3 pos = world_.position(m.slot);
    PersonState* handler = persons_.find(m.id);
    if (!handler || m.linked || (a.value -= dt_) <= 0 || !dog_is_free(a.other) ||
        !may_call_dog(world_.owner(m.slot), a.other)) {
        finish_action(m, false);
        return;
    }
    Mover* dm = world_.mover(a.other);
    if (distance_xy(world_.position(dm->slot), pos) <= kPersonReach * 1.5f) {
        // The script's GetArrested and Release use the same two-way link as an escort.
        handler->leading = a.other;
        if (auto* dog = persons_.find(a.other)) {
            dog->led_by = m.id;
        }
        m.linked = a.other;
        dm->actions.clear();
        dm->route.clear();
        dm->next = 0;
        dm->speed = 0;
        finish_action(m, true);
        return;
    }
    a.timer -= dt_;
    if (a.mode == 0 || (dm->actions.empty() && a.timer <= 0)) {
        a.timer = 1; // bound retries when there is no path to the handler
        a.mode = 1;
        Action go;
        go.type = Action::Type::Move;
        go.target = pos;
        push_action(a.other, go, ActionInsert::NewList);
    }
}

// A drowning civilian can drift on a path until picked up. Once out of the
// water the survivor needs normal treatment and transport.
void Simulation::rescue_from_water(PersonState& person) {
    constexpr std::uint32_t kFlotsam = 4096;
    if (object_flags(person.id) & kFlotsam) {
        object_flags_[person.id] = object_flags(person.id) & ~kFlotsam;
        // Mission 8 gives floating people boat terrain to follow their drift
        // paths. Clear that mobility override along with the flotsam flag so
        // the search for a disembarkation spot uses a pedestrian footprint.
        if (auto* mover = world_.mover(person.id)) {
            auto& cls = mover->params.mover_class;
            if (cls == MoverClass::Boat || cls == MoverClass::Ship)
                cls = person.role == PersonRole::Squad ? MoverClass::Squad : MoverClass::Civilian;
        }
    }
    // While held or aboard the casualty is out of the water. Go back to
    // positional detection after release, including a second immersion.
    world_.edit_water_air(person.id).inside_water = -1;
    if (const auto* mover = world_.mover(person.id)) {
        const auto& clip = animation_name(mover->animation);
        if (clip.find("drown") != std::string::npos || clip.starts_with("swim") || clip.starts_with("diver"))
            apply(CommandMessage{kSystemPlayer, cmd::SetObjectAnimation{person.id, cmd::AnimOp::Stop, {}}});
    }
    if (person.role == PersonRole::Drowning) {
        person.role = PersonRole::Civilian;
        if (!person.dead) persons_.injure(person.id, InjuryReason::Drown, person_events_);
    }
}

void Simulation::lift_step(Mover& m, Action& a) {
    if (m.next < m.route.size()) {
        if (!walk(m, 1)) {
            return;
        }
        m.route.clear();
        m.next = 0;
    }
    PersonState* me = persons_.find(m.id);
    PersonState* t = persons_.find(a.other);
    Mover* tm = world_.mover(a.other);
    const std::uint32_t ts = world_.slot(a.other);
    if (!me || !t || ts == World::kNoSlot || me->carrying || t->carried_by || (tm && tm->vehicle) ||
        !(t->injured || t->drowning())) {
        finish_action(m, false);
        return;
    }
    if (distance_xy(world_.position(m.slot), world_.position(ts)) > kPersonReach * 1.5f) {
        if (++a.tries > 3) {
            finish_action(m, false);
        } else {
            a.started = false;
        }
        return;
    }
    if (!a.phase) {
        a.phase = 1;
        a.timer = 0.8f;
        m.speed = 0;
        return;
    }
    a.timer -= dt_;
    if (a.timer > 0) {
        return;
    }
    if (t->role == PersonRole::Drowning || inside_water(t->id)) rescue_from_water(*t);
    me->carrying = a.other;
    t->carried_by = m.id;
    m.linked = a.other;
    m.speed = 0;
    if (tm) {
        tm->actions.clear();
        tm->route.clear();
        tm->next = 0;
        tm->speed = 0;
        tm->house = m.house;
        tm->house_entry = m.house_entry;
    }
    world_.set_flags(ts, (world_.flags(ts) | kCarried) & ~kInHouse);
    world_.set_position(ts, world_.position(m.slot));
    finish_action(m, true);
    begin_stretcher(m.id);
}

// A paramedic team carrying a casualty becomes its "<prototype>injured.e4p", the team with the
// casualty on its stretcher (paramedic.e4p -> paramedicinjured.e4p), as the original does: KH's
// VCmdHospital reads these names from a carrying team. Without such a prototype it stays as it is.
void Simulation::begin_stretcher(ObjectId team) {
    const PersonState* p = persons_.find(team);
    const std::uint32_t s = world_.slot(team);
    if (!p || !p->paramedic_team || !p->carrying || s == World::kNoSlot || stretcher_teams_.contains(team)) {
        return;
    }
    const std::string original = world_.prototype(s);
    if (original.size() < 4 || lower_ascii(original.substr(original.size() - 4)) != ".e4p") {
        return;
    }
    std::string loaded = original.substr(0, original.size() - 4) + "injured.e4p";
    ensure_prototype(loaded);
    if (!setup_.units.contains(lower_ascii(loaded))) {
        return;
    }
    StretcherTeam before{original, world_.commands(s)};
    apply(CommandMessage{kSystemPlayer, cmd::ChangePrototype{team, std::move(loaded)}});
    stretcher_teams_.emplace(team, std::move(before));
}

// A team that carries nobody any more (put down, loaded into a vehicle, its casualty gone)
// becomes its own prototype again, with the commands it had before.
void Simulation::update_stretchers() {
    for (auto it = stretcher_teams_.begin(); it != stretcher_teams_.end();) {
        const PersonState* p = persons_.find(it->first);
        if (!p || world_.slot(it->first) == World::kNoSlot) {
            it = stretcher_teams_.erase(it);
            continue;
        }
        if (!p->carrying) {
            const ObjectId team = it->first;
            StretcherTeam before = std::move(it->second);
            it = stretcher_teams_.erase(it);
            apply(CommandMessage{kSystemPlayer, cmd::ChangePrototype{team, std::move(before.prototype)}});
            // The commands it had before lifting, also those a script assigned or disabled.
            world_.commands(world_.slot(team)) = std::move(before.commands);
            continue;
        }
        ++it;
    }
}

} // namespace oe::sim
