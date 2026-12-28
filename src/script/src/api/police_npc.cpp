// OpenEmery OEPolice crowds, rioters and active shooters (api/openemery/police_npc.json;
// docs/modding/openemery-api.md "OEPolice", docs/sim.md "Gangsters and crowds"). Changes go
// through sim::cmd::SetCrowd and sim::cmd::SetPersonBehaviour; reads come from Simulation::npc().
// A null or deleted person, or a crowd that is none, changes nothing and reads as empty.
#include "api/bridge.hpp"

#include "legacy_api.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <tuple>
#include <vector>

namespace oe::legacy_api::OEPolice {
namespace {

sim::ObjectId person_id(const GameObject* o) {
    if (!o || !bridge::valid_ptr(o)) {
        return sim::kNoObject;
    }
    const sim::ObjectId id = bridge::as_object(*o);
    const sim::Simulation* s = bridge::simulation();
    return s && id && s->persons().find(id) ? id : sim::kNoObject;
}

const sim::Crowd* crowd_of(int crowd) {
    const sim::Simulation* s = bridge::simulation();
    return s ? s->npc().crowd(crowd) : nullptr;
}

void crowd_op(int crowd, sim::cmd::CrowdOp op, sim::ObjectId person = sim::kNoObject, float value = 0,
              std::int32_t count = 0, bool flag = false, oe::Vec3 point = {}) {
    if (!std::isfinite(value)) {
        return;
    }
    sim::cmd::SetCrowd c;
    c.crowd = crowd;
    c.op = op;
    c.person = person;
    c.value = value;
    c.count = count;
    c.flag = flag;
    c.point = point;
    bridge::execute(std::move(c));
}

void behaviour(sim::ObjectId id, sim::cmd::BehaviourSetting what, float value, bool flag) {
    bridge::execute(sim::cmd::SetPersonBehaviour{id, what, value, flag, {}});
}

// The RiotKind of a rioting person, -1 for anybody else.
int rioting(const sim::Simulation& s, sim::ObjectId id) {
    const sim::PersonState* p = s.persons().find(id);
    const auto it = s.npc().memory.find(id.value);
    return p && !p->dead && !p->arrested && p->role == sim::PersonRole::Gangster && it != s.npc().memory.end()
               ? it->second.riot
               : -1;
}

int riot_kind(int kind) {
    return std::clamp(kind, 0, 3);
}

} // namespace

// --- Active shooters ------------------------------------------------------------------------

void SetActiveShooter(GameObject* person, bool on, float radius, float accuracy, bool surrender) {
    const sim::ObjectId id = person_id(person);
    if (!id || !std::isfinite(radius)) {
        return;
    }
    behaviour(id, sim::cmd::BehaviourSetting::ActiveShooter, radius, on);
    if (!on) {
        return;
    }
    behaviour(id, sim::cmd::BehaviourSetting::ShooterSurrender, 0, surrender);
    if (std::isfinite(accuracy) && accuracy >= 0) {
        const float a = std::min(accuracy, 1.0f);
        bridge::execute(sim::cmd::SetCombat{id, sim::CombatValue::Accuracy, a, sim::kNoObject});
    }
}

bool IsActiveShooter(GameObject* person) {
    const sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = person_id(person);
    return s && id && s->is_active_shooter(id);
}

// -1: not an active shooter; 0 roaming, 1 holding out in cover, 2 surrendered.
int GetShooterState(GameObject* person) {
    const sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = person_id(person);
    const sim::ActiveShooter* a = s && id ? s->npc().shooter(id) : nullptr;
    return a ? static_cast<int>(a->state) : -1;
}

int GetShooterVictims(GameObject* person) {
    const sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = person_id(person);
    const sim::ActiveShooter* a = s && id ? s->npc().shooter(id) : nullptr;
    return a ? a->victims : 0;
}

void SetShooterSightAngle(GameObject* person, float degrees) {
    if (const sim::ObjectId id = person_id(person); id && std::isfinite(degrees)) {
        behaviour(id, sim::cmd::BehaviourSetting::ShooterSightAngle, degrees, false);
    }
}

// --- Rioters --------------------------------------------------------------------------------

void MakeRioter(GameObject* person, int kind) {
    if (const sim::ObjectId id = person_id(person)) {
        crowd_op(0, sim::cmd::CrowdOp::Rioter, id, 0, riot_kind(kind));
    }
}

void CalmRioter(GameObject* person) {
    if (const sim::ObjectId id = person_id(person)) {
        crowd_op(0, sim::cmd::CrowdOp::Calm, id);
    }
}

int GetRiotKind(GameObject* person) {
    const sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = person_id(person);
    return id ? rioting(*s, id) : -1;
}

bool IsRioter(GameObject* person) {
    return GetRiotKind(person) >= 0;
}

float GetShooterSightAngle(GameObject* person) {
    const sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = person_id(person);
    const sim::ActiveShooter* a = id ? s->npc().shooter(id) : nullptr;
    return a ? a->sight_angle : 0.0f;
}

// --- Crowds ---------------------------------------------------------------------------------

int CreateCrowd(GameObject* leader) {
    const sim::Simulation* s = bridge::simulation();
    if (!s) {
        return 0;
    }
    const std::int32_t id = s->next_crowd_id(); // commands from scripts apply at once
    crowd_op(0, sim::cmd::CrowdOp::Create, person_id(leader));
    return s->npc().crowd(id) ? id : 0;
}

void RemoveCrowd(int crowd) {
    if (crowd_of(crowd)) {
        crowd_op(crowd, sim::cmd::CrowdOp::Remove);
    }
}

bool IsCrowd(int crowd) {
    return crowd_of(crowd) != nullptr;
}

void JoinCrowd(int crowd, GameObject* person) {
    if (const sim::ObjectId id = person_id(person); id && crowd_of(crowd)) {
        crowd_op(crowd, sim::cmd::CrowdOp::Join, id);
    }
}

void LeaveCrowd(GameObject* person) {
    const sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = person_id(person);
    if (!s || !id) {
        return;
    }
    if (const std::int32_t crowd = s->npc().crowd_of(id)) {
        crowd_op(crowd, sim::cmd::CrowdOp::Leave, id);
    }
}

int GetCrowd(GameObject* person) {
    const sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = person_id(person);
    return s && id ? s->npc().crowd_of(id) : 0;
}

void SetCrowdLeader(int crowd, GameObject* person) {
    if (const sim::ObjectId id = person_id(person); id && crowd_of(crowd)) {
        crowd_op(crowd, sim::cmd::CrowdOp::SetLeader, id);
    }
}

GameObject* GetCrowdLeader(int crowd) {
    const sim::Crowd* c = crowd_of(crowd);
    return c && c->leader ? bridge::borrow_game_object(c->leader) : nullptr;
}

int GetCrowdSize(int crowd) {
    const sim::Crowd* c = crowd_of(crowd);
    return c ? static_cast<int>(c->members.size()) : 0;
}

GameObjectList GetCrowdMembers(int crowd) {
    std::vector<bridge::HandleItem> items;
    if (const sim::Crowd* c = crowd_of(crowd)) {
        items.reserve(c->members.size());
        for (const sim::ObjectId m : c->members) {
            items.push_back({bridge::kObject, m.value});
        }
    }
    GameObjectList out;
    std::tie(out.oe_list_id_, out.oe_list_gen_) = bridge::alloc_list(std::move(items));
    return out;
}

Vector GetCrowdCentre(int crowd) {
    const sim::Simulation* s = bridge::simulation();
    const auto centre = s ? s->crowd_centre(crowd) : std::nullopt;
    return centre ? bridge::vec_to_legacy(*centre) : Vector{};
}

void SetCrowdMood(int crowd, float mood) {
    if (crowd_of(crowd)) {
        crowd_op(crowd, sim::cmd::CrowdOp::SetMood, sim::kNoObject, mood);
    }
}

void AddCrowdMood(int crowd, float amount) {
    if (crowd_of(crowd)) {
        crowd_op(crowd, sim::cmd::CrowdOp::AddMood, sim::kNoObject, amount);
    }
}

float GetCrowdMood(int crowd) {
    const sim::Crowd* c = crowd_of(crowd);
    return c ? c->mood : 0.0f;
}

void SetCrowdMoodRate(int crowd, float per_second) {
    if (crowd_of(crowd)) {
        crowd_op(crowd, sim::cmd::CrowdOp::SetMoodRate, sim::kNoObject, per_second);
    }
}

void SetCrowdRecruit(int crowd, float radius, int max_size, int riot) {
    if (crowd_of(crowd)) {
        crowd_op(crowd, sim::cmd::CrowdOp::Recruit, sim::kNoObject, radius, max_size);
        crowd_op(crowd, sim::cmd::CrowdOp::RecruitRiot, sim::kNoObject, 0, riot < 0 ? -1 : riot_kind(riot));
    }
}

void SetCrowdBrawl(int crowd, bool on) {
    if (crowd_of(crowd)) {
        crowd_op(crowd, sim::cmd::CrowdOp::Brawl, sim::kNoObject, 0, 0, on);
    }
}

void SetCrowdMolotovChance(int crowd, float chance) {
    if (crowd_of(crowd)) {
        crowd_op(crowd, sim::cmd::CrowdOp::MolotovChance, sim::kNoObject, chance);
    }
}

void SetCrowdMolotovInterval(int crowd, float seconds) {
    if (crowd_of(crowd)) {
        crowd_op(crowd, sim::cmd::CrowdOp::MolotovInterval, sim::kNoObject, seconds);
    }
}

// Every member riots the same way.
void RiotCrowd(int crowd, int kind) {
    const sim::Crowd* c = crowd_of(crowd);
    if (!c) {
        return;
    }
    const std::vector<sim::ObjectId> members = c->members; // commands may change the crowd
    for (const sim::ObjectId m : members) {
        crowd_op(0, sim::cmd::CrowdOp::Rioter, m, 0, riot_kind(kind));
    }
}

// Every member stops rioting; they stay in the crowd.
void CalmCrowd(int crowd) {
    const sim::Crowd* c = crowd_of(crowd);
    if (!c) {
        return;
    }
    const std::vector<sim::ObjectId> members = c->members;
    for (const sim::ObjectId m : members) {
        crowd_op(0, sim::cmd::CrowdOp::Calm, m);
    }
}

void DisperseCrowd(int crowd, const Vector& from, float range) {
    if (crowd_of(crowd) && std::isfinite(range)) {
        const oe::Vec3 point = bridge::vec_from_legacy(from);
        crowd_op(crowd, sim::cmd::CrowdOp::Disperse, sim::kNoObject, range, 0, false, point);
    }
}

bool IsCrowdRioting(int crowd) {
    const sim::Crowd* c = crowd_of(crowd);
    return c && std::any_of(c->members.begin(), c->members.end(),
                            [](sim::ObjectId m) { return rioting(*bridge::simulation(), m) >= 0; });
}

float GetCrowdMoodRate(int crowd) {
    const sim::Crowd* c = crowd_of(crowd);
    return c ? c->mood_rate : 0.0f;
}

float GetCrowdRecruitRadius(int crowd) {
    const sim::Crowd* c = crowd_of(crowd);
    return c ? c->recruit_radius : 0.0f;
}

int GetCrowdRecruitMax(int crowd) {
    const sim::Crowd* c = crowd_of(crowd);
    return c ? c->recruit_max : 0;
}

int GetCrowdRecruitRiot(int crowd) {
    const sim::Crowd* c = crowd_of(crowd);
    return c ? c->recruit_riot : -1;
}

bool IsCrowdBrawl(int crowd) {
    const sim::Crowd* c = crowd_of(crowd);
    return c && c->brawl;
}

float GetCrowdMolotovChance(int crowd) {
    const sim::Crowd* c = crowd_of(crowd);
    return c ? c->molotov_fire_chance : 0.0f;
}

// 0: the engine's own interval.
float GetCrowdMolotovInterval(int crowd) {
    const sim::Crowd* c = crowd_of(crowd);
    return c ? c->molotov_interval : 0.0f;
}

} // namespace oe::legacy_api::OEPolice

namespace oe::legacy_api {

// A civilian taken hostage (BEHAVIOUR_CIVILIAN_HOSTAGE; **likely** the original's meaning).
bool Person::IsHostage() const {
    const sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::valid_ptr(this) ? bridge::as_object(*this) : sim::kNoObject;
    const sim::PersonState* p = s && id ? s->persons().find(id) : nullptr;
    return p && p->role == sim::PersonRole::Civilian && p->behaviour == sim::kBehaviourCivilianHostage;
}

} // namespace oe::legacy_api
