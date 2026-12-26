// Free play railway rescue. The approach is unannounced until the path finishes.
#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <cmath>

namespace oe::sim {
namespace {
constexpr float kTrackReach = 50;
constexpr auto kTrackPose = "layingwounded03";

bool train_overlaps(const World& world, const Mover& train, Vec3 point) {
    if (train.params.mover_class != MoverClass::TrackVehicle || !train.vehicle_like() ||
        train.speed == 0 || (world.flags(train.slot) & (kHidden | kUnplaced))) return false;
    const Vec3 offset = point - world.position(train.slot);
    if (std::abs(offset.z) > 100) return false;
    const float c = std::cos(train.heading), s = std::sin(train.heading);
    return std::abs(c * offset.x + s * offset.y) <= train.params.length * .5f &&
           std::abs(c * offset.y - s * offset.x) <= train.params.width * .5f;
}
} // namespace

void Simulation::start_track_rescue(const model::FreeplayEventDef& def) {
    if (freeplay_.track) return;
    ObjectId person;
    std::uint32_t path = 0;
    std::size_t count = 0;
    for (const auto& p : persons_.all()) {
        if (freeplay_.reserved_for_rescue(p.id) || !event_civilian(p.id)) continue;
        const Vec3 pos = world_.position(world_.slot(p.id));
        const auto candidate = nearest_event_path(pos, "path_suicide_track", kTrackReach);
        if (candidate && rng_index(freeplay_.rng, ++count) == 0) {
            path = *candidate;
            person = p.id;
        }
    }
    if (!person) return;
    cmd::PathOptions options;
    options.id = path + 1;
    const auto previous = action_serial_;
    apply(CommandMessage{kSystemPlayer, cmd::FollowPath{person, paths_[path].name,
                                                        ActionInsert::NewList, options}});
    if (action_serial_ != previous) {
        freeplay_.track = FreeplayState::TrackRescue{person, path, action_serial_, def,
                                                     persons_.find(person)->behaviour};
    }
}

void Simulation::update_track_approach() {
    auto& scene = *freeplay_.track;
    const ObjectId person = scene.person;
    const auto* mover = world_.mover(person);
    const bool following = mover && !mover->actions.empty() &&
                           mover->actions.front().serial == scene.approach;
    if (!event_civilian(person) || (scene.approach && !following)) {
        if (following) apply(CommandMessage{kSystemPlayer, cmd::ClearActions{person}});
        freeplay_.track.reset();
        return;
    }
    if (scene.approach) {
        if (waits_at_crossing(*mover)) {
            scene.progress_at = -1;
            return;
        }
        if (approach_stalled(world_.position(mover->slot), scene.progress, scene.progress_at)) {
            apply(CommandMessage{kSystemPlayer, cmd::ClearActions{person}});
            freeplay_.track.reset();
        }
        return;
    }

    // The profiler's command accepts an uninjured gangster. This person poses as
    // wounded but can still be talked to or taken into custody.
    apply(CommandMessage{kSystemPlayer, cmd::SetPersonValue{person, PersonValue::Role,
                                                            static_cast<float>(PersonRole::Gangster)}});
    apply(CommandMessage{kSystemPlayer, cmd::SetPersonBehaviour{
        person, cmd::BehaviourSetting::Behaviour, static_cast<float>(GangsterBehaviour::CivilUnarmed),
        false, {}}});
    apply(CommandMessage{kSystemPlayer, cmd::SetObjectAnimation{person, cmd::AnimOp::Play, kTrackPose}});
    scene.event = announce_freeplay_event(scene.definition, person, world_.position(mover->slot));
}

void Simulation::negotiate_track_rescue(ObjectId person) {
    auto& scene = *freeplay_.track;
    if (!scene.event || scene.person != person || scene.leave_at > 0) return;
    const float chance = std::clamp(scene.definition.param_float("ChanceChangeMind", 25), 0.f, 100.f);
    if (rng_unit(freeplay_.rng) < chance / 100) {
        scene.leave_at = time() + 1;
    } else if (world_.exists(person)) {
        apply(CommandMessage{kSystemPlayer, cmd::SetObjectAnimation{person, cmd::AnimOp::Play, kTrackPose}});
    }
}

bool Simulation::track_rescue_finished(bool& success) {
    const auto& scene = *freeplay_.track;
    const auto* p = persons_.find(scene.person);
    const auto* m = world_.mover(scene.person);
    if (!p || !m || p->dead) {
        success = false;
        return true;
    }
    if (p->arrested || p->carried_by || p->led_by || m->vehicle) return true;
    const Vec3 pos = world_.position(m->slot);
    if (world_.flags(m->slot) & (kHidden | kUnplaced)) {
        success = false;
        return true;
    }
    QueryFilter filter;
    filter.kinds = kQueryVehicles;
    query_radius(world_, pos, std::max(300.f, world_.spatial().max_reach(SpatialGroup::Vehicle)),
                 filter, incident_hits_);
    if (std::ranges::any_of(incident_hits_, [&](const QueryHit& hit) {
            const auto* train = world_.mover(hit.id);
            return train && train_overlaps(world_, *train, pos);
        })) {
        apply(CommandMessage{kSystemPlayer, cmd::KillPerson{scene.person, InjuryReason::Energy}});
        success = false;
        return true;
    }
    return !p->injured && scene.leave_at > 0 && time() >= scene.leave_at;
}

void Simulation::close_track_rescue() {
    const auto& scene = *freeplay_.track;
    const auto person = scene.person;
    const auto* m = world_.mover(person);
    const auto* p = persons_.find(person);
    if (m && animation_name(m->animation) == kTrackPose)
        apply(CommandMessage{kSystemPlayer, cmd::SetObjectAnimation{person, cmd::AnimOp::Stop, {}}});
    if (p && m && !p->dead && !p->arrested && p->role == PersonRole::Gangster) {
        apply(CommandMessage{kSystemPlayer, cmd::SetPersonValue{person, PersonValue::Role,
                                                                static_cast<float>(PersonRole::Civilian)}});
        apply(CommandMessage{kSystemPlayer, cmd::SetPersonBehaviour{
            person, cmd::BehaviourSetting::Behaviour, static_cast<float>(scene.previous_behaviour), false, {}}});
        if (!p->injured && !p->carried_by && !p->led_by && !m->vehicle && scene.leave_at > 0 &&
            time() >= scene.leave_at) {
            const auto& path = paths_[scene.path];
            cmd::PathOptions options;
            options.id = scene.path + 1;
            options.direction = path.mode == 1 ? cmd::PathDirection::Forward : cmd::PathDirection::Backward;
            apply(CommandMessage{kSystemPlayer, cmd::FollowPath{person, path.name, ActionInsert::NewList, options}});
        }
    }
    freeplay_.track.reset();
}

} // namespace oe::sim
