// What is left on a vehicle (docs/sim.md "Vehicle damage"): dents, debris, what they did to the way
// out, repair, and whoever is trapped inside.
#include "vehicle_math.hpp"

#include <array>

namespace oe::sim {
namespace {

constexpr float kSameDent = 24;      // a blow this near an older dent deepens it
constexpr float kMaxDentDepth = 60;  // world units
constexpr float kMaxDebrisSpeed = 2500;
constexpr float kStandGap = 50;      // from a vehicle's side to whoever got out of it
constexpr float kPersonHalf = 20;    // of the room a person needs
constexpr float kPersonTall = 60;
constexpr float kOutOfTheDoor = 70;    // from the door to where a freed person is put
constexpr float kPastFallenDoor = 130; // the same when the door lies beside the vehicle

} // namespace

const std::vector<Dent>* Simulation::dents(ObjectId vehicle) const {
    const auto it = std::ranges::lower_bound(dents_, vehicle, {}, &VehicleDents::id);
    return it != dents_.end() && it->id == vehicle ? &it->dents : nullptr;
}

DoorCrush Simulation::door_crush(ObjectId vehicle) const {
    const std::vector<Dent>* of = dents(vehicle);
    if (!of || !world_.mover(vehicle) || world_.slot(vehicle) == World::kNoSlot) {
        return {};
    }
    const model::UnitDoor* door = scene_door(vehicle);
    if (!door) {
        DoorCrush out;
        for (const Dent& d : *of) {
            out.push = std::max(out.push, d.depth);
        }
        return out;
    }
    const Vec3 size = vehicle_size(vehicle);
    return model::door_crush(*of, door->position, size.y * 0.5f, size.z);
}

const char* Simulation::dent_vehicle(const cmd::DentVehicle& c) {
    if (const char* why = vehicle_refusal(c.object, false)) {
        return why;
    }
    if (!finite(c.point) || !finite(c.direction) || !std::isfinite(c.depth)) {
        return "bad dent";
    }
    const std::uint32_t slot = world_.slot(c.object);
    const Mat3 rotation = world_.rotation(slot);
    const Vec3 in = to_local(rotation, c.direction);
    const float level = length_xy(in);
    if (!(level > 0.1f * magnitude(c.direction))) {
        return "the blow must come from a side";
    }
    const float depth = std::clamp(c.depth, 0.0f, kMaxDentDepth);
    if (depth <= 0) {
        return nullptr;
    }
    Dent dent;
    dent.direction = {in.x / level, in.y / level, 0};
    dent.point = snap_to_side(to_local(rotation, c.point - world_.position(slot)), dent.direction,
                              vehicle_size(c.object) * 0.5f);
    dent.depth = depth;

    auto of = std::ranges::lower_bound(dents_, c.object, {}, &VehicleDents::id);
    if (of == dents_.end() || of->id != c.object) {
        of = dents_.insert(of, VehicleDents{c.object, {}});
    }
    for (Dent& old : of->dents) {
        if (magnitude(old.point - dent.point) < kSameDent) {
            if (dent.depth > old.depth) {
                old = dent;
            }
            return nullptr;
        }
    }
    if (of->dents.size() < kMaxVehicleDents) {
        of->dents.push_back(dent);
    }
    return nullptr;
}

const char* Simulation::repair_vehicle(const cmd::RepairVehicle& c) {
    if (const char* why = vehicle_refusal(c.object, false)) {
        return why;
    }
    std::erase_if(dents_, [&](const VehicleDents& d) { return d.id == c.object; });
    forget_scene_vehicle(c.object); // the parts that came off are back
    return nullptr;
}

const char* Simulation::throw_debris(const cmd::ThrowDebris& c) {
    if (const char* why = vehicle_refusal(c.object, false)) {
        return why;
    }
    const float length = magnitude(c.out);
    if (!finite(c.point) || !finite(c.out) || !std::isfinite(c.strength) || c.strength < 0 || !(length > 0) ||
        !std::isfinite(length)) {
        return "bad debris";
    }
    events_.push_back(
        event::VehicleDebris{c.object, c.point, c.out * (1 / length), std::min(c.strength, kMaxDebrisSpeed)});
    return nullptr;
}

Vec3 Simulation::spot_beside(const Mover& v) const {
    const Vec3 at = world_.position(v.slot);
    const Vec3 ahead{std::cos(v.heading), std::sin(v.heading), 0}, left{-ahead.y, ahead.x, 0};
    const Obstacle box = footprint(world_, v, at, 0);
    const float side = box.half_width + kStandGap, end = box.half_length + kStandGap;
    // Right (where the door is assumed without one known), left, behind, in front.
    const std::array<Vec3, 4> spots{at - left * side, at + left * side, at - ahead * end, at + ahead * end};
    const auto open = [&](Vec3 p) {
        const Obstacle room{p.x, p.y, kPersonHalf, kPersonHalf, 0, p.z, p.z + kPersonTall, {}};
        bool taken = false;
        static_obstacles_.near(p.x, p.y, kPersonHalf * 2, [&](const Obstacle& o) {
            taken = taken || (o.z_min < room.z_max && o.z_max > room.z_min && overlaps(o, room));
        });
        for (const Mover& other : world_.movers()) {
            if (other.vehicle_like() && !(world_.flags(other.slot) & (kHidden | kUnplaced))) {
                taken = taken || overlaps(footprint(world_, other, world_.position(other.slot), 0), room);
            }
        }
        if (!taken && !nav_mesh_.empty()) {
            taken = !nav_mesh_.nearest_passable(MoverClass::Civilian, p, kStandGap, *nav_scratch_);
        } else if (!taken && !grid_.empty()) {
            taken = !grid_.nearest_passable(MoverClass::Civilian, p, kStandGap);
        }
        return !taken;
    };
    for (Vec3 p : spots) {
        p.z = ground_height(p.x, p.y);
        if (open(p)) {
            return p;
        }
    }
    return {spots[0].x, spots[0].y, ground_height(spots[0].x, spots[0].y)};
}

void Simulation::release_enclosed(ObjectId vehicle, Vec3 at) {
    const Mover* v = world_.mover(vehicle);
    if (!v || !v->enclosed_person) {
        return;
    }
    const ObjectId person = v->enclosed_person;
    apply(CommandMessage{kSystemPlayer, cmd::RemoveEnclosedPerson{vehicle}});
    apply(CommandMessage{kSystemPlayer, cmd::SetPosition{person, at}});
    apply(CommandMessage{kSystemPlayer, cmd::SetHidden{person, false}});
}

// The trapped person gets out: beside the person door if the vehicle has one.
const char* Simulation::free_enclosed_person(const cmd::FreeEnclosedPerson& c) {
    if (const char* why = vehicle_refusal(c.vehicle, false)) {
        return why;
    }
    const Mover* v = world_.mover(c.vehicle);
    if (!v->enclosed_person) {
        return "nobody is trapped in the vehicle";
    }
    Vec3 at;
    if (const model::UnitDoor* door = scene_door(c.vehicle)) {
        const VehicleParts* off = removed_parts(c.vehicle);
        const bool fallen = off && std::ranges::any_of(off->parts, [](const RemovedPart& r) {
                                return r.kind == model::ScenePart::Kind::Door && r.fall;
                            });
        const float out = fallen ? kPastFallenDoor : kOutOfTheDoor;
        const Vec3 local = door->position + Vec3{0, door->position.y > 0 ? out : -out, 0};
        at = world_.position(v->slot) + to_world(world_.rotation(v->slot), local);
        at.z = ground_height(at.x, at.y);
        if (const Mover* p = world_.mover(v->enclosed_person)) {
            if (const auto spot = free_stand_spot(*p, at)) {
                at = *spot;
            }
        }
    } else {
        at = spot_beside(*v);
    }
    release_enclosed(c.vehicle, at);
    return nullptr;
}

} // namespace oe::sim
