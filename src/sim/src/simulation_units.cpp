#include "oe/sim/simulation.hpp"
#include "simulation_names.hpp"
#include "simulation_placement.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <utility>

namespace oe::sim {

using detail::equal_ci;
using detail::fold_ascii;
using detail::lower_ascii;
using detail::rotate;
using detail::unrotate;

namespace {

// Vehicle placement and script queries look up the same long paths many times.
// Only the iterator escapes this call. Workers never share the folding buffer.
auto find_prototype(const auto& index, const std::string& path) {
    if (path.size() > 4096) return index.find(lower_ascii(path));
    thread_local std::string key;
    key.assign(path);
    fold_ascii(key);
    return index.find(key);
}

constexpr std::uint32_t kEntranceLocked = 1u << 1;

// Sample only this house's floor, not the terrain that can also be walkable below it.
// The door pivot and the ends of a straight route need not be at the height underfoot.
std::optional<float> house_floor(const World& world, const SimSetup& setup, ObjectId house, Vec3 at) {
    const auto slot = world.slot(house);
    if (slot == World::kNoSlot || world.kind(slot) != ObjectKind::OpenHouse) return std::nullopt;
    const auto parts = find_prototype(setup.interior_meshes, world.prototype(slot));
    if (parts == setup.interior_meshes.end()) return std::nullopt;
    const auto origin = world.position(slot);
    const auto& rotation = world.rotation(slot);
    // Test in the house's own space: the query is unrotated once, not every vertex.
    at = unrotate(rotation, at - origin);
    std::optional<float> floor;
    constexpr float kEdge = 1e-5f; // round-off at shared triangle edges
    for (const auto& part : parts->second) {
        if (!part.walkable || part.indices.size() % 3 != 0) continue;
        const auto& vertices = part.vertices;
        for (std::size_t i = 0; i < part.indices.size(); i += 3) {
            const auto ia = part.indices[i], ib = part.indices[i + 1], ic = part.indices[i + 2];
            if (ia >= vertices.size() || ib >= vertices.size() || ic >= vertices.size()) continue;
            const auto& a = vertices[ia];
            const auto& b = vertices[ib];
            const auto& c = vertices[ic];
            const float min_x = std::min({a.x, b.x, c.x}), max_x = std::max({a.x, b.x, c.x});
            const float min_y = std::min({a.y, b.y, c.y}), max_y = std::max({a.y, b.y, c.y});
            if (at.x < min_x - kEdge || at.x > max_x + kEdge || at.y < min_y - kEdge ||
                at.y > max_y + kEdge) {
                continue;
            }
            const auto ab = b - a;
            const auto ac = c - a;
            const auto p = at - a;
            // Same upward, below-45-degree slope test as the walk mesh. Reject slab undersides.
            const float nz = ab.x * ac.y - ab.y * ac.x;
            if (!(nz > 0)) continue;
            const float u = (p.x * ac.y - p.y * ac.x) / nz;
            const float v = (ab.x * p.y - ab.y * p.x) / nz;
            if (u < -kEdge || v < -kEdge || u + v > 1 + kEdge) continue;
            const float nx = ab.y * ac.z - ab.z * ac.y;
            const float ny = ab.z * ac.x - ab.x * ac.z;
            if (!(nz * nz > nx * nx + ny * ny)) continue;
            const float z = a.z + u * ab.z + v * ac.z;
            if (std::isfinite(z) && (!floor || std::abs(z - at.z) < std::abs(*floor - at.z))) {
                floor = z;
            }
        }
    }
    if (floor) *floor = origin.z + rotate(rotation, {at.x, at.y, *floor}).z;
    return floor;
}

} // namespace

float Simulation::floor_height_near(Vec3 at) const {
    const float ground = ground_height_near(at);
    if (setup_.interior_meshes.empty() || !std::isfinite(at.x) || !std::isfinite(at.y) ||
        !std::isfinite(at.z)) {
        return ground;
    }
    std::optional<float> house;
    for (std::uint32_t slot = 0; slot < world_.size(); ++slot) {
        if (world_.kind(slot) != ObjectKind::OpenHouse) {
            continue;
        }
        if (const auto z = house_floor(world_, setup_, world_.id(slot), at)) {
            if (!house || std::abs(*z - at.z) < std::abs(*house - at.z)) {
                house = z;
            }
        }
    }
    if (house && std::abs(*house - at.z) <= std::abs(ground - at.z)) {
        return *house;
    }
    return ground;
}

void Simulation::initialize_house_doors(ObjectId house) {
    const auto* u = unit(house);
    if (!u) return;
    const auto* entrance = u->entrance_door();
    if (entrance && (object_flags(house) & kEntranceLocked)) {
        set_house_door(house, entrance->id, false, true);
    }
    for (const auto& leaf : u->doors) {
        if (!leaf.initially_locked || leaf.entrance || !leaf.attachment.empty()) continue;
        if (entrance && leaf.group && leaf.group == entrance->group) continue;
        set_house_door(house, leaf.id, false, true);
    }
}

void Simulation::set_house_door(ObjectId house, int child, bool open, bool locked) {
    const auto* u = unit(house);
    const auto* door = u ? u->house_door(child) : nullptr;
    if (!door) return;
    const auto* entrance = u->entrance_door();
    if (entrance && (entrance == door || (door->group && door->group == entrance->group))) {
        const auto flags = object_flags(house);
        object_flags_[house] = locked ? flags | kEntranceLocked : flags & ~kEntranceLocked;
    }
    auto& doors = world_.edit_house_state(house).doors;
    for (const auto& leaf : u->doors) {
        if (&leaf == door || (door->group && leaf.group == door->group && leaf.attachment.empty())) {
            auto& state = doors[leaf.id];
            if (state.first != open) {
                auto& motion = world_.edit_anim_state(house).doors["house:" + std::to_string(leaf.id)];
                const float t = motion.duration > 0
                    ? std::clamp(static_cast<float>(time() - motion.started) / motion.duration, 0.f, 1.f)
                    : 1.f;
                const float pose = std::lerp(motion.start_pose, motion.open ? 1.f : 0.f, t);
                motion = DoorAnimation{open, 0.25f, time(), {}, pose};
            }
            state = {open, locked};
        }
    }
}

void Simulation::set_cutaway(ObjectId house, bool open, bool operate_entrance) {
    const auto slot = world_.slot(house);
    if (slot == World::kNoSlot || world_.kind(slot) != ObjectKind::OpenHouse) return;
    const auto flags = world_.flags(slot);
    const auto& state = world_.house_state(house);
    if (((flags & kRoofOff) != 0) == open || (!open && state.ceiling_hidden)) return;
    world_.set_flags(slot, open ? flags | kRoofOff : flags & ~kRoofOff);
    const auto* u = unit(house);
    if (const auto* d = u ? u->entrance_door() : nullptr; operate_entrance && d) {
        const auto it = state.doors.find(d->id);
        if (it == state.doors.end() || !it->second.second) set_house_door(house, d->id, open, false);
    }
}

bool Simulation::reveals_house(const Mover& m) const {
    const auto* p = persons_.find(m.id);
    return !m.vehicle && p && p->role == PersonRole::Squad && !p->injured && !p->dead;
}

void Simulation::update_roofs() {
    // Reconcile on membership changes. Reapplying every tick would undo a script's
    // explicit close or a release that deliberately leaves the interior visible.
    std::vector<ObjectId> occupied, scouted;
    for (Mover& m : world_.movers()) {
        // Track the current actions so removal, injury and cancellation also release the view.
        if (!m.actions.empty()) {
            const auto& a = m.actions.front();
            if (a.type == Action::Type::Order && a.mode == static_cast<std::uint8_t>(OrderKind::ScoutHouse) &&
                a.phase == 4 && std::ranges::find(scouted, a.other) == scouted.end())
                scouted.push_back(a.other);
        }
        if (!m.house) continue;
        if (!world_.exists(m.house)) {
            m.house = kNoObject;
            world_.set_flags(m.slot, world_.flags(m.slot) & ~kInHouse);
        } else if (reveals_house(m) && std::ranges::find(occupied, m.house) == occupied.end()) {
            occupied.push_back(m.house);
            if (std::ranges::find(occupied_houses_, m.house) == occupied_houses_.end())
                set_cutaway(m.house, true, true);
        }
    }
    for (ObjectId house : occupied_houses_) {
        if (std::ranges::find(occupied, house) == occupied.end()) set_cutaway(house, false, true);
    }
    // Releases a script asked not to close at once (ShowCeiling(true, ..., false)).
    for (const auto& [house, operate_entrance] : closing_houses_) {
        if (std::ranges::find(occupied, house) == occupied.end()) set_cutaway(house, false, operate_entrance);
    }
    closing_houses_.clear();
    for (ObjectId house : scouted_houses_) {
        if (std::ranges::find(scouted, house) == scouted.end() &&
            std::ranges::find(occupied, house) == occupied.end()) set_cutaway(house, false, false);
    }
    for (ObjectId house : scouted) set_cutaway(house, true, false);
    scouted_houses_.swap(scouted);
    occupied_houses_.swap(occupied);
}

bool Simulation::in_building(ObjectId building, Vec3 point, bool picked) const {
    const std::uint32_t slot = world_.slot(building);
    const bool known = std::ranges::any_of(building_footprints_,
                                           [&](const Footprint& f) { return f.id == building; });
    return slot != World::kNoSlot && (known ? range_distance_sq(slot, point) <= 0.0f : picked);
}

ObjectId Simulation::open_house_at(Vec3 point) const {
    for (const Footprint& f : building_footprints_) {
        const std::uint32_t slot = world_.slot(f.id);
        if (slot != World::kNoSlot && world_.kind(slot) == ObjectKind::OpenHouse && in_building(f.id, point, false)) {
            return f.id;
        }
    }
    return kNoObject;
}

float Simulation::range_distance_sq(std::uint32_t slot, Vec3 from) const {
    const ObjectKind kind = world_.kind(slot);
    if (kind == ObjectKind::House || kind == ObjectKind::OpenHouse) {
        const ObjectId id = world_.id(slot);
        for (const Footprint& f : building_footprints_) {
            if (f.id != id) {
                continue;
            }
            const float dx = from.x - f.x, dy = from.y - f.y;
            const float c = std::cos(f.heading), s = std::sin(f.heading);
            const float along = std::max(0.0f, std::abs(dx * c + dy * s) - f.half_length);
            const float across = std::max(0.0f, std::abs(dy * c - dx * s) - f.half_width);
            return along * along + across * across;
        }
    }
    return distance_sq_xy(from, world_.position(slot));
}

void Simulation::place(Mover& m, Vec3 position) {
    if (!setup_.interior_meshes.empty() && world_.kind(m.slot) == ObjectKind::Person) {
        ObjectId house = m.house;
        // Door membership changes only after the crossing. The last step out is outdoors.
        if (!m.actions.empty()) {
            const auto& action = m.actions.front();
            if (action.type == Action::Type::EnterHouse) house = action.other;
            const bool outside = action.type == Action::Type::LeaveHouse && m.next >= m.route.size();
            if (action.assigned_track || outside) house = kNoObject;
        }
        if (house) {
            const Vec3 feet{position.x, position.y, world_.position(m.slot).z};
            if (const auto z = house_floor(world_, setup_, house, feet)) position.z = *z;
        }
    }
    world_.set_position(m.slot, position);
}

// --- Units ------------------------------------------------------------------------

const model::UnitPrototype* Simulation::unit(ObjectId id) const {
    const std::uint32_t s = world_.slot(id);
    if (s == World::kNoSlot || setup_.units.empty()) {
        return nullptr;
    }
    const auto it = find_prototype(setup_.units, world_.prototype(s));
    return it != setup_.units.end() ? &it->second : nullptr;
}

void Simulation::ensure_prototype(const std::string& prototype) {
    if (!setup_.load_prototype || prototype.empty()) {
        return;
    }
    std::string key = lower_ascii(prototype);
    if (!requested_prototypes_.insert(key).second) {
        return;
    }
    const bool known_unit = setup_.units.contains(key);
    model::PrototypeData data = setup_.load_prototype(prototype);
    if (data.fire) {
        fire_.add_prototype(key, std::move(*data.fire));
    }
    if (data.size) {
        setup_.vehicle_sizes.emplace(key, *data.size);
    }
    if (!data.airframe.empty()) setup_.collision.try_emplace(key, std::move(data.airframe));
    if (data.unit && !known_unit) {
        setup_.units.emplace(std::move(key), std::move(*data.unit));
    }
}

std::vector<std::string> Simulation::prototype_commands(const std::string& prototype) const {
    const auto it = setup_.units.find(lower_ascii(prototype));
    return it != setup_.units.end() ? it->second.commands : std::vector<std::string>{};
}

// Register equipment placed as scenery and grant commands from active attachments.
void Simulation::apply_prototype_features(ObjectId id) {
    const model::UnitPrototype* u = unit(id);
    const std::uint32_t slot = world_.slot(id);
    if (!u || slot == World::kNoSlot) return;
    if (u->jumppad && world_.kind(slot) == ObjectKind::Object) ensure_jumppad(id);
    for (const model::UnitChild& child : u->children) {
        if (child.name.empty() || !child_active(id, child.name)) {
            continue;
        }
        for (const std::string& name : child.commands) {
            if (!name.empty() && !world_.find_command(slot, name)) {
                world_.commands(slot).push_back({name, true, true});
            }
        }
    }
}

// The new prototype's commands replace all the old ones, assigned ones too (KH re-adds the one
// it wants to keep), and a person takes its role: volunteers become crew, a crew member the
// machinist. A prototype nothing is known about leaves both as they are.
void Simulation::adopt_prototype(ObjectId id, const std::string& prototype) {
    const auto it = setup_.units.find(lower_ascii(prototype));
    if (it == setup_.units.end() || !it->second.jumppad) {
        if (const auto* pad = jumppad(id); pad && pad->state == JumpPad::State::Deinstalling) {
            apply(CommandMessage{kSystemPlayer, cmd::SetObjectAnimation{id, cmd::AnimOp::Stop, {}}});
        }
        std::erase_if(jumppads_, [id](const JumpPad& pad) { return pad.object == id; });
    }
    if (it == setup_.units.end()) return;
    std::vector<ObjectCommand>& commands = world_.commands(world_.slot(id));
    commands.clear();
    for (const std::string& name : it->second.commands) {
        const bool known = std::any_of(commands.begin(), commands.end(),
                                       [&](const ObjectCommand& c) { return same_command_name(c.name, name); });
        if (!name.empty() && !known) {
            commands.push_back({name, true});
        }
    }
    apply_prototype_features(id);
    if (it->second.person) {
        persons_.change_prototype(id, *it->second.person);
    }
    if (Mover* m = world_.mover(id)) {
        m->collides = it->second.collision;
    }
}

void Simulation::init_unit(Mover& m, const std::string& prototype) {
    m.max_passengers = 4;
    m.max_transports = 0;
    m.collides = true;
    const auto it = setup_.units.find(lower_ascii(prototype));
    if (it == setup_.units.end()) {
        return;
    }
    const model::UnitPrototype& u = it->second;
    m.collides = u.collision;
    if (u.passengers >= 0) {
        m.max_passengers = static_cast<std::uint32_t>(u.passengers);
    }
    if (u.transports >= 0) {
        m.max_transports = static_cast<std::uint32_t>(u.transports);
    }
    // Cache the spelling used by this aircraft so each descent step can
    // look up the shapes without allocating a lower-case prototype path.
    if (u.flying() && prototype != it->first && !setup_.collision.contains(prototype)) {
        const auto shapes = setup_.collision.find(it->first);
        if (shapes != setup_.collision.end()) setup_.collision.emplace(prototype, shapes->second);
    }
    // Watercraft, like aircraft, must bypass parking and land vehicle planning.
    if (u.flying() || u.mover_class == MoverClass::Boat || u.mover_class == MoverClass::Ship) {
        m.params.mover_class = u.mover_class;
    }
}

bool Simulation::jumppad_clear(Vec3 pos, const Mat3& rotation, ObjectId ignore, ObjectId installer) {
    for (const auto& shape : setup_.jump_pad.shapes) {
        const auto pad = obstacle_of(shape, pos, rotation, {});
        const auto hits = [&](const Obstacle& box) {
            return box.z_min < pad.z_max && pad.z_min < box.z_max && overlaps(pad, box);
        };
        bool blocked = false;
        aerial_obstacles_.near(pad.x, pad.y, pad.half_length + pad.half_width, [&](const Obstacle& box) {
            if (box.id != ignore && hits(box)) blocked = true;
        });
        if (blocked) return false;
        for (const auto& other : jumppads_) {
            if (other.object == ignore) continue;
            const auto s = world_.slot(other.object);
            if (s == World::kNoSlot || world_.flags(s) & (kHidden | kUnplaced)) continue;
            for (const auto& part : setup_.jump_pad.shapes) {
                if (hits(obstacle_of(part, world_.position(s), world_.rotation(s), other.object))) return false;
            }
        }
        QueryFilter filter;
        filter.kinds = kQueryPersons | kQueryVehicles;
        const float reach = std::max({300.f, world_.spatial().max_reach(SpatialGroup::Vehicle),
                                     world_.spatial().max_reach(SpatialGroup::Person)});
        query_radius(world_, {pad.x, pad.y, pos.z}, pad.half_length + pad.half_width + reach, filter, pad_hits_);
        for (const auto& hit : pad_hits_) {
            const auto* mover = world_.mover(hit.id);
            if (!mover) continue;
            const auto& m = *mover;
            if (m.id == ignore || m.id == installer || !m.collides || m.vehicle || m.loaded_on || m.house ||
                (world_.flags(m.slot) & (kHidden | kUnplaced | kInVehicle))) continue;
            const auto at = world_.position(m.slot);
            if (world_.kind(m.slot) == ObjectKind::Person) {
                if (const auto* p = persons_.find(m.id); p && p->arrested) continue;
                if (at.z >= pad.z_max || at.z + setup_.jump_pad.person_height <= pad.z_min) continue;
                const Vec3 local = rotate(rotation_z(-pad.heading), {at.x - pad.x, at.y - pad.y, 0});
                const float dx = std::max(0.f, std::abs(local.x) - pad.half_length);
                const float dy = std::max(0.f, std::abs(local.y) - pad.half_width);
                const float r = world_.radius_xy(m.slot);
                if (dx * dx + dy * dy < r * r) return false;
            } else if (m.vehicle_like()) {
                const auto it = find_prototype(setup_.collision, world_.prototype(m.slot));
                if (it != setup_.collision.end() && !it->second.empty()) {
                    for (const auto& part : it->second) {
                        if (hits(obstacle_of(part, at, world_.rotation(m.slot), m.id))) return false;
                    }
                } else if (hits({at.x, at.y, m.params.length / 2, m.params.width / 2, m.heading,
                                 at.z, at.z + m.params.width, m.id})) return false;
            }
        }
    }
    return true;
}

std::optional<Vec3> Simulation::jumppad_target(ObjectId house) const {
    const auto slot = world_.slot(house);
    if (slot == World::kNoSlot || world_.kind(slot) != ObjectKind::OpenHouse) return std::nullopt;
    const auto* u = unit(house);
    if (!u || !u->jumppad_target) return std::nullopt;
    const Vec3 point = world_.position(slot) + rotate(world_.rotation(slot), *u->jumppad_target);
    if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z)) return std::nullopt;
    return point;
}

std::optional<Vec3> Simulation::house_door_point(ObjectId house, int child, float offset) const {
    const auto* u = unit(house);
    const auto* door = u ? u->house_door(child) : nullptr;
    if (!door) return std::nullopt;
    Vec3 local{};
    int count = 0;
    for (const auto& leaf : u->doors) {
        if (&leaf == door || (door->group && leaf.group == door->group && leaf.attachment.empty())) {
            local = local + leaf.position + leaf.front * offset;
            ++count;
        }
    }
    const auto slot = world_.slot(house);
    const Vec3 mean = local * (1.0f / static_cast<float>(count));
    const Vec3 point = world_.position(slot) + rotate(world_.rotation(slot), mean);
    if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z)) return std::nullopt;
    return point;
}

std::optional<Vec3> Simulation::door_point(ObjectId object, model::DoorUse use, Vec3 from, bool entrance,
                                            float gap) const {
    const model::UnitPrototype* u = unit(object);
    const std::uint32_t s = world_.slot(object);
    if (!u || s == World::kNoSlot) {
        return std::nullopt;
    }
    if (entrance) {
        const auto* d = u->entrance_door();
        return d ? house_door_point(object, d->id, gap) : std::nullopt;
    }
    const Mover* mv = world_.mover(object);
    const float half_l = mv && mv->params.length > 0 ? mv->params.length * 0.5f : 0.0f;
    const float half_w = mv && mv->params.width > 0 ? mv->params.width * 0.5f : 0.0f;
    const Mat3& r = world_.rotation(s);
    const Vec3 origin = world_.position(s);
    std::optional<Vec3> best;
    float best_d = 0;
    for (const model::UnitDoor& d : u->doors) {
        if (!child_active(object, d.attachment)) {
            continue;
        }
        if (use != model::DoorUse::None && d.use != use) {
            continue;
        }
        // Outward: across the side the door is on (vehicles: the side of the box it is
        // nearest to; other objects: away from the centre).
        Vec3 out{d.position.x, d.position.y, 0};
        if (half_l > 0 && half_w > 0) {
            out = std::abs(d.position.x) / half_l > std::abs(d.position.y) / half_w
                      ? Vec3{d.position.x < 0 ? -1.0f : 1.0f, 0, 0}
                      : Vec3{0, d.position.y < 0 ? -1.0f : 1.0f, 0};
        } else if (const float len = length_xy(out); len > 1) {
            out = out * (1 / len);
        } else {
            out = {1, 0, 0};
        }
        Vec3 p = origin + rotate(r, d.position) + rotate(r, out) * gap;
        p.z = ground_height_near({p.x, p.y, origin.z});
        const float dist = distance_sq_xy(p, from);
        if (!best || dist < best_d) {
            best = p;
            best_d = dist;
        }
    }
    return best;
}

Vec3 Simulation::approach_point(ObjectId object, Vec3 from, float gap) const {
    const std::uint32_t s = world_.slot(object);
    if (s == World::kNoSlot) {
        return from;
    }
    const Vec3 centre = world_.position(s);
    const Mover* mv = world_.mover(object);
    const auto box_approach = [&](float cx, float cy, float h, float hl, float hw) {
        const float c = std::cos(h), sn = std::sin(h);
        const Vec3 rel = from - Vec3{cx, cy, centre.z};
        const float lx = rel.x * c + rel.y * sn, ly = -rel.x * sn + rel.y * c;
        float px = std::clamp(lx, -hl, hl), py = std::clamp(ly, -hw, hw);
        const bool inside = std::abs(lx) <= hl && std::abs(ly) <= hw;
        if (inside) { // out across the nearest side
            if (hl - std::abs(lx) < hw - std::abs(ly)) {
                px = lx < 0 ? -hl : hl;
            } else {
                py = ly < 0 ? -hw : hw;
            }
        }
        float ox = lx - px, oy = ly - py;
        const float olen = std::sqrt(ox * ox + oy * oy);
        if (!inside && olen > 0.5f) {
            ox /= olen;
            oy /= olen;
        } else {
            ox = std::abs(px) >= hl ? (px < 0 ? -1.0f : 1.0f) : 0.0f;
            oy = ox == 0 ? (py < 0 ? -1.0f : 1.0f) : 0.0f;
        }
        px += ox * gap;
        py += oy * gap;
        return Vec3{cx, cy, centre.z} + Vec3{px * c - py * sn, px * sn + py * c, 0};
    };
    Vec3 p;
    if (mv && mv->vehicle_like()) {
        // The nearest point of the vehicle's box, pushed out by `gap`.
        p = box_approach(centre.x, centre.y, mv->heading, mv->params.length * 0.5f, mv->params.width * 0.5f);
    } else if (const ObjectKind kind = world_.kind(s);
               kind == ObjectKind::House || kind == ObjectKind::OpenHouse) {
        const auto it = std::ranges::find(building_footprints_, object, &Footprint::id);
        if (it != building_footprints_.end()) {
            p = box_approach(it->x, it->y, it->heading, it->half_length, it->half_width);
        } else {
            Vec3 dir = from - centre;
            dir.z = 0;
            const float len = length_xy(dir);
            dir = len > 1 ? dir * (1 / len) : Vec3{1, 0, 0};
            p = centre + dir * (50.0f + gap);
        }
    } else {
        const float radius = world_.kind(s) == ObjectKind::Person ? 25.0f : 50.0f;
        Vec3 dir = from - centre;
        dir.z = 0;
        const float len = length_xy(dir);
        dir = len > 1 ? dir * (1 / len) : Vec3{1, 0, 0};
        p = centre + dir * (radius + gap);
    }
    p.z = ground_height_near({p.x, p.y, centre.z});
    return p;
}

Vec3 Simulation::vehicle_door(const Mover& v, Vec3 from, bool rear) const {
    if (rear) {
        if (auto p = door_point(v.id, model::DoorUse::Special, from)) {
            return *p;
        }
        const Vec3 forward{std::cos(v.heading), std::sin(v.heading), 0};
        Vec3 back = world_.position(v.slot) - forward * (v.params.length * 0.5f + 50);
        back.z = ground_height_near(back);
        return back;
    }
    if (auto p = door_point(v.id, model::DoorUse::Person, from)) {
        return *p;
    }
    // No door known: the right-hand side, the middle.
    const float h = v.heading;
    Vec3 door = world_.position(v.slot) + Vec3{std::sin(h), -std::cos(h), 0} * (v.params.width * 0.5f + 50);
    door.z = ground_height_near(door);
    return door;
}

void Simulation::swing_door(const Mover& v, Vec3 at, bool rear) {
    const auto* u = unit(v.id);
    if (!u) return;
    const Vec3 d = at - world_.position(v.slot);
    const float c = std::cos(v.heading), s = std::sin(v.heading);
    const Vec3 local{d.x * c + d.y * s, -d.x * s + d.y * c, 0};
    const auto nearest = [&](model::DoorUse use) {
        const model::UnitDoor* best = nullptr;
        for (const model::UnitDoor& door : u->doors) {
            if (door.use == use && (door.attachment.empty() || child_active(v.id, door.attachment)) &&
                (!best || distance_xy(door.position, local) < distance_xy(best->position, local))) {
                best = &door;
            }
        }
        return best;
    };
    const model::UnitDoor* used = rear ? nearest(model::DoorUse::Special) : nullptr;
    if (!used) used = nearest(model::DoorUse::Person);
    if (!used) return;
    auto& doors = world_.edit_anim_state(v.id).doors;
    for (const model::UnitDoor& leaf : u->doors) {
        if (&leaf == used || (used->group && leaf.group == used->group)) {
            // No events: scripts did not ask for this, it is only what one sees.
            doors["swing:" + std::to_string(leaf.id)] = DoorAnimation{true, 0.25f, time(), {}, 0, 0.45f};
        }
    }
}

// The injured person in the vehicle `m` sits in that a treatment ordered on `target` (the vehicle
// or one of its people) is for: the named one, or the living injured one with the least life.
ObjectId Simulation::patient_inside(const Mover& m, ObjectId target) const {
    const Mover* v = world_.mover(m.vehicle);
    if (!v || (target != m.vehicle && !std::count(v->transports.begin(), v->transports.end(), target) &&
               !std::count(v->passengers.begin(), v->passengers.end(), target))) {
        return kNoObject;
    }
    const auto treatable = [&](ObjectId id) {
        const PersonState* p = persons_.find(id);
        return p && id != m.id && !p->dead && (p->injured || p->wounded_squad() || p->bleeding > 0);
    };
    if (target != m.vehicle) {
        return treatable(target) ? target : kNoObject;
    }
    ObjectId best;
    float least = 0;
    for (const auto* inside : {&v->transports, &v->passengers}) {
        for (const ObjectId id : *inside) {
            if (treatable(id) && (!best || persons_.find(id)->life < least)) {
                best = id;
                least = persons_.find(id)->life;
            }
        }
    }
    return best;
}

// A stretcher goes in and out at the back (likely: BFERF's entercar sends its stretcher teams to
// the ambulance's rear point POS_G2, and its emptycar puts them there before they get out).
bool Simulation::uses_rear_door(const Mover& person) const {
    const PersonState* p = persons_.find(person.id);
    if (!p) {
        return false;
    }
    if (p->paramedic_team) {
        return true;
    }
    const Mover* v = world_.mover(person.vehicle);
    return v && std::find(v->transports.begin(), v->transports.end(), person.id) != v->transports.end();
}

std::uint32_t Simulation::animation_index(const std::string& name) {
    if (name.empty()) {
        return 0;
    }
    for (std::uint32_t i = 1; i < animations_.size(); ++i) {
        if (equal_ci(animations_[i], name)) {
            return i;
        }
    }
    animations_.push_back(name);
    return static_cast<std::uint32_t>(animations_.size() - 1);
}

const std::string& Simulation::animation_name(std::uint32_t index) const {
    return index < animations_.size() ? animations_[index] : animations_[0];
}

// Both off-map transport and a scripted hospital handoff count as a rescue in free play.
void Simulation::rescue_patient(ObjectId patient) {
    if (!setup_.freeplay || !setup_.freeplay_params) {
        return;
    }
    const PersonState* ps = persons_.find(patient);
    if (!ps || !ps->injured || ps->dead || !freeplay_.rescued.insert(patient).second) {
        return;
    }
    if (const auto reward = setup_.freeplay_params->injured_saved_reward; reward && *reward != 0) {
        apply(CommandMessage{kSystemPlayer, cmd::AddMoney{*reward}});
    }
}

void Simulation::remove_object(ObjectId id) {
    if (!world_.exists(id)) {
        return;
    }
    if (hooks_.mask != 0) {
        hooks_.forget(id);
    }
    if (const auto* p = persons_.find(id); p && p->led_by) {
        if (auto* leader = world_.mover(p->led_by); leader && leader->linked == id) leader->linked = {};
        if (auto* leader = persons_.find(p->led_by); leader && leader->leading == id) leader->leading = {};
    }
    hidden_actors_.erase(id);
    freeplay_.pending_fires.erase(id);
    object_flags_.erase(id);
    dive_placements_.erase(id);
    const auto marker = world_.water_air(id).dive_marker;
    if (marker && world_.exists(marker)) remove_object(marker);
    if (const auto target = world_.water_air(id).marked_object; target && world_.exists(target))
        world_.edit_water_air(target).dive_marker = {};
    if (const auto* pad = house_jumppad(id)) {
        remove_object(pad->object);
    }
    std::erase_if(jumppads_, [id](const JumpPad& pad) { return pad.object == id; });
    if (Mover* m = world_.mover(id)) {
        drop_carried(*m); // a removed carrier leaves its patient behind
        // A load is not part of its carrier: it stays where the carrier was, free again.
        const Vec3 at = world_.position(m->slot);
        const std::vector<ObjectId> loads = m->vehicle_like() ? m->carried_objects : std::vector<ObjectId>{};
        for (const ObjectId load : loads) {
            detach_load(*m, load, at);
        }
        // Its passengers go with it (World::remove): report them too.
        if (m->stretcher_patient) events_.push_back(event::Removed{m->stretcher_patient});
        for (const auto* inside : {&m->passengers, &m->transports}) {
            for (ObjectId p : *inside) {
                events_.push_back(event::Removed{p});
            }
        }
    }
    if (!scene_runs_.empty() || !scene_parts_.empty() || !scenes_done_.empty()) {
        forget_scene_vehicle(id);
    }
    set_in_pathfinder(id, false);
    walk_obstacles_.erase(id.value);
    particles_.erase(id.value);
    if (!effects_.empty()) {
        forget_effects(id);
    }
    world_.remove(id);
    events_.push_back(event::Removed{id});
}

void Simulation::remove_doomed() {
    for (const ObjectId id : doomed_) {
        remove_object(id);
    }
    doomed_.clear();
}

} // namespace oe::sim
