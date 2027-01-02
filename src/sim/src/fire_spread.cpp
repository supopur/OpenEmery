#include "fire_internal.hpp"
#include "oe/sim/weather.hpp"
#include "oe/sim/world.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace oe::sim {

using fire_detail::transform;

// --- Spread & spatial grid ------------------------------------------------------

void FireSystem::remove_dead(const World& world) {
    bool removed = false;
    for (std::uint32_t i = 0; i < ids_.size();) {
        if (!owners_[i] || world.exists(owners_[i])) {
            ++i;
            continue;
        }
        removed = true;
        const std::uint32_t last = static_cast<std::uint32_t>(ids_.size()) - 1;
        index_.erase(ids_[i]);
        if (i != last) {
            ids_[i] = ids_[last];
            owners_[i] = owners_[last];
            names_[i] = std::move(names_[last]);
            effect_index_[i] = effect_index_[last];
            large_[i] = large_[last];
            local_[i] = local_[last];
            pos_[i] = pos_[last];
            inner_[i] = inner_[last];
            outer_[i] = outer_[last];
            material_[i] = material_[last];
            class_[i] = class_[last];
            declared_class_[i] = declared_class_[last];
            class_override_[i] = class_override_[last];
            class_from_script_[i] = class_from_script_[last];
            category_[i] = category_[last];
            flags_[i] = flags_[last];
            q_[i] = q_[last];
            peak_[i] = peak_[last];
            fuel_[i] = fuel_[last];
            start_fuel_[i] = start_fuel_[last];
            model_radius_[i] = model_radius_[last];
            ignition_dose_[i] = ignition_dose_[last];
            residual_heat_[i] = residual_heat_[last];
            since_cooled_[i] = since_cooled_[last];
            wetted_[i] = wetted_[last];
            foam_blanket_[i] = foam_blanket_[last];
            bleve_[i] = bleve_[last];
            gas_cloud_[i] = gas_cloud_[last];
            metal_water_[i] = metal_water_[last];
            received_[i] = received_[last];
            smoke_in_[i] = smoke_in_[last];
            smoke_[i] = smoke_[last];
            suppr_tick_[i] = suppr_tick_[last];
            cool_suppr_tick_[i] = cool_suppr_tick_[last];
            cool_flow_tick_[i] = cool_flow_tick_[last];
            live_[i] = live_[last];
            flashover_done_[i] = flashover_done_[last];
            valve_closing_[i] = valve_closing_[last];
            index_[ids_[i]] = i;
        }
        ids_.pop_back();
        owners_.pop_back();
        names_.pop_back();
        effect_index_.pop_back();
        large_.pop_back();
        local_.pop_back();
        pos_.pop_back();
        inner_.pop_back();
        outer_.pop_back();
        material_.pop_back();
        class_.pop_back();
        declared_class_.pop_back();
        class_override_.pop_back();
        class_from_script_.pop_back();
        category_.pop_back();
        flags_.pop_back();
        q_.pop_back();
        peak_.pop_back();
        fuel_.pop_back();
        start_fuel_.pop_back();
        model_radius_.pop_back();
        ignition_dose_.pop_back();
        residual_heat_.pop_back();
        since_cooled_.pop_back();
        wetted_.pop_back();
        foam_blanket_.pop_back();
        bleve_.pop_back();
        gas_cloud_.pop_back();
        metal_water_.pop_back();
        received_.pop_back();
        smoke_in_.pop_back();
        smoke_.pop_back();
        suppr_tick_.pop_back();
        cool_suppr_tick_.pop_back();
        cool_flow_tick_.pop_back();
        live_.pop_back();
        flashover_done_.pop_back();
        valve_closing_.pop_back();
    }
    if (!removed) {
        return;
    }
    // Fires were renumbered: what the LOD kept per fire index is no longer right (it is set
    // again at the next refresh, and the far sources send afresh within a few passes).
    lod_period_.clear();
    lod_far_.clear();
    for (auto& v : far_received_) {
        std::fill(v.begin(), v.end(), 0.0f);
    }
    for (auto& v : far_smoke_) {
        std::fill(v.begin(), v.end(), 0.0f);
    }
    for (auto& v : far_touched_) {
        v.clear();
    }
    for (std::uint32_t k = 0; k < objects_.size();) {
        if (world.exists(objects_[k].id)) {
            ++k;
            continue;
        }
        object_index_.erase(objects_[k].id);
        if (k + 1 != objects_.size()) {
            objects_[k] = std::move(objects_.back());
            object_index_[objects_[k].id] = k;
        }
        objects_.pop_back();
    }
    std::erase_if(touched_, [&](ObjectId id) { return !object_index_.contains(id); });
    active_.clear();
    heated_.clear();
    for (std::uint32_t i = 0; i < ids_.size(); ++i) {
        if (flags_[i] & kListed) {
            active_.push_back(i);
        }
        if (received_[i] > 0.0f || smoke_in_[i] > 0.0f) {
            heated_.push_back(i);
        }
    }
    static_dirty_ = true;
}

// A script can move an initially static scene prop. Its fire children must leave the
// staging area immediately, even when Burn follows SetPosition in the same tick.
void FireSystem::relocate(const World& world, ObjectId object_id) {
    const auto slot = world.slot(object_id);
    if (slot == World::kNoSlot) return;
    visit_fires(object_id, [&](std::uint32_t i) {
        if (!(flags_[i] & kMovable)) static_dirty_ = true;
        flags_[i] |= kMovable;
        pos_[i] = transform(world.rotation(slot), local_[i], world.position(slot));
        received_[i] = smoke_in_[i] = 0;
        if (i < received_next_.size()) received_next_[i] = smoke_next_[i] = 0;
        for (auto& v : far_received_) if (i < v.size()) v[i] = 0;
        for (auto& v : far_smoke_) if (i < v.size()) v[i] = 0;
    });
}

void FireSystem::rebuild_cells(const World& world) {
    const float cell = std::max(64.0f, params_.grid_cell);
    auto key_of = [&](Vec3 p) { return cell_key(cell_coord(p.x, cell), cell_coord(p.y, cell)); };
    if (static_dirty_ || cell != cells_size_) {
        static_cells_.clear();
        for (std::uint32_t i = 0; i < ids_.size(); ++i) {
            if (!(flags_[i] & kMovable)) {
                static_cells_.emplace_back(key_of(pos_[i]), i);
            }
        }
        std::sort(static_cells_.begin(), static_cells_.end());
        static_dirty_ = false;
        cells_size_ = cell;
    }
    moving_cells_.clear();
    for (std::uint32_t i = 0; i < ids_.size(); ++i) {
        if (!(flags_[i] & kMovable)) {
            continue;
        }
        const std::uint32_t s = world.slot(owners_[i]);
        if (s != World::kNoSlot) {
            pos_[i] = transform(world.rotation(s), local_[i], world.position(s));
        }
        moving_cells_.emplace_back(key_of(pos_[i]), i);
    }
    std::sort(moving_cells_.begin(), moving_cells_.end());
}

void FireSystem::spread(const World& world, float dt) {
    if (spread_phase_ == 0) {
        remove_dead(world);
        rebuild_cells(world);
        spread_slices_ = static_cast<std::uint32_t>(
            std::clamp(std::lround(params_.spread_interval / std::max(dt, 1e-4f)), 1L, 64L));
        pairs_next_ = 0;
        // This pass renews what one group of far sources sends (docs/sim.md "Simulation LOD").
        if (far_cycles_ > 1) {
            far_received_.resize(far_cycles_);
            far_smoke_.resize(far_cycles_);
            far_touched_.resize(far_cycles_);
            const std::size_t g = spread_cycle_ % far_cycles_;
            for (const std::uint32_t t : far_touched_[g]) {
                if (t < far_received_[g].size()) {
                    far_received_[g][t] = 0.0f;
                    far_smoke_[g][t] = 0.0f;
                }
            }
            far_touched_[g].clear();
        }
    }
    received_next_.resize(ids_.size(), 0.0f);
    smoke_next_.resize(ids_.size(), 0.0f);
    const bool far_on = far_cycles_ > 1 && far_received_.size() == far_cycles_;
    const std::size_t far_group = far_on ? spread_cycle_ % far_cycles_ : 0;
    if (far_on) {
        far_received_[far_group].resize(ids_.size(), 0.0f);
        far_smoke_[far_group].resize(ids_.size(), 0.0f);
    }

    const float cell = cells_size_;
    const float mpu = std::max(1e-4f, params_.metres_per_unit);
    const float wind_kmh = wind_speed_ * 3.6f;
    const float wind_max = 1.0f + params_.wind_spread * wind_kmh;
    const std::uint32_t slices = spread_slices_;
    const std::uint32_t phase = original_ ? (spread_phase_ + 1) % slices : spread_phase_;
    std::uint32_t pairs = 0;

    // Mods keep future incident props hidden together. They cannot exchange heat there.
    const auto staged = [&](std::uint32_t i) {
        if (!owners_[i]) return false;
        const auto slot = world.slot(owners_[i]);
        return slot == World::kNoSlot || (world.flags(slot) & (kHidden | kUnplaced)) != 0;
    };
    for (const std::uint32_t s : active_) {
        if (!(flags_[s] & kBurning) || s % slices != phase || s >= received_next_.size() || staged(s)) {
            continue;
        }
        // A far source (LOD) sends once in far_cycles_ passes, to the buffer of its group.
        const bool far = far_on && s < lod_far_.size() && lod_far_[s];
        if (far && (s / slices) % far_cycles_ != far_group) {
            continue;
        }
        const float q_kw = q_[s] * 1000.0f;
        if (q_kw <= 0.0f) {
            continue;
        }
        const CategoryParams& cp = params_.categories[static_cast<std::size_t>(category_[s])];
        const float q_rad_k = params_.radiated_fraction * q_kw / (4.0f * kPi);
        const float r_rad_m = std::sqrt(std::max(0.0f, q_rad_k * wind_max / std::max(0.01f, params_.min_flux)));
        const float r_rad_wu = std::max(inner_[s], r_rad_m / mpu + max_inner_ * params_.target_extent);

        const float soot_g_s = cp.soot_yield * q_kw / std::max(1.0f, params_.heat_of_combustion);
        const float soot_tox = soot_g_s * cp.toxicity;
        float r_smoke_wu = 0.0f;
        if (soot_tox > 0.0f) {
            const float base_v = (flags_[s] & kInside) ? params_.smoke_dilution_inside : params_.smoke_dilution_outside;
            const float spread_v = (flags_[s] & kInside) ? params_.smoke_inside_spread : params_.smoke_plume_spread;
            const float max_v = params_.smoke_extinction_per_soot * soot_tox * wind_max /
                                std::max(1e-4f, params_.smoke_min_toxic_k);
            if (max_v > base_v) {
                r_smoke_wu = std::sqrt((max_v - base_v) / std::max(0.01f, spread_v)) / mpu;
            }
        }
        // The grid stores centres. A large receiving point can overlap the range at its edge.
        const float reach = original_ ? std::min(max_inner_ + outer_[s], 50000.0f) : 0.0f;
        const float search = std::max({r_rad_wu, r_smoke_wu, reach});

        const Vec3 at = pos_[s];
        const auto x0 = cell_coord(at.x - search, cell), x1 = cell_coord(at.x + search, cell);
        const auto y0 = cell_coord(at.y - search, cell), y1 = cell_coord(at.y + search, cell);
        const bool s_inside = (flags_[s] & kInside) != 0;
        const float flame_r_m = std::max(0.2f, inner_[s] * mpu);
        const float q_frac = peak_[s] > 0.0f ? std::clamp(q_[s] / peak_[s], 0.0f, 2.0f) : 1.0f;

        auto visit = [&](std::uint32_t t) {
            if (t == s || t >= received_next_.size() || staged(t)) {
                return;
            }
            ++pairs;
            const float dx = pos_[t].x - at.x, dy = pos_[t].y - at.y, dz = pos_[t].z - at.z;
            const float d_wu = std::sqrt(dx * dx + dy * dy + dz * dz);
            const float d_m = d_wu * mpu;
            const float d_eff_m = std::max(0.0f, d_m - params_.target_extent * (inner_[t] * mpu));

            const bool t_inside = (flags_[t] & kInside) != 0;
            const bool same_owner = owners_[s] && owners_[s] == owners_[t];
            float wall = 1.0f;
            if (s_inside != t_inside) {
                wall = params_.wall_factor;
            } else if (s_inside && !same_owner) {
                wall = params_.wall_factor * params_.wall_factor;
            }

            float w = 1.0f;
            if (wind_kmh > 0.0f && !(s_inside && t_inside && same_owner)) {
                const float dxy = std::sqrt(dx * dx + dy * dy);
                if (dxy > 1.0f) {
                    const float cos_t = (wind_dir_.x * dx + wind_dir_.y * dy) / dxy;
                    w = std::max(params_.wind_min_factor, 1.0f + params_.wind_spread * wind_kmh * cos_t);
                }
            }

            const float r_m = std::max(flame_r_m, d_eff_m);
            float flux = q_rad_k / (r_m * r_m);
            const bool touch = same_owner ? (d_wu <= inner_[s] + inner_[t]) : (d_wu <= inner_[s]);
            if (touch) {
                flux = std::max(flux, params_.flame_contact_flux * q_frac);
            }
            flux *= wall * w;
            if (wet_weather_ && !(flags_[t] & (kInside | kPersonFire))) { // rain slows what burns in the open
                flux *= std::max(0.0f, 1.0f - params_.rain_spread_slow * rain_exposure(pos_[t].x, pos_[t].y));
            }
            if (flux < params_.min_flux) {
                flux = 0.0f;
            }

            const auto original_falloff = [&] {
                const float f = std::clamp(1.0f - (d_wu - inner_[t]) / std::max(1.0f, outer_[s]), 0.0f, 1.0f);
                return f * f;
            };
            if (original_ && (flags_[t] & kPersonFire)) {
                // The person damage model consumes radiant flux, but the fire point's
                // authored range still bounds its reach. Preserve direct flame contact.
                if (!touch) flux *= original_falloff();
            } else if (original_point(t)) {
                // Heat is in material temperature units per second, with squared falloff.
                flux = temperature_of(s) * original_falloff();
                // Keep interior heat within the owning structure. Smoke is
                // evaluated separately below, including for nearby people.
                if (!same_owner && (s_inside || t_inside) && owners_[s] && owners_[t]) {
                    const auto ordinary = [&](ObjectId id) {
                        const auto* o = object(id);
                        return o && o->kind != ObjectKind::Person && o->kind != ObjectKind::Vehicle;
                    };
                    if (ordinary(owners_[s]) && ordinary(owners_[t])) flux = 0;
                }
            } else if (original_ && flux > 0 && (flags_[t] & kOwnFire) &&
                       !(flags_[t] & (kBurning | kBurntOut | kDisabled))) {
                const auto& body = materials_[material_[t]];
                const auto& target = params_.categories[static_cast<std::size_t>(category_[t])];
                if (body.duration == 1 && body.heat_resistance > 0 && flux > target.critical_flux &&
                    world.kind(world.slot(owners_[t])) == ObjectKind::Vehicle) {
                    // One-second bodies use physical ignition. Compare heatres with incoming
                    // heat in material units, not kW/m^2. Inferred: attenuate only the excess
                    // flux, bounded by the material ratio limit so strong heat can still ignite.
                    const float heat = temperature_of(s) * original_falloff();
                    const float resisted = body.heat_resistance / (heat + body.heat_resistance);
                    const float floor = 1.0f / std::max(1.0f, params_.mod_ratio_max);
                    flux = std::lerp(flux, target.critical_flux, resisted * (1.0f - floor));
                }
            }
            float k_tox = 0.0f;
            if ((flags_[t] & kPersonFire) && soot_tox > 0.0f) {
                const float base_v = s_inside ? params_.smoke_dilution_inside : params_.smoke_dilution_outside;
                const float spread_v = s_inside ? params_.smoke_inside_spread : params_.smoke_plume_spread;
                const float v_dot = base_v + spread_v * d_m * d_m;
                k_tox = (params_.smoke_extinction_per_soot * soot_tox / std::max(0.1f, v_dot)) * wall * w;
                if (k_tox < params_.smoke_min_toxic_k) {
                    k_tox = 0.0f;
                }
            }

            if (flux <= 0.0f && k_tox <= 0.0f) {
                return;
            }
            if (far) {
                auto& fr = far_received_[far_group];
                auto& fs = far_smoke_[far_group];
                if (fr[t] == 0.0f && fs[t] == 0.0f) {
                    far_touched_[far_group].push_back(t);
                }
                fr[t] += flux;
                fs[t] += k_tox;
                return;
            }
            if (received_next_[t] == 0.0f && smoke_next_[t] == 0.0f) {
                heated_next_.push_back(t);
            }
            received_next_[t] += flux;
            smoke_next_[t] += k_tox;
        };

        for (std::int32_t cx = x0; cx <= x1; ++cx) {
            for (std::int32_t cy = y0; cy <= y1; ++cy) {
                const std::uint64_t key = cell_key(cx, cy);
                for (const auto* cells : {&static_cells_, &moving_cells_}) {
                    auto it = std::lower_bound(cells->begin(), cells->end(),
                                               std::pair<std::uint64_t, std::uint32_t>{key, 0});
                    for (; it != cells->end() && it->first == key; ++it) {
                        visit(it->second);
                    }
                }
            }
        }
    }
    pairs_next_ += pairs;
    if (++spread_phase_ < slices) {
        return;
    }
    spread_phase_ = 0;
    for (const std::uint32_t i : heated_) {
        if (i < ids_.size()) {
            received_[i] = 0.0f;
            smoke_in_[i] = 0.0f;
        }
    }
    for (const std::uint32_t t : heated_next_) {
        received_[t] = received_next_[t];
        smoke_in_[t] = smoke_next_[t];
        received_next_[t] = 0.0f;
        smoke_next_[t] = 0.0f;
        list(t);
    }
    heated_.swap(heated_next_);
    heated_next_.clear();
    // What the far sources sent, in their last turns, still counts.
    if (far_on) {
        for (std::size_t g = 0; g < far_cycles_; ++g) {
            for (const std::uint32_t t : far_touched_[g]) {
                if (t >= ids_.size() || t >= far_received_[g].size()) {
                    continue;
                }
                const float r = far_received_[g][t], k = far_smoke_[g][t];
                if (r == 0.0f && k == 0.0f) {
                    continue;
                }
                if (received_[t] == 0.0f && smoke_in_[t] == 0.0f) {
                    heated_.push_back(t);
                }
                received_[t] += r;
                smoke_in_[t] += k;
                list(t);
            }
        }
    }
    ++spread_cycle_;
    stats_.spread_pairs = pairs_next_;
}

} // namespace oe::sim
