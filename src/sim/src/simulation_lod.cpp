// Simulation level of detail: which tier each object is in and what a lower tier does
// (lod.hpp; docs/sim.md "Simulation LOD", D-117).
#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <cmath>

namespace oe::sim {

// The camera's ground focus: where its line of sight meets the ground.
static Vec3 view_focus(Vec3 eye, Vec3 forward, float ground) {
    const float drop = std::max(-forward.z, 0.2f);
    const float distance = std::max(eye.z - ground, 1.0f) / drop;
    return {eye.x + forward.x * distance, eye.y + forward.y * distance, ground};
}

void Simulation::update_lod() {
    const LodSettings& s = setup_.lod;
    // What a refresh found stays until the next one (`stats_` starts empty every tick).
    struct Publish {
        Simulation& sim;
        ~Publish() {
            LodStats& out = sim.stats_.lod;
            const LodStats& kept = sim.lod_stats_;
            out.interests = kept.interests;
            out.changes = kept.changes;
            for (std::size_t t = 0; t < kLodTierCount; ++t) {
                out.tier_count[t] = kept.tier_count[t];
                out.fire_tier_count[t] = kept.fire_tier_count[t];
            }
        }
    } publish{*this};
    LodStats& stats = lod_stats_;
    if (!s.enabled) {
        if (lod_active_) { // switched off while playing: everything is exact again
            for (Mover& m : world_.movers()) {
                m.lod = LodTier::Full;
            }
            for (PersonState& p : persons_.all_mutable()) {
                p.lod_period = 1;
            }
            lod_active_ = false;
        }
        return;
    }
    if (lod_refreshed_ != 0 && tick_ + 1 < lod_refreshed_ + std::max<std::uint32_t>(1, s.refresh_ticks)) {
        return;
    }
    lod_refreshed_ = tick_ + 1;

    // Interests: every view that has told its camera, and the units players own.
    lod_map_.clear();
    for (const auto& [player, view] : views_) {
        if (!view.reported) {
            continue;
        }
        const Vec3 focus = view_focus(view.eye, view.forward, ground_height(view.eye.x, view.eye.y));
        const float away = distance_xy(view.eye, focus) + std::max(0.0f, view.eye.z - focus.z);
        const float scale = std::max(1.0f, away * s.view_scale / std::max(1.0f, s.view_full));
        lod_map_.add({focus, s.view_full * scale, s.view_reduced * scale});
    }
    for (const Mover& m : world_.movers()) {
        if (world_.owner(m.slot) != kNoPlayer && !(world_.flags(m.slot) & kHidden)) {
            lod_map_.add_unit(world_.position(m.slot), s.unit_full, s.unit_reduced);
        }
    }
    stats.interests = static_cast<std::uint32_t>(lod_map_.size());
    lod_active_ = !lod_map_.empty();

    stats.changes = 0;
    stats.tier_count[0] = stats.tier_count[1] = stats.tier_count[2] = 0;
    for (Mover& m : world_.movers()) {
        const LodTier t =
            lod_active_ ? lod_map_.tier_at(world_.position(m.slot), m.lod, s.hysteresis) : LodTier::Full;
        if (t != m.lod) {
            // Nothing to convert: every tier keeps the same state (position, heading, speed,
            // route and its index), the lower ones only step it less exactly.
            m.lod = t;
            ++stats.changes;
        }
        ++stats.tier_count[static_cast<std::size_t>(t)];
    }
    for (PersonState& p : persons_.all_mutable()) {
        const Mover* m = world_.mover(p.id);
        p.lod_period = static_cast<std::uint8_t>(m ? s.period(m->lod) : 1);
    }
    // Fires: the tier of every active fire (hysteresis is not needed: a fire does not move, and
    // the period only changes the step it takes).
    stats.fire_tier_count[0] = stats.fire_tier_count[1] = stats.fire_tier_count[2] = 0;
    fire_.set_lod(
        [&](Vec3 at) -> FireSystem::LodStep {
            const LodTier t = lod_active_ ? lod_map_.tier_at(at) : LodTier::Full;
            ++stats.fire_tier_count[static_cast<std::size_t>(t)];
            return {s.fire_period(t), t == LodTier::Coarse};
        },
        lod_active_ ? s.fire_spread_cycles : 1);
}

// Whether a mover of a lower tier may take longer steps: only while it does nothing but move.
// Anything else (treating, fighting, working a ladder or a hose, a scripted command) is exact,
// and so is a unit in the air, chased, held up by a policeman or carrying.
bool Simulation::lod_steppable(const Mover& m) const {
    if (m.vehicle_like() || m.actions.empty() || m.chasing || m.halted_time > 0 || m.loaded_on || m.vehicle ||
        m.pulling || m.linked) {
        return false;
    }
    switch (m.actions.front().type) {
    case Action::Type::Move:
    case Action::Type::FollowPath:
    case Action::Type::Wait:
    case Action::Type::ReturnToBase:
        return true;
    default:
        return false;
    }
}

void Simulation::step_mover(Mover& m) {
    if (!lod_active_ || m.lod == LodTier::Full || !lod_steppable(m)) {
        update(m);
        return;
    }
    const std::uint32_t period = setup_.lod.period(m.lod);
    if (period > 1 && (tick_ + m.id.value) % period != 0) {
        ++stats_.lod.skipped;
        return;
    }
    // The step covers every tick since the last one (a mover that arrived on a skipped tick
    // waits at most one period to be told).
    dt_ = base_dt_ * static_cast<float>(period);
    update(m);
    dt_ = base_dt_;
}

} // namespace oe::sim
