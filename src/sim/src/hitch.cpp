// Hitched vehicles: a follower placed behind its leader every tick (docs/sim.md "Hitched
// vehicles"). Its rear axle is dragged towards the pivot, so it cuts corners like a trailer. It
// is "loaded on" the leader: it takes no orders and nothing collides with it.
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace oe::sim {

namespace {

constexpr float kMinWheelbase = 10;    // pivot to rear axle, world units
constexpr float kDefaultAxle = -0.35f; // of the follower's length, from its origin
constexpr float kMaxPitchSine = 0.5f;
constexpr int kMaxChain = 8;

Vec3 turned(const Mat3& r, Vec3 v) {
    return {r.m[0][0] * v.x + r.m[0][1] * v.y + r.m[0][2] * v.z,
            r.m[1][0] * v.x + r.m[1][1] * v.y + r.m[1][2] * v.z,
            r.m[2][0] * v.x + r.m[2][1] * v.y + r.m[2][2] * v.z};
}

bool finite(Vec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

} // namespace

ObjectId Simulation::hitched_behind(ObjectId leader) const {
    for (const auto& [follower, hitch] : hitches_) {
        if (hitch.leader == leader) return follower;
    }
    return kNoObject;
}

const char* Simulation::hitch_vehicle(const cmd::HitchVehicle& c) {
    Mover* follower = world_.mover(c.follower);
    if (!c.on) {
        if (!hitches_.erase(c.follower)) return "that vehicle is not hitched";
        if (follower) follower->loaded_on = kNoObject;
        return nullptr;
    }
    const Mover* leader = world_.mover(c.leader);
    if (c.leader == c.follower || !leader || !follower || !leader->ground_vehicle() ||
        !follower->ground_vehicle() || leader->airborne || follower->airborne) {
        return "hitching needs two ground vehicles";
    }
    if (follower->loaded_on) return "that vehicle is already hitched or loaded";
    if (leader->loaded_on && !hitches_.contains(c.leader)) return "the leading vehicle is loaded on another";
    if (hitched_behind(c.leader)) return "the leading vehicle already tows one";
    int length = 1;
    for (ObjectId up = c.leader; hitches_.contains(up); up = hitches_.at(up).leader) {
        if (hitches_.at(up).leader == c.follower) return "vehicles cannot tow each other";
        if (++length >= kMaxChain) return "too many vehicles in one chain";
    }
    if (!finite(c.leader_point) || !finite(c.follower_point) || !std::isfinite(c.min_angle) ||
        !std::isfinite(c.max_angle) || c.min_angle > c.max_angle) {
        return "bad hitch points or angles";
    }
    Hitch hitch;
    hitch.leader = c.leader;
    hitch.leader_point = c.leader_point;
    hitch.follower_point = c.follower_point;
    hitch.min_angle = std::clamp(c.min_angle, -180.0f, 180.0f) * kPi / 180;
    hitch.max_angle = std::clamp(c.max_angle, -180.0f, 180.0f) * kPi / 180;
    hitch.axle_x = kDefaultAxle * follower->params.length;
    const float wheelbase = c.follower_point.x - hitch.axle_x;
    if (wheelbase < kMinWheelbase) return "the pivot is not ahead of the rear axle";

    // It keeps the way it faces, as far as the angle limits allow.
    const Vec3 pivot = world_.position(leader->slot) + turned(world_.rotation(leader->slot), c.leader_point);
    const float heading = heading_of(world_.rotation(follower->slot));
    hitch.axle = pivot - Vec3{std::cos(heading), std::sin(heading), 0} * wheelbase;
    follower->loaded_on = c.leader;
    follower->actions.clear();
    follower->route.clear();
    follower->next = 0;
    follower->speed = 0;
    place_hitched(*follower, hitches_[c.follower] = hitch);
    return nullptr;
}

const char* Simulation::set_hitch_axle(const cmd::SetHitchAxle& c) {
    const auto it = hitches_.find(c.follower);
    Mover* follower = world_.mover(c.follower);
    if (it == hitches_.end() || !follower) return "that vehicle is not hitched";
    Hitch& hitch = it->second;
    const float wheelbase = hitch.follower_point.x - c.x;
    if (!std::isfinite(c.x) || wheelbase < kMinWheelbase) return "the pivot is not ahead of the rear axle";
    const float old = hitch.follower_point.x - hitch.axle_x;
    const float heading = heading_of(world_.rotation(follower->slot));
    hitch.axle = hitch.axle + Vec3{std::cos(heading), std::sin(heading), 0} * (old - wheelbase);
    hitch.axle_x = c.x;
    place_hitched(*follower, hitch);
    return nullptr;
}

void Simulation::place_hitched(Mover& follower, Hitch& hitch) {
    const std::uint32_t ls = world_.slot(hitch.leader);
    const std::uint32_t fs = follower.slot;
    const Vec3 pivot = world_.position(ls) + turned(world_.rotation(ls), hitch.leader_point);
    const float lead = heading_of(world_.rotation(ls));
    const Vec3 drag = pivot - hitch.axle;
    float heading = length_xy(drag) > 0.001f ? std::atan2(drag.y, drag.x) : heading_of(world_.rotation(fs));
    heading = lead + std::clamp(wrap_angle(heading - lead), hitch.min_angle, hitch.max_angle);

    const float wheelbase = hitch.follower_point.x - hitch.axle_x;
    const float c = std::cos(heading), s = std::sin(heading);
    hitch.axle = pivot - Vec3{c, s, 0} * wheelbase;
    // Nose up or down so that the rear wheels stay near the ground.
    const float ground = ground_height_near({hitch.axle.x, hitch.axle.y, pivot.z});
    const float sp = std::clamp((pivot.z - ground - hitch.follower_point.z) / wheelbase, -kMaxPitchSine,
                                kMaxPitchSine);
    const float cp = std::sqrt(1 - sp * sp);
    Mat3 rotation;
    rotation.m = {{{cp * c, -s, -sp * c}, {cp * s, c, -sp * s}, {sp, 0, cp}}};
    const Vec3 spot = pivot - turned(rotation, hitch.follower_point);

    follower.heading = heading;
    follower.speed = 0;
    if (world_.position(fs) != spot || world_.rotation(fs) != rotation) {
        world_.set_position(fs, spot);
        world_.set_rotation(fs, rotation);
        fire_.relocate(world_, follower.id);
    }
    for (const auto* inside : {&follower.passengers, &follower.transports}) {
        for (const ObjectId person : *inside) {
            if (const std::uint32_t ps = world_.slot(person); ps != World::kNoSlot) {
                world_.set_position(ps, spot);
            }
        }
    }
}

void Simulation::follow_hitches() {
    if (hitches_.empty()) return;
    for (auto it = hitches_.begin(); it != hitches_.end();) {
        Mover* follower = world_.mover(it->first);
        if (!follower || !world_.mover(it->second.leader)) {
            if (follower) follower->loaded_on = kNoObject;
            it = hitches_.erase(it);
        } else {
            ++it;
        }
    }
    // Front of each chain first, so that the ones behind see where it is now.
    std::vector<std::pair<int, ObjectId>> order;
    order.reserve(hitches_.size());
    for (const auto& [id, hitch] : hitches_) {
        int depth = 0;
        for (ObjectId up = hitch.leader; hitches_.contains(up) && depth < kMaxChain; up = hitches_.at(up).leader) {
            ++depth;
        }
        order.emplace_back(depth, id);
    }
    std::sort(order.begin(), order.end());
    for (const auto& entry : order) {
        place_hitched(*world_.mover(entry.second), hitches_.at(entry.second));
    }
}

} // namespace oe::sim
