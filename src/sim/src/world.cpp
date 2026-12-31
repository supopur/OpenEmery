#include "oe/sim/world.hpp"

#include <utility>

#include <algorithm>
#include <cmath>

namespace oe::sim {
namespace {

std::string name_key(std::string_view name) {
    std::string key(name);
    for (char& c : key) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return key;
}

SpatialGroup spatial_group(ObjectKind kind) {
    switch (kind) {
    case ObjectKind::Person:
        return SpatialGroup::Person;
    case ObjectKind::Vehicle:
        return SpatialGroup::Vehicle;
    case ObjectKind::House:
    case ObjectKind::OpenHouse:
        return SpatialGroup::House;
    case ObjectKind::Object:
        break;
    }
    return SpatialGroup::Object;
}

} // namespace

void World::set_selection_mask(std::uint32_t slot, std::uint64_t mask) {
    if (mask) {
        selected_by_[ids_[slot]] = mask;
    } else {
        selected_by_.erase(ids_[slot]);
    }
    set_flags(slot, mask ? flags_[slot] | kSelected : flags_[slot] & ~kSelected);
}

void World::record_change(ObjectId id) {
    constexpr std::size_t kJournalSize = 512;
    if (static_changes_.empty()) {
        static_changes_.resize(kJournalSize);
    }
    static_changes_[static_revision_ % kJournalSize] = id;
    ++static_revision_;
}

bool World::static_changes_since(std::uint64_t revision, std::vector<ObjectId>& out) const {
    out.clear();
    if (revision == 0 || revision > static_revision_ || static_revision_ - revision > static_changes_.size()) {
        return false;
    }
    for (; revision < static_revision_; ++revision) {
        out.push_back(static_changes_[revision % static_changes_.size()]);
    }
    return true;
}

ObjectId World::create(const ObjectSpec& spec) {
    ObjectId id = spec.id ? spec.id : ObjectId{next_id_};
    if (!id || slots_.count(id)) {
        return kNoObject;
    }
    next_id_ = std::max(next_id_, id.value + 1);
    record_change(id);
    const auto s = static_cast<std::uint32_t>(ids_.size());
    prototype_stamps_.push_back(++catalog_revision_);
    ids_.push_back(id);
    kinds_.push_back(spec.kind);
    positions_.push_back(spec.position);
    rotations_.push_back(spec.rotation);
    flags_.push_back(spec.flags);
    user_data_.push_back(0);
    radii_.push_back(spec.radius);
    radii_xy_.push_back(spec.radius_xy);
    owners_.push_back(spec.owner);
    movers_of_.push_back(kNoSlot);
    names_.push_back(spec.name);
    named_slots_[name_key(spec.name)].push_back(s);
    prototypes_.push_back(spec.prototype);
    models_.emplace_back();
    commands_.emplace_back();
    for (const std::string& name : spec.commands) {
        if (!name.empty() && find_command(s, name) == nullptr) {
            commands_.back().push_back({name, true});
        }
    }
    slots_.emplace(id, s);
    spatial_.add(s, spatial_group(spec.kind), spec.position, spec.radius_xy);
    return id;
}

const WaterAirState& World::water_air(ObjectId id) const {
    static const WaterAirState kDefault;
    const auto it = water_air_.find(id);
    return it == water_air_.end() ? kDefault : it->second;
}

const CombatState& World::combat(ObjectId id) const {
    static const CombatState kDefault;
    const auto it = combat_.find(id);
    return it == combat_.end() ? kDefault : it->second;
}

const LightState& World::lights(ObjectId id) const {
    static const LightState kDefault;
    const auto it = lights_.find(id);
    return it == lights_.end() ? kDefault : it->second;
}

const LadderState& World::ladder(ObjectId id) const {
    static const LadderState kDefault;
    const auto it = ladders_.find(id);
    return it == ladders_.end() ? kDefault : it->second;
}

const HouseState& World::house_state(ObjectId id) const {
    static const HouseState kDefault;
    const auto it = houses_.find(id);
    return it == houses_.end() ? kDefault : it->second;
}

const AnimState& World::anim_state(ObjectId id) const {
    static const AnimState kDefault;
    const auto it = anims_.find(id);
    return it == anims_.end() ? kDefault : it->second;
}

bool World::remove(ObjectId id) {
    const std::uint32_t s = slot(id);
    if (s == kNoSlot) {
        return false;
    }
    record_change(id);
    // The person in a ladder's basket stays behind when the ladder goes.
    if (const auto it = ladders_.find(id); it != ladders_.end() && it->second.basket_person) {
        if (Mover* p = mover(it->second.basket_person)) {
            p->vehicle = kNoObject;
        }
    }
    // Passengers go with their vehicle; a person leaves the vehicle it is in.
    if (Mover* m = mover(id)) {
        // A trapped patient is not cargo. A script removing the wreck leaves the patient behind.
        if (Mover* p = mover(m->enclosed_person); p && p->vehicle == id) {
            p->vehicle = kNoObject;
            set_flags(p->slot, flags(p->slot) & ~(kHidden | kInVehicle));
        }
        std::vector<ObjectId> inside = m->passengers;
        inside.insert(inside.end(), m->transports.begin(), m->transports.end());
        if (m->stretcher_patient) inside.push_back(m->stretcher_patient);
        const ObjectId vehicle = m->vehicle;
        for (ObjectId p : inside) {
            remove(p);
        }
        if (const auto it = ladders_.find(vehicle); it != ladders_.end() && it->second.basket_person == id) {
            it->second.basket_person = kNoObject;
            it->second.cannon_in_use = false;
        }
        if (Mover* v = mover(vehicle)) {
            std::erase(v->passengers, id);
            std::erase(v->transports, id);
            if (v->stretcher_patient == id) v->stretcher_patient = kNoObject;
        }
    }
    const std::uint32_t s2 = slot(id); // unchanged unless a passenger was swapped into it
    const std::uint32_t mi = movers_of_[s2];
    if (mi != kNoSlot) {
        movers_.erase(movers_.begin() + mi);
        reindex_movers(mi);
    }
    selected_by_.erase(id);
    houses_.erase(id);
    combat_.erase(id);
    lights_.erase(id);
    anims_.erase(id);
    ladders_.erase(id);
    water_air_.erase(id);
    data_.erase(DataOwner::of(id));
    tags_.erase(id);
    timers_.cancel_object(id);
    events_.unsubscribe_object(id);
    script_ui_.destroy_object(id);
    spatial_.remove(s2);
    // Swap with the last slot.
    const std::uint32_t last = static_cast<std::uint32_t>(ids_.size() - 1);
    // A name can belong to many objects. Keep the same order as a linear scan
    // even when the last object moves into the middle of a different group.
    auto removed = named_slots_.find(name_key(names_[s2]));
    auto moved = named_slots_.find(name_key(names_[last]));
    if (removed == moved) {
        removed->second.pop_back();
    } else {
        auto& from = removed->second;
        from.erase(std::lower_bound(from.begin(), from.end(), s2));
        auto& to = moved->second;
        to.pop_back();
        to.insert(std::lower_bound(to.begin(), to.end(), s2), s2);
    }
    if (removed->second.empty()) named_slots_.erase(removed);
    if (s2 != last) {
        ids_[s2] = ids_[last];
        kinds_[s2] = kinds_[last];
        positions_[s2] = positions_[last];
        rotations_[s2] = rotations_[last];
        flags_[s2] = flags_[last];
        user_data_[s2] = user_data_[last];
        radii_[s2] = radii_[last];
        radii_xy_[s2] = radii_xy_[last];
        owners_[s2] = owners_[last];
        movers_of_[s2] = movers_of_[last];
        names_[s2] = std::move(names_[last]);
        prototype_stamps_[s2] = prototype_stamps_[last];
        prototypes_[s2] = std::move(prototypes_[last]);
        models_[s2] = std::move(models_[last]);
        commands_[s2] = std::move(commands_[last]);
        slots_[ids_[s2]] = s2;
        if (movers_of_[s2] != kNoSlot) {
            movers_[movers_of_[s2]].slot = s2;
        }
    }
    ++catalog_revision_;
    ids_.pop_back();
    kinds_.pop_back();
    positions_.pop_back();
    rotations_.pop_back();
    flags_.pop_back();
    user_data_.pop_back();
    radii_.pop_back();
    radii_xy_.pop_back();
    owners_.pop_back();
    movers_of_.pop_back();
    names_.pop_back();
    prototype_stamps_.pop_back();
    prototypes_.pop_back();
    models_.pop_back();
    commands_.pop_back();
    slots_.erase(id);
    return true;
}

std::uint32_t World::slot(ObjectId id) const {
    const auto it = slots_.find(id);
    return it == slots_.end() ? kNoSlot : it->second;
}

std::span<const std::uint32_t> World::named_slots(std::string_view name) const {
    const auto it = named_slots_.find(name_key(name));
    if (it == named_slots_.end()) return {};
    return it->second;
}

ObjectId World::find_by_name(const std::string& name) const {
    const auto matches = named_slots(name);
    return matches.empty() ? kNoObject : ids_[matches.front()];
}

bool same_command_name(std::string_view a, std::string_view b) {
    auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [&](char x, char y) { return lower(x) == lower(y); });
}

const ObjectCommand* World::find_command(std::uint32_t s, std::string_view name) const {
    for (const ObjectCommand& c : commands_[s]) {
        if (same_command_name(c.name, name)) {
            return &c;
        }
    }
    return nullptr;
}

ObjectCommand* World::find_command(std::uint32_t s, std::string_view name) {
    return const_cast<ObjectCommand*>(std::as_const(*this).find_command(s, name));
}

Mover* World::mover(ObjectId id) {
    const std::uint32_t s = slot(id);
    return s == kNoSlot || movers_of_[s] == kNoSlot ? nullptr : &movers_[movers_of_[s]];
}

const Mover* World::mover(ObjectId id) const {
    const std::uint32_t s = slot(id);
    return s == kNoSlot || movers_of_[s] == kNoSlot ? nullptr : &movers_[movers_of_[s]];
}

Mover& World::ensure_mover(ObjectId id, const MoverParams& params) {
    if (Mover* m = mover(id)) {
        return *m;
    }
    const std::uint32_t s = slot(id);
    record_change(id);
    Mover m;
    m.id = id;
    m.slot = s;
    m.params = params;
    m.default_max_speed = params.max_speed;
    const Mat3& r = rotations_[s];
    m.heading = r.m[0][0] == 0 && r.m[1][0] == 0 ? 0.0f : std::atan2(r.m[1][0], r.m[0][0]);
    const auto it = std::lower_bound(movers_.begin(), movers_.end(), id,
                                     [](const Mover& a, ObjectId b) { return a.id < b; });
    const auto index = static_cast<std::size_t>(it - movers_.begin());
    movers_.insert(it, std::move(m));
    reindex_movers(index);
    return movers_[index];
}

void World::reindex_movers(std::size_t from) {
    for (std::size_t i = from; i < movers_.size(); ++i) {
        movers_of_[movers_[i].slot] = static_cast<std::uint32_t>(i);
    }
}

} // namespace oe::sim
