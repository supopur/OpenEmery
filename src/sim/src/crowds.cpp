// Crowds, rioters and the free play director's crowd events (docs/sim.md "Gangsters and
// crowds"). A crowd is a group of people with a leader and a mood that rises and falls; members
// riot through the gangster behaviours (gangsters.cpp). Scripts drive it through OEPolice
// (cmd::SetCrowd); the free play director makes demonstrations, riot mobs and brawls from the
// mode file's EFPDemonstration, EFPRiotMob and EFPPunchFest, and rowdies, gunmen and murderers
// from EFPRowdy, EFPRunningAmok and EFPBecomingMurderer.
#include "oe/sim/simulation.hpp"

#include "oe/sim/queries.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace oe::sim {
namespace {

using GB = GangsterBehaviour;

// Metres of the free play mode files in world units (**likely**: the script scale of
// SetShootRange; the original's is not known).
constexpr float kUnitsPerMetre = 100;

bool iequals(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

bool istarts_with(std::string_view s, std::string_view prefix) {
    return s.size() >= prefix.size() && iequals(s.substr(0, prefix.size()), prefix);
}

constexpr std::uint32_t kDemoSignMask =
    model::kEquipDemoSign01 | model::kEquipDemoSign02 | model::kEquipDemoSign03;

bool is_demo_sign(std::uint32_t equipment) {
    return (equipment & kDemoSignMask) != 0;
}

bool is_weapon(std::uint32_t equipment) {
    return equipment == model::kEquipPistol || equipment == model::kEquipRifle;
}

bool is_fight(Action::Type t) {
    return t == Action::Type::Shoot || t == Action::Type::FistFight || t == Action::Type::Throw;
}

} // namespace

// --- Members ------------------------------------------------------------------------------

void Simulation::join_crowd(Crowd& c, ObjectId person) {
    const auto it = std::lower_bound(c.members.begin(), c.members.end(), person);
    if (it == c.members.end() || *it != person) {
        c.members.insert(it, person);
    }
}

void Simulation::give_crowd_sign(ObjectId person, std::uint32_t sign) {
    auto* m = world_.mover(person);
    if (!m || m->equipment || hose_of(person)) return;
    apply(CommandMessage{kSystemPlayer, cmd::SetEquipment{person, sign}});
    // The issuing crowd owns the loan. Any subsequent equipment command ends it.
    if (m->equipment == sign) m->crowd_sign = true;
}

void Simulation::release_crowd_sign(ObjectId person) {
    const auto* m = world_.mover(person);
    if (m && m->crowd_sign && is_demo_sign(m->equipment))
        apply(CommandMessage{kSystemPlayer, cmd::SetEquipment{person, m->equipment & ~kDemoSignMask}});
}

void Simulation::order_riot(ObjectId person, RiotKind kind) {
    apply(CommandMessage{kSystemPlayer, cmd::SetCrowd{0, cmd::CrowdOp::Rioter, person, 0,
                                                       static_cast<std::int32_t>(kind), false, {}}});
}

void Simulation::leave_crowds(ObjectId person) {
    std::vector<std::int32_t> left;
    for (Crowd& c : npc_.crowds) {
        if (std::erase(c.members, person) > 0) {
            release_crowd_sign(person);
            left.push_back(c.id);
        }
        if (c.leader == person) {
            c.leader = c.members.empty() ? kNoObject : c.members.front();
        }
    }
    // Crowds it left empty end (not one a script made without members yet).
    for (auto it = npc_.crowds.begin(); it != npc_.crowds.end();) {
        if (it->members.empty() && std::find(left.begin(), left.end(), it->id) != left.end()) {
            world_.events().raise({"CrowdEnded", kNoObject, {}, it->id, 0, it->mood, {}, 0});
            it = npc_.crowds.erase(it);
        } else {
            ++it;
        }
    }
}

std::optional<Vec3> Simulation::crowd_centre(std::int32_t id) const {
    const Crowd* c = npc_.crowd(id);
    if (!c) {
        return std::nullopt;
    }
    if (c->leader) {
        if (const std::uint32_t s = world_.slot(c->leader); s != World::kNoSlot) {
            return world_.position(s);
        }
    }
    Vec3 sum{};
    int n = 0;
    for (const ObjectId m : c->members) {
        if (const std::uint32_t s = world_.slot(m); s != World::kNoSlot) {
            sum = sum + world_.position(s);
            ++n;
        }
    }
    if (n == 0) {
        return std::nullopt;
    }
    return sum * (1.0f / static_cast<float>(n));
}

void Simulation::make_rioter(ObjectId person, RiotKind kind) {
    PersonState* p = persons_.find(person);
    Mover* m = world_.mover(person);
    if (!p || !m || m->vehicle_like() || p->dead) {
        return;
    }
    release_crowd_sign(person);
    p->role = PersonRole::Gangster;
    p->fleeing = false;
    p->resorting = false;
    GB b = GB::FistFight;
    switch (kind) {
    case RiotKind::Fists: b = GB::FistFight; break;
    case RiotKind::Stones: b = GB::ThrowStones; break;
    case RiotKind::Molotovs: b = GB::ThrowMolotov; break;
    case RiotKind::Gun: b = GB::AttackSquad; break;
    }
    p->behaviour = static_cast<std::int32_t>(b);
    GangsterMemory& mem = npc_.memory[person.value];
    mem.behaviour_set = true;
    mem.riot = static_cast<std::int8_t>(kind);
    mem.has_post = false;
    if (kind == RiotKind::Gun) {
        arm(*m);
    } else if (is_weapon(m->equipment)) {
        m->equipment = 0;
    }
}

void Simulation::calm_rioter(ObjectId person) {
    PersonState* p = persons_.find(person);
    Mover* m = world_.mover(person);
    if (!p) {
        return;
    }
    p->role = PersonRole::Civilian;
    p->behaviour = 0; // BEHAVIOUR_CIVILIAN_NORMAL
    if (const auto it = npc_.memory.find(person.value); it != npc_.memory.end()) {
        it->second.riot = -1;
    }
    if (!m) {
        return;
    }
    const bool front = !m->actions.empty() && is_fight(m->actions.front().type);
    std::erase_if(m->actions, [](const Action& a) { return is_fight(a.type); });
    if (front) {
        m->route.clear();
        m->next = 0;
        m->speed = 0;
        if (!m->actions.empty()) {
            m->actions.front().started = false;
        }
    }
    release_crowd_sign(person);
    if (is_weapon(m->equipment)) m->equipment = 0;
    if (m->animation != 0 && animation_name(m->animation) == "curse") {
        m->animation = 0;
        ++m->anim_serial;
    }
    CombatState& cs = world_.edit_combat(person);
    cs.aim_target = kNoObject;
    cs.primary_target = kNoObject;
    cs.aiming = false;
}

// --- Commands -------------------------------------------------------------------------------

void Simulation::apply_crowd(const cmd::SetCrowd& c) {
    using cmd::CrowdOp;
    auto reject = [&](const char* why) {
        rejection_ = why;
        const auto index = static_cast<std::uint16_t>(Command::index_of<cmd::SetCrowd>());
        events_.push_back(event::CommandRejected{kSystemPlayer, index, why});
    };
    const bool is_person = persons_.find(c.person) != nullptr;
    if (c.op == CrowdOp::Create) {
        if (is_person) {
            leave_crowds(c.person); // before the new one exists: leaving ends empty crowds
        }
        Crowd n;
        n.id = npc_.next_crowd++;
        npc_.crowds.push_back(n); // ids only grow: the list stays sorted
        if (is_person) {
            Crowd& made = *npc_.crowd(n.id);
            join_crowd(made, c.person);
            made.leader = c.person;
        }
        return;
    }
    if (c.op == CrowdOp::Rioter || c.op == CrowdOp::Calm) {
        if (!is_person) {
            reject("no such person");
        } else if (c.op == CrowdOp::Calm) {
            calm_rioter(c.person);
        } else {
            make_rioter(c.person, static_cast<RiotKind>(std::clamp(c.count, 0, 3)));
        }
        return;
    }
    Crowd* cr = npc_.crowd(c.crowd);
    if (!cr) {
        reject("no such crowd");
        return;
    }
    const float v = std::isfinite(c.value) ? c.value : 0.0f;
    switch (c.op) {
    case CrowdOp::Create:
    case CrowdOp::Rioter:
    case CrowdOp::Calm: break; // above
    case CrowdOp::Remove:
        for (auto who : cr->members) release_crowd_sign(who);
        world_.events().raise({"CrowdEnded", cr->leader, {}, cr->id, 0, cr->mood, {}, 0});
        std::erase_if(npc_.crowds, [&](const Crowd& x) { return x.id == c.crowd; });
        break;
    case CrowdOp::Join:
    case CrowdOp::SetLeader:
        if (!is_person) {
            reject("no such person");
            break;
        }
        if (!std::binary_search(cr->members.begin(), cr->members.end(), c.person)) {
            const std::int32_t id = cr->id;
            leave_crowds(c.person); // may end other crowds: find this one again
            cr = npc_.crowd(id);
            if (!cr) {
                break;
            }
            join_crowd(*cr, c.person);
        }
        if (c.op == CrowdOp::SetLeader || !cr->leader) {
            cr->leader = c.person;
        }
        break;
    case CrowdOp::Leave:
        if (std::binary_search(cr->members.begin(), cr->members.end(), c.person)) {
            leave_crowds(c.person);
        }
        break;
    case CrowdOp::SetMood: cr->mood = std::clamp(v, 0.0f, 1.0f); break;
    case CrowdOp::AddMood: cr->mood = std::clamp(cr->mood + v, 0.0f, 1.0f); break;
    case CrowdOp::SetMoodRate: cr->mood_rate = v; break;
    case CrowdOp::Recruit:
        cr->recruit_radius = std::max(0.0f, v);
        cr->recruit_max = std::max(0, c.count);
        break;
    case CrowdOp::RecruitRiot: cr->recruit_riot = static_cast<std::int8_t>(std::clamp(c.count, -1, 3)); break;
    case CrowdOp::Brawl: cr->brawl = c.flag; break;
    case CrowdOp::MolotovChance: cr->molotov_fire_chance = std::clamp(v, 0.0f, 1.0f); break;
    case CrowdOp::MolotovInterval: cr->molotov_interval = std::max(0.0f, v); break;
    case CrowdOp::Disperse: {
        const float range = v > 0 ? v : setup_.behaviour.flee_range;
        const std::vector<ObjectId> members = cr->members;
        const std::int32_t id = cr->id;
        for (const ObjectId who : members) {
            release_crowd_sign(who);
            PersonState* p = persons_.find(who);
            const Mover* m = world_.mover(who);
            if (!p || p->arrested || p->injured || p->dead || p->led_by || p->carried_by) {
                continue;
            }
            const bool unarmed = p->behaviour == static_cast<std::int32_t>(GB::CivilUnarmed);
            if (p->role == PersonRole::Gangster && (is_hostile_gangster(*p) || unarmed)) {
                calm_rioter(who); // a dispersed crowd stops fighting
            }
            if (Mover* mut = world_.mover(who)) {
                if (mut->animation != 0 && animation_name(mut->animation) == "curse") {
                    mut->animation = 0;
                    ++mut->anim_serial;
                }
            }
            if (m && !m->vehicle && !m->house && !m->vehicle_like()) {
                p->fleeing = true;
                p->flee_from = c.point;
                p->flee_range = range;
                p->flee_tries = 0;
                p->flee_retry = 0;
                p->resorting = false;
            }
        }
        if (const Crowd* still = npc_.crowd(id)) {
            world_.events().raise({"CrowdEnded", still->leader, {}, id, 1, still->mood, {}, 0});
            std::erase_if(npc_.crowds, [&](const Crowd& x) { return x.id == id; });
        }
        break;
    }
    }
}

// --- The tick ---------------------------------------------------------------------------------

void Simulation::update_crowds() {
    if (npc_.crowds.empty()) {
        return;
    }
    const GangsterRules& r = setup_.gangsters;
    const auto second = std::max<std::uint64_t>(1, static_cast<std::uint64_t>(std::lround(1.0f / base_dt_)));
    for (std::size_t i = 0; i < npc_.crowds.size();) {
        Crowd& c = npc_.crowds[i];
        // Members that are gone, arrested or down leave; the squad taking one angers the rest.
        std::erase_if(c.members, [&](ObjectId who) {
            const PersonState* p = persons_.find(who);
            if (!p || !world_.exists(who)) {
                return true;
            }
            if (p->arrested || p->led_by || p->injured || p->dead) release_crowd_sign(who);
            if (p->arrested || p->led_by) {
                c.mood += r.crowd_arrest_anger;
                return true;
            }
            if (p->injured || p->dead) {
                c.mood += r.crowd_hurt_anger;
                return true;
            }
            return false;
        });
        if (c.leader && !std::binary_search(c.members.begin(), c.members.end(), c.leader)) {
            c.leader = c.members.empty() ? kNoObject : c.members.front();
        }
        if (c.members.empty()) {
            world_.events().raise({"CrowdEnded", kNoObject, {}, c.id, 0, c.mood, {}, 0});
            npc_.crowds.erase(npc_.crowds.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }
        c.mood = std::clamp(c.mood + c.mood_rate * base_dt_, 0.0f, 1.0f);
        const auto step = static_cast<std::int32_t>(std::floor(c.mood * 4.0f + 1e-4f));
        if (step != c.mood_step) {
            c.mood_step = step;
            world_.events().raise({"CrowdMood", c.leader, {}, c.id, step, c.mood, {}, 0});
        }
        // Recruiting: once a second, up to two idle civilians near the centre join and walk up.
        if (c.recruit_radius > 0 && static_cast<std::int32_t>(c.members.size()) < c.recruit_max &&
            (tick_ + static_cast<std::uint64_t>(c.id)) % second == 0) {
            if (const auto centre = crowd_centre(c.id)) {
                static thread_local std::vector<QueryHit> found;
                QueryFilter filter;
                filter.kinds = kQueryPersons;
                filter.owner = 0; // nobody's
                query_nearest(world_, *centre, c.recruit_radius, filter, 16, found);
                int taken = 0;
                for (const QueryHit& hit : found) {
                    if (taken >= 2 || static_cast<std::int32_t>(c.members.size()) >= c.recruit_max) {
                        break;
                    }
                    const PersonState* p = persons_.find(hit.id);
                    Mover* m = world_.mover(hit.id);
                    if (!p || !m || freeplay_.reserved_for_rescue(hit.id) || p->role != PersonRole::Civilian ||
                        p->behaviour == kBehaviourCivilianHostage || p->fleeing || p->injured || p->dead ||
                        p->arrested || p->carried_by || p->led_by ||
                        m->vehicle || m->house || m->vehicle_like() || npc_.crowd_of(hit.id) != 0) {
                        continue;
                    }
                    const bool idle = m->actions.empty() ||
                                      m->actions.front().type == Action::Type::FollowPath ||
                                      m->actions.front().type == Action::Type::Wait;
                    if (!idle) {
                        continue;
                    }
                    join_crowd(c, hit.id);
                    if (!c.leader) {
                        c.leader = hit.id;
                    }
                    const bool is_demo = std::any_of(
                        npc_.freeplay_crowds.begin(), npc_.freeplay_crowds.end(),
                        [&](const FreeplayCrowd& fc) {
                            return fc.crowd == c.id && !fc.escalated && fc.kind == FreeplayCrowd::Kind::Demonstration;
                        });
                    if (is_demo && !m->equipment) {
                        static constexpr std::array<std::uint32_t, 3> kDemoSigns = {
                            model::kEquipDemoSign01,
                            model::kEquipDemoSign02,
                            model::kEquipDemoSign03,
                        };
                        give_crowd_sign(hit.id, kDemoSigns[(c.members.size() - 1) % kDemoSigns.size()]);
                    }
                    const float angle = random01() * 2 * kPi;
                    const float dist = random01() * r.crowd_gather_radius;
                    Action a;
                    a.type = Action::Type::Move;
                    a.target = *centre + Vec3{std::cos(angle), std::sin(angle), 0} * dist;
                    push_action(hit.id, a, ActionInsert::NewList);
                    if (is_demo) {
                        Action curse;
                        curse.type = Action::Type::SwitchAnim;
                        curse.path = animation_index("curse");
                        push_action(hit.id, curse, ActionInsert::Append);
                    }
                    if (c.recruit_riot >= 0) {
                        order_riot(hit.id, static_cast<RiotKind>(c.recruit_riot));
                    }
                    ++taken;
                }
            }
        }
        ++i;
    }
    update_freeplay_crowds();
}

// --- Free play -------------------------------------------------------------------------------

bool Simulation::spawn_gang_event(const model::FreeplayEventDef& def, ObjectId& target, Vec3& pos) {
    const std::string& name = def.name;
    const bool crowd_event = name == "EFPDemonstration" || name == "EFPRiotMob" || name == "EFPPunchFest";
    const bool sniper = name == "EFPSniper";
    if (!crowd_event && !sniper && name != "EFPRowdy" && name != "EFPRunningAmok" && name != "EFPBecomingMurderer") {
        return false;
    }
    if (!setup_.gangsters.enabled) {
        return false; // the director's old way: the perpetrator only runs
    }
    // Someone of nobody's, up and outside.
    std::vector<ObjectId> pool;
    for (const PersonState& p : persons_.all()) {
        if (freeplay_.reserved_for_rescue(p.id) || !event_civilian(p.id)) continue;
        pool.push_back(p.id);
    }
    if (pool.empty()) {
        return true; // nobody to do it: the event is only reported
    }
    target = pool[rng_index(freeplay_.rng, pool.size())];
    pos = world_.position(world_.slot(target));
    std::optional<Vec3> demo_area_pos;
    if (name == "EFPDemonstration") {
        struct DemoSite {
            Vec3 target_pos;
            Vec3 area_pos;
        };
        std::vector<DemoSite> sites;
        for (std::uint32_t s = 0; s < world_.size(); ++s) {
            const std::string_view obj_name = world_.name(s);
            if (!istarts_with(obj_name, "demotarget_")) {
                continue;
            }
            const std::string area_name = std::string("demoarea_") + std::string(obj_name.substr(11));
            for (std::size_t a = 0; a < num_virtual_objects(); ++a) {
                if (iequals(virtual_object_name(a), area_name) && !virtual_areas_[a].polygon.empty()) {
                    sites.push_back({world_.position(s), virtual_object_position(a)});
                    break;
                }
            }
        }
        if (!sites.empty()) {
            const float max_dist = std::max(0.0f, def.param_float("MaxDistance", 50.0f)) * kUnitsPerMetre;
            const float max_dist_sq = max_dist * max_dist;
            struct Candidate {
                ObjectId person;
                Vec3 area_pos;
            };
            std::vector<Candidate> candidates;
            for (const DemoSite& site : sites) {
                for (const ObjectId id : pool) {
                    if (distance_sq_xy(site.target_pos, world_.position(world_.slot(id))) <= max_dist_sq) {
                        candidates.push_back({id, site.area_pos});
                    }
                }
            }
            if (candidates.empty()) {
                target = kNoObject;
                return true;
            }
            const Candidate chosen = candidates[rng_index(freeplay_.rng, candidates.size())];
            target = chosen.person;
            pos = chosen.area_pos;
            demo_area_pos = chosen.area_pos;
        }
    }
    // The nearest other civilian within `range` of the target (a victim).
    auto victim_near = [&](float range) {
        ObjectId best;
        float best_d = range * range;
        for (const ObjectId id : pool) {
            if (id == target) {
                continue;
            }
            const float d = distance_sq_xy(pos, world_.position(world_.slot(id)));
            if (d <= best_d) {
                best_d = d;
                best = id;
            }
        }
        return best;
    };
    auto behaviour = [&](cmd::BehaviourSetting what, float value, bool flag) {
        apply(CommandMessage{kSystemPlayer, cmd::SetPersonBehaviour{target, what, value, flag, {}}});
    };
    auto combat = [&](CombatValue what, float value) {
        apply(CommandMessage{kSystemPlayer, cmd::SetCombat{target, what, value, kNoObject}});
    };
    if (sniper || name == "EFPRunningAmok") {
        // A gunman: shoots at anybody it sees within ReactionRange, ahead within SightAngle.
        const CombatRules& cr = setup_.combat;
        const float reaction = def.param_float("ReactionRange", sniper ? 80.0f : 25.0f) * kUnitsPerMetre;
        behaviour(cmd::BehaviourSetting::ActiveShooter, reaction, true);
        behaviour(cmd::BehaviourSetting::ShooterSightAngle, def.param_float("SightAngle", 0), false);
        combat(CombatValue::Range, def.param_float("ShootRange", sniper ? 75.0f : 20.0f) * kUnitsPerMetre);
        const float spread = def.param_float("Spread", sniper ? 1.0f : 5.0f) * (kPi / 180.0f);
        combat(CombatValue::Accuracy,
               cr.max_spread > 0 ? std::clamp(1 - spread / cr.max_spread, 0.0f, 1.0f) : 1.0f);
        combat(CombatValue::Power, cr.power * def.param_float("ShootPower", 100) / 100.0f);
        combat(CombatValue::Interval, std::max(0.1f, def.param_float("ShotDuration", 1)));
        apply(CommandMessage{kSystemPlayer, cmd::SetPersonResistance{
            target, InjuryReason::Shot, def.param_float("ResistanceShot", 0)}});
        return true;
    }
    if (name == "EFPRowdy") {
        // A rowdy: fights the nearest bystander within MaxDistance, then the police.
        order_riot(target, RiotKind::Fists);
        apply(CommandMessage{kSystemPlayer, cmd::SetPersonResistance{
            target, InjuryReason::Energy, def.param_float("Resistance", 0)}});
        if (const ObjectId v = victim_near(def.param_float("MaxDistance", 25) * kUnitsPerMetre)) {
            apply(CommandMessage{kSystemPlayer, cmd::SetCombat{target, CombatValue::PrimaryTarget, 0, v}});
            apply(CommandMessage{kSystemPlayer, cmd::FistFight{target, v, false, ActionInsert::NewList}});
        }
        return true;
    }
    if (name == "EFPBecomingMurderer") {
        // A civilian draws a gun on the nearest bystander within MaxDistanceToVictim, then fights
        // the police.
        order_riot(target, RiotKind::Gun);
        if (const ObjectId v = victim_near(def.param_float("MaxDistanceToVictim", 25) * kUnitsPerMetre)) {
            apply(CommandMessage{kSystemPlayer, cmd::SetCombat{target, CombatValue::PrimaryTarget, 0, v}});
            apply(CommandMessage{kSystemPlayer, cmd::Shoot{target, v, ActionInsert::NewList}});
        }
        return true;
    }
    // A crowd round the target.
    FreeplayCrowd fc;
    fc.event = freeplay_.next_event_id; // the event ShowFreeplayEvent makes next
    fc.opened = time();
    fc.crowd = npc_.next_crowd;
    apply(CommandMessage{kSystemPlayer, cmd::SetCrowd{0, cmd::CrowdOp::Create, target, 0, 0, false, {}}});
    auto crowd = [&](cmd::CrowdOp op, float value, std::int32_t count = 0, bool flag = false) {
        apply(CommandMessage{kSystemPlayer, cmd::SetCrowd{fc.crowd, op, kNoObject, value, count, flag, {}}});
    };
    auto between = [&](const char* lo, const char* hi, std::int32_t lo_default, std::int32_t hi_default) {
        const std::int32_t a = std::max(1, def.param_int(lo, lo_default));
        const std::int32_t b = std::max(a, def.param_int(hi, hi_default));
        return a + static_cast<std::int32_t>(rng_index(freeplay_.rng, static_cast<std::size_t>(b - a + 1)));
    };
    if (name == "EFPDemonstration") {
        // Demonstrators gather within MaxAttractRadius up to MaxDemonstrants. Left alone, the mood
        // rises to 1 in MaxMolCockTime and one of them throws molotovs at the police; with police
        // near it falls to 0 in CalmDownTime and they go home.
        fc.kind = FreeplayCrowd::Kind::Demonstration;
        give_crowd_sign(target, model::kEquipDemoSign01);
        Action curse;
        curse.type = Action::Type::SwitchAnim;
        curse.path = animation_index("curse");
        if (demo_area_pos) {
            Action move;
            move.type = Action::Type::Move;
            move.target = *demo_area_pos;
            push_action(target, move, ActionInsert::NewList);
            push_action(target, curse, ActionInsert::Append);
        } else {
            push_action(target, curse, ActionInsert::NewList);
        }
        crowd(cmd::CrowdOp::Recruit, def.param_float("MaxAttractRadius", 25) * kUnitsPerMetre,
              std::max(2, def.param_int("MaxDemonstrants", 10)));
        fc.rise = 1.0f / std::max(1.0f, def.param_float("MaxMolCockTime", 30));
        fc.calm = 1.0f / std::max(1.0f, def.param_float("CalmDownTime", 60));
    } else if (name == "EFPRiotMob") {
        // A mob of MinMobSize..MaxMobSize gathers within InfectRadius and riots: stones, and a
        // molotov every MolotovPause seconds that catches with ChanceMolotovFire per cent.
        fc.kind = FreeplayCrowd::Kind::RiotMob;
        order_riot(target, RiotKind::Molotovs);
        crowd(cmd::CrowdOp::Recruit, def.param_float("InfectRadius", 1000),
              between("MinMobSize", "MaxMobSize", 3, 6));
        crowd(cmd::CrowdOp::RecruitRiot, 0, static_cast<std::int32_t>(RiotKind::Stones));
        crowd(cmd::CrowdOp::MolotovChance, def.param_float("ChanceMolotovFire", 25) / 100.0f);
        crowd(cmd::CrowdOp::MolotovInterval, def.param_float("MolotovPause", 30));
        crowd(cmd::CrowdOp::SetMood, 1);
    } else {
        // A brawl of MinPunchFestSize..MaxPunchFestSize within InfectRadius: everybody hits everybody.
        fc.kind = FreeplayCrowd::Kind::PunchFest;
        order_riot(target, RiotKind::Fists);
        crowd(cmd::CrowdOp::Recruit, def.param_float("InfectRadius", 500),
              between("MinPunchFestSize", "MaxPunchFestSize", 4, 10));
        crowd(cmd::CrowdOp::RecruitRiot, 0, static_cast<std::int32_t>(RiotKind::Fists));
        crowd(cmd::CrowdOp::Brawl, 0, 0, true);
        crowd(cmd::CrowdOp::SetMood, 1);
    }
    npc_.freeplay_crowds.push_back(fc);
    return true;
}

void Simulation::update_freeplay_crowds() {
    const auto second = std::max<std::uint64_t>(1, static_cast<std::uint64_t>(std::lround(1.0f / base_dt_)));
    if (tick_ % second != 0) {
        return;
    }
    // Kept until the director resolves the event (freeplay.cpp); dropped when it ended otherwise.
    std::erase_if(npc_.freeplay_crowds, [&](const FreeplayCrowd& fc) {
        return std::none_of(freeplay_.active_events.begin(), freeplay_.active_events.end(),
                            [&](const ActiveFreeplayEvent& ev) { return ev.id == fc.event; });
    });
    for (FreeplayCrowd& fc : npc_.freeplay_crowds) {
        if (fc.kind != FreeplayCrowd::Kind::Demonstration) {
            continue; // mobs and brawls riot until the police end them
        }
        Crowd* c = npc_.crowd(fc.crowd);
        const auto centre = crowd_centre(fc.crowd);
        if (!c || !centre) {
            continue;
        }
        // The police are there: squad members within the attract radius (or 1500).
        QueryFilter filter;
        filter.kinds = kQueryPersons;
        const float near = std::max(c->recruit_radius, 1500.0f);
        bool police = false;
        static thread_local std::vector<QueryHit> found;
        query_radius(world_, *centre, near, filter, found);
        for (const QueryHit& hit : found) {
            const PersonState* p = persons_.find(hit.id);
            if (p && p->role == PersonRole::Squad && !p->injured) {
                police = true;
                break;
            }
        }
        // They go home after CalmDownTime with the police near, not at once: a crowd that has just
        // come together is at mood 0 and would "calm down" the second a unit of ours stood near.
        fc.police_seconds = police ? fc.police_seconds + 1.0f : 0.0f;
        if (police && fc.escalated) {
            c->mood_rate = 0; // a riot that started goes on until the police end it
        } else {
            c->mood_rate = police ? -fc.calm : fc.rise;
        }
        if (!fc.escalated && c->mood >= 1.0f && c->leader) {
            fc.escalated = true;
            if (fc.chant_sound) {
                apply(CommandMessage{kSystemPlayer, cmd::StopSound{fc.chant_sound}});
                fc.chant_sound = 0;
            }
            c->recruit_riot = static_cast<std::int8_t>(RiotKind::Stones);
            order_riot(c->leader, RiotKind::Molotovs);
            for (const ObjectId member : c->members) {
                if (member != c->leader) {
                    order_riot(member, RiotKind::Stones);
                }
            }
        }
        if (police && !fc.escalated && fc.formed && c->mood <= 0.0f &&
            fc.police_seconds >= 1.0f / std::max(fc.calm, 1.0e-6f)) {
            // Calmed down: they go home (the crowd ends; the event is done).
            const Vec3 at = *centre;
            const std::int32_t id = fc.crowd;
            apply(CommandMessage{kSystemPlayer,
                                 cmd::SetCrowd{id, cmd::CrowdOp::Disperse, kNoObject, 400, 0, false, at}});
        } else if (!fc.escalated && !setup_.demonstration_chants.empty() &&
                   (fc.formed || c->members.size() >= 2)) {
            fc.chant_cooldown -= 1.f;
            if (fc.chant_cooldown <= 0.f) {
                const auto& chants = setup_.demonstration_chants;
                const auto& [clip, seconds] = chants[rng_index(freeplay_.rng, chants.size())];
                const auto sound = next_sound_id();
                apply(CommandMessage{kSystemPlayer,
                                     cmd::PlaySound{clip, *centre, true, false, seconds, c->leader}});
                fc.chant_sound = next_sound_id() != sound ? sound : 0;
                fc.chant_cooldown = seconds;
            }
        }
    }
}

} // namespace oe::sim
