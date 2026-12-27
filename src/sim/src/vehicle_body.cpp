// Vehicle bodies (vehicle_body.hpp, docs/sim.md "Vehicle bodies"): launched vehicles drive straight
// ahead, the simulation hands them and what they are about to touch to rigid bodies, and takes them
// back once they stand. Bodies are walked in id order and nothing reads a wall clock: replays agree.
#include "vehicle_math.hpp"

#include <array>
#include <limits>
#include <utility>
#include <vector>

namespace oe::sim {
namespace {

constexpr int kLookaheadTicks = 2;    // of travel tested before each step of a launched vehicle
constexpr int kLookaheadSamples = 8;  // poses tested over that time, so nothing is jumped over
constexpr float kGroundNormal = 0.7f; // an unnamed contact steeper than this is the ground
constexpr float kGripSeconds = 0.3f;  // tyres hold from this on even before a contact
constexpr float kParkedMargin = 500;  // beyond the indexed reach of a vehicle, for its footprint

constexpr float kOnWheels = 0.6f;  // the up axis above this: the car is on its wheels
constexpr float kOffGround = 10;   // higher above the ground than this: no tyres touch it

Vec3 velocity_of(const Mover& m, float speed) {
    return {std::cos(m.heading) * speed, std::sin(m.heading) * speed, 0};
}

// A ground vehicle that simply stands there: what a launched or rolling one can shove.
bool stands_parked(const World& world, const Mover& m) {
    if (!m.ground_vehicle() || !m.collides || m.airborne || m.loaded_on || m.speed != 0 ||
        world.kind(m.slot) != ObjectKind::Vehicle ||
        (world.flags(m.slot) & (kHidden | kUnplaced | kAirborne | kInVehicle | kInHouse))) {
        return false;
    }
    return std::ranges::none_of(m.actions, [](const Action& a) {
        using T = Action::Type;
        return a.type == T::Move || a.type == T::FollowPath || a.type == T::Flee || a.type == T::Fly ||
               a.type == T::MoveWithHose || a.type == T::ReturnToBase || a.type == T::DeleteOwner ||
               a.type == T::Pursue || a.type == T::Evade || a.type == T::MoveToPoint;
    });
}

// Whether two footprints, each given by time, overlap within `horizon` seconds.
template <class A, class B> bool about_to_touch(float horizon, const A& first, const B& second) {
    for (int k = 0; k <= kLookaheadSamples; ++k) {
        const float t = horizon * static_cast<float>(k) / kLookaheadSamples;
        const Obstacle a = first(t), b = second(t);
        if (a.z_min < b.z_max && b.z_min < a.z_max && overlaps(a, b)) {
            return true;
        }
    }
    return false;
}

// How far a point is from the sides of a body (its footprint; the height does not matter).
float off_the_sides(const VehicleBody& body, Vec3 local) {
    const float x = std::abs(local.x) - (body.half.x - body.crumple.x);
    const float y = std::abs(local.y) - (body.half.y - body.crumple.y);
    return x > 0 && y > 0 ? std::sqrt(x * x + y * y) : std::abs(std::max(x, y));
}

} // namespace

const VehicleBody* Simulation::find_vehicle_body(ObjectId id) const {
    const auto it = std::ranges::lower_bound(bodies_, id, {}, &VehicleBody::id);
    return it != bodies_.end() && it->id == id ? &*it : nullptr;
}

VehicleBody* Simulation::find_vehicle_body(ObjectId id) {
    return const_cast<VehicleBody*>(std::as_const(*this).find_vehicle_body(id));
}

bool Simulation::has_vehicle_body(ObjectId id) const {
    return find_vehicle_body(id) != nullptr;
}

bool Simulation::vehicle_body_moving(ObjectId id) const {
    const VehicleBody* body = find_vehicle_body(id);
    return body && body->state != VehicleBodyState::Registered;
}

bool Simulation::is_vehicle(ObjectId id) const {
    const Mover* m = world_.mover(id);
    return m && m->vehicle_like();
}

const char* Simulation::vehicle_refusal(ObjectId id, bool on_ground) const {
    const Mover* m = world_.mover(id);
    if (world_.slot(id) == World::kNoSlot) {
        return "no such object";
    }
    if (world_.kind(world_.slot(id)) != ObjectKind::Vehicle || !m) {
        return "not a vehicle";
    }
    if (m->params.mover_class == MoverClass::Airplane) {
        return "aircraft are not supported";
    }
    if (world_.flags(m->slot) & (kHidden | kUnplaced)) {
        return "the vehicle is hidden";
    }
    if (m->loaded_on) {
        return "the vehicle is loaded on another";
    }
    if (on_ground && (!m->ground_vehicle() || m->airborne || (world_.flags(m->slot) & kAirborne))) {
        return "the vehicle is not standing on the ground";
    }
    return nullptr;
}

VehicleBody Simulation::make_vehicle_body(const Mover& m, const cmd::SetVehicleBody& size) const {
    const VehicleBodyRules& r = body_rules_;
    const Obstacle box = footprint(world_, m, {}, 0);
    const float length = size.length > 0 ? std::clamp(size.length, 20.0f, 5000.0f) : box.half_length * 2;
    const float width = size.width > 0 ? std::clamp(size.width, 20.0f, 2000.0f) : box.half_width * 2;
    float height = 0;
    if (size.height > 0) {
        height = std::clamp(size.height, 10.0f, 2000.0f);
    } else {
        std::string key = world_.prototype(m.slot);
        for (char& ch : key) {
            ch = ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch;
        }
        // How far above the prototype's origin its collision shapes reach.
        if (const auto shapes = setup_.collision.find(key); shapes != setup_.collision.end()) {
            for (const model::CollisionShape& s : shapes->second) {
                const auto& t = s.rotation.m;
                const float up = s.type == model::CollisionShape::Type::Sphere
                                     ? s.half.x
                                     : std::abs(t[2][0]) * s.half.x + std::abs(t[2][1]) * s.half.y +
                                           std::abs(t[2][2]) * s.half.z;
                height = std::max(height, s.centre.z + up);
            }
        }
        if (!(height > 0)) {
            height = r.car_height * std::max(1.0f, width / r.car_width);
        }
        height = std::clamp(height, r.min_height, r.max_height);
    }
    VehicleBody body;
    body.id = m.id;
    body.half = {length * 0.5f, width * 0.5f, height * 0.5f};
    const float density = r.car_mass / (r.car_length * r.car_width * r.car_height);
    body.mass = size.mass > 0 ? std::clamp(size.mass, 1.0f, 1000000.0f)
                              : std::clamp(length * width * height * density, r.min_mass, r.max_mass);
    body.centre_height = size.centre_height > 0 ? std::min(size.centre_height, height)
                                                : height * (r.car_centre_height / r.car_height);
    body.crumple = {std::clamp(size.crumple_ends, 0.0f, std::min(r.max_crumple, 0.5f * body.half.x)),
                    std::clamp(size.crumple_sides, 0.0f, std::min(r.max_crumple, 0.5f * body.half.y))};
    body.grip_along = r.grip_along;
    body.grip_across = r.grip_across;
    return body;
}

VehicleBody& Simulation::register_vehicle_body(ObjectId id) {
    if (VehicleBody* body = find_vehicle_body(id)) {
        return *body;
    }
    const auto it = std::ranges::lower_bound(bodies_, id, {}, &VehicleBody::id);
    return *bodies_.insert(it, make_vehicle_body(*world_.mover(id), cmd::SetVehicleBody{id}));
}

Vec3 Simulation::vehicle_size(ObjectId id) const {
    if (const VehicleBody* body = find_vehicle_body(id)) {
        return body->half * 2.0f;
    }
    const Mover* m = world_.mover(id);
    if (!m || world_.slot(id) == World::kNoSlot || world_.kind(m->slot) != ObjectKind::Vehicle) {
        return {};
    }
    return make_vehicle_body(*m, cmd::SetVehicleBody{id}).half * 2.0f;
}

const char* Simulation::set_vehicle_body(const cmd::SetVehicleBody& c) {
    if (const char* why = vehicle_refusal(c.object, true)) {
        return why;
    }
    for (const float v : {c.length, c.width, c.height, c.mass, c.centre_height, c.crumple_ends, c.crumple_sides}) {
        if (!std::isfinite(v)) {
            return "bad vehicle body";
        }
    }
    if (vehicle_body_moving(c.object)) {
        return "the vehicle is moving";
    }
    apply(CommandMessage{kSystemPlayer, cmd::ClearActions{c.object}});
    Mover& m = *world_.mover(c.object);
    m.speed = 0;
    VehicleBody body = make_vehicle_body(m, c);
    if (VehicleBody* old = find_vehicle_body(c.object)) {
        body.grip_along = old->grip_along;
        body.grip_across = old->grip_across;
        *old = std::move(body);
    } else {
        const auto it = std::ranges::lower_bound(bodies_, c.object, {}, &VehicleBody::id);
        bodies_.insert(it, std::move(body));
    }
    return nullptr;
}

const char* Simulation::launch_vehicle(const cmd::LaunchVehicle& c) {
    if (const char* why = vehicle_refusal(c.object, true)) {
        return why;
    }
    if (!std::isfinite(c.speed) || c.speed < 0 || c.speed > body_rules_.max_speed) {
        return "bad speed";
    }
    if (const VehicleBody* body = find_vehicle_body(c.object); body && body->state == VehicleBodyState::Dynamic) {
        return "the vehicle is still rolling";
    }
    apply(CommandMessage{kSystemPlayer, cmd::ClearActions{c.object}});
    Mover& m = *world_.mover(c.object);
    m.speed = c.speed;
    m.slide = 0;
    VehicleBody& body = register_vehicle_body(c.object);
    body.state = VehicleBodyState::Launched;
    body.speed = c.speed;
    body.seconds = 0;
    return nullptr;
}

const char* Simulation::set_vehicle_grip(const cmd::SetVehicleGrip& c) {
    if (const char* why = vehicle_refusal(c.object, true)) {
        return why;
    }
    if (!std::isfinite(c.along) || !std::isfinite(c.across) || c.along < 0 || c.across < 0) {
        return "bad grip";
    }
    VehicleBody& body = register_vehicle_body(c.object);
    body.grip_along = std::min(c.along, body_rules_.max_grip);
    body.grip_across = std::min(c.across, body_rules_.max_grip);
    return nullptr;
}

void Simulation::release_vehicle_body(ObjectId id) {
    const auto it = std::ranges::lower_bound(bodies_, id, {}, &VehicleBody::id);
    if (it == bodies_.end() || it->id != id) {
        return;
    }
    if (it->state != VehicleBodyState::Registered) {
        if (Mover* m = world_.mover(id)) {
            m->speed = 0;
        }
    }
    if (it->state == VehicleBodyState::Dynamic) {
        physics_.set(world_, terrain_, id, PhysicsValue::Enabled, 0, {});
    }
    for (const std::uint32_t index : it->scenery) {
        const auto box = scenery_.find(index);
        if (box != scenery_.end() && --box->second.users == 0) {
            physics_.remove_static_boxes(box->second.handle);
            scenery_.erase(box);
        }
    }
    bodies_.erase(it);
}

void Simulation::make_body_dynamic(VehicleBody& body, Vec3 velocity) {
    apply(CommandMessage{kSystemPlayer, cmd::ClearActions{body.id}});
    world_.mover(body.id)->speed = 0;
    physics_.set(world_, terrain_, body.id, PhysicsValue::Enabled, 1, {});
    physics_.set_shape(world_, terrain_, body.id,
                       BodyShape{{body.half.x - body.crumple.x, body.half.y - body.crumple.y, body.half.z}, body.mass, body.centre_height});
    physics_.set(world_, terrain_, body.id, PhysicsValue::Friction, body_rules_.friction, {});
    physics_.set(world_, terrain_, body.id, PhysicsValue::Simulating, 1, {});
    // Also for a body a script had already made dynamic.
    physics_.set(world_, terrain_, body.id, PhysicsValue::Velocity, 0, velocity);
    body.state = VehicleBodyState::Dynamic;
    body.seconds = 0;
    body.still = 0;
    body.hit = false;
}

// Makes the scenery around a new body solid. A box is shared by all bodies near it and removed
// with the last of them.
void Simulation::add_body_scenery(VehicleBody& body) {
    const Vec3 at = world_.position(world_.slot(body.id));
    std::vector<const Obstacle*> near;
    static_obstacles_.near(at.x, at.y, body_rules_.scenery_radius, [&](const Obstacle& o) { near.push_back(&o); });
    std::ranges::sort(near); // one vector's elements: the order they were added in
    near.erase(std::unique(near.begin(), near.end()), near.end());
    for (const Obstacle* o : near) {
        const float half_height = (o->z_max - o->z_min) * 0.5f;
        if (!(half_height > 0) || is_vehicle(o->id)) {
            continue;
        }
        // Not where a body already stands: it would be thrown out of the box.
        const bool inside = std::ranges::any_of(bodies_, [&](const VehicleBody& b) {
            if (b.state != VehicleBodyState::Dynamic) {
                return false;
            }
            const Mover& m = *world_.mover(b.id);
            return overlaps(*o, footprint(world_, m, world_.position(m.slot), b.half.z * 2));
        });
        if (inside) {
            continue;
        }
        const auto index = static_cast<std::uint32_t>(o - static_obstacles_.items().data());
        auto box = scenery_.find(index);
        if (box == scenery_.end()) {
            const std::array<StaticBox, 1> solid{StaticBox{{o->x, o->y, o->z_min + half_height},
                                                           {o->half_length, o->half_width, half_height},
                                                           o->heading}};
            const std::uint32_t handle = physics_.add_static_boxes(solid);
            if (handle == 0) {
                continue;
            }
            box = scenery_.emplace(index, SceneryBox{handle, 0}).first;
        }
        ++box->second.users;
        body.scenery.push_back(index);
    }
}

// Each wheel pushes against the way it moves over the ground, more across than along, up to what the
// tyre holds. A car that comes out of a hit sideways therefore scrubs off its speed at once and
// turns, where a box with friction glides on the same in every direction.
void Simulation::apply_grip(const VehicleBody& body) {
    const Mover* m = world_.mover(body.id);
    Vec3 velocity{}, spin{};
    if (!m || !physics_.linear_velocity(body.id, velocity) || !physics_.angular_velocity(body.id, spin)) {
        return;
    }
    const Vec3 at = world_.position(m->slot);
    const Mat3 rotation = world_.rotation(m->slot);
    const bool upright = rotation.m[2][2] > kOnWheels;
    physics_.set(world_, terrain_, body.id, PhysicsValue::Friction,
                 upright ? body_rules_.friction : body_rules_.roof_friction, {});
    if (!upright || at.z - ground_height(at.x, at.y) > kOffGround ||
        (body.grip_along <= 0 && body.grip_across <= 0)) {
        return;
    }
    const float heading = heading_of(rotation);
    const Vec3 ahead{std::cos(heading), std::sin(heading), 0}, left{-ahead.y, ahead.x, 0};
    // Four wheels stop a turn harder than their share of the mass says: less than all of it a tick.
    constexpr float kShare = 0.6f;
    for (const float x : {-0.34f, 0.34f}) {
        for (const float y : {-0.4f, 0.4f}) {
            const Vec3 arm = ahead * (2 * x * body.half.x) + left * (2 * y * body.half.y);
            const Vec3 v{velocity.x - spin.z * arm.y, velocity.y + spin.z * arm.x, 0};
            float along = body.grip_along > 0 ? (v.x * ahead.x + v.y * ahead.y) * kShare : 0.0f;
            float across = body.grip_across > 0 ? (v.x * left.x + v.y * left.y) * kShare : 0.0f;
            const float share_a = body.grip_along > 0 ? along / (body.grip_along * dt_) : 0.0f;
            const float share_c = body.grip_across > 0 ? across / (body.grip_across * dt_) : 0.0f;
            const float used = std::sqrt(share_a * share_a + share_c * share_c);
            if (used > 1) {
                along /= used;
                across /= used;
            }
            // At the height of the centre of mass: the box has no springs to lean on.
            const Vec3 point = at + arm + Vec3{0, 0, body.centre_height};
            physics_.apply_force(world_, body.id, (ahead * along + left * across) * (-body.mass / 4), point,
                                 true);
        }
    }
}

// Whoever is trapped is where the vehicle is, so that removing it leaves them there.
void Simulation::carry_enclosed() {
    for (const VehicleBody& body : bodies_) {
        const Mover* v = body.state != VehicleBodyState::Registered ? world_.mover(body.id) : nullptr;
        if (v && v->enclosed_person) {
            if (const Mover* p = world_.mover(v->enclosed_person)) {
                world_.set_position(p->slot, world_.position(v->slot));
            }
        }
    }
}

// Standing vehicles are solid even without a body: those a launched or rolling one is about to
// touch get the default one, and are handed over with it.
template <class Motion> void Simulation::register_parked_ahead(float horizon, const Motion& motion) {
    std::vector<ObjectId> near;
    for (const VehicleBody& body : bodies_) {
        if (body.state == VehicleBodyState::Registered) {
            continue;
        }
        const Vec3 at = world_.position(world_.slot(body.id));
        const float far = length_xy(body.half) + length_xy(motion(body)) * horizon +
                          world_.spatial().max_reach(SpatialGroup::Vehicle) + kParkedMargin;
        world_.spatial().for_box(SpatialGroup::Vehicle, at.x - far, at.y - far, at.x + far, at.y + far,
                                 [&](const SpatialIndex::Entry& e) {
                                     if (std::abs(e.x - at.x) <= far && std::abs(e.y - at.y) <= far) {
                                         near.push_back(world_.id(e.slot));
                                     }
                                 });
    }
    std::ranges::sort(near);
    near.erase(std::unique(near.begin(), near.end()), near.end());
    std::vector<VehicleBody> struck;
    for (const ObjectId id : near) {
        const Mover* m = world_.mover(id);
        if (!m || has_vehicle_body(id) || !stands_parked(world_, *m)) {
            continue;
        }
        VehicleBody parked = make_vehicle_body(*m, cmd::SetVehicleBody{id});
        const Vec3 at = world_.position(m->slot);
        const bool reached = std::ranges::any_of(bodies_, [&](const VehicleBody& body) {
            if (body.state == VehicleBodyState::Registered) {
                return false;
            }
            const Mover& other = *world_.mover(body.id);
            const Vec3 from = world_.position(other.slot), velocity = motion(body);
            return about_to_touch(
                horizon,
                [&](float t) { return footprint(world_, other, from + velocity * t, body.half.z * 2); },
                [&](float) { return footprint(world_, *m, at, parked.half.z * 2); });
        });
        if (reached) {
            struck.push_back(std::move(parked));
        }
    }
    for (VehicleBody& body : struck) {
        const auto it = std::ranges::lower_bound(bodies_, body.id, {}, &VehicleBody::id);
        bodies_.insert(it, std::move(body));
    }
}

void Simulation::update_vehicle_bodies() {
    std::erase_if(dents_, [&](const VehicleDents& d) { return world_.slot(d.id) == World::kNoSlot; });
    // Removed, hidden or loaded vehicles are let go; launched ones that met nothing too.
    std::vector<ObjectId> gone, expired;
    for (const VehicleBody& body : bodies_) {
        const Mover* m = world_.mover(body.id);
        if (!m || world_.slot(body.id) == World::kNoSlot || (world_.flags(m->slot) & (kHidden | kUnplaced)) ||
            m->loaded_on) {
            gone.push_back(body.id);
        } else if (body.state == VehicleBodyState::Launched && body.seconds >= body_rules_.launch_timeout) {
            expired.push_back(body.id);
        }
    }
    for (const ObjectId id : gone) {
        release_vehicle_body(id);
    }
    for (const ObjectId id : expired) {
        release_vehicle_body(id);
        events_.push_back(event::VehicleAtRest{id, false});
    }
    if (std::ranges::none_of(bodies_, [](const VehicleBody& b) { return b.state != VehicleBodyState::Registered; })) {
        return;
    }
    // Whatever ordered the moving ones since the last tick is dropped: they are not anybody's to drive.
    for (const VehicleBody& body : bodies_) {
        if (body.state != VehicleBodyState::Registered && !world_.mover(body.id)->actions.empty()) {
            apply(CommandMessage{kSystemPlayer, cmd::ClearActions{body.id}});
        }
    }

    const float horizon = dt_ * kLookaheadTicks;
    const auto motion = [&](const VehicleBody& body) {
        const Mover& m = *world_.mover(body.id);
        if (body.state != VehicleBodyState::Dynamic) {
            return velocity_of(m, body.state == VehicleBodyState::Launched ? body.speed : m.speed);
        }
        Vec3 v{};
        physics_.linear_velocity(body.id, v);
        return v;
    };
    register_parked_ahead(horizon, motion);

    // Who is about to touch what, from where everybody is now.
    const std::size_t count = bodies_.size();
    std::vector<Vec3> at(count), velocity(count);
    for (std::size_t i = 0; i < count; ++i) {
        const VehicleBody& body = bodies_[i];
        at[i] = world_.position(world_.slot(body.id));
        velocity[i] = motion(body);
    }
    const auto box_of = [&](std::size_t i, float t) {
        const VehicleBody& body = bodies_[i];
        return footprint(world_, *world_.mover(body.id), at[i] + velocity[i] * t, body.half.z * 2);
    };
    const auto reach = [&](std::size_t i) {
        return length_xy(bodies_[i].half) + length_xy(velocity[i]) * horizon;
    };
    std::vector<bool> wake(count);
    for (std::size_t i = 0; i < count; ++i) {
        if (bodies_[i].state == VehicleBodyState::Registered) {
            continue;
        }
        for (std::size_t j = 0; j < count; ++j) {
            const bool both_dynamic = bodies_[i].state == VehicleBodyState::Dynamic &&
                                      bodies_[j].state == VehicleBodyState::Dynamic;
            if (i == j || both_dynamic || distance_xy(at[i], at[j]) > reach(i) + reach(j)) {
                continue;
            }
            if (about_to_touch(horizon, [&](float t) { return box_of(i, t); },
                               [&](float t) { return box_of(j, t); })) {
                wake[i] = wake[i] || bodies_[i].state != VehicleBodyState::Dynamic;
                wake[j] = wake[j] || bodies_[j].state != VehicleBodyState::Dynamic;
            }
        }
        if (bodies_[i].state != VehicleBodyState::Launched || wake[i]) {
            continue;
        }
        // A wall or anything else higher than a kerb that it is about to run into.
        const Obstacle now = box_of(i, 0);
        static_obstacles_.near(at[i].x, at[i].y, reach(i), [&](const Obstacle& o) {
            if (wake[i] || is_vehicle(o.id) || overlaps(o, now)) {
                return;
            }
            for (int k = 1; k <= kLookaheadSamples && !wake[i]; ++k) {
                const Obstacle box = box_of(i, horizon * static_cast<float>(k) / kLookaheadSamples);
                wake[i] = o.z_max > box.z_min + body_rules_.kerb && o.z_min < box.z_max && overlaps(box, o);
            }
        });
    }

    // Hand over to the bodies where they stand, with the speeds they have.
    std::vector<std::size_t> woken;
    for (std::size_t i = 0; i < count; ++i) {
        if (wake[i]) {
            make_body_dynamic(bodies_[i], velocity[i]);
            woken.push_back(i);
        }
    }
    for (const std::size_t i : woken) {
        add_body_scenery(bodies_[i]);
    }
    for (std::size_t i = 0; i < count; ++i) {
        VehicleBody& body = bodies_[i];
        if (body.state == VehicleBodyState::Launched) {
            Mover& m = *world_.mover(body.id);
            m.speed = body.speed;
            if (m.speed != 0) {
                set_on_ground(m, at[i] + velocity_of(m, m.speed) * dt_, m.heading,
                              std::numeric_limits<float>::quiet_NaN(), 0);
            }
            body.seconds += dt_;
        } else if (body.state == VehicleBodyState::Dynamic) {
            // Not before the blow: nobody brakes in the last moment, and a gentle bump must happen.
            if (body.hit || body.seconds > kGripSeconds) {
                apply_grip(body);
            }
            Vec3 v{};
            physics_.linear_velocity(body.id, v);
            body.velocity_before = v;
            const std::uint32_t slot = world_.slot(body.id);
            body.position_before = world_.position(slot);
            body.rotation_before = world_.rotation(slot);
        }
    }
    carry_enclosed();
}

// Where `impact` struck the body. The contact lies somewhere within the tick, in which a fast car
// goes a quarter of its length: the moment is the one at which the point touches the bodies.
void Simulation::report_impact(const VehicleBody& body, const Impact& impact, float delta_v) {
    const ObjectId other = impact.a == body.id ? impact.b : impact.a;
    const VehicleBody* partner = other ? find_vehicle_body(other) : nullptr;
    const auto touching = [&](const VehicleBody& b, float t) {
        return to_local(b.rotation_before, impact.point - (b.position_before + b.velocity_before * (dt_ * t)));
    };
    constexpr int kMoments = 10;
    float best = std::numeric_limits<float>::max(), when = 0;
    for (int k = 0; k <= kMoments; ++k) {
        const float t = static_cast<float>(k) / kMoments;
        const float off = off_the_sides(body, touching(body, t)) +
                          (partner ? off_the_sides(*partner, touching(*partner, t)) : 0.0f);
        if (off < best) {
            best = off;
            when = t;
        }
    }
    Vec3 point = touching(body, when);
    const Vec3 in = to_local(body.rotation_before, impact.a == body.id ? impact.normal * -1.0f : impact.normal);
    const float level = length_xy(in);
    Vec3 direction{};
    if (level > 0.1f) { // else from above or below
        direction = {in.x / level, in.y / level, 0};
        point = snap_to_side(point, direction, body.half);
    }
    const std::uint32_t slot = world_.slot(body.id);
    const Mat3 rotation = world_.rotation(slot);
    events_.push_back(event::VehicleImpact{body.id, other, world_.position(slot) + to_world(rotation, point),
                                           to_world(rotation, direction), delta_v});
}

void Simulation::take_vehicle_impacts() {
    if (bodies_.empty()) {
        return;
    }
    for (VehicleBody& body : bodies_) {
        if (body.state != VehicleBodyState::Dynamic) {
            continue;
        }
        Mover& m = *world_.mover(body.id);
        // The body moved it: the driving code only hears where it points.
        m.heading = heading_of(world_.rotation(m.slot));
        m.speed = 0;
        Vec3 velocity{};
        physics_.linear_velocity(body.id, velocity);
        body.still = magnitude(velocity) < body_rules_.still_speed ? body.still + dt_ : 0;
        body.seconds += dt_;
        const float delta_v = magnitude(velocity - body.velocity_before);
        for (const Impact& impact : physics_events_.impacts) {
            if (impact.a != body.id && impact.b != body.id) {
                continue;
            }
            const ObjectId other = impact.a == body.id ? impact.b : impact.a;
            if (other) {
                const VehicleBody* partner = find_vehicle_body(other);
                if (!partner || partner->state != VehicleBodyState::Dynamic) {
                    continue;
                }
            } else if (std::abs(impact.normal.z) > kGroundNormal) {
                continue;
            }
            body.hit = true;
            if (delta_v >= body_rules_.impact_delta_v) {
                report_impact(body, impact, delta_v);
            }
        }
    }
    carry_enclosed();

    // Bodies close together are let go together.
    std::vector<std::pair<ObjectId, bool>> done;
    for (const VehicleBody& body : bodies_) {
        if (body.state != VehicleBodyState::Dynamic) {
            continue;
        }
        if (body.seconds >= body_rules_.dynamic_timeout) {
            done.emplace_back(body.id, false);
            continue;
        }
        const Vec3 here = world_.position(world_.slot(body.id));
        const bool all_stand = std::ranges::all_of(bodies_, [&](const VehicleBody& b) {
            return b.state != VehicleBodyState::Dynamic || b.still >= body_rules_.still_seconds ||
                   distance_xy(here, world_.position(world_.slot(b.id))) > body_rules_.together;
        });
        if (all_stand) {
            done.emplace_back(body.id, true);
        }
    }
    for (const auto& [id, settled] : done) {
        release_vehicle_body(id);
        events_.push_back(event::VehicleAtRest{id, settled});
    }
}

bool Simulation::apply_vehicle(const CommandMessage& msg) {
    using VehicleCommands =
        CommandSet<cmd::SetVehicleBody, cmd::LaunchVehicle, cmd::SetVehicleGrip, cmd::ReleaseVehicleBody,
                   cmd::DentVehicle, cmd::RepairVehicle, cmd::ThrowDebris, cmd::FreeEnclosedPerson>;
    return VehicleCommands::visit(
        [&](const auto& c) {
            using T = std::decay_t<decltype(c)>;
            if constexpr (!VehicleCommands::contains<T>) {
                return false;
            } else {
                const char* why = nullptr;
                if (msg.issuer != kSystemPlayer) {
                    why = "only the game may do this";
                } else if constexpr (std::is_same_v<T, cmd::SetVehicleBody>) {
                    why = set_vehicle_body(c);
                } else if constexpr (std::is_same_v<T, cmd::LaunchVehicle>) {
                    why = launch_vehicle(c);
                } else if constexpr (std::is_same_v<T, cmd::SetVehicleGrip>) {
                    why = set_vehicle_grip(c);
                } else if constexpr (std::is_same_v<T, cmd::ReleaseVehicleBody>) {
                    why = vehicle_refusal(c.object, true);
                    if (!why && !has_vehicle_body(c.object)) {
                        why = "the vehicle has no body";
                    }
                    if (!why) {
                        release_vehicle_body(c.object);
                    }
                } else if constexpr (std::is_same_v<T, cmd::DentVehicle>) {
                    why = dent_vehicle(c);
                } else if constexpr (std::is_same_v<T, cmd::RepairVehicle>) {
                    why = repair_vehicle(c);
                } else if constexpr (std::is_same_v<T, cmd::ThrowDebris>) {
                    why = throw_debris(c);
                } else {
                    why = free_enclosed_person(c);
                }
                if (why) {
                    rejection_ = why;
                    events_.push_back(event::CommandRejected{
                        msg.issuer, static_cast<std::uint8_t>(msg.command.index()), why});
                }
                return true;
            }
        },
        msg.command, false);
}

} // namespace oe::sim
