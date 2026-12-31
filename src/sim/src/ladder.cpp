// Turntable ladders: outriggers (install), the rescue basket and its cannon, water cannon
// on and off, and a bucket going up and down (docs/sim.md, "Ladder and basket"; state in
// ladder.hpp). The original's timings and reaches are unknown: every number is **likely**.
// A ladder is a vehicle; the person in its basket has Mover::vehicle set to it (legacy
// GetEnteredCarID), stands at the basket's place and may only work with the cannon, turn the
// ladder, get out or step into the house the basket is at.
#include "oe/model/vehicle_type.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include "simulation_names.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace oe::sim {

namespace {

// The bridge layer (docs/sim.md "Water and air"). The reach is ours; the sizes apply when neither
// the site's record nor compat.toml gives them, and are those of the original's records and
// pontoon (**likely**).
constexpr float kBridgeReach = 500;         // from the truck to the nearer bank
constexpr float kBridgeHalfWidth = 82;      // half extent across the span in m08, m13 and m14
constexpr float kBridgeSegmentLength = 225; // of one floating section
constexpr float kBridgeSegmentHeight = 34;  // of its deck above its origin
constexpr int kMaxBridgeSegments = 128;     // however long a mod's span is

bool is_house(ObjectKind k) {
    return k == ObjectKind::House || k == ObjectKind::OpenHouse;
}

constexpr float kAligned = 0.03f; // radians: the ladder points where it should

Vec3 turned(Vec3 v, float angle) {
    const float c = std::cos(angle), s = std::sin(angle);
    return {v.x * c - v.y * s, v.x * s + v.y * c, v.z};
}

// Starts and stops gently.
float eased(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

constexpr const char* kLadderChannels[] = {"ladder:out",    "ladder:turn",   "ladder:tilt",
                                           "ladder:extend", "ladder:x",      "ladder:z",
                                           "ladder:axisx",  "ladder:axisy",  "ladder:footx",
                                           "ladder:footz"};

} // namespace

std::vector<JointPose> LadderPose::joints() const {
    const float values[] = {out, turn, elevation, extension, lift.x, lift.z, axis.x, axis.y, shoulder.x, shoulder.z};
    std::vector<JointPose> all;
    for (std::size_t i = 0; i < std::size(values); ++i) all.push_back({kLadderChannels[i], values[i]});
    return all;
}

std::optional<LadderPose> LadderPose::from(std::span<const JointPose> joints) {
    if (joints.size() != std::size(kLadderChannels) || joints[0].channel != kLadderChannels[0]) return std::nullopt;
    LadderPose p;
    p.out = joints[0].phase;
    p.turn = joints[1].phase;
    p.elevation = joints[2].phase;
    p.extension = joints[3].phase;
    p.lift = {joints[4].phase, 0, joints[5].phase};
    p.axis = {joints[6].phase, joints[7].phase, 0};
    p.shoulder = {joints[8].phase, 0, joints[9].phase};
    return p;
}

LadderPose lerp(const LadderPose& a, const LadderPose& b, float t) {
    LadderPose p = b;
    p.out = std::lerp(a.out, b.out, t);
    p.turn = a.turn + wrap_angle(b.turn - a.turn) * t;
    p.elevation = std::lerp(a.elevation, b.elevation, t);
    p.extension = std::lerp(a.extension, b.extension, t);
    p.lift = lerp(a.lift, b.lift, t);
    return p;
}

// --- Queries ------------------------------------------------------------------------

bool Simulation::in_basket(const Mover& m) const {
    return m.vehicle && !m.vehicle_like() && world_.ladder(m.vehicle).basket_person == m.id;
}

bool Simulation::in_basket(ObjectId person) const {
    const Mover* m = world_.mover(person);
    return m && in_basket(*m);
}

LadderRig Simulation::ladder_rig(ObjectId ladder) const {
    LadderRig rig;
    const Mover* v = world_.mover(ladder);
    // Without the parts: just ahead of the front bumper, on the ground.
    rig.basket = {(v ? v->params.length * 0.5f : 0.0f) + 40, 0, kBasketDrop};
    const model::UnitPrototype* u = vehicle_type(ladder) == model::vehicle_type::kTurntableLadder ? unit(ladder) : nullptr;
    if (!u) return rig;
    const model::UnitChild *base = nullptr, *foot = nullptr, *basket = nullptr;
    for (const model::UnitChild& c : u->children) {
        const std::string name = detail::lower_ascii(c.name);
        if (name == "base") base = &c;
        if (name == "l1") foot = &c;
        if (name == "basket") basket = &c;
    }
    if (!foot || !basket) return rig;
    rig.parts = true;
    rig.shoulder = foot->position;
    rig.axis = base ? base->position : foot->position;
    rig.axis.z = 0;
    rig.basket = basket->position;
    return rig;
}

Vec3 Simulation::basket_base_position(ObjectId ladder) const {
    const std::uint32_t vs = world_.slot(ladder);
    if (vs == World::kNoSlot) {
        return {};
    }
    const Mover* v = world_.mover(ladder);
    // The folded ladder lies over the cab: its basket hangs down in front of the vehicle.
    Vec3 at = ladder_rig(ladder).basket;
    at.z = 0;
    Vec3 base = world_.position(vs) + turned(at, v ? v->heading : 0.0f);
    base.z = ground_height(base.x, base.y);
    return base;
}

// The top: at the house's wall facing the ladder, up at the floors.
Vec3 Simulation::window_position(ObjectId ladder) const {
    Vec3 top = approach_point(world_.ladder(ladder).install_target, world_.position(world_.slot(ladder)), 40);
    top.z = ground_height(top.x, top.y) + setup_.ladder.basket_height;
    return top;
}

float Simulation::house_turn(ObjectId ladder, const LadderRig& rig) const {
    const Mover* v = world_.mover(ladder);
    const Vec3 axis = world_.position(v->slot) + turned(rig.axis, v->heading);
    return wrap_angle(heading_to(axis, window_position(ladder)) - v->heading);
}

Vec3 Simulation::basket_local(ObjectId ladder, const LadderRig& rig) const {
    const LadderState& ls = world_.ladder(ladder);
    const Mover* v = world_.mover(ladder);
    if (ls.basket_t <= 0 || !v || !world_.exists(ls.install_target)) {
        return rig.basket;
    }
    const Vec3 at = world_.position(v->slot), top = window_position(ladder);
    const float reach = distance_xy(at + turned(rig.axis, v->heading), top);
    const Vec3 up{rig.axis.x + reach, rig.basket.y, top.z - at.z + kBasketDrop};
    return lerp(rig.basket, up, eased(ls.basket_t));
}

Vec3 Simulation::basket_position(ObjectId ladder) const {
    const std::uint32_t vs = world_.slot(ladder);
    const Mover* v = world_.mover(ladder);
    if (vs == World::kNoSlot || !v) {
        return basket_base_position(ladder);
    }
    const LadderState& ls = world_.ladder(ladder);
    const LadderRig rig = ladder_rig(ladder);
    if (!rig.parts) { // straight from the boarding point to the window
        const Vec3 base = basket_base_position(ladder);
        if (ls.basket_t <= 0 || !world_.exists(ls.install_target)) return base;
        return lerp(base, window_position(ladder), std::clamp(ls.basket_t, 0.0f, 1.0f));
    }
    const Vec3 local = rig.axis + turned(basket_local(ladder, rig) - rig.axis, ls.turn);
    Vec3 floor = world_.position(vs) + turned(local, v->heading);
    floor.z = std::max(floor.z - kBasketDrop, ground_height(floor.x, floor.y));
    return floor;
}

std::optional<LadderPose> Simulation::ladder_pose(ObjectId ladder) const {
    if (!world_.ladders().contains(ladder) || !world_.mover(ladder)) return std::nullopt;
    const LadderRig rig = ladder_rig(ladder);
    if (!rig.parts) return std::nullopt;
    const LadderState& ls = world_.ladder(ladder);
    LadderPose p;
    p.out = ls.out;
    p.turn = ls.turn;
    p.axis = rig.axis;
    p.shoulder = rig.shoulder;
    const Vec3 tip = basket_local(ladder, rig);
    p.lift = tip - rig.basket;
    p.lift.y = 0;
    // The sections lie along the vehicle and slide along themselves: how far out, and how steep, so
    // that the end is as far from the foot as the basket.
    const float x0 = rig.basket.x - rig.shoulder.x, z0 = rig.basket.z - rig.shoulder.z;
    const float x = tip.x - rig.shoulder.x, z = tip.z - rig.shoulder.z;
    const float along = std::sqrt(std::max(0.0f, x * x + z * z - z0 * z0));
    p.extension = std::max(0.0f, along - x0);
    p.elevation = std::atan2(z, x) - std::atan2(z0, x0 + p.extension);
    return p;
}

bool Simulation::aim_ladder(ObjectId ladder, Vec3 point) {
    const LadderState& cur = world_.ladder(ladder);
    const Mover* v = world_.mover(ladder);
    // At a window only the nozzle turns, not the ladder.
    if (!v || !cur.installed || cur.basket_up || cur.basket_moving) return true;
    const LadderRig rig = ladder_rig(ladder);
    LadderState& ls = world_.edit_ladder(ladder);
    ls.aimed = true;
    ls.aim = wrap_angle(heading_to(world_.position(v->slot) + turned(rig.axis, v->heading), point) - v->heading);
    return !rig.parts || std::abs(wrap_angle(ls.aim - ls.turn)) < 0.1f;
}

// --- Commands -----------------------------------------------------------------------

bool Simulation::apply_ladder(const CommandMessage& msg) {
    const auto* c = msg.command.get_if<cmd::PushLadder>();
    if (!c) {
        return false;
    }
    auto reject = [&](std::string why) {
        events_.push_back(
            event::CommandRejected{msg.issuer, static_cast<std::uint16_t>(msg.command.index()), std::move(why)});
    };
    std::string reason;
    if (!allowed(msg.issuer, c->object, reason)) {
        reject(reason);
        return true;
    }
    const std::uint32_t os = world_.slot(c->object);
    if (!world_.mover(c->object)) {
        reject("not a unit that can act");
        return true;
    }
    if (c->target && !world_.exists(c->target)) {
        reject("no such object");
        return true;
    }
    if (!std::isfinite(c->point.x) || !std::isfinite(c->point.y) || !std::isfinite(c->point.z)) {
        reject("bad point");
        return true;
    }
    const bool person = world_.kind(os) == ObjectKind::Person;
    const bool vehicle = world_.kind(os) == ObjectKind::Vehicle;
    bool fits = false;
    switch (c->op) {
    case LadderOp::BasketUp:
    case LadderOp::WaterOn:
    case LadderOp::WaterOff:
    case LadderOp::Install:
    case LadderOp::Deinstall:
    case LadderOp::MoveBucket: fits = vehicle; break;
    case LadderOp::BasketDown: fits = vehicle || person; break;
    case LadderOp::EnterBasket:
        fits = person && c->target && world_.kind(world_.slot(c->target)) == ObjectKind::Vehicle;
        break;
    case LadderOp::UseCannon:
    case LadderOp::StopUseCannon: fits = person; break;
    }
    if (!fits) {
        reject("the object cannot do this");
        return true;
    }
    Action a;
    a.type = Action::Type::Ladder;
    a.mode = static_cast<std::uint8_t>(c->op);
    a.other = c->target;
    a.target = c->point;
    a.rounds = c->number;
    a.agent = c->flag ? 1 : 0;
    push_action(c->object, a, c->insert);
    return true;
}

// --- Actions ------------------------------------------------------------------------

void Simulation::settle_ladder(ObjectId id) {
    const auto it = world_.ladders().find(id);
    if (it == world_.ladders().end()) {
        return;
    }
    const LadderState& cur = it->second;
    if (!cur.busy && !cur.basket_moving && !cur.bucket_moving) {
        return;
    }
    LadderState& ls = world_.edit_ladder(id);
    if (ls.busy) {
        // An interrupted setup leaves the supports in their previous state.
        // Both clips start at that pose. Leave unrelated script animations alone.
        const auto& clip = world_.anim_state(id).animation;
        if (clip == (ls.installed ? "dlk_support_in" : "dlk_support_out")) {
            apply(CommandMessage{kSystemPlayer,
                                 cmd::SetObjectAnimation{id, cmd::AnimOp::SetTime, {}, 0, false}});
        }
    }
    if (ls.basket_moving) { // stops where it is: the half it is nearer to
        ls.basket_up = ls.basket_t >= 0.5f;
        ls.basket_t = ls.basket_up ? 1.0f : 0.0f;
    }
    ls.basket_moving = false;
    ls.busy = false;
    ls.bucket_moving = false;
    ls.out = ls.installed ? 1.0f : 0.0f;
}

// Pack-up scripts lower the basket and take the ladder in with somebody still aboard (BFERF's
// remove.script), so a Deinstall queued behind the lowering needs an empty basket.
bool Simulation::packing_up(const Mover& ladder) const {
    return std::ranges::any_of(ladder.actions, [](const Action& a) {
        return a.type == Action::Type::Ladder && static_cast<LadderOp>(a.mode) == LadderOp::Deinstall;
    });
}

// Onto the ground at the boarding point, or the nearest place a person can stand.
Vec3 Simulation::step_out_of_basket(Mover& m) {
    Vec3 out = basket_position(m.vehicle);
    out.z = ground_height(out.x, out.y);
    if (!grid_.empty() && !grid_.passable(m.params.mover_class, out.x, out.y)) {
        if (const auto free = grid_.nearest_passable(m.params.mover_class, out, 600)) out = *free;
    }
    leave_basket(m);
    world_.set_position(m.slot, out);
    return out;
}

void Simulation::leave_basket(Mover& m) {
    if (!in_basket(m)) {
        return;
    }
    LadderState& ls = world_.edit_ladder(m.vehicle);
    ls.basket_person = kNoObject;
    ls.cannon_in_use = false;
    ls.aimed = false;
    m.vehicle = kNoObject;
    m.speed = 0;
}

bool Simulation::start_ladder(Mover& m, Action& a) {
    const auto op = static_cast<LadderOp>(a.mode);
    const LadderRules& rules = setup_.ladder;
    if (m.vehicle_like()) {
        settle_ladder(m.id); // whatever was going on was dropped
    }
    const LadderState& ls = world_.ladder(m.id);
    switch (op) {
    case LadderOp::BasketUp:
        if (!m.vehicle_like() || !ls.installed || ls.basket_up || !world_.exists(ls.install_target) ||
            ls.cannon_in_use) {
            return false;
        }
        a.value = rules.basket_time;
        world_.edit_ladder(m.id).basket_moving = true;
        return true;
    case LadderOp::BasketDown:
        if (m.vehicle_like()) {
            if (ls.installed && !ls.basket_up && ls.basket_person && packing_up(m)) {
                if (Mover* p = world_.mover(ls.basket_person)) step_out_of_basket(*p);
                a.value = 0;
                return true;
            }
            if (!ls.installed || !ls.basket_up || (ls.install_target && ls.cannon_in_use)) {
                return false;
            }
            a.value = rules.basket_time;
            world_.edit_ladder(m.id).basket_moving = true;
            return true;
        } else {
            // A person climbs out of a basket that is down, and walks to the point.
            if (!in_basket(m) || world_.ladder(m.vehicle).basket_up || world_.ladder(m.vehicle).basket_moving) {
                return false;
            }
            const Vec3 out = step_out_of_basket(m);
            if (distance_xy(out, a.target) > 20) {
                plan_walk(m, out, a.target);
            }
            return true;
        }
    case LadderOp::EnterBasket: {
        const Mover* v = world_.mover(a.other);
        if (m.vehicle_like() || m.vehicle || !v || !v->vehicle_like() || !persons_.find(m.id)) {
            return false;
        }
        a.value = rules.enter_wait;
        return true;
    }
    case LadderOp::UseCannon:
    case LadderOp::StopUseCannon:
        return in_basket(m);
    case LadderOp::WaterOn:
    case LadderOp::WaterOff:
        return m.vehicle_like();
    case LadderOp::Install: {
        if (!m.vehicle_like() || ls.basket_moving || ls.busy) {
            return false;
        }
        if (vehicle_type(m.id) == model::vehicle_type::kBridgeLayer) {
            const auto point = std::ranges::find(bridge_points_, static_cast<std::uint32_t>(a.rounds),
                                                 &BridgePoint::id);
            if (point == bridge_points_.end() || bridge_layer_empty(m.id) || !bridge_point_free(*point)) {
                return false;
            }
            const auto truck = world_.position(m.slot);
            const auto offset = truck - point->nearer_bank(truck);
            if (std::hypot(offset.x, offset.y, offset.z) > kBridgeReach) return false;
        }
        ObjectId house;
        if (a.other && a.other != m.id) {
            const std::uint32_t hs = world_.slot(a.other);
            if (hs == World::kNoSlot || !is_house(world_.kind(hs))) {
                return false;
            }
            house = a.other;
            const Vec3 vp = world_.position(m.slot);
            if (distance_xy(approach_point(house, vp, 0), vp) > rules.install_reach) {
                return false;
            }
        }
        a.other = house; // from here on: where it installs (none: in the open)
        m.speed = 0;
        m.route.clear();
        m.next = 0;
        if (ls.installed) {
            // Set up already: the same place is done at once, another needs the ladder taken in first.
            if (ls.install_target != house || ls.install_point != a.rounds) {
                return false;
            }
            a.value = 0;
            return true;
        }
        break;
    }
    case LadderOp::Deinstall:
        if (!m.vehicle_like()) {
            return false;
        }
        if (!ls.installed) { // nothing to take in (**likely**: not an error, a crane's chain may ask)
            a.value = 0;
            return true;
        }
        if (ls.basket_up || ls.basket_moving || ls.basket_person || (crane(m.id) && crane(m.id)->load)) {
            return false;
        }
        break;
    case LadderOp::MoveBucket:
        if (!m.vehicle_like()) {
            return false;
        }
        if (ls.bucket_up == (a.agent == 1)) {
            a.value = 0;
            return true;
        }
        a.value = rules.bucket_time;
        world_.edit_ladder(m.id).bucket_moving = true;
        return true;
    default: return false;
    }
    a.value = rules.install_time;
    world_.edit_ladder(m.id).busy = true;
    if (vehicle_type(m.id) == model::vehicle_type::kTurntableLadder) {
        world_.edit_anim_state(m.id); // its parts travel with these (ladder_pose)
        const auto* u = unit(m.id);
        const char* clip = op == LadderOp::Install ? "dlk_support_out" : "dlk_support_in";
        if (u && std::ranges::find(u->animations, clip) != u->animations.end()) {
            apply(CommandMessage{kSystemPlayer, cmd::SetObjectAnimation{m.id, cmd::AnimOp::Play, clip}});
        }
    }
    return true;
}

void Simulation::ladder_step(Mover& m, Action& a) {
    const auto op = static_cast<LadderOp>(a.mode);
    const LadderRules& rules = setup_.ladder;
    switch (op) {
    case LadderOp::BasketUp:
    case LadderOp::BasketDown: {
        if (!m.vehicle_like()) { // a person walking out of the basket
            if (m.next < m.route.size() && !walk(m, 1)) {
                break;
            }
            finish_action(m, true);
            break;
        }
        LadderState& ls = world_.edit_ladder(m.id);
        if (!ls.basket_moving) { // nothing to lower (start_ladder)
            finish_action(m, true);
            break;
        }
        if (const LadderRig rig = ladder_rig(m.id); rig.parts && world_.exists(ls.install_target) &&
            std::abs(wrap_angle(house_turn(m.id, rig) - ls.turn)) > kAligned) {
            break; // first it turns towards the window (update_ladders)
        }
        a.value -= dt_;
        const bool up = op == LadderOp::BasketUp;
        const float left = std::max(a.value, 0.0f) / std::max(rules.basket_time, 0.001f);
        ls.basket_t = up ? 1.0f - left : left;
        if (a.value <= 0) {
            ls.basket_up = up;
            ls.basket_t = up ? 1.0f : 0.0f;
            ls.basket_moving = false;
            if (!up && ls.basket_person && packing_up(m)) {
                if (Mover* p = world_.mover(ls.basket_person)) step_out_of_basket(*p);
            }
            finish_action(m, true);
        }
        break;
    }
    case LadderOp::EnterBasket: {
        a.value -= dt_;
        const Mover* v = world_.mover(a.other);
        if (!v) {
            finish_action(m, false);
            break;
        }
        const LadderState& ls = world_.ladder(a.other);
        if (ls.basket_person && ls.basket_person != m.id) {
            finish_action(m, false);
            break;
        }
        // Outdoors it climbs in from the ground; from a house, where the basket is up.
        const bool state_ok = m.house ? (m.house == ls.install_target && ls.basket_up) : !ls.basket_up;
        const bool ready = ls.installed && !ls.busy && !ls.basket_moving &&
                           (ls.basket_up || std::abs(ls.turn) <= kAligned);
        if (ready && state_ok &&
            (m.house || distance_xy(world_.position(m.slot), basket_base_position(a.other)) <= rules.enter_reach)) {
            world_.edit_ladder(a.other).basket_person = m.id;
            m.vehicle = a.other;
            m.house = kNoObject;
            m.speed = 0;
            world_.set_flags(m.slot, world_.flags(m.slot) & ~kInHouse);
            world_.set_position(m.slot, basket_position(a.other));
            finish_action(m, true);
            break;
        }
        if (a.value <= 0) {
            finish_action(m, false);
        }
        break;
    }
    case LadderOp::UseCannon:
    case LadderOp::StopUseCannon:
        if (!in_basket(m)) {
            finish_action(m, false);
            break;
        }
        world_.edit_ladder(m.vehicle).cannon_held = op == LadderOp::UseCannon;
        finish_action(m, true);
        break;
    case LadderOp::WaterOn:
    case LadderOp::WaterOff:
        world_.edit_ladder(m.id).water_on = op == LadderOp::WaterOn;
        finish_action(m, true);
        break;
    case LadderOp::Install:
    case LadderOp::Deinstall: {
        if (std::abs(world_.ladder(m.id).turn) > kAligned) {
            break; // back over the cab first (update_ladders)
        }
        if (op == LadderOp::Deinstall && !crane_folded(m.id)) {
            break; // the same for a crane's boom (update_cranes)
        }
        a.value -= dt_;
        const float done = 1 - std::max(a.value, 0.0f) / std::max(rules.install_time, 0.001f);
        world_.edit_ladder(m.id).out = op == LadderOp::Install || !world_.ladder(m.id).installed ? done : 1 - done;
        if (a.value > 0) {
            break;
        }
        LadderState& ls = world_.edit_ladder(m.id);
        if (op == LadderOp::Install && vehicle_type(m.id) == model::vehicle_type::kBridgeLayer) {
            // Another truck can finish on the same site during setup.
            const auto point = std::ranges::find(bridge_points_, static_cast<std::uint32_t>(a.rounds),
                                                 &BridgePoint::id);
            ls.busy = false;
            if (point == bridge_points_.end() || !bridge_point_free(*point) || bridge_layer_empty(m.id)) {
                finish_action(m, false);
                break;
            }
            point->installed = true;
            world_.edit_water_air(m.id).bridge_empty = true;
            const auto start = point->start, end = point->end;
            const float length = distance_xy(start, end);
            if (length > 0) {
                const float half_width = point->half_width > 0 ? point->half_width : kBridgeHalfWidth;
                wait_for_routes();
                grid_.install_bridge(start, end, half_width);
                refresh_water_clearance();
                drop_bridge_decks();
                const auto side = Vec3{start.y - end.y, end.x - start.x, 0} * (half_width / length);
                const std::array deck{start + side, end + side, end - side, start - side};
                if (!nav_mesh_.empty() && !nav_mesh_.set_area_terrain(deck, "Road")) nav_mesh_ = {};
                // Place ordinary replicated objects. Slight overlap at the joints
                // keeps the deck continuous when the span is not an exact multiple.
                const model::CompatRules& compat = setup_.compat;
                const std::string& prototype =
                    point->segment_prototype.empty() ? compat.bridge_segment : point->segment_prototype;
                if (!prototype.empty()) {
                    float section = compat.bridge_segment_length, deck_height = compat.bridge_segment_height;
                    if (section <= 0) section = kBridgeSegmentLength;
                    if (deck_height <= 0) deck_height = kBridgeSegmentHeight;
                    const int count = static_cast<int>(std::clamp(std::ceil(length / section), 1.0f,
                                                                  static_cast<float>(kMaxBridgeSegments)));
                    const float heading = std::atan2(end.y - start.y, end.x - start.x);
                    for (int i = 0; i < count; ++i) {
                        auto position = start + (end - start) * ((static_cast<float>(i) + 0.5f) / static_cast<float>(count));
                        position.z -= deck_height;
                        const auto segment = world_.next_id();
                        execute(cmd::Spawn{ObjectKind::Object, prototype, {}, position,
                                           heading, kNoPlayer});
                        if (world_.exists(segment)) {
                            set_in_pathfinder(segment, false);
                            execute(cmd::SetWaterAir{segment, WaterAirValue::IsBridge, 1});
                            world_.edit_water_air(segment).bridge_point = point->id;
                        }
                    }
                }
            }
            finish_action(m, true);
            break;
        }
        if (op == LadderOp::Install) {
            ls.installed = true;
            ls.install_target = a.other;
            ls.install_point = a.rounds;
        } else {
            ls.installed = false;
            ls.install_target = kNoObject;
            ls.install_point = -1;
            ls.basket_up = false;
            ls.basket_t = 0;
            ls.water_on = false;
            ls.aimed = false;
        }
        ls.out = ls.installed ? 1.0f : 0.0f;
        ls.busy = false;
        finish_action(m, true);
        break;
    }
    case LadderOp::MoveBucket: {
        a.value -= dt_;
        if (a.value > 0) {
            break;
        }
        LadderState& ls = world_.edit_ladder(m.id);
        ls.bucket_up = a.agent == 1;
        ls.bucket_moving = false;
        finish_action(m, true);
        break;
    }
    }
}

void Simulation::update_ladders() {
    add_idle_cannons();
    for (const auto& entry : world_.ladders()) {
        const ObjectId id = entry.first;
        const LadderState& cur = entry.second;
        const Mover* v = world_.mover(id);
        // A move that lost its action stops where it is.
        if (v && (cur.busy || cur.basket_moving || cur.bucket_moving) &&
            (v->actions.empty() || v->actions.front().type != Action::Type::Ladder)) {
            settle_ladder(id);
        }
        LadderState& ls = world_.edit_ladder(id);
        if (v) {
            // Towards the window while the basket is on its way or up there, where the person in it
            // aims, else folded over the cab.
            const LadderRig rig = ladder_rig(id);
            float goal = 0;
            if (rig.parts && ls.installed && !ls.busy) {
                if ((ls.basket_up || ls.basket_moving) && world_.exists(ls.install_target)) {
                    goal = house_turn(id, rig);
                } else if (ls.basket_person && ls.aimed) {
                    goal = ls.aim;
                }
            }
            const float step = setup_.ladder.turn_speed * dt_, left = wrap_angle(goal - ls.turn);
            ls.turn = !rig.parts || std::abs(left) <= step ? goal : wrap_angle(ls.turn + std::copysign(step, left));
        }
        if (!ls.basket_person) {
            ls.cannon_held = ls.cannon_in_use = false;
            continue;
        }
        Mover* p = world_.mover(ls.basket_person);
        if (!v || !p || p->vehicle != id) { // the person went away by other means
            ls.basket_person = kNoObject;
            ls.cannon_held = ls.cannon_in_use = false;
            continue;
        }
        ls.cannon_in_use = ls.cannon_held || (!p->actions.empty() &&
            (p->actions.front().type == Action::Type::Extinguish || p->actions.front().type == Action::Type::Cool));
        world_.set_position(p->slot, basket_position(id));
        if (!ls.cannon_in_use) {
            p->heading = wrap_angle(v->heading + ls.turn);
            world_.set_rotation(p->slot, rotation_z(p->heading));
        }
    }
}

} // namespace oe::sim
