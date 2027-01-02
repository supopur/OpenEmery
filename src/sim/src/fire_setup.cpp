#include "fire_internal.hpp"
#include "oe/sim/weather.hpp"
#include "oe/sim/world.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace oe::sim {

using fire_detail::lower_char;
using fire_detail::transform;

namespace {

std::string lower(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), lower_char);
    return out;
}

float median_positive(std::vector<float>& vals) {
    if (vals.empty()) {
        return 0.0f;
    }
    std::sort(vals.begin(), vals.end());
    const std::size_t n = vals.size();
    return (n % 2 == 1) ? vals[n / 2] : 0.5f * (vals[n / 2 - 1] + vals[n / 2]);
}

bool is_fireproof_material(const model::FireMaterial& m, const FireParams& p) {
    return m.ignition_heat >= p.fireproof_combustion ||
           (m.ignition_heat >= 999999.0f && m.heat_resistance >= p.fireproof_heat_resistance);
}

} // namespace

// --- Building & materials -------------------------------------------------------

void FireSystem::compute_base_medians() {
    base_medians_.fill(CategoryMedians{});
    const model::FireMaterials* ref = base_materials_ ? base_materials_ : source_materials_;
    if (!ref) {
        return;
    }
    std::array<std::vector<float>, kFireCategoryCount> burn, growth, ign, cool;
    for (const auto& m : ref->materials) {
        const auto ci = static_cast<std::size_t>(model::classify_material_category(m.name, false));
        if (m.burn_time > 0.0f) {
            burn[ci].push_back(m.burn_time);
        }
        if (m.growth_time > 0.0f) {
            growth[ci].push_back(m.growth_time);
        }
        if (m.ignition_heat > 0.0f && !is_fireproof_material(m, params_)) {
            ign[ci].push_back(m.ignition_heat);
        }
        if (m.cooling > 0.0f) {
            cool[ci].push_back(m.cooling);
        }
    }
    for (std::size_t c = 0; c < kFireCategoryCount; ++c) {
        base_medians_[c].burn_time = median_positive(burn[c]);
        base_medians_[c].growth_time = median_positive(growth[c]);
        base_medians_[c].ignition_heat = median_positive(ign[c]);
        base_medians_[c].cooling = median_positive(cool[c]);
    }
    const auto std_idx = static_cast<std::size_t>(FireCategory::Standard);
    for (std::size_t c = 0; c < kFireCategoryCount; ++c) {
        if (base_medians_[c].burn_time <= 0.0f) {
            base_medians_[c].burn_time = base_medians_[std_idx].burn_time;
        }
        if (base_medians_[c].growth_time <= 0.0f) {
            base_medians_[c].growth_time = base_medians_[std_idx].growth_time;
        }
        if (base_medians_[c].ignition_heat <= 0.0f) {
            base_medians_[c].ignition_heat = base_medians_[std_idx].ignition_heat;
        }
        if (base_medians_[c].cooling <= 0.0f) {
            base_medians_[c].cooling = base_medians_[std_idx].cooling;
        }
    }
}

std::uint32_t FireSystem::material_index(const std::string& name) {
    if (materials_.empty()) {
        Material def;
        def.max_temp = params_.default_heat_output;
        materials_.push_back(std::move(def));
    }
    if (name.empty()) {
        return 0;
    }
    const std::string key = lower(name);
    if (const auto it = material_by_name_.find(key); it != material_by_name_.end()) {
        return it->second;
    }
    const model::FireMaterial* m = source_materials_ ? source_materials_->find(name) : nullptr;
    if (!m) {
        material_by_name_.emplace(key, 0);
        return 0;
    }
    const model::FireMaterial* bm = base_materials_ ? base_materials_->find(name) : nullptr;
    const FireCategory cat = model::classify_material_category(m->name, false);
    const CategoryMedians& med = base_medians_[static_cast<std::size_t>(cat)];

    auto ratio_of = [&](float val, float base_val, float med_val) {
        if (val <= 0.0f) {
            return 1.0f;
        }
        const float denom = base_val > 0.0f ? base_val : med_val;
        if (denom <= 0.0f) {
            return 1.0f;
        }
        return std::clamp(val / denom, params_.mod_ratio_min, params_.mod_ratio_max);
    };

    Material out;
    out.name = m->name;
    out.ignition = std::max(0.0f, m->ignition_heat);
    out.duration = std::max(0.0f, m->burn_time);
    out.charge = std::max(0.0f, m->growth_time);
    out.cooling = std::max(0.0f, m->cooling);
    out.max_temp = m->heat_output > 0.0f ? m->heat_output : params_.default_heat_output;
    out.heat_resistance = std::max(0.0f, m->heat_resistance);
    out.force = std::max(0.0f, m->force);
    out.force_radius = std::max(0.0f, m->force_radius);
    out.explodes = m->explodes;
    out.fireproof = is_fireproof_material(*m, params_);
    out.declared_class = m->fire_class;
    const bool fp_base = bm ? is_fireproof_material(*bm, params_) : false;
    // A mod can extend an existing building's burn time while raising its heat threshold
    // above the automatic spread cutoff. Only allow explicit Burn(), never heat transfer.
    const bool extended_building = cat == FireCategory::Building && bm && !fp_base && !bm->explodes &&
                                   bm->burn_time > 1.0f && bm->heat_output > 1.0f &&
                                   m->burn_time > bm->burn_time && m->growth_time > 0.0f &&
                                   m->heat_resistance < params_.fireproof_heat_resistance;
    // Keep the existing zero-resistance exception for mission 1's wood pile (heapm01).
    out.script_burns = out.fireproof && !m->explodes && m->burn_time > 1.0f && m->heat_output > 1.0f &&
                       (m->heat_resistance <= 0.0f || extended_building);
    out.burn_ratio = ratio_of(m->burn_time, bm ? bm->burn_time : 0.0f, med.burn_time);
    out.growth_ratio = ratio_of(m->growth_time, bm ? bm->growth_time : 0.0f, med.growth_time);
    out.ignition_ratio =
        out.fireproof ? 1.0f
                      : ratio_of(m->ignition_heat, (bm && !fp_base) ? bm->ignition_heat : 0.0f, med.ignition_heat);
    out.cooling_ratio = ratio_of(m->cooling, bm ? bm->cooling : 0.0f, med.cooling);

    const auto idx = static_cast<std::uint32_t>(materials_.size());
    materials_.push_back(std::move(out));
    material_by_name_.emplace(key, idx);
    return idx;
}

// Bigger things hold more: the fuel of a standing object goes by its model's size against the
// typical one of its kind (bounding radius; KH's trees, bushes and buildings, docs/fire.md).
float FireSystem::fuel_load(std::uint32_t i) const {
    float typical = 0;
    switch (category_[i]) {
    case FireCategory::Tree: typical = 300; break;
    case FireCategory::Bush: typical = 140; break;
    case FireCategory::Standard:
    case FireCategory::Plastic: typical = 100; break;
    case FireCategory::Room:
    case FireCategory::Building: typical = 600; break;
    default: break; // vehicles, spills, people: their category says it all
    }
    const float size = typical > 0 && model_radius_[i] > 0
                           ? std::clamp(std::pow(model_radius_[i] / typical, 1.5f), 0.5f, 4.0f)
                           : 1.0f;
    const CategoryParams& cp = params_.categories[static_cast<std::size_t>(category_[i])];
    return std::max(0.1f, cp.fuel_mj * materials_[material_[i]].burn_ratio * size);
}

void FireSystem::init_fire_category(std::uint32_t i, FireCategory cat) {
    category_[i] = cat;
    class_[i] = declared_class_[i].value_or(model::category_fire_class(cat));
    const CategoryParams& cp = params_.categories[static_cast<std::size_t>(cat)];
    const float prev_frac = start_fuel_[i] > 0.0f ? std::clamp(fuel_[i] / start_fuel_[i], 0.0f, 1.0f) : 1.0f;
    peak_[i] = std::max(0.01f, cp.peak_mw);
    start_fuel_[i] = fuel_load(i);
    fuel_[i] = (flags_[i] & kBurntOut) ? 0.0f : prev_frac * start_fuel_[i];
    const FireClass live_cls = declared_class_[i].value_or(class_[i]);
    live_[i] = (live_cls == FireClass::Electrical || live_cls == FireClass::Gas) ? 1 : 0;
}

std::uint32_t FireSystem::add_fire(ObjectId owner, const std::string& name, Vec3 local, Vec3 world,
                                   float inner, float outer, std::uint32_t material, bool inside,
                                   std::uint8_t flags, std::optional<FireClass> declared_class, float model_radius) {
    const auto i = static_cast<std::uint32_t>(ids_.size());
    const FireId id{next_fire_++};
    const std::string& mat_name = materials_[material].name;
    const FireCategory cat =
        (flags & kPersonFire) ? FireCategory::Person : model::classify_material_category(mat_name, inside);
    const std::optional<FireClass> decl = declared_class ? declared_class : materials_[material].declared_class;

    ids_.push_back(id);
    owners_.push_back(owner);
    names_.push_back(name);
    effect_index_.push_back(0);
    large_.push_back(0);
    local_.push_back(local);
    pos_.push_back(world);
    inner_.push_back(std::max(1.0f, inner));
    outer_.push_back(std::max(inner, outer));
    material_.push_back(material);
    class_.push_back(decl.value_or(model::category_fire_class(cat)));
    declared_class_.push_back(decl);
    class_override_.push_back(declared_class.has_value());
    class_from_script_.push_back(0);
    category_.push_back(cat);
    flags_.push_back(static_cast<std::uint8_t>(flags | (inside ? kInside : 0)));

    q_.push_back(0.0f);
    peak_.push_back(0.0f);
    fuel_.push_back(1.0f);
    model_radius_.push_back(model_radius);
    start_fuel_.push_back(0.0f);
    ignition_dose_.push_back(0.0f);
    residual_heat_.push_back(0.0f);
    since_cooled_.push_back(0.0f);
    wetted_.push_back(0.0f);
    foam_blanket_.push_back(0.0f);
    bleve_.push_back(0.0f);
    gas_cloud_.push_back(0.0f);
    metal_water_.push_back(0.0f);
    received_.push_back(0.0f);
    smoke_in_.push_back(0.0f);
    smoke_.push_back(0.0f);
    suppr_tick_.push_back(0.0f);
    cool_suppr_tick_.push_back(0.0f);
    cool_flow_tick_.push_back(0.0f);
    live_.push_back(0);
    flashover_done_.push_back(0);
    valve_closing_.push_back(0);

    init_fire_category(i, cat);

    index_.emplace(id, i);
    max_inner_ = std::max(max_inner_, inner_[i]);
    static_dirty_ = true;
    return i;
}

void FireSystem::add_object_fires(const World& world, std::uint32_t slot) {
    const ObjectId id = world.id(slot);
    if (object_index_.contains(id)) {
        return;
    }
    const ObjectKind kind = world.kind(slot);
    const std::string proto_key = lower(world.prototype(slot));
    const auto pit = prototypes_.find(proto_key);
    const model::FirePrototype* proto = pit == prototypes_.end() ? nullptr : &pit->second;

    const bool vehicle = kind == ObjectKind::Vehicle;
    const bool person = kind == ObjectKind::Person;
    const std::string own_material = proto ? proto->material : std::string{};
    const bool has_children = proto && !proto->children.empty();
    if (!vehicle && !person && own_material.empty() && !has_children) {
        return;
    }

    ObjectFire o;
    o.id = id;
    o.kind = kind;
    o.smoke_level_duration = proto ? proto->smoke_level_duration : 0.0f;
    o.collapses = kind == ObjectKind::House || kind == ObjectKind::OpenHouse;
    if (vehicle) {
        o.energy = o.max_energy = params_.vehicle_max_energy;
    }
    if (person) {
        o.life = o.max_life = params_.person_max_life;
    }

    const bool movable = world.mover_index(slot) != World::kNoSlot || vehicle || person;
    const std::uint8_t move_flag = movable ? kMovable : 0;
    const Mat3& rot = world.rotation(slot);
    const Vec3 at = world.position(slot);
    const std::uint32_t own_mat = material_index(own_material);
    if (!own_material.empty() || person) {
        float inner = params_.object_inner_radius, outer = params_.object_outer_radius;
        if (vehicle) {
            inner = params_.vehicle_inner_radius;
            outer = params_.vehicle_outer_radius;
        } else if (person) {
            inner = params_.person_inner_radius;
            outer = params_.person_outer_radius;
        }
        const std::uint8_t own_flags =
            static_cast<std::uint8_t>(kOwnFire | move_flag | (person ? kPersonFire : 0));
        const std::uint32_t i =
            add_fire(id, "", {}, at, inner, outer, own_mat, false, own_flags,
                     proto ? proto->fire_class : std::nullopt, world.radius(slot));
        o.own = ids_[i];
    }
    if (proto) {
        for (const auto& c : proto->children) {
            const std::uint32_t mat = c.material.empty() ? own_mat : material_index(c.material);
            const std::optional<FireClass> child_decl = c.fire_class ? c.fire_class : proto->fire_class;
            const float inner = c.inner_radius > 0.0f ? c.inner_radius : params_.object_inner_radius;
            const float outer =
                c.outer_radius > inner ? c.outer_radius : std::max(inner, params_.object_outer_radius);
            const std::uint32_t i = add_fire(id, c.name, c.position, transform(rot, c.position, at), inner, outer,
                                             mat, c.inside, move_flag, child_decl, world.radius(slot));
            o.children.push_back(ids_[i]);
            effect_index_[i] = static_cast<std::uint32_t>(o.children.size());
        }
    }
    object_index_.emplace(id, static_cast<std::uint32_t>(objects_.size()));
    objects_.push_back(std::move(o));
}

void FireSystem::change_body_material(ObjectId id, const std::string& prototype) {
    auto* o = object(id);
    if (!o || (o->kind != ObjectKind::Person && o->kind != ObjectKind::Vehicle)) return;
    const auto i = index_of(o->own);
    if (i == kNone) return;
    const auto it = prototypes_.find(lower(prototype));
    if (it == prototypes_.end()) return;
    const auto& proto = it->second;
    // An empty material is not a request to install the default body or kit.
    if (proto.material.empty()) return;
    const auto mat = material_index(proto.material);
    // Missing materials cannot provide a replacement. A cosmetic change with
    // the same material must not undo a script's class or fuel overrides.
    if (mat == 0 || mat == material_[i]) return;
    // A script's fire class survives a body or kit swap. A class that only came
    // from the previous prototype follows the new one.
    const auto keep = class_from_script_[i] ? declared_class_[i] : proto.fire_class;
    replace_material(i, mat, keep);
}

bool FireSystem::set_material(ObjectId owner, FireId fire, const std::string& name) {
    const auto i = index_of(fire);
    if (i == kNone || owners_[i] != owner || name.empty()) return false;
    const auto mat = material_index(name);
    if (!mat) return false; // unknown names must not install the default material
    if (material_[i] != mat) {
        replace_material(i, mat, class_override_[i] ? declared_class_[i] : std::nullopt);
    }
    return true;
}

void FireSystem::replace_material(std::uint32_t i, std::uint32_t mat, std::optional<FireClass> override_class) {
    const bool person = (flags_[i] & kPersonFire) != 0;
    auto* o = person ? object(owners_[i]) : nullptr;

    // Persons lose health when the fraction of the burn threshold rises. Keep that
    // fraction stable, or removing gear would charge the wearer for old exposure twice.
    if (o && o->heat_dose > 0) {
        const float before = std::max(params_.person_heat_burn_dose, materials_[material_[i]].heat_resistance);
        const float after = std::max(params_.person_heat_burn_dose, materials_[mat].heat_resistance);
        if (before > 0 && after > 0 && before != after) {
            o->heat_dose = (o->heat_dose / before) * after;
        }
    }

    // Keep the fire id and relative fuel and intensity.
    const float intensity = q_[i] / peak_[i];
    const float fuel_share = fuel_[i] / start_fuel_[i];
    const auto old_class = class_[i];
    const auto was_live = live_[i];
    material_[i] = mat;
    class_override_[i] = override_class.has_value();
    declared_class_[i] = override_class ? override_class : materials_[mat].declared_class;
    const bool inside = (flags_[i] & kInside) != 0;
    init_fire_category(i, person ? FireCategory::Person
                                 : model::classify_material_category(materials_[mat].name, inside));
    if (class_[i] == old_class) {
        live_[i] = was_live;
    } else {
        gas_cloud_[i] = bleve_[i] = 0;
        valve_closing_[i] = 0;
    }
    // SetFuel can exceed the nominal load.
    if (fuel_share > 1 && std::isfinite(fuel_share * start_fuel_[i])) {
        fuel_[i] = fuel_share * start_fuel_[i];
    }
    q_[i] = intensity * peak_[i];
}

void FireSystem::build(const World& world, FireSetup setup) {
    original_ = setup.original;
    params_ = setup.params;
    source_materials_ = setup.materials;
    base_materials_ = setup.base_materials;
    prototypes_ = std::move(setup.prototypes);

    watched_blasts_.clear();
    materials_.clear();
    material_by_name_.clear();
    ids_.clear();
    owners_.clear();
    names_.clear();
    effect_index_.clear();
    large_.clear();
    local_.clear();
    pos_.clear();
    inner_.clear();
    outer_.clear();
    material_.clear();
    class_.clear();
    declared_class_.clear();
    class_override_.clear();
    class_from_script_.clear();
    category_.clear();
    flags_.clear();
    q_.clear();
    peak_.clear();
    fuel_.clear();
    start_fuel_.clear();
    model_radius_.clear();
    ignition_dose_.clear();
    residual_heat_.clear();
    since_cooled_.clear();
    wetted_.clear();
    foam_blanket_.clear();
    bleve_.clear();
    gas_cloud_.clear();
    metal_water_.clear();
    received_.clear();
    smoke_in_.clear();
    smoke_.clear();
    suppr_tick_.clear();
    cool_suppr_tick_.clear();
    cool_flow_tick_.clear();
    live_.clear();
    flashover_done_.clear();
    valve_closing_.clear();
    index_.clear();
    next_fire_ = 1;
    active_.clear();
    objects_.clear();
    object_index_.clear();
    fireballs_.clear();
    static_cells_.clear();
    moving_cells_.clear();
    static_dirty_ = true;
    cells_size_ = 0;
    heated_.clear();
    received_next_.clear();
    smoke_next_.clear();
    heated_next_.clear();
    spread_phase_ = 0;
    spread_slices_ = 1;
    pairs_next_ = 0;
    touched_.clear();
    pending_explosions_.clear();
    max_inner_ = 0.0f;

    compute_base_medians();
    material_index("");
    for (std::uint32_t s = 0; s < world.size(); ++s) {
        add_object_fires(world, s);
    }
    std::uint32_t map_index = 0;
    for (const auto& f : setup.map_fires) {
        add_fire(kNoObject, f.name, f.position, f.position, f.inner_radius, f.outer_radius,
                 material_index(f.material), false, 0, f.fire_class);
        effect_index_.back() = ++map_index;
    }
}

void FireSystem::add_object(const World& world, ObjectId id) {
    material_index("");
    const std::uint32_t s = world.slot(id);
    if (s != World::kNoSlot) {
        add_object_fires(world, s);
    }
}

} // namespace oe::sim
