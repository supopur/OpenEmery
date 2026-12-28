// Free play thefts. Keep the approach private until someone has actually been robbed.
#include "oe/sim/simulation.hpp"

#include "oe/sim/queries.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace oe::sim {
namespace {

constexpr float kMapRange = std::numeric_limits<float>::infinity();

float parameter(const model::FreeplayEventDef& def, const char* key, float fallback) {
    const float value = def.param_float(key, fallback);
    return std::isfinite(value) ? std::max(0.f, value) : fallback;
}

float separation_sq(Vec3 a, Vec3 b) {
    return distance_sq_xy(a, b) + (a.z - b.z) * (a.z - b.z);
}

ObjectId draw(std::vector<ObjectId>& pool, std::mt19937& rng) {
    const auto index = rng_index(rng, pool.size());
    const auto id = pool[index];
    pool[index] = pool.back();
    pool.pop_back();
    return id;
}

} // namespace

void Simulation::start_thief_escape(ObjectId suspect, GangsterBehaviour behaviour,
                                    std::optional<std::uint32_t> path) {
    apply(CommandMessage{kSystemPlayer, cmd::SetPersonValue{suspect, PersonValue::Role,
                                                            static_cast<float>(PersonRole::Gangster)}});
    apply(CommandMessage{kSystemPlayer, cmd::SetPersonBehaviour{suspect, cmd::BehaviourSetting::Behaviour,
                                                                static_cast<float>(behaviour), false, {}}});
    const auto house = world_.mover(suspect)->house;
    if (house) apply(CommandMessage{kSystemPlayer, cmd::LeaveHouse{suspect, house}});
    if (path) {
        // Keep the index even when several paths have the same name.
        cmd::PathOptions options;
        options.id = *path + 1;
        const auto& name = paths_[*path].name;
        apply(CommandMessage{kSystemPlayer, cmd::SetPersonBehaviour{suspect, cmd::BehaviourSetting::EscapePath,
                                                                    0, false, name}});
        apply(CommandMessage{kSystemPlayer, cmd::SetObjectPath{suspect, name, options}});
        apply(CommandMessage{kSystemPlayer, cmd::FollowPath{suspect, name, ActionInsert::Append, options}});
    }
    // A shoplifter starts running on leaving the house. Without a path a street thief
    // uses ordinary flight away from the scene.
    if (!house) {
        apply(CommandMessage{kSystemPlayer, cmd::SetPersonBehaviour{suspect, cmd::BehaviourSetting::Fleeing,
                                                                    0, true, {}}});
    }
}

void Simulation::start_pickpocket(const model::FreeplayEventDef& def) {
    if (freeplay_.pickpocket) return;
    const float radius = std::min(parameter(def, "MaxDistance", 50), 2000.f) * 50;
    std::vector<ObjectId> pool;
    for (const auto& p : persons_.all()) {
        if (freeplay_.reserved_for_rescue(p.id)) continue;
        if (event_civilian(p.id)) pool.push_back(p.id);
    }
    QueryFilter filter;
    filter.kinds = kQueryPersons;
    filter.owner = 0;
    std::vector<QueryHit> nearby;
    // Random order and first viable thief avoid building all pairs on crowded maps.
    while (!pool.empty()) {
        const auto suspect = draw(pool, freeplay_.rng);
        const auto here = world_.position(world_.slot(suspect));
        filter.exclude = suspect;
        query_radius(world_, here, radius, filter, nearby);
        std::erase_if(nearby, [&](const QueryHit& hit) {
            return freeplay_.reserved_for_rescue(hit.id) || !event_civilian(hit.id) ||
                   separation_sq(here, world_.position(world_.slot(hit.id))) > radius * radius;
        });
        if (nearby.empty()) continue;
        const auto victim = nearby[rng_index(freeplay_.rng, nearby.size())].id;
        freeplay_.pickpocket = FreeplayState::Pickpocket{suspect, victim, def, time() + 30};
        update_pickpocket();
        return;
    }
}

void Simulation::update_pickpocket() {
    auto& scene = *freeplay_.pickpocket;
    const auto suspect = scene.suspect, victim = scene.victim;
    const auto* m = world_.mover(suspect);
    const bool busy = m && !m->actions.empty();
    const bool own_order = busy && scene.action && m->actions.front().serial == scene.action;
    if (time() >= scene.deadline || !event_civilian(suspect) || !event_civilian(victim) ||
        (scene.action && !own_order)) {
        if (own_order) apply(CommandMessage{kSystemPlayer, cmd::ClearActions{suspect}});
        freeplay_.pickpocket.reset();
        return;
    }
    if (own_order) return;
    const Vec3 here = world_.position(m->slot);
    const Vec3 there = world_.position(world_.slot(victim));
    const float gap = separation_sq(here, there);
    if (scene.turning && gap < 80 * 80) {
        const bool armed = rng_unit(freeplay_.rng) < parameter(scene.definition, "Armed", 10) / 100;
        if (armed) apply(CommandMessage{kSystemPlayer, cmd::SetEquipment{suspect, model::kEquipPistol}});
        start_thief_escape(suspect, armed ? GangsterBehaviour::AttackSquad : GangsterBehaviour::CivilUnarmed,
                           nearest_event_path(here, "escapepath", kMapRange));
        apply(CommandMessage{kSystemPlayer, cmd::SwitchAnim{victim, "demonstrate", ActionInsert::Insert, 20}});
        announce_freeplay_event(scene.definition, suspect, here);
        freeplay_.pickpocket.reset();
        return;
    }
    const auto previous = action_serial_;
    if (gap < 80 * 80) {
        apply(CommandMessage{kSystemPlayer, cmd::TurnTo{suspect, there}});
        scene.turning = true;
    } else {
        cmd::PushOrder follow;
        follow.object = suspect;
        follow.kind = OrderKind::Follow;
        follow.target = victim;
        follow.value = 55;
        apply(CommandMessage{kSystemPlayer, follow});
        scene.turning = false;
    }
    if (action_serial_ == previous) {
        freeplay_.pickpocket.reset();
        return;
    }
    scene.action = action_serial_;
}

ObjectId Simulation::start_shoplifting(const model::FreeplayEventDef& def, Vec3& pos) {
    std::vector<ObjectId> shops;
    for (std::uint32_t slot = 0; slot < world_.size(); ++slot) {
        if (world_.kind(slot) != ObjectKind::OpenHouse || world_.owner(slot) != kNoPlayer ||
            (world_.flags(slot) & (kHidden | kUnplaced)) || !same_command_name(world_.name(slot), "shop"))
            continue;
        const auto id = world_.id(slot);
        if (!fire_.destroyed(id) && !fire_.is_burning(id)) shops.push_back(id);
    }
    while (!shops.empty()) {
        const auto shop = draw(shops, freeplay_.rng);
        const auto door = door_point(shop, model::DoorUse::None, {}, true, 0);
        const auto outside = door_point(shop, model::DoorUse::None, {}, true, 60);
        if (!door || !outside || !unit(shop)->has_ground_entrance()) continue;

        bool occupied = false;
        std::vector<ObjectId> people;
        for (const auto& m : world_.movers()) {
            if (m.house != shop) continue;
            occupied = true;
            if (!freeplay_.reserved_for_rescue(m.id) && event_civilian(m.id, shop)) people.push_back(m.id);
        }
        // The base map has empty shop floors. Until indoor pedestrians are simulated,
        // stage a pair from the map's pedestrian traffic only in a completely empty shop.
        if (!occupied) {
            if (!nearest_event_path(*door, "escapepath", kMapRange)) continue;
            std::vector<const model::MapSpawnChoice*> choices;
            for (const auto& spawner : spawners_) {
                if (!spawner.enabled || spawner.vehicles || spawner.made) continue;
                for (const auto& choice : spawner.choices) choices.push_back(&choice);
            }
            if (choices.empty()) continue;
            const Vec3 front = (*outside - *door) * (1.f / 60);
            for (float offset : {-30.f, 30.f}) {
                const auto& prototype = choices[rng_index(freeplay_.rng, choices.size())]->prototype;
                const Vec3 inside = *door - front * 60 + Vec3{-front.y, front.x, 0} * offset;
                const auto id = world_.next_id();
                apply(CommandMessage{kSystemPlayer, cmd::Spawn{ObjectKind::Person, prototype, "", inside,
                                                               heading_to(inside, *outside), kNoPlayer}});
                if (!world_.exists(id)) break;
                people.push_back(id);
                apply(CommandMessage{kSystemPlayer,
                                     cmd::SetPersonBehaviour{id, cmd::BehaviourSetting::EnteredHouse,
                                                             0, false, {}, shop}});
                if (!event_civilian(id, shop)) break;
            }
            if (people.size() != 2 || !event_civilian(people.back(), shop)) {
                for (const auto id : people) apply(CommandMessage{kSystemPlayer, cmd::Remove{id}});
                continue;
            }
        }
        if (people.size() < 2) continue;
        const auto suspect = draw(people, freeplay_.rng);
        const auto victim = draw(people, freeplay_.rng);
        const Vec3 start = world_.position(world_.slot(suspect));
        const auto path = nearest_event_path(start, "escapepath", kMapRange);
        if (!path) {
            if (!occupied) {
                apply(CommandMessage{kSystemPlayer, cmd::Remove{victim}});
                apply(CommandMessage{kSystemPlayer, cmd::Remove{suspect}});
            }
            continue;
        }
        if (!occupied) {
            freeplay_.temporary_people.insert(suspect);
            freeplay_.temporary_people.insert(victim);
        }
        pos = world_.position(world_.slot(victim));
        const bool armed = rng_unit(freeplay_.rng) < parameter(def, "IsArmed", .5f) / 100;
        start_thief_escape(suspect, armed ? GangsterBehaviour::CivilArmed : GangsterBehaviour::CivilUnarmed,
                           path);

        Vec3 direction = *door - start;
        direction.z = 0;
        const float distance = length_xy(direction);
        direction = distance > 0 ? direction * (1 / distance) : (*outside - *door) * (1.f / 60);
        const float metres = std::min(parameter(def, "VictimMoveDistance", 4), 2000.f);
        const Vec3 wave_at = *door + direction * (metres * 50);
        const float delay = parameter(def, "VictimWaitTime", 5);
        const float duration = parameter(def, "VictimWaveTime", 120);
        apply(CommandMessage{kSystemPlayer, cmd::Wait{victim, delay, ActionInsert::NewList}});
        apply(CommandMessage{kSystemPlayer, cmd::LeaveHouse{victim, shop, ActionInsert::Append}});
        apply(CommandMessage{kSystemPlayer, cmd::MoveTo{victim, wave_at, ActionInsert::Append}});
        if (duration > 0) {
            apply(CommandMessage{kSystemPlayer,
                                 cmd::SwitchAnim{victim, "wavehelp", ActionInsert::Append, duration}});
        }
        apply(CommandMessage{kSystemPlayer, cmd::MoveTo{victim, *outside, ActionInsert::Append}});
        apply(CommandMessage{kSystemPlayer, cmd::EnterHouse{victim, shop, ActionInsert::Append}});
        apply(CommandMessage{kSystemPlayer, cmd::MoveTo{victim, pos, ActionInsert::Append}});
        if (!occupied) apply(CommandMessage{kSystemPlayer, cmd::DeleteOwner{victim}});
        return suspect;
    }
    return {};
}

} // namespace oe::sim
