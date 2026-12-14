// The fire system: heat, burning, spread, damage and extinguishing (docs/fire.md).
#include "oe/sim/fire.hpp"

#include "oe/sim/world.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace oe::sim {
namespace {

using Clock = std::chrono::steady_clock;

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
bool contains(const std::string& lower_name, std::string_view what) {
    return lower_name.find(what) != std::string::npos;
}

// The fire class of a material, from its name: the original data has no classes.
// A placeholder rule (docs/fire.md, "Fire classes"); scripts and commands can set
// the class of any fire.
FireClass classify(const std::string& name) {
    const std::string n = lower(name);
    if (contains(n, "cooking") || contains(n, "fryer") || contains(n, "kitchen")) {
        return FireClass::CookingOil;
    }
    if (contains(n, "gas")) {
        return FireClass::Gas;
    }
    if (contains(n, "oil") || contains(n, "fuel") || contains(n, "petrol") || contains(n, "diesel") ||
        contains(n, "tank") || contains(n, "barrel")) {
        return FireClass::Liquid;
    }
    if (contains(n, "transformer") || contains(n, "electr") || contains(n, "generator") ||
        contains(n, "lamp")) {
        return FireClass::Electrical;
    }
    if (contains(n, "magnes") || contains(n, "metal")) {
        return FireClass::Metal;
    }
    return FireClass::Solid;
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

std::uint64_t cell_key(std::int32_t cx, std::int32_t cy) {
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(cx)) << 32) | static_cast<std::uint32_t>(cy);
}

} // namespace

// --- Building -------------------------------------------------------------------

std::uint32_t FireSystem::material_index(const std::string& name) {
    if (materials_.empty()) { // 0: defaults for unknown materials
        materials_.push_back({"", 0, 0, 0, 0, 0, 0, 0, 0, false, FireClass::Solid});
        materials_[0].ignition_heat = -1; // marks "use the default parameters"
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
    Material out{m->name,
                 std::max(0.0f, m->ignition_heat),
                 std::max(0.0f, m->heat_output),
                 std::max(0.0f, m->burn_time),
                 std::max(0.0f, m->growth_time),
                 std::max(0.0f, m->cooling),
                 std::max(0.0f, m->heat_resistance),
                 std::max(0.0f, m->force),
                 std::max(0.0f, m->force_radius),
                 m->explodes,
                 classify(m->name)};
    const auto index = static_cast<std::uint32_t>(materials_.size());
    materials_.push_back(std::move(out));
    material_by_name_.emplace(key, index);
    return index;
}

std::uint32_t FireSystem::add_fire(ObjectId owner, const std::string& name, Vec3 local, Vec3 world, float inner,
                                   float outer, std::uint32_t material, bool inside, std::uint8_t flags) {
    const auto i = static_cast<std::uint32_t>(ids_.size());
    const FireId id{next_fire_++};
    ids_.push_back(id);
    owners_.push_back(owner);
    names_.push_back(name);
    local_.push_back(local);
    pos_.push_back(world);
    inner_.push_back(std::max(0.0f, inner));
    outer_.push_back(std::max(inner, outer));
    material_.push_back(material);
    class_.push_back(materials_[material].fire_class);
    flags_.push_back(static_cast<std::uint8_t>(flags | (inside ? kInside : 0)));
    heat_.push_back(0);
    intensity_.push_back(0);
    fuel_.push_back(1);
    smoke_.push_back(0);
    cover_.push_back(0);
    received_.push_back(0);
    smoke_in_.push_back(0);
    relight_.push_back(0);
    index_.emplace(id, i);
    max_inner_ = std::max(max_inner_, inner);
    if (!(flags & kMovable)) {
        static_dirty_ = true;
    }
    return i;
}

void FireSystem::add_object_fires(const World& world, std::uint32_t slot) {
    const ObjectId id = world.id(slot);
    if (object_index_.contains(id)) {
        return;
    }
    const ObjectKind kind = world.kind(slot);
    const auto it = prototypes_.find(lower(world.prototype(slot)));
    const model::FirePrototype* proto = it == prototypes_.end() ? nullptr : &it->second;
    const bool vehicle = kind == ObjectKind::Vehicle, person = kind == ObjectKind::Person;
    std::string own_material = proto ? proto->material : std::string{};
    if (own_material.empty() && vehicle) {
        own_material = "Car";
    } else if (own_material.empty() && person) {
        own_material = "Person";
    }
    const bool has_children = proto && !proto->children.empty();
    if (!vehicle && !person && own_material.empty() && !has_children) {
        return;
    }
    ObjectFire o;
    o.id = id;
    o.kind = kind;
    o.smoke_level_duration = proto ? proto->smoke_level_duration : 0;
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
    if (!own_material.empty()) {
        float inner = params_.object_inner_radius, outer = params_.object_outer_radius;
        if (vehicle) {
            inner = params_.vehicle_inner_radius;
            outer = params_.vehicle_outer_radius;
        } else if (person) {
            inner = params_.person_inner_radius;
            outer = params_.person_outer_radius;
        }
        const std::uint32_t i = add_fire(id, "", {}, at, inner, outer, own_mat, false,
                                         static_cast<std::uint8_t>(kOwnFire | move_flag));
        o.own = ids_[i];
    }
    if (proto) {
        for (const auto& c : proto->children) {
            const std::uint32_t mat = c.material.empty() ? own_mat : material_index(c.material);
            const float inner = c.inner_radius > 0 ? c.inner_radius : params_.object_inner_radius;
            const float outer = c.outer_radius > inner ? c.outer_radius : std::max(inner, params_.object_outer_radius);
            const std::uint32_t i =
                add_fire(id, c.name, c.position, transform(rot, c.position, at), inner, outer, mat, c.inside, move_flag);
            o.children.push_back(ids_[i]);
        }
    }
    object_index_.emplace(id, static_cast<std::uint32_t>(objects_.size()));
    objects_.push_back(std::move(o));
}

void FireSystem::build(const World& world, FireSetup setup) {
    params_ = setup.params;
    source_materials_ = setup.materials;
    prototypes_ = std::move(setup.prototypes);
    material_index(""); // the default material
    for (std::uint32_t s = 0; s < world.size(); ++s) {
        add_object_fires(world, s);
    }
    for (const auto& f : setup.map_fires) {
        add_fire(kNoObject, f.name, f.position, f.position, f.inner_radius, f.outer_radius,
                 material_index(f.material), false, 0);
    }
}

void FireSystem::add_object(const World& world, ObjectId id) {
    material_index("");
    const std::uint32_t s = world.slot(id);
    if (s != World::kNoSlot) {
        add_object_fires(world, s);
    }
}

// --- Lookup -----------------------------------------------------------------------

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
    // Copy: fn may add fires to lists but never fires to objects.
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

// --- Material values, scaled by the parameters ---------------------------------

float FireSystem::ignition_of(std::uint32_t i) const {
    const Material& m = materials_[material_[i]];
    const float base = m.ignition_heat < 0 ? params_.default_ignition_heat : m.ignition_heat;
    return std::max(1.0f, base * params_.ignition_scale);
}

float FireSystem::output_of(std::uint32_t i) const {
    const Material& m = materials_[material_[i]];
    const float base = m.ignition_heat < 0 ? params_.default_heat_output : m.heat_output;
    return std::clamp(base, 0.0f, std::max(0.0f, params_.max_heat_output));
}

float FireSystem::effective_burn_time(std::uint32_t i) const {
    const Material& m = materials_[material_[i]];
    float t = (m.ignition_heat < 0 ? params_.default_burn_time : m.burn_time) * params_.burn_time_scale;
    t = std::max(t, params_.min_burn_time);
    if (flags_[i] & kOwnFire) {
        if (const ObjectFire* o = object(owners_[i])) {
            if (o->kind == ObjectKind::Vehicle) {
                t = std::max(t, params_.vehicle_min_burn_time);
            } else if (o->kind == ObjectKind::Person) {
                t = params_.person_burn_time;
            }
        }
    }
    return std::max(0.1f, t);
}

float FireSystem::effective_growth_time(std::uint32_t i) const {
    const Material& m = materials_[material_[i]];
    const float t = (m.ignition_heat < 0 ? params_.default_growth_time : m.growth_time) * params_.growth_time_scale;
    return std::max({t, params_.min_growth_time, 0.05f});
}


// --- State changes ---------------------------------------------------------------

void FireSystem::list(std::uint32_t i) {
    if (!(flags_[i] & kListed)) {
        flags_[i] |= kListed;
        active_.push_back(i);
    }
}

void FireSystem::start_burning(std::uint32_t i, std::vector<FireEvent>& events) {
    if (flags_[i] & (kBurning | kBurntOut | kDisabled)) {
        return;
    }
    flags_[i] |= kBurning;
    intensity_[i] = std::max(intensity_[i], std::clamp(params_.start_intensity, 0.0f, 1.0f));
    heat_[i] = std::max(heat_[i], ignition_of(i));
    relight_[i] = 0;
    list(i);
    events.push_back(event::Ignited{ids_[i], owners_[i]});
}

void FireSystem::put_out(std::uint32_t i, std::vector<FireEvent>& events) {
    if (!(flags_[i] & kBurning)) {
        return;
    }
    flags_[i] &= static_cast<std::uint8_t>(~kBurning);
    intensity_[i] = 0;
    events.push_back(event::Extinguished{ids_[i], owners_[i]});
}

void FireSystem::burn_out(std::uint32_t i, std::vector<FireEvent>& events) {
    flags_[i] = static_cast<std::uint8_t>((flags_[i] & ~kBurning) | kBurntOut);
    intensity_[i] = 0;
    fuel_[i] = 0;
    heat_[i] = 0;
    events.push_back(event::BurntOut{ids_[i], owners_[i]});
    const Material& m = materials_[material_[i]];
    if (m.explodes) {
        if (owners_[i]) {
            // The object explodes when its own fire burns out; one fire child of a
            // building (a gas tank) explodes on its own.
            ObjectFire* o = object(owners_[i]);
            if (o && !o->exploded && (flags_[i] & kOwnFire)) {
                pending_explosions_.push_back(owners_[i]);
            } else if (!(flags_[i] & kOwnFire)) {
                const float force = m.force > 0 ? m.force : params_.explosion_default_force;
                explode_at(pos_[i], force, m.force_radius, owners_[i], events);
            }
        } else {
            const float force = m.force > 0 ? m.force : params_.explosion_default_force;
            explode_at(pos_[i], force, m.force_radius, kNoObject, events);
        }
    }
}

void FireSystem::ignite(const World& world, ObjectId object_id, FireId fire, float heat,
                        std::vector<FireEvent>& events) {
    (void)world;
    if (heat > 0) {
        for_fires(object_id, fire, [&](std::uint32_t i) {
            heat_[i] += heat;
            list(i);
        });
        return;
    }
    if (!fire && params_.burn_ignites_all < 0.5f) {
        // Only the object's own fire, or its first fire child; the rest catch by spread.
        const ObjectFire* o = object(object_id);
        if (!o) {
            return;
        }
        const FireId first = o->own ? o->own : (o->children.empty() ? kNoFire : o->children.front());
        if (const std::uint32_t i = index_of(first); i != kNone) {
            start_burning(i, events);
        }
        return;
    }
    for_fires(object_id, fire, [&](std::uint32_t i) { start_burning(i, events); });
}

void FireSystem::stop_burning(ObjectId object_id, FireId fire, std::vector<FireEvent>& events) {
    for_fires(object_id, fire, [&](std::uint32_t i) {
        put_out(i, events);
        heat_[i] = 0;
        relight_[i] = 0;
    });
}

void FireSystem::extinguish_all(std::vector<FireEvent>& events) {
    for (const std::uint32_t i : active_) {
        put_out(i, events);
        heat_[i] = 0;
        relight_[i] = 0;
    }
}

float FireSystem::extinguish(ObjectId object_id, FireId fire, Agent agent, float amount, const Vec3* at, ObjectId by,
                             std::vector<FireEvent>& events) {
    if (!(amount > 0) || static_cast<std::size_t>(agent) >= kAgentCount) {
        return 0;
    }
    const AgentParams& ap = params_.agents[static_cast<std::size_t>(agent)];
    // Targets: the burning fires (all fires if none burns: cooling what is about to
    // catch), weighted by nearness to `at`.
    std::vector<std::uint32_t>& targets = scratch_;
    targets.clear();
    for_fires(object_id, fire, [&](std::uint32_t i) {
        if (flags_[i] & kBurning) {
            targets.push_back(i);
        }
    });
    if (targets.empty()) {
        for_fires(object_id, fire, [&](std::uint32_t i) { targets.push_back(i); });
    }
    if (targets.empty()) {
        return 0;
    }
    std::vector<float>& weights = weights_;
    weights.assign(targets.size(), 1.0f);
    if (at) {
        for (std::size_t k = 0; k < targets.size(); ++k) {
            weights[k] = 1.0f / (1.0f + distance3(*at, pos_[targets[k]]) / 500.0f);
        }
    }
    float total = 0;
    for (const float w : weights) {
        total += w;
    }
    float knocked = 0;
    float shock = 0;
    bool flared = false;
    for (std::size_t k = 0; k < targets.size(); ++k) {
        const std::uint32_t i = targets[k];
        const float u = amount * weights[k] / total;
        const float e = ap.effect[static_cast<std::size_t>(class_[i])];
        const float size = std::max(1.0f, output_of(i) / std::max(1.0f, params_.reference_heat));
        const float ignition = ignition_of(i);
        if (e >= 0) {
            const float before = intensity_[i];
            intensity_[i] = std::max(0.0f, intensity_[i] - u * ap.knockdown * e / size);
            knocked += before - intensity_[i];
            heat_[i] = std::max(0.0f, heat_[i] - u * ap.cooling * e * ignition);
            if (e > 0) {
                cover_[i] = std::max(cover_[i], ap.cover_time * std::min(1.0f, e));
            }
            if ((flags_[i] & kBurning) && intensity_[i] < params_.out_below) {
                put_out(i, events);
                relight_[i] = params_.relight_delay;
            }
        } else if (flags_[i] & kBurning) {
            intensity_[i] = std::min(1.0f, intensity_[i] + u * ap.knockdown * (-e) / size);
            heat_[i] += u * (-e) * params_.flare_up_heat * ignition;
            flared = true;
            events.push_back(event::FlaredUp{ids_[i], owners_[i]});
        }
        if (agent == Agent::Water && class_[i] == FireClass::Electrical && (flags_[i] & kBurning)) {
            shock += u;
        }
        list(i);
    }
    (void)flared;
    if (shock > 0 && by) {
        if (ObjectFire* p = object(by); p && p->kind == ObjectKind::Person && p->ignore_energy <= 0) {
            p->life = std::max(0.0f, p->life - shock * params_.shock_damage);
            touch(*p);
        }
    }
    return knocked;
}

void FireSystem::extinguish_area(Vec3 at, float radius, Agent agent, float amount, std::vector<FireEvent>& events) {
    std::vector<std::uint32_t> hit;
    for (const std::uint32_t i : active_) {
        if ((flags_[i] & kBurning) && distance_xy(at, pos_[i]) <= radius + inner_[i]) {
            hit.push_back(i);
        }
    }
    if (hit.empty()) {
        return;
    }
    const float each = amount / static_cast<float>(hit.size());
    for (const std::uint32_t i : hit) {
        extinguish(kNoObject, ids_[i], agent, each, &at, kNoObject, events);
    }
}

void FireSystem::explode(const World& world, ObjectId object_id, float force, std::vector<FireEvent>& events) {
    ObjectFire* o = object(object_id);
    const std::uint32_t slot = world.slot(object_id);
    if (slot == World::kNoSlot) {
        return;
    }
    if (o && o->exploded) {
        return;
    }
    // The material of its own fire, else of its first fire child.
    float radius = 0, f = force;
    if (o) {
        const FireId src = o->own ? o->own : (o->children.empty() ? kNoFire : o->children.front());
        if (const std::uint32_t i = index_of(src); i != kNone) {
            const Material& m = materials_[material_[i]];
            radius = m.force_radius;
            if (!(f > 0)) {
                f = m.force;
            }
        }
    }
    if (!(f > 0)) {
        f = params_.explosion_default_force;
    }
    if (o) {
        o->exploded = true;
        if (o->kind == ObjectKind::Vehicle && !o->destroyed) {
            o->energy = 0;
            o->destroyed = true;
            events.push_back(event::Destroyed{o->id});
        }
        touch(*o);
    }
    explode_at(world.position(slot), f, radius, object_id, events);
    // What is left of it burns.
    if (o && o->kind != ObjectKind::Person) {
        for_fires(object_id, kNoFire, [&](std::uint32_t i) { start_burning(i, events); });
    }
}

void FireSystem::explode_at(Vec3 at, float force, float radius, ObjectId source, std::vector<FireEvent>& events) {
    radius = std::max(radius, params_.explosion_min_radius);
    events.push_back(event::Exploded{source, at, radius, force});
    for (std::uint32_t i = 0; i < ids_.size(); ++i) {
        const float d = distance3(at, pos_[i]);
        if (d >= radius + inner_[i] * params_.target_extent) {
            continue;
        }
        const float falloff = 1.0f - std::clamp(d / radius, 0.0f, 1.0f);
        if (!(flags_[i] & kBurntOut)) {
            heat_[i] += force * params_.explosion_heat * falloff;
            list(i);
        }
        if ((flags_[i] & kOwnFire) && owners_[i] != source) {
            if (ObjectFire* o = object(owners_[i]); o && o->ignore_energy <= 0) {
                const float dmg = force * params_.explosion_damage * falloff;
                if (o->kind == ObjectKind::Vehicle) {
                    o->energy = std::max(0.0f, o->energy - dmg);
                } else if (o->kind == ObjectKind::Person) {
                    o->life = std::max(0.0f, o->life - dmg);
                }
                touch(*o);
            }
        }
    }
}

void FireSystem::set_wind(Vec3 direction, float speed) {
    const float len = length_xy(direction);
    wind_dir_ = len > 1e-6f ? Vec3{direction.x / len, direction.y / len, 0} : Vec3{1, 0, 0};
    wind_speed_ = std::isfinite(speed) ? std::max(0.0f, speed) : 0.0f;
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
    case FireValue::Energy:
        if (o) {
            o->energy = std::clamp(value, 0.0f, std::max(o->max_energy, value));
            o->max_energy = std::max(o->max_energy, o->energy);
            touch(*o);
            done = true;
        }
        break;
    case FireValue::MaxEnergy:
        if (o) {
            o->max_energy = std::max(0.0f, value);
            o->energy = std::min(o->energy, o->max_energy);
            touch(*o);
            done = true;
        }
        break;
    case FireValue::Life:
        if (o) {
            o->life = std::clamp(value, 0.0f, std::max(o->max_life, value));
            o->max_life = std::max(o->max_life, o->life);
            if (o->life > 0) {
                o->injured = false;
            }
            touch(*o);
            done = true;
        }
        break;
    case FireValue::Heat:
        for_fires(object_id, fire, [&](std::uint32_t i) {
            heat_[i] = std::max(0.0f, value);
            list(i);
            if (!(flags_[i] & kBurning) && heat_[i] >= ignition_of(i)) {
                start_burning(i, events);
            }
            done = true;
        });
        break;
    case FireValue::Fuel:
        for_fires(object_id, fire, [&](std::uint32_t i) {
            fuel_[i] = std::clamp(value, 0.0f, 1.0f);
            if (fuel_[i] > 0) {
                flags_[i] &= static_cast<std::uint8_t>(~kBurntOut);
            } else if (flags_[i] & kBurning) {
                burn_out(i, events);
            }
            list(i);
            done = true;
        });
        break;
    case FireValue::Class: {
        const auto c = static_cast<int>(value);
        if (c < 0 || c >= static_cast<int>(kFireClassCount)) {
            return false;
        }
        for_fires(object_id, fire, [&](std::uint32_t i) {
            class_[i] = static_cast<FireClass>(c);
            done = true;
        });
        break;
    }
    case FireValue::Active:
        for_fires(object_id, fire, [&](std::uint32_t i) {
            if (value != 0) {
                flags_[i] &= static_cast<std::uint8_t>(~kDisabled);
            } else {
                put_out(i, events);
                flags_[i] |= kDisabled;
            }
            done = true;
        });
        break;
    case FireValue::Smoking:
        if (o) {
            o->smoking = value != 0;
            done = true;
        }
        break;
    case FireValue::SmokeLevelDuration:
        if (o) {
            o->smoke_level_duration = std::max(0.0f, value);
            done = true;
        }
        break;
    case FireValue::IgnoreEnergy:
        if (o) {
            o->ignore_energy += value > 0 ? 1 : -1;
            o->ignore_energy = std::max(0, o->ignore_energy);
            done = true;
        }
        break;
    case FireValue::BurnStatus:
        if (o) {
            const auto s = static_cast<int>(value);
            if (s != 1 && s != 2 && s != 4) {
                return false;
            }
            const auto status = static_cast<BurnStatus>(s);
            if (status == BurnStatus::Normal) {
                // Restored: fuel back, fires out, damage repaired.
                for_fires(object_id, kNoFire, [&](std::uint32_t i) {
                    put_out(i, events);
                    flags_[i] &= static_cast<std::uint8_t>(~kBurntOut);
                    fuel_[i] = 1;
                    heat_[i] = 0;
                    smoke_[i] = 0;
                });
                o->destroyed = o->exploded = o->injured = false;
                o->energy = o->max_energy;
                o->life = o->max_life;
            } else {
                const float fuel = status == BurnStatus::FullBurned ? 0.0f : 1.0f - params_.half_burned_at;
                for_fires(object_id, kNoFire, [&](std::uint32_t i) {
                    if (status == BurnStatus::FullBurned) {
                        put_out(i, events);
                        flags_[i] |= kBurntOut;
                    }
                    fuel_[i] = std::min(fuel_[i], fuel);
                });
            }
            if (o->status != status) {
                o->status = status;
                events.push_back(event::BurnStatusChanged{o->id, status});
            }
            touch(*o);
            done = true;
        }
        break;
    }
    return done;
}

// --- Update ---------------------------------------------------------------------

void FireSystem::touch(ObjectFire& o) {
    if (!o.touched) {
        o.touched = true;
        touched_.push_back(o.id);
    }
}

void FireSystem::remove_dead(const World& world) {
    // Fires whose owner is gone; swap-remove from every array.
    bool removed = false;
    for (std::uint32_t i = 0; i < ids_.size();) {
        if (!owners_[i] || world.exists(owners_[i])) {
            ++i;
            continue;
        }
        removed = true;
        index_.erase(ids_[i]);
        const auto last = static_cast<std::uint32_t>(ids_.size() - 1);
        if (i != last) {
            ids_[i] = ids_[last];
            owners_[i] = owners_[last];
            names_[i] = std::move(names_[last]);
            local_[i] = local_[last];
            pos_[i] = pos_[last];
            inner_[i] = inner_[last];
            outer_[i] = outer_[last];
            material_[i] = material_[last];
            class_[i] = class_[last];
            flags_[i] = flags_[last];
            heat_[i] = heat_[last];
            intensity_[i] = intensity_[last];
            fuel_[i] = fuel_[last];
            smoke_[i] = smoke_[last];
            cover_[i] = cover_[last];
            received_[i] = received_[last];
            smoke_in_[i] = smoke_in_[last];
            relight_[i] = relight_[last];
            index_[ids_[i]] = i;
        }
        ids_.pop_back();
        owners_.pop_back();
        names_.pop_back();
        local_.pop_back();
        pos_.pop_back();
        inner_.pop_back();
        outer_.pop_back();
        material_.pop_back();
        class_.pop_back();
        flags_.pop_back();
        heat_.pop_back();
        intensity_.pop_back();
        fuel_.pop_back();
        smoke_.pop_back();
        cover_.pop_back();
        received_.pop_back();
        smoke_in_.pop_back();
        relight_.pop_back();
    }
    if (!removed) {
        return;
    }
    // Objects that are gone.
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
    // Lists that hold indices.
    active_.clear();
    heated_.clear();
    for (std::uint32_t i = 0; i < ids_.size(); ++i) {
        if (flags_[i] & kListed) {
            active_.push_back(i);
        }
        if (received_[i] > 0 || smoke_in_[i] > 0) {
            heated_.push_back(i);
        }
    }
    static_dirty_ = true;
}

void FireSystem::rebuild_cells(const World& world) {
    const float cell = std::max(64.0f, params_.grid_cell);
    auto key_of = [&](Vec3 p) {
        return cell_key(static_cast<std::int32_t>(std::floor(p.x / cell)),
                        static_cast<std::int32_t>(std::floor(p.y / cell)));
    };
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
        // A new pass: drop fires whose owner is gone (only here, so that indices hold
        // for the whole pass) and sort the fires into cells.
        remove_dead(world);
        rebuild_cells(world);
        spread_slices_ = static_cast<std::uint32_t>(
            std::clamp(std::lround(params_.spread_interval / std::max(dt, 1e-4f)), 1L, 64L));
        pairs_next_ = 0;
    }
    received_next_.resize(ids_.size(), 0.0f);
    smoke_next_.resize(ids_.size(), 0.0f);

    const float cell = cells_size_;
    const float wind = wind_speed_ * params_.wind_spread;
    const auto& cls_smoke = params_.class_smoke;
    std::uint32_t pairs = 0;
    const std::uint32_t slices = spread_slices_, phase = spread_phase_;
    for (const std::uint32_t s : active_) {
        if (!(flags_[s] & kBurning) || s % slices != phase || s >= received_next_.size()) {
            continue;
        }
        const float output = intensity_[s] * output_of(s) * params_.spread_scale;
        const float smoke = std::min(1.0f, intensity_[s] * cls_smoke[static_cast<std::size_t>(class_[s])]);
        const float reach = std::max(inner_[s] + 1.0f, outer_[s] * params_.range_scale);
        const float search = reach + max_inner_ * params_.target_extent;
        const Vec3 at = pos_[s];
        const auto x0 = static_cast<std::int32_t>(std::floor((at.x - search) / cell));
        const auto x1 = static_cast<std::int32_t>(std::floor((at.x + search) / cell));
        const auto y0 = static_cast<std::int32_t>(std::floor((at.y - search) / cell));
        const auto y1 = static_cast<std::int32_t>(std::floor((at.y + search) / cell));
        const bool s_inside = flags_[s] & kInside;
        auto visit = [&](std::uint32_t t) {
            if (t == s) {
                return;
            }
            ++pairs;
            const float dx = pos_[t].x - at.x, dy = pos_[t].y - at.y, dz = pos_[t].z - at.z;
            const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
            const float d_eff = std::max(0.0f, d - inner_[t] * params_.target_extent);
            if (d_eff >= reach) {
                return;
            }
            float f = 1.0f;
            if (d_eff > inner_[s]) {
                const float r = 1.0f - (d_eff - inner_[s]) / (reach - inner_[s]);
                f = r * r;
            }
            const bool t_inside = flags_[t] & kInside;
            if (s_inside != t_inside) {
                f *= params_.wall_factor;
            } else if (s_inside && owners_[s] != owners_[t]) {
                f *= params_.wall_factor * params_.wall_factor;
            }
            float w = 1.0f;
            if (wind > 0) {
                const float dxy = std::sqrt(dx * dx + dy * dy);
                if (dxy > 1.0f) {
                    const float c = (wind_dir_.x * dx + wind_dir_.y * dy) / dxy;
                    w = std::max(params_.wind_min_factor, 1.0f + wind * c);
                }
            }
            if (t >= received_next_.size()) {
                return; // added during this pass: heated from the next one
            }
            if (received_next_[t] == 0 && smoke_next_[t] == 0) {
                heated_next_.push_back(t);
            }
            received_next_[t] += output * f * w;
            smoke_next_[t] += smoke * f * w;
        };
        for (std::int32_t cx = x0; cx <= x1; ++cx) {
            for (std::int32_t cy = y0; cy <= y1; ++cy) {
                const std::uint64_t key = cell_key(cx, cy);
                for (const auto* cells : {&static_cells_, &moving_cells_}) {
                    auto it = std::lower_bound(cells->begin(), cells->end(), std::pair<std::uint64_t, std::uint32_t>{key, 0});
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
    // The pass is complete: its heat and smoke replace the last pass's.
    spread_phase_ = 0;
    for (const std::uint32_t i : heated_) {
        if (i < ids_.size()) {
            received_[i] = 0;
            smoke_in_[i] = 0;
        }
    }
    for (const std::uint32_t t : heated_next_) {
        received_[t] = received_next_[t];
        smoke_in_[t] = smoke_next_[t];
        received_next_[t] = 0;
        smoke_next_[t] = 0;
        list(t);
    }
    heated_.swap(heated_next_);
    heated_next_.clear();
    stats_.spread_pairs = pairs_next_;
}

void FireSystem::update(const World& world, float dt, std::vector<FireEvent>& events) {
    const auto t0 = Clock::now();
    material_index("");
    spread(world, dt);
    const auto t1 = Clock::now();
    stats_.spread_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

    // Fires.
    const float smoke_fall = params_.smoke_decay_time > 0 ? dt / params_.smoke_decay_time : 1.0f;
    const std::size_t n = active_.size();
    for (std::size_t k = 0; k < n; ++k) {
        const std::uint32_t i = active_[k];
        const Material& m = materials_[material_[i]];
        const bool defaults = m.ignition_heat < 0;
        const bool covered = cover_[i] > 0;
        cover_[i] = std::max(0.0f, cover_[i] - dt);
        const float ignition = ignition_of(i);
        const bool person_fire = (flags_[i] & kOwnFire) && [&] {
            const ObjectFire* o = object(owners_[i]);
            return o && o->kind == ObjectKind::Person;
        }();
        if (flags_[i] & kBurning) {
            if (!covered) {
                intensity_[i] = std::min(1.0f, intensity_[i] + dt / effective_growth_time(i));
            }
            fuel_[i] -= dt * intensity_[i] / effective_burn_time(i);
            smoke_[i] = std::min(1.0f, intensity_[i] * params_.class_smoke[static_cast<std::size_t>(class_[i])]);
            heat_[i] = std::max(heat_[i], ignition * (1.0f + intensity_[i]));
            if (fuel_[i] <= 0) {
                burn_out(i, events);
            } else if (intensity_[i] < params_.out_below) {
                put_out(i, events);
                relight_[i] = params_.relight_delay;
            }
        } else {
            const float resistance = (defaults ? 0.0f : m.heat_resistance) * params_.resistance_scale;
            const float cooling = (defaults ? params_.default_cooling : m.cooling) * params_.cooling_scale;
            const float net = received_[i] - resistance;
            const float loss = heat_[i] * params_.heat_loss_rate;
            if (net > 0 && !covered && !(flags_[i] & kBurntOut)) {
                heat_[i] = std::max(0.0f, heat_[i] + (net - loss) * dt);
            } else {
                heat_[i] = std::max(0.0f, heat_[i] - (cooling + loss) * dt);
            }
            if (heat_[i] < ignition * 1e-4f && net <= 0) {
                heat_[i] = 0; // proportional loss alone never reaches 0
            }
            smoke_[i] = std::max(0.0f, smoke_[i] - smoke_fall);
            const bool may_burn = !(flags_[i] & (kBurntOut | kDisabled)) && !covered &&
                                  (!person_fire || params_.person_ignites >= 0.5f);
            if (relight_[i] > 0) {
                // Put out with heat left: it flares up again unless it was cooled.
                relight_[i] -= dt;
                if (relight_[i] <= 0) {
                    relight_[i] = 0;
                    if (may_burn && heat_[i] >= ignition * params_.reignite_share) {
                        start_burning(i, events);
                    }
                }
            } else if (may_burn && heat_[i] >= ignition) {
                start_burning(i, events);
            }
        }
        if (flags_[i] & kOwnFire) {
            if (ObjectFire* o = object(owners_[i])) {
                touch(*o);
            }
        } else if (owners_[i]) {
            if (ObjectFire* o = object(owners_[i])) {
                touch(*o);
            }
        }
    }
    // Drop fires with nothing going on from the list.
    std::size_t out = 0;
    for (std::size_t k = 0; k < active_.size(); ++k) {
        const std::uint32_t i = active_[k];
        const bool keep = (flags_[i] & kBurning) || heat_[i] > 0 || smoke_[i] > 0 || cover_[i] > 0 ||
                          received_[i] > 0 || smoke_in_[i] > 0 || relight_[i] > 0;
        if (keep) {
            active_[out++] = i;
        } else {
            flags_[i] &= static_cast<std::uint8_t>(~kListed);
        }
    }
    active_.resize(out);

    const auto t2 = Clock::now();
    update_objects(world, dt, events);
    stats_.objects_ms = std::chrono::duration<double, std::milli>(Clock::now() - t2).count();

    stats_.fires = static_cast<std::uint32_t>(ids_.size());
    stats_.active = static_cast<std::uint32_t>(active_.size());
    stats_.burning = 0;
    for (const std::uint32_t i : active_) {
        stats_.burning += (flags_[i] & kBurning) ? 1u : 0u;
    }
    stats_.ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

void FireSystem::update_objects(const World& world, float dt, std::vector<FireEvent>& events) {
    // Damage to vehicles and persons, burn status of every object a fire touched.
    std::size_t out = 0;
    for (std::size_t k = 0; k < touched_.size(); ++k) {
        ObjectFire* o = object(touched_[k]);
        if (!o) {
            continue;
        }
        bool busy = false;
        const std::uint32_t own = o->own ? index_of(o->own) : kNone;
        if (own != kNone && o->ignore_energy <= 0) {
            const Material& m = materials_[material_[own]];
            const float resistance = (m.ignition_heat < 0 ? 0.0f : m.heat_resistance) * params_.resistance_scale;
            const float net = std::max(0.0f, received_[own] - resistance);
            const float burning = (flags_[own] & kBurning) ? intensity_[own] : 0.0f;
            if (o->kind == ObjectKind::Vehicle && !o->destroyed) {
                o->energy -= (net * params_.vehicle_heat_damage + burning * params_.vehicle_burn_damage) * dt;
                if (o->energy <= 0) {
                    o->energy = 0;
                    o->destroyed = true;
                    events.push_back(event::Destroyed{o->id});
                    if (materials_[material_[own]].explodes && !o->exploded && burning > 0) {
                        pending_explosions_.push_back(o->id);
                    }
                }
            } else if (o->kind == ObjectKind::Person && !o->injured) {
                const float heat_loss = (net * params_.person_heat_damage + burning * params_.person_burn_damage) * dt;
                const float smoke_loss = std::min(1.0f, smoke_in_[own]) * params_.person_smoke_damage * dt;
                o->life -= heat_loss + smoke_loss;
                if (o->life <= 0) {
                    o->life = 0;
                    o->injured = true;
                    events.push_back(event::Injured{o->id, smoke_loss > heat_loss});
                }
            }
            busy = net > 0 || burning > 0 || smoke_in_[own] > 0;
        }
        if (o->kind == ObjectKind::Person && o->life <= 0 && !o->injured) {
            o->injured = true;
            events.push_back(event::Injured{o->id, false});
        }
        update_status(*o, events);
        // Still something going on?
        for_fires(o->id, kNoFire, [&](std::uint32_t i) { busy = busy || (flags_[i] & kListed); });
        if (busy) {
            touched_[out++] = o->id;
        } else {
            o->touched = false;
        }
    }
    touched_.resize(out);
    // Explosions decided this tick (objects whose fire burnt out or that were destroyed).
    for (std::size_t k = 0; k < pending_explosions_.size(); ++k) {
        explode(world, pending_explosions_[k], 0, events);
    }
    pending_explosions_.clear();
}

void FireSystem::update_status(ObjectFire& o, std::vector<FireEvent>& events) {
    float burnt = 0;
    int count = 0;
    bool burning = false;
    for_fires(o.id, kNoFire, [&](std::uint32_t i) {
        burning = burning || (flags_[i] & kBurning);
        // A person's own fire does not burn the person down.
        if ((flags_[i] & kOwnFire) && o.kind == ObjectKind::Person) {
            return;
        }
        burnt += 1.0f - std::clamp(fuel_[i], 0.0f, 1.0f);
        ++count;
    });
    const float share = count > 0 ? burnt / static_cast<float>(count) : 0.0f;
    BurnStatus s = o.status;
    if (o.destroyed || (count > 0 && share >= params_.full_burned_at && !burning)) {
        s = BurnStatus::FullBurned;
    } else if (count > 0 && share >= params_.half_burned_at && s == BurnStatus::Normal) {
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

// --- Queries ----------------------------------------------------------------------

bool FireSystem::has_fire(ObjectId id) const {
    const ObjectFire* o = object(id);
    return o && (o->own || !o->children.empty());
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

bool FireSystem::is_smouldering(ObjectId id) const {
    return any_fire(id, [&](std::uint32_t i) {
        return !(flags_[i] & kBurning) && relight_[i] > 0 && heat_[i] >= ignition_of(i) * params_.reignite_share;
    });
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
            n += i != kNone && (flags_[i] & kBurning) ? 1 : 0;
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
        const std::uint32_t i = index_of(c);
        if (i != kNone && equal_ci(names_[i], name)) {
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
    const Material& m = materials_[material_[i]];
    FireInfo f;
    f.id = id;
    f.object = owners_[i];
    f.name = names_[i];
    f.position = pos_[i];
    f.fire_class = class_[i];
    f.material = m.name;
    f.heat = heat_[i];
    f.ignition_heat = ignition_of(i);
    f.heat_output = m.ignition_heat < 0 ? params_.default_heat_output : m.heat_output;
    f.intensity = intensity_[i];
    f.fuel = fuel_[i];
    f.smoke = smoke_[i];
    f.inner_radius = inner_[i];
    f.outer_radius = outer_[i];
    f.burning = flags_[i] & kBurning;
    f.burnt_out = flags_[i] & kBurntOut;
    f.inside = flags_[i] & kInside;
    f.active = !(flags_[i] & kDisabled);
    return f;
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
    std::sort(out.begin(), out.end());
    return out;
}

void FireSystem::burning_objects(std::vector<ObjectId>& out) const {
    out.clear();
    for (const std::uint32_t i : active_) {
        if ((flags_[i] & kBurning) && owners_[i]) {
            out.push_back(owners_[i]);
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
}

std::size_t FireSystem::num_burning_objects() const {
    std::vector<ObjectId> ids;
    burning_objects(ids);
    return ids.size();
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
bool FireSystem::is_smoking(ObjectId id) const {
    const ObjectFire* o = object(id);
    if (!o) {
        return false;
    }
    if (o->smoking || (o->kind == ObjectKind::Vehicle && o->max_energy > 0 &&
                       o->energy < o->max_energy * params_.vehicle_smoke_below)) {
        return true;
    }
    return any_fire(id, [&](std::uint32_t i) { return smoke_[i] > 0.05f; });
}
float FireSystem::smoke_level_duration(ObjectId id) const {
    const ObjectFire* o = object(id);
    return o ? o->smoke_level_duration : 0.0f;
}
float FireSystem::heat(ObjectId id) const {
    float h = 0;
    visit_fires(id, [&](std::uint32_t i) { h = std::max(h, heat_[i]); });
    return h;
}
float FireSystem::intensity(ObjectId id) const {
    float v = 0;
    visit_fires(id, [&](std::uint32_t i) { v = std::max(v, intensity_[i]); });
    return v;
}
float FireSystem::fuel(ObjectId id) const {
    float sum = 0;
    int n = 0;
    visit_fires(id, [&](std::uint32_t i) {
        sum += fuel_[i];
        ++n;
    });
    return n > 0 ? sum / static_cast<float>(n) : 1.0f;
}
FireClass FireSystem::fire_class(ObjectId id) const {
    FireClass c = FireClass::Solid;
    bool found = false;
    visit_fires(id, [&](std::uint32_t i) {
        if (!found) {
            c = class_[i];
            found = true;
        }
    });
    return c;
}
bool FireSystem::exploded(ObjectId id) const {
    const ObjectFire* o = object(id);
    return o && o->exploded;
}

float FireSystem::smoke_at(Vec3 p) const {
    float s = 0;
    for (const std::uint32_t i : active_) {
        if (smoke_[i] <= 0) {
            continue;
        }
        const float reach = std::max(inner_[i] + 1.0f, outer_[i] * params_.range_scale);
        const float d = distance3(p, pos_[i]);
        if (d < reach) {
            const float f = d <= inner_[i] ? 1.0f : 1.0f - (d - inner_[i]) / (reach - inner_[i]);
            s += smoke_[i] * f;
        }
    }
    return std::min(1.0f, s);
}

void FireSystem::write_emitters(std::vector<FireEmitter>& out) const {
    out.clear();
    for (const std::uint32_t i : active_) {
        if (!(flags_[i] & kBurning) && smoke_[i] <= 0.01f) {
            continue;
        }
        FireEmitter e;
        e.fire = ids_[i];
        e.object = owners_[i];
        e.position = pos_[i];
        e.size = inner_[i];
        e.intensity = (flags_[i] & kBurning) ? intensity_[i] : 0.0f;
        e.smoke = smoke_[i];
        e.fire_class = class_[i];
        e.inside = flags_[i] & kInside;
        out.push_back(e);
    }
    std::sort(out.begin(), out.end(), [](const FireEmitter& a, const FireEmitter& b) { return a.fire < b.fire; });
}

void FireSystem::write_burn_amounts(std::vector<BurnAmount>& out) const {
    out.clear();
    for (const ObjectFire& o : objects_) {
        if (o.burnt > 0 || o.status != BurnStatus::Normal) {
            out.push_back({o.id, std::clamp(o.burnt, 0.0f, 1.0f), o.status});
        }
    }
    std::sort(out.begin(), out.end(), [](const BurnAmount& a, const BurnAmount& b) { return a.object < b.object; });
}

} // namespace oe::sim
