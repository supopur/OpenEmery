// The fire system: physical combustion, spread, smoke, damage and extinguishing (docs/fire.md).
#include "oe/sim/fire.hpp"

#include "oe/sim/weather.hpp"
#include "oe/sim/world.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace oe::sim {
namespace {

using Clock = std::chrono::steady_clock;
constexpr float kLn2 = 0.6931471805599453f;
constexpr float kFullHandLine = 20.0f; // suppression that stops a script-energy fire growing where it hits

char lower_char(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

std::string lower(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), lower_char);
    return out;
}

bool equal_ci(std::string_view a, std::string_view b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return lower_char(x) == lower_char(y); });
}

Vec3 transform(const Mat3& r, Vec3 v, Vec3 t) {
    return {r.m[0][0] * v.x + r.m[0][1] * v.y + r.m[0][2] * v.z + t.x,
            r.m[1][0] * v.x + r.m[1][1] * v.y + r.m[1][2] * v.z + t.y,
            r.m[2][0] * v.x + r.m[2][1] * v.y + r.m[2][2] * v.z + t.z};
}

float distance3(Vec3 a, Vec3 b) {
    const float dx = b.x - a.x, dy = b.y - a.y, dz = b.z - a.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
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

float decay_exp(float value, float half_life, float dt) {
    if (value <= 0.0f || half_life <= 0.0f) {
        return 0.0f;
    }
    return value * std::exp(-kLn2 * dt / half_life);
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
    // Base mission 1's wood pile (heapm01): above the combustion threshold so that nothing
    // spreads to it, yet a fire with a burn time, no resistance and no blast, lit by Burn().
    out.script_burns = out.fireproof && !m->explodes && m->heat_resistance <= 0.0f && m->burn_time > 1.0f &&
                       m->heat_output > 1.0f;

    const bool fp_base = bm ? is_fireproof_material(*bm, params_) : false;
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

// --- Lookup ---------------------------------------------------------------------

std::uint32_t FireSystem::index_of(FireId id) const {
    const auto it = index_.find(id);
    return it == index_.end() ? kNone : it->second;
}

FireSystem::ObjectFire* FireSystem::object(ObjectId id) {
    const auto it = object_index_.find(id);
    return it == object_index_.end() ? nullptr : &objects_[it->second];
}

const FireSystem::ObjectFire* FireSystem::object(ObjectId id) const {
    const auto it = object_index_.find(id);
    return it == object_index_.end() ? nullptr : &objects_[it->second];
}

template <class Fn> void FireSystem::for_fires(ObjectId object_id, FireId fire, Fn&& fn) {
    if (fire) {
        if (const std::uint32_t i = index_of(fire); i != kNone) {
            fn(i);
        }
        return;
    }
    const ObjectFire* o = object(object_id);
    if (!o) {
        return;
    }
    if (o->own) {
        if (const std::uint32_t i = index_of(o->own); i != kNone) {
            fn(i);
        }
    }
    for (const FireId c : o->children) {
        if (const std::uint32_t i = index_of(c); i != kNone) {
            fn(i);
        }
    }
}

template <class Fn> void FireSystem::visit_fires(ObjectId id, Fn&& fn) const {
    const ObjectFire* o = object(id);
    if (!o) {
        return;
    }
    if (o->own) {
        if (const std::uint32_t i = index_of(o->own); i != kNone) {
            fn(i);
        }
    }
    for (const FireId c : o->children) {
        if (const std::uint32_t i = index_of(c); i != kNone) {
            fn(i);
        }
    }
}

template <class Fn> bool FireSystem::any_fire(ObjectId id, Fn&& fn) const {
    bool any = false;
    visit_fires(id, [&](std::uint32_t i) { any = any || fn(i); });
    return any;
}

// --- Material & physical helpers --------------------------------------------------

bool FireSystem::original_point(std::uint32_t i) const {
    // Person and vehicle bodies have separate health/energy systems. Their one-second
    // placeholder materials do not describe the fuel of a fire child.
    const Material& m = materials_[material_[i]];
    if (!original_ || m.duration <= 0 || m.charge <= 0 || (flags_[i] & kPersonFire)) {
        return false;
    }
    if (!(flags_[i] & kOwnFire) || m.duration > 1) return true;
    // A longer charge time alone does not give a one-second vehicle body usable fuel.
    const auto* owner = object(owners_[i]);
    return m.charge > 1 && (!owner || owner->kind != ObjectKind::Vehicle);
}

float FireSystem::time_to_peak_game(std::uint32_t i) const {
    const CategoryParams& cp = params_.categories[static_cast<std::size_t>(category_[i])];
    const Material& m = materials_[material_[i]];
    return std::max(0.5f, cp.time_to_peak_s * m.growth_ratio / std::max(0.01f, params_.fire_growth_time_scale));
}

float FireSystem::ignition_energy_of(std::uint32_t i) const {
    const CategoryParams& cp = params_.categories[static_cast<std::size_t>(category_[i])];
    const Material& m = materials_[material_[i]];
    if (original_point(i)) {
        return std::max(1.0f, m.ignition);
    }
    if (category_[i] == FireCategory::Person) {
        return std::max(1.0f, cp.ignition_energy);
    }
    return std::max(1.0f, cp.ignition_energy * m.ignition_ratio);
}

float FireSystem::cooling_half_life_of(std::uint32_t i) const {
    const Material& m = materials_[material_[i]];
    return std::max(1.0f, params_.ignition_dose_half_life / std::max(0.05f, m.cooling_ratio));
}

FireClass FireSystem::agent_class_of(std::uint32_t i) const {
    if (params_.agents_enabled < 0.5f) {
        return FireClass::Solid;
    }
    return declared_class_[i].value_or(FireClass::Solid);
}

float FireSystem::effective_power(Agent agent, std::uint32_t fire_idx) const {
    const auto ai = static_cast<std::size_t>(agent);
    if (ai >= kAgentCount) {
        return 0.0f;
    }
    float base = 0.0f;
    if (params_.agents_enabled < 0.5f) {
        // Switch OFF: every agent acts as water on Class A (jet vs spray/hand flow), no hazards.
        const std::size_t water_ai =
            static_cast<std::size_t>(agent == Agent::WaterJet ? Agent::WaterJet : Agent::WaterSpray);
        base = params_.agents[water_ai].power[static_cast<std::size_t>(FireClass::Solid)];
    } else {
        const FireClass cls = agent_class_of(fire_idx);
        const auto ci = static_cast<std::size_t>(cls);
        base = ci < kFireClassCount ? params_.agents[ai].power[ci] : 0.0f;
        if (agent == Agent::WaterSpray && cls == FireClass::Liquid && category_[fire_idx] == FireCategory::Petrol) {
            base = 0.0f; // water spray does not extinguish declared petrol spills
        }
    }
    return std::max(0.0f, base * params_.fire_extinguish_time_scale);
}

float FireSystem::max_temp_of(std::uint32_t i) const {
    const float t = materials_[material_[i]].max_temp;
    return t > 0.0f ? t : params_.default_heat_output;
}

float FireSystem::temperature_of(std::uint32_t i) const {
    if (peak_[i] <= 0.0f) {
        return 0.0f;
    }
    const float max_t = max_temp_of(i);
    if (flags_[i] & kBurning) {
        return std::clamp(q_[i] / peak_[i], 0.0f, 1.0f) * max_t;
    }
    if (original_point(i)) {
        return ignition_dose_[i];
    }
    if (residual_heat_[i] > 0.0f) {
        return std::clamp(residual_heat_[i] * 0.25f, 0.0f, 0.5f) * max_t;
    }
    return 0.0f;
}

// --- State transitions ----------------------------------------------------------

void FireSystem::list(std::uint32_t i) {
    if (!(flags_[i] & kListed)) {
        flags_[i] |= kListed;
        active_.push_back(i);
    }
}

void FireSystem::touch(ObjectFire& o) {
    if (!o.touched) {
        o.touched = true;
        touched_.push_back(o.id);
    }
}

void FireSystem::start_burning(std::uint32_t i, std::vector<FireEvent>& events, float start_fraction) {
    if ((flags_[i] & (kBurning | kBurntOut | kDisabled)) || foam_blanket_[i] > 0.0f || wetted_[i] > 0.0f) {
        return;
    }
    if (start_fuel_[i] <= 0.0f || fuel_[i] <= (original_point(i) ? 0.0f : params_.burnt_out_fuel_fraction * start_fuel_[i])) {
        return;
    }
    // An object that burns already is not "about to catch fire".
    if (ignite_gate_ && owners_[i] && !is_burning(owners_[i]) && !ignite_gate_(owners_[i])) {
        return;
    }
    const float frac = start_fraction > 0.0f ? std::clamp(start_fraction, params_.start_q_fraction, 2.0f)
                                             : original_point(i) ? 0.0f : params_.start_q_fraction;
    flags_[i] |= kBurning;
    large_[i] = frac >= 0.9f;
    q_[i] = peak_[i] * frac;
    ignition_dose_[i] = 0.0f;
    since_cooled_[i] = 0.0f;
    gas_cloud_[i] = 0.0f;
    metal_water_[i] = 0.0f;
    residual_heat_[i] = std::max(residual_heat_[i], 0.2f + 0.8f * std::sqrt(std::clamp(frac, 0.0f, 1.0f)));
    if ((flags_[i] & kInside) && frac >= 1.0f && !flashover_done_[i]) {
        flashover_done_[i] = 1;
        events.push_back(event::Flashover{ids_[i], owners_[i]});
    }
    list(i);
    events.push_back(event::Ignited{ids_[i], owners_[i]});
    if (ObjectFire* o = object(owners_[i])) {
        if (o->smoke_elapsed >= 0) {
            o->smoke_elapsed = -1;
            o->smoking = false; // combustion supplies the smoke now
        }
        touch(*o);
    }
}

void FireSystem::put_out(std::uint32_t i, std::vector<FireEvent>& events) {
    if (!(flags_[i] & kBurning)) {
        return;
    }
    flags_[i] &= static_cast<std::uint8_t>(~kBurning);
    q_[i] = 0.0f;
    since_cooled_[i] = 0.0f;
    metal_water_[i] = 0.0f;
    const CategoryParams& cp = params_.categories[static_cast<std::size_t>(category_[i])];
    const FireClass agent_cls = agent_class_of(i);
    if (agent_cls == FireClass::Electrical && !live_[i]) {
        residual_heat_[i] = std::min(residual_heat_[i], params_.reignite_residual_heat * 0.5f);
    } else if (cp.overhaul_time_s <= 0.0f && !(live_[i] && agent_cls == FireClass::Electrical)) {
        residual_heat_[i] = 0.0f;
    }
    if (agent_cls == FireClass::Gas && live_[i] && !valve_closing_[i]) {
        gas_cloud_[i] = params_.gas_cloud_delay;
    }
    if (original_point(i)) {
        residual_heat_[i] = 0;
        large_[i] = 0;
    }
    events.push_back(event::Extinguished{ids_[i], owners_[i]});
    if (ObjectFire* o = object(owners_[i])) {
        touch(*o);
    }
}

void FireSystem::burn_out(std::uint32_t i, std::vector<FireEvent>& events) {
    flags_[i] &= static_cast<std::uint8_t>(~kBurning);
    flags_[i] |= kBurntOut;
    q_[i] = 0.0f;
    fuel_[i] = 0.0f;
    residual_heat_[i] = 0.0f;
    gas_cloud_[i] = 0.0f;
    valve_closing_[i] = 0;
    bleve_[i] = 0.0f;
    events.push_back(event::BurntOut{ids_[i], owners_[i]});
    if (ObjectFire* o = object(owners_[i])) {
        touch(*o);
    }
}

void FireSystem::stand_up(ObjectId person) {
    ObjectFire* o = object(person);
    if (!o || o->kind != ObjectKind::Person) {
        return;
    }
    o->injured = false;
    o->life = std::max(o->life, o->max_life * 0.05f);
    o->heat_dose = std::min(o->heat_dose, 0.9f * params_.person_heat_burn_dose);
    o->smoke_fed = std::min(o->smoke_fed, 0.9f * params_.person_smoke_collapse_fed);
    touch(*o);
}

DamageSource FireSystem::harm(ObjectId person) const {
    DamageSource s;
    if (const ObjectFire* o = object(person)) {
        s.cause = o->harm_cause;
        s.attacker = o->harm_by;
        s.point = o->harm_point;
    }
    s.continuous = s.cause != static_cast<std::uint8_t>(DamageCause::Blast);
    return s;
}

void FireSystem::harmed(ObjectFire& o, DamageCause cause, ObjectId by, Vec3 point) {
    o.harm_cause = static_cast<std::uint8_t>(cause);
    o.harm_by = by;
    o.harm_point = point;
}

void FireSystem::note_energy(const ObjectFire& o, float before, DamageCause cause, ObjectId by, Vec3 point,
                             bool continuous, std::vector<FireEvent>& events) const {
    const float lost = before - o.energy;
    if (report_ && lost > 0.0f) {
        events.push_back(event::DamageDone{o.id, by, lost, static_cast<std::uint8_t>(cause), 0, continuous, point});
    }
}

void FireSystem::trigger_bleve(std::uint32_t i, std::vector<FireEvent>& events) {
    const Material& m = materials_[material_[i]];
    const float mass = std::max(1.0f, params_.bleve_default_mass_kg);
    const float cbrt_m = std::cbrt(mass);
    const float diam_m = params_.bleve_fireball_k_diam * cbrt_m;
    const float dur_s = params_.bleve_fireball_k_dur * cbrt_m;
    const float radius_m = std::max(2.0f, 0.5f * diam_m);

    fireballs_.push_back(Fireball{pos_[i], radius_m, params_.bleve_fireball_flux, dur_s, owners_[i]});

    const float force = m.force > 0.0f ? m.force : params_.explosion_default_force;
    const float rad_wu = std::max(m.force_radius, radius_m / std::max(1e-4f, params_.metres_per_unit));
    const ObjectId src = owners_[i];
    const Vec3 at = pos_[i];
    burn_out(i, events);
    if (src) {
        if (ObjectFire* o = object(src)) {
            o->exploded = true;
            if (o->kind == ObjectKind::Vehicle && !o->destroyed) {
                const float before = o->energy;
                o->energy = 0.0f;
                o->destroyed = true;
                note_energy(*o, before, DamageCause::Blast, {}, at, false, events);
                events.push_back(event::Destroyed{src});
            }
            touch(*o);
        }
    }
    explode_at(at, force, rad_wu, src, events);
}

void FireSystem::ignite(const World& world, ObjectId object_id, FireId fire, float heat,
                        std::vector<FireEvent>& events) {
    (void)world;
    auto ignite_one = [&](std::uint32_t i) -> bool {
        if (flags_[i] & (kBurning | kBurntOut | kDisabled)) {
            return false;
        }
        const Material& m = materials_[material_[i]];
        if (heat > 0.0f) {
            if (m.fireproof || wetted_[i] > 0.0f || foam_blanket_[i] > 0.0f) {
                return false;
            }
            ignition_dose_[i] += heat;
            list(i);
            const float threshold = ignition_energy_of(i);
            const bool can_ignite = !(flags_[i] & kPersonFire) || params_.person_ignites >= 0.5f;
            if (can_ignite && original_point(i)) {
                if (ignition_dose_[i] > threshold) {
                    const float excess = ignition_dose_[i] - threshold;
                    start_burning(i, events);
                    if (flags_[i] & kBurning) {
                        const float fraction = std::min(1.0f, excess / max_temp_of(i));
                        q_[i] = peak_[i] * fraction;
                        large_[i] = fraction >= 0.9f;
                    }
                }
            } else if (can_ignite && ignition_dose_[i] >= threshold) {
                start_burning(i, events);
            }
            return true;
        }
        // Burn() does not light what is fireproof, except what is authored to be lit by it.
        if (m.fireproof && !m.script_burns) {
            return false;
        }
        wetted_[i] = 0.0f;
        foam_blanket_[i] = 0.0f;
        start_burning(i, events);
        return true;
    };

    if (fire) {
        if (const std::uint32_t i = index_of(fire); i != kNone) {
            ignite_one(i);
        }
        return;
    }
    const ObjectFire* o = object(object_id);
    if (!o) {
        return;
    }
    if (heat <= 0.0f && params_.burn_ignites_all < 0.5f) {
        // Burn() ignites only the first unburnt/unignited fire (children spread naturally).
        if (!o->children.empty()) {
            for (const FireId c : o->children) {
                if (const std::uint32_t i = index_of(c); i != kNone && ignite_one(i)) {
                    return;
                }
            }
        } else if (o->own) {
            if (const std::uint32_t i = index_of(o->own); i != kNone) {
                ignite_one(i);
            }
        }
        return;
    }
    for_fires(object_id, kNoFire, [&](std::uint32_t i) { ignite_one(i); });
}

void FireSystem::stop_burning(ObjectId object_id, FireId fire, std::vector<FireEvent>& events) {
    for_fires(object_id, fire, [&](std::uint32_t i) {
        residual_heat_[i] = 0.0f;
        gas_cloud_[i] = 0.0f;
        bleve_[i] = 0.0f;
        put_out(i, events);
        ignition_dose_[i] = original_point(i) ? -3000.0f : 0.0f;
        if (original_point(i)) list(i);
    });
}

float FireSystem::extinguish(ObjectId object_id, FireId fire, Agent agent, float amount, const Vec3* at, ObjectId by,
                             std::vector<FireEvent>& events) {
    if (amount <= 0.0f) {
        return 0.0f;
    }
    const bool off = params_.agents_enabled < 0.5f;
    scratch_.clear();
    for_fires(object_id, fire, [&](std::uint32_t i) {
        if (flags_[i] & (kBurntOut | kDisabled)) {
            return;
        }
        const bool burning = (flags_[i] & kBurning) != 0;
        const bool cools = off || params_.agents[static_cast<std::size_t>(agent)].cools >= 0.5f;
        const bool smouldering = !burning && cools && residual_heat_[i] > 0.0f;
        const bool hot_tank = !burning && cools && bleve_[i] > 0.0f;
        if (burning || smouldering || hot_tank) {
            scratch_.push_back(i);
        }
    });
    if (scratch_.empty()) {
        return 0.0f;
    }

    // A directed stream can work through the burning points of a large building
    // one at a time. Splitting one line between every room could leave all of
    // them heating faster than the line cooled them. Keep area and class-specific
    // attack rules unchanged.
    if (original_ && at && scratch_.size() > 1 &&
        std::ranges::all_of(scratch_, [&](auto i) { return original_point(i) && !declared_class_[i]; })) {
        const auto nearest = std::ranges::min_element(scratch_, {}, [&](auto i) {
            return distance3(*at, pos_[i]);
        });
        scratch_.front() = *nearest;
        scratch_.resize(1);
    }

    weights_.assign(scratch_.size(), 1.0f);
    float sum = 0.0f;
    if (at) {
        for (std::size_t k = 0; k < scratch_.size(); ++k) {
            const float d = distance3(*at, pos_[scratch_[k]]);
            weights_[k] = 1.0f / (1.0f + (d / 200.0f) * (d / 200.0f));
            sum += weights_[k];
        }
    } else {
        sum = static_cast<float>(scratch_.size());
    }
    if (sum <= 0.0f) {
        return 0.0f;
    }

    const bool agent_cools = off || params_.agents[static_cast<std::size_t>(agent)].cools >= 0.5f;
    const bool is_water_or_foam = agent == Agent::WaterJet || agent == Agent::WaterSpray ||
                                  agent == Agent::FoamA || agent == Agent::FoamB;
    const bool is_water = agent == Agent::WaterJet || agent == Agent::WaterSpray;

    float delivered_mw_sum = 0.0f;
    bool shocked_once = false;
    bool co2_indoors_once = false;

    for (std::size_t k = 0; k < scratch_.size(); ++k) {
        const std::uint32_t i = scratch_[k];
        const float portion = amount * (weights_[k] / sum);
        const FireClass cls = agent_class_of(i);
        const bool burning = (flags_[i] & kBurning) != 0;
        list(i);

        if (original_point(i) && !declared_class_[i]) {
            // Recover the script energy passed through the common litre-based delivery path.
            const float units = portion / std::max(0.001f, params_.legacy_flow_per_energy);
            suppr_tick_[i] += units;
            delivered_mw_sum += portion * effective_power(agent, i);
            continue;
        }
        // Wrong-agent hazards (only when agents_enabled == 1).
        if (params_.agents_enabled >= 0.5f) {
            if (burning && cls == FireClass::CookingOil && is_water_or_foam) {
                fireballs_.push_back(Fireball{pos_[i], params_.fryer_fireball_radius_m, params_.fryer_fireball_flux,
                                              params_.fryer_fireball_duration, owners_[i]});
                q_[i] = std::min(peak_[i] * 2.0f, q_[i] * 1.5f + 0.5f * peak_[i]);
                events.push_back(event::FlaredUp{ids_[i], owners_[i]});
                continue;
            }
            if (burning && cls == FireClass::Metal && is_water_or_foam) {
                const bool first_flare_this_tick = suppr_tick_[i] == 0.0f && metal_water_[i] == 0.0f;
                const float dt_eq = portion / std::max(0.1f, params_.liquid_spread_ref_flow);
                if (first_flare_this_tick || metal_water_[i] == 0.0f) {
                    q_[i] = std::min(peak_[i] * 2.5f, q_[i] * (1.0f + params_.metal_flare_fraction));
                }
                metal_water_[i] += dt_eq;
                events.push_back(event::FlaredUp{ids_[i], owners_[i]});
                while (metal_water_[i] >= params_.metal_blast_interval) {
                    metal_water_[i] -= params_.metal_blast_interval;
                    const float blast_wu = params_.metal_blast_radius_m / std::max(1e-4f, params_.metres_per_unit);
                    if (defer_explosions_ && owners_[i]) {
                        pending_explosions_.push_back({PendingExplosion::Kind::Metal, owners_[i], ids_[i],
                                                       params_.metal_blast_force, blast_wu});
                    } else {
                        explode_at(pos_[i], params_.metal_blast_force, blast_wu, owners_[i], events);
                    }
                }
                continue;
            }
            if (burning && cls == FireClass::Liquid && agent == Agent::WaterJet) {
                const float dt_eq = portion / std::max(0.1f, params_.liquid_spread_ref_flow);
                const float grow = 1.0f + params_.liquid_spread_rate * dt_eq;
                peak_[i] *= grow;
                q_[i] *= grow;
                inner_[i] *= std::sqrt(grow);
                events.push_back(event::FlaredUp{ids_[i], owners_[i]});
                continue;
            }
            if (live_[i] && cls == FireClass::Electrical && is_water && at && by) {
                const float dist_m = distance3(*at, pos_[i]) * params_.metres_per_unit;
                const float limit_m =
                    agent == Agent::WaterJet ? params_.shock_distance_jet : params_.shock_distance_spray;
                if (dist_m <= limit_m) {
                    if (!shocked_once) {
                        shocked_once = true;
                        events.push_back(event::FlaredUp{ids_[i], owners_[i]});
                        if (ObjectFire* op = object(by); op && op->ignore_energy <= 0 && !op->injured) {
                            const float hurt = params_.shock_damage_per_litre * amount;
                            op->life = std::max(
                                0.0f, op->life - gated(by, DamageCause::Shock, owners_[i], {}, hurt, true, 0));
                            harmed(*op, DamageCause::Shock, owners_[i]);
                            if (op->life <= 0.0f) {
                                op->injured = true;
                                events.push_back(event::Injured{by, InjuryCause::Shock});
                            }
                            touch(*op);
                        }
                    }
                }
            }
            if (agent == Agent::CO2 && (flags_[i] & kInside) && by && !co2_indoors_once) {
                co2_indoors_once = true;
                if (ObjectFire* op = object(by); op && op->ignore_energy <= 0 && !op->injured) {
                    float mat_heatres = 0.0f;
                    if (op->own) {
                        if (const std::uint32_t oi = index_of(op->own); oi != kNone) {
                            mat_heatres = materials_[material_[oi]].heat_resistance;
                        }
                    }
                    if (mat_heatres < params_.mask_heatres) {
                        const float prev = op->smoke_fed;
                        float fed = params_.co2_indoor_fed_per_kg * amount;
                        if (damage_gate_) {
                            const float per_fed =
                                op->max_life / std::max(params_.person_smoke_collapse_fed, 0.01f);
                            fed = gated(by, DamageCause::Smoke, {}, {}, fed * per_fed, true, 0) /
                                  std::max(per_fed, 1e-6f);
                        }
                        op->smoke_fed += fed;
                        harmed(*op, DamageCause::Smoke);
                        if (prev < params_.person_smoke_cough_fed && op->smoke_fed >= params_.person_smoke_cough_fed &&
                            !op->smoke_endangered) {
                            op->smoke_endangered = true;
                            events.push_back(event::Endangered{by, InjuryCause::Smoke});
                        }
                        if (op->smoke_fed >= params_.person_smoke_collapse_fed) {
                            op->life = 0.0f;
                            op->injured = true;
                            events.push_back(event::Injured{by, InjuryCause::Smoke});
                        }
                        touch(*op);
                    }
                }
            }
        }

        const float eff = effective_power(agent, i);
        const float energy = portion * eff;
        suppr_tick_[i] += energy;
        delivered_mw_sum += energy;
        if (agent_cools) {
            cool_flow_tick_[i] += portion; // keeps gas vessels cooled even when water does not blow out the flame
            if (eff > 0.0f) {
                cool_suppr_tick_[i] += energy;
                wetted_[i] = params_.wetted_no_ignition_time;
                since_cooled_[i] = 0.0f;
            }
        }
        if (params_.agents_enabled >= 0.5f && agent == Agent::FoamB && cls == FireClass::Liquid) {
            foam_blanket_[i] =
                std::min(params_.foam_blanket_time, foam_blanket_[i] + portion * params_.foam_blanket_per_litre);
        }
    }
    return delivered_mw_sum;
}

float FireSystem::cool(ObjectId object_id, FireId fire, Agent agent, float amount, const Vec3* at, ObjectId by,
                       std::vector<FireEvent>& events) {
    if (amount <= 0.0f) {
        return 0.0f;
    }
    const bool cools = params_.agents_enabled < 0.5f || params_.agents[static_cast<std::size_t>(agent)].cools >= 0.5f;
    if (cools) {
        std::size_t places = 0;
        for_fires(object_id, fire, [&](std::uint32_t i) {
            if (!(flags_[i] & (kBurning | kBurntOut | kDisabled))) {
                ++places;
            }
        });
        if (auto* o = object(object_id); places && o && o->smoke_elapsed >= 0 && o->smoke_level_duration > 0) {
            o->smoke_cooling += amount;
            if (o->smoke_cooling >= std::max(0.01f, params_.cool_litres)) {
                o->smoke_elapsed = -1;
                o->smoking = false;
            }
        }
        const float portion = places ? amount / static_cast<float>(places) : 0.0f;
        const float keep = std::exp(-portion / std::max(0.01f, params_.cool_litres));
        for_fires(object_id, fire, [&](std::uint32_t i) {
            if (flags_[i] & (kBurning | kBurntOut | kDisabled)) {
                return;
            }
            if (original_point(i)) {
                if (ignition_dose_[i] <= 0) return;
                ignition_dose_[i] = std::max(0.0f, ignition_dose_[i] -
                    portion / std::max(0.001f, params_.legacy_flow_per_energy));
            } else {
                wetted_[i] = params_.wetted_no_ignition_time;
                ignition_dose_[i] *= keep;
            }
            list(i);
        });
    }
    return extinguish(object_id, fire, agent, amount, at, by, events);
}

void FireSystem::extinguish_area(Vec3 at, float radius, Agent agent, float amount, std::vector<FireEvent>& events) {
    if (amount <= 0.0f || radius <= 0.0f) {
        return;
    }
    std::vector<std::uint32_t> targets;
    for (const std::uint32_t i : active_) {
        if ((flags_[i] & (kBurning | kDisabled | kBurntOut)) == kBurning && distance3(at, pos_[i]) <= radius) {
            targets.push_back(i);
        }
    }
    if (targets.empty()) {
        return;
    }
    const float each = amount / static_cast<float>(targets.size());
    for (const std::uint32_t i : targets) {
        extinguish(kNoObject, ids_[i], agent, each, &at, kNoObject, events);
    }
}

void FireSystem::extinguish_all(std::vector<FireEvent>& events) {
    for (std::uint32_t i = 0; i < ids_.size(); ++i) {
        residual_heat_[i] = 0.0f;
        gas_cloud_[i] = 0.0f;
        bleve_[i] = 0.0f;
        ignition_dose_[i] = 0.0f;
        if (flags_[i] & kBurning) {
            put_out(i, events);
        }
    }
}

void FireSystem::explode(const World& world, ObjectId id, float force, std::vector<FireEvent>& events) {
    if (id == deciding_explosion_) return; // OnExplode requesting itself
    if (defer_explosions_ && id) {
        pending_explosions_.push_back({PendingExplosion::Kind::Object, id, {}, force});
    } else {
        explode_object(world, id, force, events);
    }
}

void FireSystem::resolve_explosions(const World& world, std::vector<FireEvent>& events,
                                    const std::function<bool(ObjectId)>& allow) {
    if (pending_explosions_.empty()) return;
    // New requests from a callback wait for the next batch. Never retain slots,
    // fire indices or object pointers across script execution.
    std::vector<PendingExplosion> batch;
    batch.swap(pending_explosions_);
    using Kind = PendingExplosion::Kind;
    for (const auto& blast : batch) {
        const auto id = blast.source;
        if (!world.exists(id) || (blast.kind == Kind::Object && exploded(id))) continue;
        if (blast.fire && index_of(blast.fire) == kNone) continue;
        deciding_explosion_ = id;
        const bool accepted = allow(id);
        deciding_explosion_ = {};
        if (!accepted || !world.exists(id)) continue;
        if (blast.kind == Kind::Object) {
            explode_object(world, id, blast.force, events);
            continue;
        }
        const auto i = index_of(blast.fire);
        if (i == kNone || owners_[i] != id || (flags_[i] & (kBurntOut | kDisabled))) continue;
        if (blast.kind == Kind::Tank) {
            trigger_bleve(i, events);
        } else {
            explode_at(pos_[i], blast.force, blast.radius, id, events);
            if (blast.kind == Kind::Cloud) {
                wetted_[i] = 0.0f;
                start_burning(i, events, params_.reignite_peak_fraction);
            }
        }
    }
}

void FireSystem::explode_object(const World& world, ObjectId object_id, float force,
                                std::vector<FireEvent>& events) {
    const std::uint32_t slot = world.slot(object_id);
    if (slot == World::kNoSlot) {
        return;
    }
    ObjectFire* o = object(object_id);
    if (o && o->exploded) {
        return;
    }
    float radius = 0.0f, f = force;
    if (o) {
        const FireId src = o->own ? o->own : (o->children.empty() ? kNoFire : o->children.front());
        if (const std::uint32_t i = index_of(src); i != kNone) {
            const Material& m = materials_[material_[i]];
            radius = m.force_radius;
            if (!(f > 0.0f)) {
                f = m.force;
            }
        }
    }
    if (!(f > 0.0f)) {
        f = params_.explosion_default_force;
    }
    if (o) {
        o->exploded = true;
        if (o->kind == ObjectKind::Vehicle && !o->destroyed) {
            const float before = o->energy;
            o->energy = 0.0f;
            o->destroyed = true;
            note_energy(*o, before, DamageCause::Blast, {}, world.position(slot), false, events);
            events.push_back(event::Destroyed{o->id});
        }
        touch(*o);
    }
    explode_at(world.position(slot), f, radius, object_id, events);
    if (o && o->kind != ObjectKind::Person) {
        for_fires(object_id, kNoFire, [&](std::uint32_t i) {
            if (!materials_[material_[i]].fireproof) {
                start_burning(i, events);
            }
        });
    }
}

void FireSystem::explode_at(Vec3 at, float force, float radius, ObjectId source, std::vector<FireEvent>& events) {
    radius = std::max(radius, params_.explosion_min_radius);
    events.push_back(event::Exploded{source, at, radius, force});
    const auto watched = watched_blasts_.find(source);
    auto* damage = watched != watched_blasts_.end() ? &watched->second : nullptr;
    for (std::uint32_t i = 0; i < ids_.size(); ++i) {
        const float d = distance3(at, pos_[i]);
        if (d >= radius + inner_[i] * params_.target_extent) {
            continue;
        }
        const float falloff = 1.0f - std::clamp(d / radius, 0.0f, 1.0f);
        if (!(flags_[i] & (kBurntOut | kDisabled)) && !materials_[material_[i]].fireproof &&
            (!(flags_[i] & kPersonFire) || params_.person_ignites >= 0.5f)) {
            ignition_dose_[i] += force * params_.explosion_heat * falloff;
            list(i);
            if (!(flags_[i] & kBurning) && ignition_dose_[i] >= ignition_energy_of(i)) {
                start_burning(i, events);
                if (damage && (flags_[i] & kBurning) && owners_[i] && owners_[i] != source &&
                    std::ranges::find(damage->fires, owners_[i]) == damage->fires.end())
                    damage->fires.push_back(owners_[i]);
            }
        }
        if ((flags_[i] & kOwnFire) && owners_[i] != source) {
            if (ObjectFire* o = object(owners_[i]); o && o->ignore_energy <= 0) {
                float dmg = force * params_.explosion_damage * falloff;
                if ((o->kind == ObjectKind::Vehicle && !o->destroyed) ||
                    (o->kind == ObjectKind::Person && !o->injured)) {
                    dmg = gated(o->id, DamageCause::Blast, source, at, dmg, false, 0);
                }
                if (o->kind == ObjectKind::Vehicle && !o->destroyed) {
                    const float before = o->energy;
                    o->energy = std::max(0.0f, o->energy - dmg);
                    o->damaged = true;
                    note_energy(*o, before, DamageCause::Blast, source, at, false, events);
                    if (o->energy <= 0.0f) {
                        o->destroyed = true;
                        events.push_back(event::Destroyed{o->id});
                    }
                    touch(*o);
                } else if (o->kind == ObjectKind::Person && !o->injured) {
                    o->life = std::max(0.0f, o->life - dmg);
                    harmed(*o, DamageCause::Blast, source, at);
                    if (o->life <= 0.0f) {
                        o->injured = true;
                        events.push_back(event::Injured{o->id, InjuryCause::Blast});
                        if (damage) damage->injured.push_back(o->id);
                    }
                    touch(*o);
                }
            }
        }
    }
}

bool FireSystem::damage_energy(ObjectId object_id, float amount, std::vector<FireEvent>& events) {
    ObjectFire* o = object(object_id);
    if (!o || o->max_energy <= 0.0f) {
        return false;
    }
    const auto note = [&](float lost) {
        if (report_ && (lost > 0.0f || source_.hit)) {
            events.push_back(event::DamageDone{object_id, source_.attacker, std::max(lost, 0.0f), source_.cause,
                                               source_.zone, false, source_.point});
        }
    };
    if (!std::isfinite(amount) || amount <= 0.0f || o->ignore_energy > 0 || o->destroyed) {
        note(0.0f);
        return true;
    }
    if (damage_gate_) {
        amount = gated(object_id, static_cast<DamageCause>(source_.cause), source_.attacker, source_.point,
                       amount, false, 0);
        if (!(amount > 0)) {
            note(0.0f);
            return true;
        }
    }
    const float before = o->energy;
    o->energy = std::max(0.0f, o->energy - amount);
    o->damaged = true;
    note(before - o->energy);
    if (o->energy <= 0.0f && o->kind == ObjectKind::Vehicle) {
        o->destroyed = true;
        events.push_back(event::Destroyed{o->id});
    }
    touch(*o);
    return true;
}

bool FireSystem::set_position(FireId id, Vec3 position) {
    const std::uint32_t i = index_of(id);
    if (i == kNone) {
        return false;
    }
    pos_[i] = position;
    return true;
}

void FireSystem::set_wind(Vec3 direction, float speed) {
    const float len = std::sqrt(direction.x * direction.x + direction.y * direction.y);
    wind_dir_ = len > 1e-6f ? Vec3{direction.x / len, direction.y / len, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
    wind_speed_ = std::isfinite(speed) ? std::max(0.0f, speed) : 0.0f;
}

float FireSystem::rain_exposure(float x, float y) const {
    const float direct = std::clamp(params_.rain_direct_share, 0.0f, 1.0f) * weather_->rain();
    return std::clamp(direct + (1.0f - direct) * weather_->wetness_at(x, y), 0.0f, 1.0f);
}

void FireSystem::receive_person_energy(ObjectId person, bool is_water, float amount, std::vector<FireEvent>& events) {
    if (amount <= 0.0f || !std::isfinite(amount)) {
        return;
    }
    ObjectFire* o = object(person);
    if (!o || o->kind != ObjectKind::Person || o->ignore_energy > 0 || o->injured) {
        return;
    }
    if (is_water) {
        o->heat_dose = std::max(0.0f, o->heat_dose - amount * 5.0f);
        if (o->own) {
            extinguish(kNoObject, o->own, Agent::WaterSpray, amount, nullptr, kNoObject, events);
        }
        touch(*o);
        return;
    }
    o->heat_dose += amount;
    harmed(*o, DamageCause::Fire);
    float heatres = 0.0f;
    if (o->own) {
        if (const std::uint32_t oi = index_of(o->own); oi != kNone) {
            heatres = materials_[material_[oi]].heat_resistance;
        }
    }
    const float burn_dose = std::max(params_.person_heat_burn_dose, heatres);
    if (o->heat_dose >= burn_dose * params_.person_heat_flee_fraction && !o->heat_endangered) {
        o->heat_endangered = true;
        events.push_back(event::Endangered{person, InjuryCause::Heat});
    }
    if (o->heat_dose >= burn_dose) {
        o->life = 0.0f;
        o->injured = true;
        events.push_back(event::Injured{person, InjuryCause::Heat});
    }
    touch(*o);
}

bool FireSystem::set_value(const World& world, ObjectId object_id, FireId fire, FireValue what, float value,
                           std::vector<FireEvent>& events) {
    (void)world;
    if (!std::isfinite(value)) {
        return false;
    }
    ObjectFire* o = object(object_id);
    bool done = false;
    switch (what) {
    case FireValue::DamageVehicle:
        return damage_energy(object_id, value, events);
    case FireValue::DestroyVehicle:
        if (!o || o->kind != ObjectKind::Vehicle) return false;
        if (!o->destroyed) {
            const float before = o->energy;
            o->energy = 0;
            o->destroyed = true;
            note_energy(*o, before, DamageCause::Unknown, {}, {}, false, events);
            events.push_back(event::Destroyed{o->id});
            touch(*o);
        }
        return true;
    case FireValue::Energy:
        if (!o) return false;
        o->energy = value;
        o->damaged = false; // assignment supersedes damage pending this tick
        touch(*o);
        return true;
    case FireValue::MaxEnergy:
        if (o) {
            o->max_energy = std::max(0.0f, value);
            touch(*o);
            return true;
        }
        return false;
    case FireValue::Life:
        if (o) {
            o->life = std::clamp(value, 0.0f, o->max_life);
            harmed(*o, DamageCause::Unknown);
            if (o->life > 0.0f) {
                o->injured = false;
                o->heat_dose = 0.0f;
                o->smoke_fed = 0.0f;
                o->heat_endangered = false;
                o->smoke_endangered = false;
            } else if (o->kind == ObjectKind::Person && !o->injured) {
                o->injured = true;
                events.push_back(event::Injured{o->id, InjuryCause::Heat});
            }
            touch(*o);
            return true;
        }
        return false;
    case FireValue::Temperature:
        for_fires(object_id, fire, [&](std::uint32_t i) {
            done = true;
            const float max_t = max_temp_of(i);
            const float frac = max_t > 0.0f ? value / max_t : 0.0f;
            if (original_point(i)) {
                if (flags_[i] & kBurning) {
                    q_[i] = peak_[i] * std::clamp(frac, 0.0f, 1.0f);
                    large_[i] = frac >= 0.9f;
                } else {
                    ignition_dose_[i] = value;
                    list(i);
                }
            } else if (frac <= 0.0f) {
                ignition_dose_[i] = 0.0f;
                residual_heat_[i] = 0.0f;
                put_out(i, events);
            } else if (flags_[i] & kBurning) {
                q_[i] = peak_[i] * std::clamp(frac, params_.start_q_fraction, 2.0f);
            } else if (frac >= params_.start_q_fraction && !(flags_[i] & (kBurntOut | kDisabled))) {
                wetted_[i] = 0.0f;
                foam_blanket_[i] = 0.0f;
                start_burning(i, events, frac);
            } else {
                ignition_dose_[i] = ignition_energy_of(i) * std::clamp(frac / params_.start_q_fraction, 0.0f, 0.99f);
                list(i);
            }
        });
        return done;
    case FireValue::Fuel:
        for_fires(object_id, fire, [&](std::uint32_t i) {
            done = true;
            // Script energy can exceed the nominal load. Keep the public display share bounded.
            const float load = value * start_fuel_[i];
            if (!std::isfinite(load)) return;
            if (value > 0) {
                flags_[i] &= static_cast<std::uint8_t>(~kBurntOut);
            } else if (!(flags_[i] & kBurntOut)) {
                burn_out(i, events);
            }
            fuel_[i] = load;
        });
        if (o) {
            touch(*o);
        }
        return done;
    case FireValue::Class:
        for_fires(object_id, fire, [&](std::uint32_t i) {
            done = true;
            if (value < -0.5f) {
                declared_class_[i].reset();
                class_[i] = model::category_fire_class(category_[i]);
            } else {
                const auto c =
                    static_cast<std::size_t>(std::clamp<long>(std::lround(value), 0, kFireClassCount - 1));
                const auto cls = static_cast<FireClass>(c);
                declared_class_[i] = cls;
                class_[i] = cls;
                if (cls == FireClass::Electrical || cls == FireClass::Gas) {
                    live_[i] = 1;
                }
            }
        });
        return done;
    case FireValue::Active:
        for_fires(object_id, fire, [&](std::uint32_t i) {
            done = true;
            if (value >= 0.5f) {
                flags_[i] &= static_cast<std::uint8_t>(~kDisabled);
            } else {
                flags_[i] |= kDisabled;
                residual_heat_[i] = 0.0f;
                gas_cloud_[i] = 0.0f;
                bleve_[i] = 0.0f;
                put_out(i, events);
            }
        });
        return done;
    case FireValue::Smoking:
        if (o) {
            const bool smoking = value >= 0.5f;
            if (!smoking || o->smoke_elapsed < 0) {
                o->smoke_elapsed = smoking && o->kind == ObjectKind::Vehicle && !is_burning(o->id) ? 0 : -1;
                o->smoke_cooling = 0;
            }
            o->smoking = smoking;
            if (o->smoking && o->kind == ObjectKind::Vehicle) {
                if (const auto i = index_of(o->own); i != kNone) list(i);
            }
            touch(*o);
            return true;
        }
        return false;
    case FireValue::SmokeLevelDuration:
        if (o) {
            o->smoke_level_duration = std::max(0.0f, value);
            return true;
        }
        return false;
    case FireValue::IgnoreEnergy:
        if (o) {
            if (value > 0.0f) {
                ++o->ignore_energy;
            } else if (value < 0.0f && o->ignore_energy > 0) {
                --o->ignore_energy;
            }
            return true;
        }
        return false;
    case FireValue::BurnStatus:
        if (o) {
            const auto b = static_cast<int>(std::lround(value));
            BurnStatus s = BurnStatus::Normal;
            if (b >= static_cast<int>(BurnStatus::FullBurned)) {
                s = BurnStatus::FullBurned;
            } else if (b >= static_cast<int>(BurnStatus::HalfBurned)) {
                s = BurnStatus::HalfBurned;
            }
            if (s != o->status) {
                o->status = s;
                events.push_back(event::BurnStatusChanged{o->id, s});
                if (s == BurnStatus::FullBurned && o->collapses) {
                    events.push_back(event::Collapsed{o->id});
                }
            }
            if (s == BurnStatus::Normal) {
                o->burnt = 0.0f;
                o->destroyed = false;
            } else if (s == BurnStatus::HalfBurned) {
                o->burnt = std::max(o->burnt, params_.half_burned_at);
            } else {
                o->burnt = 1.0f;
            }
            return true;
        }
        return false;
    case FireValue::HeatRelease:
        for_fires(object_id, fire, [&](std::uint32_t i) {
            done = true;
            if (value <= 0.0f) {
                residual_heat_[i] = 0.0f;
                put_out(i, events);
                return;
            }
            if (flags_[i] & (kBurntOut | kDisabled)) {
                return;
            }
            peak_[i] = std::max(peak_[i], value);
            if (!(flags_[i] & kBurning)) {
                wetted_[i] = 0.0f;
                foam_blanket_[i] = 0.0f;
                start_burning(i, events, std::clamp(value / peak_[i], params_.start_q_fraction, 1.0f));
            }
            q_[i] = value;
        });
        return done;
    case FireValue::Live:
        for_fires(object_id, fire, [&](std::uint32_t i) {
            done = true;
            const bool v = value >= 0.5f;
            live_[i] = v ? 1 : 0;
            if (!v) {
                gas_cloud_[i] = 0.0f;
                const FireClass cls = agent_class_of(i);
                if (cls == FireClass::Gas && (flags_[i] & kBurning)) {
                    valve_closing_[i] = 1;
                }
                if (cls == FireClass::Electrical && !(flags_[i] & kBurning)) {
                    residual_heat_[i] = std::min(residual_heat_[i], params_.reignite_residual_heat * 0.5f);
                }
            } else {
                valve_closing_[i] = 0;
            }
        });
        return done;
    case FireValue::Category: {
        const auto c =
            static_cast<FireCategory>(std::clamp<long>(std::lround(value), 0, static_cast<long>(kFireCategoryCount - 1)));
        for_fires(object_id, fire, [&](std::uint32_t i) {
            done = true;
            init_fire_category(i, c);
        });
        return done;
    }
    case FireValue::Large:
        for_fires(object_id, fire, [&](std::uint32_t i) {
            if (flags_[i] & kBurning) {
                large_[i] = 1;
                done = true;
            }
        });
        return done;
    case FireValue::ClearReceivedEnergies:
        if (o && o->kind == ObjectKind::Person) {
            o->heat_dose = 0.0f;
            o->smoke_fed = 0.0f;
            o->heat_endangered = false;
            o->smoke_endangered = false;
            return true;
        }
        return false;
    }
    return false;
}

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

// --- Tick update ----------------------------------------------------------------

void FireSystem::set_lod(const std::function<LodStep(Vec3)>& step_of, std::uint32_t far_cycles) {
    lod_period_.resize(ids_.size(), 1);
    lod_far_.resize(ids_.size(), 0);
    far_cycles_ = std::clamp<std::uint32_t>(far_cycles, 1, 64);
    for (const std::uint32_t i : active_) {
        if (i < ids_.size()) {
            const LodStep step = step_of ? step_of(pos_[i]) : LodStep{};
            lod_period_[i] = static_cast<std::uint8_t>(std::clamp<std::uint32_t>(step.period, 1, 255));
            lod_far_[i] = step.far && far_cycles_ > 1 ? 1 : 0;
        }
    }
}

void FireSystem::update(const World& world, float dt, std::vector<FireEvent>& events) {
    if (dt <= 0.0f) {
        return;
    }
    const auto t0 = Clock::now();
    material_index("");
    ++update_count_;
    wet_weather_ = weather_ && weather_->wet_possible();
    spread(world, dt);
    const auto t1 = Clock::now();
    stats_.spread_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

    // Active fireballs add thermal flux onto nearby fires and persons.
    std::vector<float> fb_fire_flux;
    if (!fireballs_.empty()) {
        fb_fire_flux.assign(ids_.size(), 0.0f);
        const float mpu = std::max(1e-4f, params_.metres_per_unit);
        for (std::size_t fbi = 0; fbi < fireballs_.size();) {
            Fireball& fb = fireballs_[fbi];
            for (std::uint32_t i = 0; i < ids_.size(); ++i) {
                if (distance3(fb.pos, pos_[i]) * mpu <= fb.radius_m) {
                    fb_fire_flux[i] += fb.flux;
                    list(i);
                }
            }
            fb.time_left -= dt;
            if (fb.time_left <= 0.0f) {
                fireballs_[fbi] = fireballs_.back();
                fireballs_.pop_back();
            } else {
                ++fbi;
            }
        }
    }

    const float mpu = std::max(1e-4f, params_.metres_per_unit);
    const float bleve_time_game =
        std::max(1.0f, params_.bleve_time_100l / std::max(0.01f, params_.fire_growth_time_scale));

    const std::size_t active_n = active_.size();
    for (std::size_t k = 0; k < active_n; ++k) {
        const std::uint32_t i = active_[k];
        if (i >= ids_.size()) {
            continue;
        }
        // A fire of a lower LOD tier steps every `period` ticks, with a step that long (the
        // hoses' and fireballs' per-tick sums keep adding up meanwhile; docs/sim.md "Simulation LOD").
        const std::uint32_t period = i < lod_period_.size() && fireballs_.empty() ? lod_period_[i] : 1u;
        if (period > 1 && (update_count_ + i) % period != 0) {
            continue;
        }
        const float fdt = dt * static_cast<float>(period);
        const float smoke_decay_fdt = params_.smoke_decay_time > 0.0f ? fdt / params_.smoke_decay_time : 1.0f;
        const Material& m = materials_[material_[i]];
        const CategoryParams& cp = params_.categories[static_cast<std::size_t>(category_[i])];
        const float ext_flux = received_[i] + (i < fb_fire_flux.size() ? fb_fire_flux[i] : 0.0f);

        const float suppr_mw = suppr_tick_[i] / fdt;
        const float cool_mw = cool_suppr_tick_[i] / fdt;
        const float cool_flow = cool_flow_tick_[i] / fdt;
        suppr_tick_[i] = 0.0f;
        cool_suppr_tick_[i] = 0.0f;
        cool_flow_tick_[i] = 0.0f;

        wetted_[i] = std::max(0.0f, wetted_[i] - fdt);
        foam_blanket_[i] = std::max(0.0f, foam_blanket_[i] - fdt);

        if (original_point(i) && !(flags_[i] & (kBurntOut | kDisabled))) {
            // Convert the shared heat release back to the material scale for one step.
            const float suppression = declared_class_[i] ? suppr_mw * m.max_temp / std::max(peak_[i], 0.01f)
                                                         : suppr_mw;
            // Spread heats unlit targets. Once alight, the material drives its own growth.
            const float input = (flags_[i] & kBurning) ? -suppression : ext_flux - suppression;
            const float net = input > 0 ? std::max(0.0f, input - m.heat_resistance) : input;
            float temp = temperature_of(i) + net * fdt;
            if (!(flags_[i] & kBurning)) {
                smoke_[i] = std::max(0.0f, smoke_[i] - smoke_decay_fdt);
                if (m.fireproof || foam_blanket_[i] > 0 || wetted_[i] > 0) {
                    ignition_dose_[i] = 0;
                    continue;
                }
                const float threshold = ignition_energy_of(i);
                if (temp <= threshold) {
                    ignition_dose_[i] = temp < 0 ? std::min(0.0f, temp + 10.0f * fdt)
                                                  : std::max(0.0f, temp - m.cooling * fdt);
                    continue;
                }
                temp -= threshold;
                start_burning(i, events);
                if (!(flags_[i] & kBurning)) continue;
            } else if (suppression > 0 && temp < 0) {
                put_out(i, events);
                ignition_dose_[i] = -30000.0f; // Thermal extinguishing leaves a cold point.
                continue;
            }
            // Approximation for script energy units: a full hand line arrests
            // growth at the point it hits. Partial flow still allows some growth.
            // Otherwise a material gaining 25 units/s defeats even a 25-unit cannon.
            const float held = std::clamp(1.0f - suppression / kFullHandLine, 0.0f, 1.0f);
            const float growth = declared_class_[i] ? 1.0f : held;
            const float fraction = std::clamp(temp / max_temp_of(i) + growth * fdt / m.charge, 0.0f, 1.0f);
            q_[i] = peak_[i] * fraction;
            fuel_[i] = std::max(0.0f, fuel_[i] - start_fuel_[i] * fraction * fdt / m.duration);
            smoke_[i] = fraction;
            if (fraction >= 0.9f || suppression > 0) large_[i] = fraction >= 0.9f;
            if ((flags_[i] & kInside) && fraction >= 1 && !flashover_done_[i]) {
                flashover_done_[i] = 1;
                events.push_back(event::Flashover{ids_[i], owners_[i]});
            }
            if (auto* owner = object(owners_[i])) {
                touch(*owner);
            }
            if (fuel_[i] <= 0) {
                burn_out(i, events);
                if (m.explodes) {
                    if (owners_[i]) {
                        explode(world, owners_[i], m.force, events);
                    } else {
                        explode_at(pos_[i], m.force, m.force_radius, {}, events);
                    }
                }
            }
            continue;
        }

        // BLEVE progression on declared pressurized gas containers (agents enabled).
        if (m.explodes && agent_class_of(i) == FireClass::Gas && !(flags_[i] & (kBurntOut | kDisabled))) {
            if (cool_flow >= params_.bleve_cool_flow) {
                bleve_[i] = std::max(0.0f, bleve_[i] - fdt / (0.5f * bleve_time_game));
            } else if ((flags_[i] & kBurning) || ext_flux >= params_.bleve_impingement_flux) {
                bleve_[i] += fdt / bleve_time_game;
                if (bleve_[i] >= 1.0f) {
                    if (defer_explosions_ && owners_[i]) {
                        bleve_[i] = 0; // a veto consumes this pressure buildup
                        pending_explosions_.push_back({PendingExplosion::Kind::Tank, owners_[i], ids_[i]});
                    } else {
                        trigger_bleve(i, events);
                    }
                    continue;
                }
            } else if (bleve_[i] > 0.0f) {
                bleve_[i] = std::max(0.0f, bleve_[i] - fdt / bleve_time_game);
            }
        }

        if (flags_[i] & kBurning) {
            const float prev_fuel = fuel_[i];
            const float d_fuel = q_[i] * params_.fire_burnout_time_scale * fdt;
            fuel_[i] = std::max(0.0f, fuel_[i] - d_fuel);

            if (ObjectFire* o = object(owners_[i]); o && o->kind == ObjectKind::Vehicle && o->ignore_energy <= 0) {
                float total_start = 0.0f;
                visit_fires(o->id, [&](std::uint32_t fi) { total_start += start_fuel_[fi]; });
                if (total_start > 0.0f) {
                    const float burnt_df = prev_fuel - fuel_[i];
                    const float before = o->energy;
                    float lost = o->max_energy * (burnt_df / total_start);
                    if (lost > 0) lost = gated(o->id, DamageCause::Fire, {}, {}, lost, true, fdt);
                    o->energy = std::max(0.0f, o->energy - lost);
                    o->damaged = true;
                    note_energy(*o, before, DamageCause::Fire, {}, {}, true, events);
                    touch(*o);
                }
            }

            if (valve_closing_[i]) {
                const float drop = peak_[i] / std::max(0.5f, params_.gas_valve_close_time) * fdt;
                q_[i] = std::max(0.0f, q_[i] - drop);
                if (q_[i] <= 0.0f) {
                    burn_out(i, events);
                    continue;
                }
            } else if (fuel_[i] <= params_.burnt_out_fuel_fraction * start_fuel_[i]) {
                burn_out(i, events);
                continue;
            } else {
                // Suppression or t^2 growth.
                const float crit_s = params_.critical_fraction * q_[i];
                if (suppr_mw > crit_s) {
                    const float tau_kd = std::max(0.5f, cp.knockdown_time_s / std::max(0.01f, params_.fire_extinguish_time_scale));
                    q_[i] = std::max(0.0f, q_[i] - (suppr_mw - crit_s) * fdt / tau_kd);
                    if (cool_mw > 0.0f && cp.overhaul_time_s > 0.0f) {
                        const float tau_oh = std::max(1.0f, cp.overhaul_time_s / std::max(0.05f, m.cooling_ratio));
                        const float oh_floor = (live_[i] && agent_class_of(i) == FireClass::Electrical)
                                                   ? params_.reignite_residual_heat + 0.05f
                                                   : 0.0f;
                        residual_heat_[i] =
                            std::max(oh_floor, residual_heat_[i] - 0.25f * cool_mw * fdt / (peak_[i] * tau_oh));
                    }
                    if (q_[i] <= peak_[i] * params_.knockdown_below_fraction) {
                        put_out(i, events);
                        continue;
                    }
                } else {
                    const float t_peak = time_to_peak_game(i);
                    float dq = 2.0f * std::sqrt(std::max(0.0f, q_[i] * peak_[i])) / t_peak * fdt;
                    if (suppr_mw > 0.0f && crit_s > 0.0f) {
                        dq *= std::clamp(1.0f - suppr_mw / crit_s, 0.0f, 1.0f);
                    }
                    if (wet_weather_ && !(flags_[i] & (kInside | kPersonFire))) { // slower in the rain, outdoors
                        dq *= std::max(0.0f, 1.0f - params_.rain_growth_slow * rain_exposure(pos_[i].x, pos_[i].y));
                    }
                    q_[i] = std::min(peak_[i], q_[i] + dq);
                    if ((flags_[i] & kInside) && q_[i] >= peak_[i] - 1e-3f && !flashover_done_[i]) {
                        flashover_done_[i] = 1;
                        events.push_back(event::Flashover{ids_[i], owners_[i]});
                    }
                    const float decay_thr = params_.decay_fuel_fraction * start_fuel_[i];
                    if (decay_thr > 0.0f && fuel_[i] < decay_thr) {
                        q_[i] = std::min(q_[i], peak_[i] * (fuel_[i] / decay_thr));
                    }
                }

                // Residual heat tracks developed fire intensity.
                const float res_target =
                    std::clamp(0.2f + 0.8f * std::sqrt(std::clamp(q_[i] / peak_[i], 0.0f, 1.0f)), 0.2f, 1.0f);
                if (res_target > residual_heat_[i]) {
                    residual_heat_[i] = std::min(1.0f, residual_heat_[i] + (res_target - residual_heat_[i]) *
                                                                               std::min(1.0f, fdt / std::max(2.0f, 0.25f * time_to_peak_game(i))));
                }
            }

            // Smoke production rate mapped onto emitter 0..1.
            const float soot_g_s = cp.soot_yield * (q_[i] * 1000.0f) / std::max(1.0f, params_.heat_of_combustion);
            const float target_smoke =
                std::clamp(soot_g_s / std::max(0.1f, params_.smoke_emitter_full_soot), 0.0f, 1.0f);
            smoke_[i] = std::max(target_smoke, std::max(0.0f, smoke_[i] - smoke_decay_fdt));
            if (ObjectFire* o = object(owners_[i]); o && prev_fuel > fuel_[i]) {
                touch(*o);
            }
            continue;
        }

        // Not burning.
        if (smoke_[i] > 0.0f) {
            smoke_[i] = std::max(0.0f, smoke_[i] - smoke_decay_fdt);
        }

        // Unburnt gas leak cloud explosion.
        if (gas_cloud_[i] > 0.0f) {
            if (!live_[i] || (flags_[i] & (kBurntOut | kDisabled))) {
                gas_cloud_[i] = 0.0f;
            } else {
                gas_cloud_[i] -= fdt;
                if (gas_cloud_[i] <= 1e-4f) {
                    gas_cloud_[i] = 0.0f;
                    const float force = m.force > 0.0f ? m.force : params_.explosion_default_force;
                    const float rad_wu = std::max(m.force_radius, 6.0f / mpu);
                    if (defer_explosions_ && owners_[i]) {
                        pending_explosions_.push_back({PendingExplosion::Kind::Cloud, owners_[i], ids_[i],
                                                       force, rad_wu});
                        continue;
                    }
                    explode_at(pos_[i], force, rad_wu, owners_[i], events);
                    wetted_[i] = 0.0f;
                    start_burning(i, events, params_.reignite_peak_fraction);
                    continue;
                }
            }
        }

        // Overhaul cooling & re-ignition.
        const bool live_elec = live_[i] && agent_class_of(i) == FireClass::Electrical;
        if (residual_heat_[i] > 0.0f && !(flags_[i] & (kBurntOut | kDisabled))) {
            if (cool_mw > 0.0f) {
                const float tau_oh = std::max(1.0f, cp.overhaul_time_s / std::max(0.05f, m.cooling_ratio));
                const float floor = live_elec ? params_.reignite_residual_heat + 0.05f : 0.0f;
                residual_heat_[i] =
                    std::max(floor, residual_heat_[i] - cool_mw * fdt / (peak_[i] * tau_oh));
                since_cooled_[i] = 0.0f;
            } else {
                since_cooled_[i] += fdt;
                if (!live_elec) {
                    residual_heat_[i] = decay_exp(residual_heat_[i], params_.residual_cooldown_time, fdt);
                } else {
                    residual_heat_[i] = std::max(residual_heat_[i], params_.reignite_residual_heat + 0.05f);
                }
                if (residual_heat_[i] > params_.reignite_residual_heat && since_cooled_[i] >= params_.reignite_delay &&
                    foam_blanket_[i] <= 0.0f) {
                    wetted_[i] = 0.0f;
                    start_burning(i, events, params_.reignite_peak_fraction);
                    continue;
                }
            }
        }

        // Thermal ignition dose from radiant heat.
        if (!(flags_[i] & (kBurntOut | kDisabled)) && !m.fireproof && foam_blanket_[i] <= 0.0f &&
            wetted_[i] <= 0.0f) {
            const float net = ext_flux - cp.critical_flux;
            if (net > 0.0f) {
                ignition_dose_[i] += net * params_.fire_growth_time_scale * fdt;
                if (ignition_dose_[i] >= ignition_energy_of(i)) {
                    const bool is_person = (flags_[i] & kPersonFire) != 0;
                    if (!is_person || params_.person_ignites >= 0.5f) {
                        start_burning(i, events);
                        continue;
                    }
                }
            } else if (ignition_dose_[i] > 0.0f) {
                ignition_dose_[i] = decay_exp(ignition_dose_[i], cooling_half_life_of(i), fdt);
            }
        }
    }

    // Drop settled fires from active_.
    for (std::size_t k = 0; k < active_.size();) {
        const std::uint32_t i = active_[k];
        const bool needed = i < ids_.size() && ((flags_[i] & kBurning) || std::abs(ignition_dose_[i]) > 1e-4f ||
                                                residual_heat_[i] > 1e-4f || smoke_[i] > 1e-4f || bleve_[i] > 1e-4f ||
                                                gas_cloud_[i] > 1e-4f || wetted_[i] > 1e-4f ||
                                                foam_blanket_[i] > 1e-4f || received_[i] > 0.0f ||
                                                (i < fb_fire_flux.size() && fb_fire_flux[i] > 0.0f));
        // Keep a smoking engine visible until repaired, even without combustion.
        const auto* owner = !needed && i < ids_.size() && (flags_[i] & kOwnFire) ? object(owners_[i]) : nullptr;
        if (needed || (owner && owner->kind == ObjectKind::Vehicle && owner->smoking && !owner->destroyed)) {
            ++k;
            continue;
        }
        if (i < ids_.size()) {
            flags_[i] &= static_cast<std::uint8_t>(~kListed);
            ignition_dose_[i] = 0.0f;
            residual_heat_[i] = 0.0f;
            smoke_[i] = 0.0f;
            bleve_[i] = 0.0f;
            gas_cloud_[i] = 0.0f;
            wetted_[i] = 0.0f;
            foam_blanket_[i] = 0.0f;
        }
        active_[k] = active_.back();
        active_.pop_back();
    }

    const auto t2 = Clock::now();
    update_objects(world, dt, events);
    const auto t3 = Clock::now();

    stats_.objects_ms = std::chrono::duration<double, std::milli>(t3 - t2).count();
    stats_.ms = std::chrono::duration<double, std::milli>(t3 - t0).count();
    stats_.fires = static_cast<std::uint32_t>(ids_.size());
    stats_.active = static_cast<std::uint32_t>(active_.size());
    std::uint32_t nb = 0;
    for (const std::uint32_t i : active_) {
        nb += (flags_[i] & kBurning) ? 1 : 0;
    }
    stats_.burning = nb;
}

void FireSystem::update_objects(const World& world, float dt, std::vector<FireEvent>& events) {
    // Active fireball flux per person & thermal dose / smoke FED on all persons.
    const float mpu = std::max(1e-4f, params_.metres_per_unit);

    for (ObjectFire& o : objects_) {
        // Scripted vehicle smoke is a warning phase. Advance once per vehicle,
        // independent of fire point count, visibility and fire simulation LOD.
        if (o.smoke_elapsed >= 0 && o.smoke_level_duration > 0 && world.exists(o.id)) {
            o.smoke_elapsed += dt;
            if (o.destroyed || o.exploded) {
                o.smoke_elapsed = -1;
            } else if (o.smoke_elapsed >= o.smoke_level_duration) {
                ignite(world, o.id, {}, 0, events);
                o.smoke_elapsed = -1; // a fireproof vehicle must not retry every tick
            }
        }
        if (o.kind != ObjectKind::Person || !world.exists(o.id) || o.injured) {
            continue;
        }
        if (o.ignore_energy > 0) {
            continue;
        }
        float flux = 0.0f;
        float k_tox = 0.0f;
        float heatres = 0.0f;
        bool own_burning = false;
        if (const std::uint32_t oi = index_of(o.own); oi != kNone) {
            flux = received_[oi];
            k_tox = smoke_in_[oi];
            heatres = materials_[material_[oi]].heat_resistance;
            own_burning = (flags_[oi] & kBurning) != 0;
            if (!fireballs_.empty()) {
                for (const auto& fb : fireballs_) {
                    if (distance3(fb.pos, pos_[oi]) * mpu <= fb.radius_m) {
                        flux += fb.flux;
                    }
                }
            }
        }
        if (own_burning) {
            flux += params_.person_burn_flux;
        }

        // SFPE thermal dose: (q - threshold)^(4/3) * dt.
        const float burn_dose = std::max(params_.person_heat_burn_dose, heatres);
        if (flux > params_.person_heat_dose_threshold) {
            float dose = std::pow(flux - params_.person_heat_dose_threshold, 4.0f / 3.0f) * dt;
            if (damage_gate_) { // the hook sees it as the life it costs
                const float per_dose = o.max_life / std::max(burn_dose, 0.01f);
                dose = gated(o.id, DamageCause::Fire, {}, {}, dose * per_dose, true, dt) /
                       std::max(per_dose, 1e-6f);
            }
            o.heat_dose += dose;
            harmed(o, DamageCause::Fire);
            if (o.heat_dose >= burn_dose * params_.person_heat_flee_fraction && !o.heat_endangered) {
                o.heat_endangered = true;
                events.push_back(event::Endangered{o.id, InjuryCause::Heat});
            }
            if (o.heat_dose >= burn_dose) {
                o.life = 0.0f;
                o.injured = true;
                events.push_back(event::Injured{o.id, InjuryCause::Heat});
                touch(o);
                continue;
            }
        } else if (o.heat_dose > 0.0f) {
            o.heat_dose = decay_exp(o.heat_dose, params_.person_heat_recovery_half_life, dt);
        }

        // ISO 13571 smoke FED (breathing mask heatres >= mask_heatres eliminates smoke intake).
        const bool masked = heatres >= params_.mask_heatres;
        if (!masked && k_tox > 0.0f) {
            float fed = (params_.person_smoke_fed_per_min / 60.0f) * k_tox * dt;
            if (damage_gate_) {
                const float per_fed = o.max_life / std::max(params_.person_smoke_collapse_fed, 0.01f);
                fed = gated(o.id, DamageCause::Smoke, {}, {}, fed * per_fed, true, dt) /
                      std::max(per_fed, 1e-6f);
            }
            o.smoke_fed += fed;
            harmed(o, DamageCause::Smoke);
            if (o.smoke_fed >= params_.person_smoke_cough_fed && !o.smoke_endangered) {
                o.smoke_endangered = true;
                events.push_back(event::Endangered{o.id, InjuryCause::Smoke});
            }
            if (o.smoke_fed >= params_.person_smoke_collapse_fed) {
                o.life = 0.0f;
                o.injured = true;
                events.push_back(event::Injured{o.id, InjuryCause::Smoke});
                touch(o);
                continue;
            }
        } else if (o.smoke_fed > 0.0f) {
            o.smoke_fed = decay_exp(o.smoke_fed, params_.person_smoke_recovery_half_life, dt);
        }

        if (o.heat_dose > 0.0f || o.smoke_fed > 0.0f) {
            o.life = std::clamp(
                o.max_life * (1.0f - std::max(o.heat_dose / burn_dose,
                                              o.smoke_fed / std::max(0.01f, params_.person_smoke_collapse_fed))),
                0.0f, o.max_life);
        }
    }

    std::size_t recheck = 0;
    for (const ObjectId id : touched_) {
        ObjectFire* o = object(id);
        if (!o) {
            continue;
        }
        o->touched = false;
        if (!world.exists(id)) {
            continue;
        }
        if (o->kind == ObjectKind::Vehicle) {
            if (o->damaged && o->energy <= 0.0f && !o->destroyed) {
                o->destroyed = true;
                events.push_back(event::Destroyed{o->id});
            }
            if (o->damaged && o->energy > 0.0f && o->energy < o->max_energy * params_.vehicle_smoke_below &&
                !o->smoking) {
                o->smoking = true;
                if (const auto i = index_of(o->own); i != kNone) list(i);
            }
            o->damaged = false;
        }
        const auto previous = o->status;
        update_status(*o, events);
        // Sudden fuel loss can cross both thresholds and leave no active fire to touch us again.
        // Keep those objects at the front for the next tick's second status check.
        if (previous == BurnStatus::Normal && o->status == BurnStatus::HalfBurned &&
            o->burnt >= params_.full_burned_at) {
            touched_[recheck++] = id;
            o->touched = true;
        }
    }
    touched_.resize(recheck);
}

void FireSystem::update_status(ObjectFire& o, std::vector<FireEvent>& events) {
    // Each fire point contributes equally, even when their fuel loads differ.
    float remaining = 0.0f;
    unsigned points = 0;
    visit_fires(o.id, [&](std::uint32_t i) {
        if (start_fuel_[i] > 0.0f) {
            ++points;
            if (!(flags_[i] & kBurntOut)) {
                remaining += std::clamp(fuel_[i] / start_fuel_[i], 0.0f, 1.0f);
            }
        }
    });
    const float share = points ? 1.0f - remaining / static_cast<float>(points) : 0.0f;
    BurnStatus s = o.status;
    if (o.destroyed || (s == BurnStatus::HalfBurned && points && share >= params_.full_burned_at)) {
        s = BurnStatus::FullBurned;
    } else if (points && share > params_.half_burned_at && s == BurnStatus::Normal) {
        s = BurnStatus::HalfBurned;
    }
    if (s != o.status && static_cast<int>(s) > static_cast<int>(o.status)) {
        o.status = s;
        events.push_back(event::BurnStatusChanged{o.id, s});
        if (s == BurnStatus::FullBurned && o.collapses) {
            events.push_back(event::Collapsed{o.id});
        }
    }
    o.burnt = std::max(o.burnt, o.destroyed ? 1.0f : share);
}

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
