#include "fire_internal.hpp"
#include "oe/sim/weather.hpp"
#include "oe/sim/world.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace oe::sim {

using fire_detail::distance3;
using fire_detail::lower_char;

namespace {

bool equal_ci(std::string_view a, std::string_view b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return lower_char(x) == lower_char(y); });
}

} // namespace

// --- Queries --------------------------------------------------------------------

bool FireSystem::has_fire(ObjectId id) const {
    const ObjectFire* o = object(id);
    return o && (o->own || !o->children.empty());
}

bool FireSystem::is_smouldering(ObjectId id) const {
    return any_fire(id, [&](std::uint32_t i) {
        return !(flags_[i] & (kBurning | kBurntOut | kDisabled)) &&
               residual_heat_[i] > params_.reignite_residual_heat;
    });
}

bool FireSystem::needs_extinguish(ObjectId object_id, FireId fire, bool agent_cools) const {
    auto needs_one = [&](std::uint32_t i) {
        if (flags_[i] & (kBurntOut | kDisabled)) {
            return false;
        }
        if (flags_[i] & kBurning) {
            return true;
        }
        if (!agent_cools) {
            return false;
        }
        return residual_heat_[i] > params_.reignite_residual_heat * 0.8f || bleve_[i] > 0.0f;
    };
    if (fire) {
        const std::uint32_t i = index_of(fire);
        return i != kNone && needs_one(i);
    }
    return any_fire(object_id, needs_one);
}

bool FireSystem::is_burning(ObjectId id) const {
    return any_fire(id, [&](std::uint32_t i) { return (flags_[i] & kBurning) != 0; });
}

bool FireSystem::is_burning_inside(ObjectId id) const {
    return any_fire(id, [&](std::uint32_t i) { return (flags_[i] & kBurning) && (flags_[i] & kInside); });
}

bool FireSystem::is_burning_outside(ObjectId id) const {
    return any_fire(id, [&](std::uint32_t i) { return (flags_[i] & kBurning) && !(flags_[i] & kInside); });
}

bool FireSystem::is_completely_burning(ObjectId id) const {
    bool all = true, any = false;
    visit_fires(id, [&](std::uint32_t i) {
        any = true;
        all = all && (flags_[i] & kBurning);
    });
    return any && all;
}

BurnStatus FireSystem::burn_status(ObjectId id) const {
    const ObjectFire* o = object(id);
    return o ? o->status : BurnStatus::Normal;
}

float FireSystem::burn_amount(ObjectId id) const {
    const ObjectFire* o = object(id);
    return o ? o->burnt : 0.0f;
}

std::size_t FireSystem::num_fire_children(ObjectId id) const {
    const ObjectFire* o = object(id);
    return o ? o->children.size() : 0;
}

std::size_t FireSystem::num_active_fire_children(ObjectId id) const {
    const ObjectFire* o = object(id);
    std::size_t n = 0;
    if (o) {
        for (const FireId c : o->children) {
            const std::uint32_t i = index_of(c);
            n += i != kNone && !(flags_[i] & kDisabled) ? 1 : 0;
        }
    }
    return n;
}

FireId FireSystem::fire_child(ObjectId id, std::size_t index) const {
    const ObjectFire* o = object(id);
    return o && index < o->children.size() ? o->children[index] : kNoFire;
}

FireId FireSystem::fire_child(ObjectId id, std::string_view name) const {
    const ObjectFire* o = object(id);
    if (!o) {
        return kNoFire;
    }
    for (const FireId c : o->children) {
        if (const std::uint32_t i = index_of(c); i != kNone && equal_ci(names_[i], name)) {
            return c;
        }
    }
    return kNoFire;
}

FireId FireSystem::own_fire(ObjectId id) const {
    const ObjectFire* o = object(id);
    return o ? o->own : kNoFire;
}

std::optional<FireSystem::FireInfo> FireSystem::fire(FireId id) const {
    const std::uint32_t i = index_of(id);
    if (i == kNone) {
        return std::nullopt;
    }
    FireInfo out;
    out.id = id;
    out.object = owners_[i];
    out.name = names_[i];
    out.position = pos_[i];
    out.fire_class = class_[i];
    out.declared_class = declared_class_[i];
    out.category = category_[i];
    out.material = materials_[material_[i]].name;
    out.heat_release = q_[i];
    out.peak = peak_[i];
    out.fuel_mj = fuel_[i];
    out.start_fuel_mj = start_fuel_[i];
    out.fuel = start_fuel_[i] > 0.0f ? std::clamp(fuel_[i] / start_fuel_[i], 0.0f, 1.0f) : 0.0f;
    out.ignition_dose = ignition_dose_[i];
    out.ignition_energy = ignition_energy_of(i);
    out.residual_heat = residual_heat_[i];
    out.temperature = temperature_of(i);
    out.max_temperature = max_temp_of(i);
    out.intensity = peak_[i] > 0.0f ? std::clamp(q_[i] / peak_[i], 0.0f, 1.0f) : 0.0f;
    out.smoke = smoke_[i];
    out.inner_radius = inner_[i];
    out.outer_radius = outer_[i];
    out.burning = (flags_[i] & kBurning) != 0;
    out.burnt_out = (flags_[i] & kBurntOut) != 0;
    out.inside = (flags_[i] & kInside) != 0;
    out.active = (flags_[i] & kDisabled) == 0;
    out.live = live_[i] != 0;
    return out;
}

FireId FireSystem::map_fire(std::string_view name) const {
    for (std::uint32_t i = 0; i < ids_.size(); ++i) {
        if (!owners_[i] && equal_ci(names_[i], name)) {
            return ids_[i];
        }
    }
    return kNoFire;
}

std::vector<FireId> FireSystem::map_fires() const {
    std::vector<FireId> out;
    for (std::uint32_t i = 0; i < ids_.size(); ++i) {
        if (!owners_[i]) {
            out.push_back(ids_[i]);
        }
    }
    return out;
}

std::size_t FireSystem::num_burning_objects() const {
    std::size_t n = 0;
    for (const ObjectFire& o : objects_) {
        n += is_burning(o.id) ? 1 : 0;
    }
    return n;
}

void FireSystem::burning_objects(std::vector<ObjectId>& out) const {
    out.clear();
    for (const ObjectFire& o : objects_) {
        if (is_burning(o.id)) {
            out.push_back(o.id);
        }
    }
}

float FireSystem::energy(ObjectId id) const {
    const ObjectFire* o = object(id);
    return o ? o->energy : 0.0f;
}

float FireSystem::max_energy(ObjectId id) const {
    const ObjectFire* o = object(id);
    return o ? o->max_energy : 0.0f;
}

float FireSystem::life(ObjectId id) const {
    const ObjectFire* o = object(id);
    return o ? o->life : 0.0f;
}

float FireSystem::max_life(ObjectId id) const {
    const ObjectFire* o = object(id);
    return o ? o->max_life : 0.0f;
}

bool FireSystem::injured(ObjectId id) const {
    const ObjectFire* o = object(id);
    return o && o->injured;
}

bool FireSystem::is_smoking(ObjectId id) const {
    const ObjectFire* o = object(id);
    return o && (o->smoking || is_burning(id));
}

float FireSystem::smoke_level_duration(ObjectId id) const {
    const ObjectFire* o = object(id);
    return o ? o->smoke_level_duration : 0.0f;
}

float FireSystem::temperature(ObjectId id) const {
    float t = 0.0f;
    visit_fires(id, [&](std::uint32_t i) { t = std::max(t, temperature_of(i)); });
    return t;
}

float FireSystem::heat_release(ObjectId id) const {
    float q = 0.0f;
    visit_fires(id, [&](std::uint32_t i) { q += q_[i]; });
    return q;
}

float FireSystem::ignition_dose(ObjectId id) const {
    float r = 0.0f;
    visit_fires(id, [&](std::uint32_t i) {
        const float e = ignition_energy_of(i);
        if (e > 0.0f) {
            r = std::max(r, std::clamp(ignition_dose_[i] / e, 0.0f, 1.0f));
        }
    });
    return r;
}

float FireSystem::radiant_flux(Vec3 point) const {
    float flux = 0;
    for (auto i : active_) {
        if (!(flags_[i] & kBurning) || q_[i] <= 0) continue;
        const float radius = std::max(0.1f, distance3(point, pos_[i]) * params_.metres_per_unit);
        flux += params_.radiated_fraction * q_[i] * 1000 / (4 * kPi * radius * radius);
        if (flux > params_.person_heat_dose_threshold) break;
    }
    return flux;
}

FireId FireSystem::sweep_target(ObjectId object_id, std::uint64_t pass) const {
    // Visit this object's fire children only. Reverse at each end of the sweep.
    std::size_t count = 0;
    visit_fires(object_id, [&](auto i) { if (flags_[i] & kBurning) ++count; });
    if (!count) return {};
    const auto period = count == 1 ? 1 : (count - 1) * 2;
    const auto step = pass % period;
    const auto wanted = std::min(step, period - step);
    FireId target{};
    std::size_t index = 0;
    visit_fires(object_id, [&](auto i) {
        if ((flags_[i] & kBurning) && index++ == wanted) target = ids_[i];
    });
    return target;
}

float FireSystem::smoke_at(Vec3 p) const {
    float total = 0.0f;
    const float mpu = std::max(1e-4f, params_.metres_per_unit);
    const float wind_kmh = wind_speed_ * 3.6f;
    for (const std::uint32_t s : active_) {
        if (!(flags_[s] & kBurning) || q_[s] <= 0.0f) {
            continue;
        }
        const CategoryParams& cp = params_.categories[static_cast<std::size_t>(category_[s])];
        const float soot_g_s = cp.soot_yield * (q_[s] * 1000.0f) / std::max(1.0f, params_.heat_of_combustion);
        const float soot_tox = soot_g_s * cp.toxicity;
        if (soot_tox <= 0.0f) {
            continue;
        }
        const float dx = p.x - pos_[s].x, dy = p.y - pos_[s].y, dz = p.z - pos_[s].z;
        const float d_m = std::sqrt(dx * dx + dy * dy + dz * dz) * mpu;
        const bool s_inside = (flags_[s] & kInside) != 0;
        const float base_v = s_inside ? params_.smoke_dilution_inside : params_.smoke_dilution_outside;
        const float spread_v = s_inside ? params_.smoke_inside_spread : params_.smoke_plume_spread;
        const float v_dot = base_v + spread_v * d_m * d_m;
        float w = 1.0f;
        if (wind_kmh > 0.0f) {
            const float dxy = std::sqrt(dx * dx + dy * dy);
            if (dxy > 1.0f) {
                const float cos_t = (wind_dir_.x * dx + wind_dir_.y * dy) / dxy;
                w = std::max(params_.wind_min_factor, 1.0f + params_.wind_spread * wind_kmh * cos_t);
            }
        }
        const float wall = s_inside ? params_.wall_factor : 1.0f;
        total += (params_.smoke_extinction_per_soot * soot_tox / std::max(0.1f, v_dot)) * wall * w;
    }
    return total;
}

float FireSystem::intensity(ObjectId id) const {
    float m = 0.0f;
    visit_fires(id, [&](std::uint32_t i) {
        if ((flags_[i] & kBurning) && peak_[i] > 0.0f) {
            m = std::max(m, std::clamp(q_[i] / peak_[i], 0.0f, 1.0f));
        }
    });
    return m;
}

float FireSystem::fuel(ObjectId id) const {
    float f = 0.0f, sf = 0.0f;
    visit_fires(id, [&](std::uint32_t i) {
        f += fuel_[i];
        sf += start_fuel_[i];
    });
    return sf > 0.0f ? std::clamp(f / sf, 0.0f, 1.0f) : 0.0f;
}

FireClass FireSystem::fire_class(ObjectId id) const {
    FireClass c = FireClass::Solid;
    bool set = false;
    visit_fires(id, [&](std::uint32_t i) {
        if (!set || (flags_[i] & kBurning)) {
            c = class_[i];
            set = true;
        }
    });
    return c;
}

FireCategory FireSystem::category(ObjectId id) const {
    FireCategory c = FireCategory::Standard;
    bool set = false;
    visit_fires(id, [&](std::uint32_t i) {
        if (!set || (flags_[i] & kBurning)) {
            c = category_[i];
            set = true;
        }
    });
    return c;
}

bool FireSystem::is_live(ObjectId id) const {
    return any_fire(id, [&](std::uint32_t i) { return live_[i] != 0; });
}

bool FireSystem::destroyed(ObjectId id) const {
    const auto* o = object(id);
    return o && o->destroyed;
}

bool FireSystem::exploded(ObjectId id) const {
    const ObjectFire* o = object(id);
    return o && o->exploded;
}

float FireSystem::heat_dose(ObjectId id) const {
    const ObjectFire* o = object(id);
    return o ? o->heat_dose : 0.0f;
}

float FireSystem::smoke_fed(ObjectId id) const {
    const ObjectFire* o = object(id);
    return o ? o->smoke_fed : 0.0f;
}

void FireSystem::write_emitters(std::vector<FireEmitter>& out) const {
    out.clear();
    for (const std::uint32_t i : active_) {
        const bool burning = (flags_[i] & kBurning) != 0;
        const bool has_smoke = smoke_[i] > 0.01f;
        const ObjectFire* o = owners_[i] ? object(owners_[i]) : nullptr;
        const bool vehicle_smoking =
            o && o->kind == ObjectKind::Vehicle && (flags_[i] & kOwnFire) && o->smoking;
        if (!burning && !has_smoke && !vehicle_smoking) {
            continue;
        }
        const float inten = burning && peak_[i] > 0.0f ? std::clamp(q_[i] / peak_[i], 0.0f, 1.0f) : 0.0f;
        const float sm = vehicle_smoking ? std::max(smoke_[i], 0.5f) : smoke_[i];
        out.push_back(FireEmitter{
            ids_[i],
            owners_[i],
            pos_[i],
            inner_[i],
            inten,
            sm,
            q_[i],
            class_[i],
            category_[i],
            (flags_[i] & kInside) != 0,
            effect_index_[i],
            original_point(i) ? large_[i] != 0 : inten >= 0.9f,
        });
    }
}

void FireSystem::write_burn_amounts(std::vector<BurnAmount>& out) const {
    out.clear();
    for (const ObjectFire& o : objects_) {
        if (o.burnt > 0.0f || o.status != BurnStatus::Normal) {
            out.push_back(BurnAmount{o.id, o.burnt, o.status});
        }
    }
}

void FireSystem::write_ignition_progress(std::vector<IgnitionProgress>& out) const {
    out.clear();
    for (const std::uint32_t i : active_) {
        if (!(flags_[i] & (kBurning | kBurntOut | kDisabled)) && ignition_dose_[i] > 1e-4f) {
            const float ign = ignition_energy_of(i);
            if (ign > 0.0f) {
                out.push_back(IgnitionProgress{
                    ids_[i],
                    owners_[i],
                    pos_[i],
                    std::clamp(ignition_dose_[i] / ign, 0.0f, 1.0f),
                });
            }
        }
    }
}

bool FireSystem::set_param(std::string_view name, float value) {
    if (!params_.set(name, value)) {
        return false;
    }
    if (name.starts_with("cat.")) {
        const std::size_t dot = name.find('.', 4);
        if (dot != std::string_view::npos) {
            const std::string_view cat_name = name.substr(4, dot - 4);
            const std::string_view field = name.substr(dot + 1);
            const bool is_peak = field == "peak_mw";
            const bool is_fuel = field == "fuel_mj";
            if (is_peak || is_fuel) {
                for (std::size_t c = 0; c < kFireCategoryCount; ++c) {
                    const auto cat = static_cast<FireCategory>(c);
                    if (model::fire_category_name(cat) == cat_name) {
                        const CategoryParams& cp = params_.categories[c];
                        for (std::size_t i = 0; i < ids_.size(); ++i) {
                            if (category_[i] != cat) {
                                continue;
                            }
                            if (is_peak) {
                                peak_[i] = std::max(0.01f, cp.peak_mw);
                            }
                            if (is_fuel) {
                                const float frac =
                                    start_fuel_[i] > 0.0f ? std::clamp(fuel_[i] / start_fuel_[i], 0.0f, 1.0f) : 1.0f;
                                start_fuel_[i] = fuel_load(static_cast<std::uint32_t>(i));
                                fuel_[i] = (flags_[i] & kBurntOut) ? 0.0f : frac * start_fuel_[i];
                            }
                        }
                        break;
                    }
                }
            }
        }
    }
    return true;
}

void FireSystem::write_object_fires(ObjectId object, std::vector<FireInfo>& out) const {
    out.clear();
    if (!object) {
        return;
    }
    visit_fires(object, [&](std::uint32_t i) {
        if (auto info = fire(ids_[i])) {
            out.push_back(std::move(*info));
        }
    });
}

} // namespace oe::sim
