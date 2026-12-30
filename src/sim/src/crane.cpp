// The boom of a recovery crane (crane.hpp, docs/sim.md "Crane"). OrderKind::LiftWithCrane and
// DropWithCrane move it (orders.cpp); without work it folds itself back.
#include "oe/sim/crane.hpp"

#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"
#include "simulation_names.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace oe::sim {
namespace {

constexpr float kCruise = 0.6f;    // radians the boom prefers to work at
constexpr float kSteepest = 1.35f;
constexpr float kFlattest = 0.12f;
constexpr float kClearElevation = 0.2f; // it turns only this far up, clear of the cab
constexpr float kSlide = 0.85f;         // of a section's length it can be out
constexpr float kFoldAfter = 1.5f;      // seconds without work
constexpr float kLevelTime = 2.0f;      // seconds in which a load on the hook comes level
constexpr float kTravel = 220;          // a load is carried this far above the crane's ground
constexpr float kMotorSeconds = 3.87f, kWinchSeconds = 1.64f; // the stock samples
// Radians and units per second, and per second squared: turn, elevation, extension, drop.
constexpr std::array<float, 4> kSpeed{0.35f, 0.17f, 140, 140};
constexpr std::array<float, 4> kGain{0.25f, 0.15f, 120, 160};
constexpr std::array<float, 4> kClose{0.004f, 0.004f, 1.5f, 1.5f};

constexpr const char* kChannels[] = {"crane:turn",  "crane:tilt",  "crane:extend", "crane:drop",
                                     "crane:axisx", "crane:axisy", "crane:footx",  "crane:footy",
                                     "crane:footz", "crane:hookx", "crane:hooky",  "crane:hookz"};

Vec3 turned(Vec3 v, float angle) {
    const float c = std::cos(angle), s = std::sin(angle);
    return {v.x * c - v.y * s, v.x * s + v.y * c, v.z};
}

Vec3 rotate(const Mat3& r, Vec3 v) {
    return {r.m[0][0] * v.x + r.m[0][1] * v.y + r.m[0][2] * v.z,
            r.m[1][0] * v.x + r.m[1][1] * v.y + r.m[1][2] * v.z,
            r.m[2][0] * v.x + r.m[2][1] * v.y + r.m[2][2] * v.z};
}

Vec3 unrotate(const Mat3& r, Vec3 v) {
    return {r.m[0][0] * v.x + r.m[1][0] * v.y + r.m[2][0] * v.z,
            r.m[0][1] * v.x + r.m[1][1] * v.y + r.m[2][1] * v.z,
            r.m[0][2] * v.x + r.m[1][2] * v.y + r.m[2][2] * v.z};
}

Mat3 product(const Mat3& a, const Mat3& b) {
    Mat3 out;
    for (std::size_t i = 0; i < 3; ++i) {
        for (std::size_t j = 0; j < 3; ++j) {
            out.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j];
        }
    }
    return out;
}

// From `tilt` (at 0) to level (at 1), always a rotation.
Mat3 levelled(const Mat3& tilt, float t) {
    if (t >= 1) return {};
    const auto column = [&](std::size_t c) {
        return lerp(Vec3{tilt.m[0][c], tilt.m[1][c], tilt.m[2][c]}, Vec3{c == 0 ? 1.0f : 0, 0, c == 2 ? 1.0f : 0}, t);
    };
    const auto dot = [](Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; };
    Vec3 x = column(0), z = column(2);
    const float lz = std::sqrt(dot(z, z));
    if (lz < 0.01f) return {}; // upside down: there is no way half round
    z = z * (1 / lz);
    x = x - z * dot(x, z);
    const float lx = std::sqrt(dot(x, x));
    if (lx < 0.01f) return {};
    x = x * (1 / lx);
    const Vec3 y{z.y * x.z - z.z * x.y, z.z * x.x - z.x * x.z, z.x * x.y - z.y * x.x};
    Mat3 out;
    out.m = {{{x.x, y.x, z.x}, {x.y, y.y, z.y}, {x.z, y.z, z.z}}};
    return out;
}

// One axis towards its goal, starting and stopping gently. True once it is there.
bool approach(float& at, float& speed, float left, std::size_t axis, float dt) {
    if (std::abs(left) <= kClose[axis] && std::abs(speed) <= kGain[axis] * dt * 2) {
        at += left;
        speed = 0;
        return true;
    }
    const float want = std::copysign(std::min(kSpeed[axis], std::sqrt(2 * kGain[axis] * std::abs(left))), left);
    speed += std::clamp(want - speed, -kGain[axis] * dt, kGain[axis] * dt);
    const float step = speed * dt;
    // The step that would reach it ends there: long steps (simulation LOD) would swing past it for ever.
    if (step * left > 0 && std::abs(step) >= std::abs(left)) {
        at += left;
        speed = 0;
        return true;
    }
    at += step;
    return false;
}

Vec3 direction(const CraneRig& rig) {
    const Vec3 along{rig.hook.x - rig.foot.x, rig.hook.y - rig.foot.y, 0};
    const float l = length_xy(along);
    return l > 1 ? along * (1 / l) : Vec3{1, 0, 0};
}

} // namespace

float CranePose::length() const {
    return std::max(distance_xy(rig.foot, rig.hook), 1.0f);
}

Vec3 CranePose::tip() const {
    const float l = length() + extension;
    Vec3 at = rig.foot + direction(rig) * (l * std::cos(elevation));
    at.z += l * std::sin(elevation);
    return rig.axis + turned(at - rig.axis, turn);
}

Vec3 CranePose::hook() const {
    return tip() + Vec3{0, 0, rig.hook.z - rig.foot.z - drop};
}

std::vector<JointPose> CranePose::joints() const {
    const float values[] = {turn,       elevation,  extension,  drop,       rig.axis.x, rig.axis.y,
                            rig.foot.x, rig.foot.y, rig.foot.z, rig.hook.x, rig.hook.y, rig.hook.z};
    std::vector<JointPose> all;
    for (std::size_t i = 0; i < std::size(values); ++i) all.push_back({kChannels[i], values[i]});
    return all;
}

std::optional<CranePose> CranePose::from(std::span<const JointPose> joints) {
    if (joints.size() != std::size(kChannels) || joints[0].channel != kChannels[0]) return std::nullopt;
    const auto v = [&](std::size_t i) { return joints[i].phase; };
    return CranePose{v(0), v(1), v(2), v(3), {{v(4), v(5), 0}, {v(6), v(7), v(8)}, {v(9), v(10), v(11)}}};
}

CranePose lerp(const CranePose& a, const CranePose& b, float t) {
    CranePose p = b;
    p.turn = a.turn + wrap_angle(b.turn - a.turn) * t;
    p.elevation = std::lerp(a.elevation, b.elevation, t);
    p.extension = std::lerp(a.extension, b.extension, t);
    p.drop = std::lerp(a.drop, b.drop, t);
    return p;
}

CranePose aim_crane(const CraneRig& rig, Vec3 point, float height) {
    CranePose p;
    p.rig = rig;
    const Vec3 dir = direction(rig), from = rig.foot - rig.axis, to = point - rig.axis;
    const float rest = p.length();
    // The boom's foot is not on the axis: how far out along the boom the hook must be to be as far
    // from the axis as the point.
    const float along = from.x * dir.x + from.y * dir.y;
    const float across_sq = from.x * from.x + from.y * from.y - along * along;
    const float out = std::sqrt(std::max(0.0f, to.x * to.x + to.y * to.y - across_sq)) - along;
    const float flat = std::max(out, rest * std::cos(kSteepest));
    const float longest = rest * (1 + 3 * kSlide);
    float up = kCruise;
    if (flat > longest * std::cos(up)) up = flat < longest ? std::acos(flat / longest) : 0;
    if (flat < rest * std::cos(up)) up = std::acos(flat / rest);
    up = std::clamp(up, kFlattest, kSteepest);
    while (up < kSteepest && rig.hook.z + flat * std::tan(up) < height) up = std::min(up + 0.02f, kSteepest);
    p.elevation = up;
    p.extension = std::max(0.0f, flat / std::cos(up) - rest);
    const Vec3 reach = from + dir * flat;
    p.turn = length_xy(to) > 1 ? wrap_angle(std::atan2(to.y, to.x) - std::atan2(reach.y, reach.x)) : 0;
    return p;
}

bool crane_part(std::string_view name) {
    return name == "base" || name == "hook" || name == "arm" || name == "arm2" || name == "arm3" || name == "arm4";
}

Mat4 crane_transform(const CranePose& pose, std::string_view part, Vec3 origin, float length) {
    const auto matrix = [](const Mat3& r, Vec3 t) {
        Mat4 m;
        for (std::size_t i = 0; i < 3; ++i) {
            for (std::size_t j = 0; j < 3; ++j) m.m[i][j] = r.m[i][j];
        }
        m.m[0][3] = t.x;
        m.m[1][3] = t.y;
        m.m[2][3] = t.z;
        return m;
    };
    const Mat3 turn = rotation_z(pose.turn);
    // A rotation about `pivot` and then a move, as one matrix.
    const auto about = [&](const Mat3& r, Vec3 pivot, Vec3 moved) { return matrix(r, pivot + moved - rotate(r, pivot)); };
    if (part == "base") return about(turn, pose.rig.axis, {});
    if (part == "hook") return about(turn, pose.rig.hook, pose.hook() - pose.rig.hook);
    const Vec3 dir = direction(pose.rig);
    const float c = std::cos(pose.elevation), s = std::sin(pose.elevation);
    Mat3 tilt; // turns `dir` upwards
    tilt.m = {{{1 - (1 - c) * dir.x * dir.x, -(1 - c) * dir.x * dir.y, -s * dir.x},
               {-(1 - c) * dir.x * dir.y, 1 - (1 - c) * dir.y * dir.y, -s * dir.y},
               {s * dir.x, s * dir.y, c}}};
    const float share = part == "arm2" ? 1.0f : part == "arm3" ? 2.0f / 3 : part == "arm4" ? 1.0f / 3 : 0.0f;
    Mat3 stretch;
    if (const float gap = pose.extension / 3; share > 0 && length > 1 && gap > kSlide * length) {
        // Backwards from its far end, which stays where the extension puts it.
        const float k = gap / (kSlide * length) - 1;
        stretch.m = {{{1 + k * dir.x * dir.x, k * dir.x * dir.y, 0},
                      {k * dir.x * dir.y, 1 + k * dir.y * dir.y, 0},
                      {0, 0, 1}}};
    }
    const Vec3 end = origin + dir * length;
    const Mat3 r = product(product(turn, tilt), stretch);
    const Vec3 shift = end + dir * (pose.extension * share) - rotate(stretch, end); // before the tilt
    const Vec3 foot = pose.rig.axis + turned(pose.rig.foot - pose.rig.axis, pose.turn);
    return matrix(r, foot + rotate(product(turn, tilt), shift - pose.rig.foot));
}

// --- Simulation ---------------------------------------------------------------------

std::optional<CraneRig> Simulation::crane_rig(ObjectId id) const {
    const model::UnitPrototype* u = recovery_crane(id) ? unit(id) : nullptr;
    if (!u) return std::nullopt;
    const model::UnitChild *base = nullptr, *arm = nullptr, *hook = nullptr;
    for (const model::UnitChild& c : u->children) {
        const std::string name = detail::lower_ascii(c.name);
        if (name == "base") base = &c;
        if (name == "arm") arm = &c;
        if (name == "hook") hook = &c;
    }
    if (!arm || !hook) return std::nullopt;
    CraneRig rig{base ? base->position : arm->position, arm->position, hook->position};
    rig.axis.z = 0;
    return rig;
}

const CraneState* Simulation::crane(ObjectId id) const {
    const auto it = cranes_.find(id);
    return it == cranes_.end() ? nullptr : &it->second;
}

// Towards having the hook's origin over `point` and `height` high (both of the world); sideways only
// with the hook up. True once it is there.
bool Simulation::work_crane(Mover& m, const CraneRig& rig, Vec3 point, float height, bool lower) {
    auto [it, fresh] = cranes_.try_emplace(m.id);
    CraneState& s = it->second;
    if (fresh) world_.edit_anim_state(m.id); // clients get its parts with these
    s.pose.rig = rig;
    s.worked = tick_;
    s.idle = 0;
    const Vec3 at = world_.position(m.slot);
    const Vec3 local = unrotate(world_.rotation(m.slot), point - at);
    const float travel = s.load ? kTravel + s.load_top : height - at.z + 60;
    const CranePose goal = aim_crane(rig, local, std::max(travel, height - at.z) + 40);
    const float dt = dt_;
    const bool raised = approach(s.pose.elevation, s.speed[1], goal.elevation - s.pose.elevation, 1, dt);
    const bool clear = s.pose.elevation >= std::min(goal.elevation, kClearElevation) - kClose[1];
    const float left = clear ? wrap_angle(goal.turn - s.pose.turn) : 0;
    const bool aligned = approach(s.pose.turn, s.speed[0], left, 0, dt) && clear;
    // Not out over the cab or a neighbour before it points there.
    const float out = std::abs(wrap_angle(goal.turn - s.pose.turn)) < 0.6f ? goal.extension : s.pose.extension;
    const bool extended = approach(s.pose.extension, s.speed[2], out - s.pose.extension, 2, dt) && out == goal.extension;
    const bool over = raised && aligned && extended;
    CranePose up = s.pose;
    up.drop = 0;
    const float highest = up.hook().z;
    const float want = over && lower ? height - at.z : std::max(travel, height - at.z);
    const float drop = std::max(0.0f, highest - want);
    return approach(s.pose.drop, s.speed[3], drop - s.pose.drop, 3, dt) && over;
}

void Simulation::hook_load(Mover& m, ObjectId load, float top) {
    CraneState& s = cranes_[m.id];
    const std::uint32_t ls = world_.slot(load);
    const float boom = m.heading + s.pose.turn;
    const float heading = heading_of(world_.rotation(ls));
    s.load = load;
    s.load_top = top;
    s.load_heading = wrap_angle(heading - boom);
    s.load_tilt = product(rotation_z(-heading), world_.rotation(ls));
    s.hooked = 0;
    s.slack = world_.position(ls) - crane_hook(m, s) + Vec3{0, 0, top};
    crane_noise(m, kCraneHooked, 1);
}

Vec3 Simulation::crane_hook(const Mover& m, const CraneState& s) const {
    return world_.position(m.slot) + rotate(world_.rotation(m.slot), s.pose.hook());
}

void Simulation::crane_noise(const Mover& m, const char* path, float seconds) {
    apply(CommandMessage{kSystemPlayer, cmd::PlaySound{path, world_.position(m.slot), true, false, seconds, m.id}});
}

std::optional<std::pair<Vec3, Mat3>> Simulation::crane_load_pose(const Mover& m) const {
    const CraneState* s = crane(m.id);
    if (!s || !s->load) return std::nullopt;
    const float t = std::clamp(s->hooked / kLevelTime, 0.0f, 1.0f), ease = t * t * (3 - 2 * t);
    const Vec3 at = crane_hook(m, *s) - Vec3{0, 0, s->load_top} + s->slack * (1 - ease);
    const float heading = m.heading + s->pose.turn + s->load_heading;
    return std::pair{at, product(rotation_z(heading), levelled(s->load_tilt, ease))};
}

bool Simulation::crane_folded(ObjectId id) const {
    return !cranes_.contains(id);
}

void Simulation::update_cranes() {
    for (auto it = cranes_.begin(); it != cranes_.end();) {
        CraneState& s = it->second;
        const Mover* m = world_.mover(it->first);
        const auto rig = m ? crane_rig(it->first) : std::nullopt;
        if (!m || !rig) { // gone, or another prototype
            if (s.sound) apply(CommandMessage{kSystemPlayer, cmd::StopSound{s.sound}});
            it = cranes_.erase(it);
            continue;
        }
        if (s.load && std::ranges::find(m->carried_objects, s.load) == m->carried_objects.end()) s.load = kNoObject;
        if (s.load) s.hooked += dt_;
        bool folded = false;
        // Off screen its actions run only every few ticks (simulation_lod.cpp): at work all the same.
        const Action* now = m->actions.empty() ? nullptr : &m->actions.front();
        const bool working = now && now->type == Action::Type::Order &&
                             (static_cast<OrderKind>(now->mode) == OrderKind::LiftWithCrane ||
                              static_cast<OrderKind>(now->mode) == OrderKind::DropWithCrane);
        if (!working && s.worked != tick_) {
            const bool packing = now && now->type == Action::Type::Ladder;
            s.idle += dt_;
            if (s.load || (s.idle < kFoldAfter && !packing) || fire_.destroyed(m->id)) {
                s.speed = {}; // it stays where it is
            } else {
                // The way it came: hook up, in, round, down.
                const bool up = approach(s.pose.drop, s.speed[3], -s.pose.drop, 3, dt_);
                const bool in = approach(s.pose.extension, s.speed[2], up ? -s.pose.extension : 0, 2, dt_) && up;
                const bool ahead = approach(s.pose.turn, s.speed[0], up ? wrap_angle(-s.pose.turn) : 0, 0, dt_) && up;
                const bool down = ahead && in;
                folded = approach(s.pose.elevation, s.speed[1], down ? -s.pose.elevation : 0, 1, dt_) && down;
            }
        }
        const bool motor = s.speed[0] != 0 || s.speed[1] != 0 || s.speed[2] != 0;
        const bool heard = motor || s.speed[3] != 0;
        if (s.sound && (!heard || s.winch == motor)) {
            apply(CommandMessage{kSystemPlayer, cmd::StopSound{s.sound}});
            s.sound = 0;
        }
        if (heard && !s.sound && sounds_.size() < kMaxScriptSounds) {
            s.winch = !motor;
            s.sound = next_sound_id();
            apply(CommandMessage{kSystemPlayer,
                                 cmd::PlaySound{motor ? kCraneMotor : kCraneWinch, world_.position(m->slot), true, true,
                                                motor ? kMotorSeconds : kWinchSeconds, m->id}});
        }
        it = folded ? cranes_.erase(it) : std::next(it);
    }
}

// Lifting in steps (Action::phase; 1 is the wait for the outriggers): over the load, down to it, hooked,
// up. The load is checked again all the way until it hangs.
void Simulation::crane_lift_step(Mover& m, Action& a, const CraneRig& rig) {
    enum : std::uint8_t { Over = 2, Lower, Hook, Raise }; // from Hook on: `lifted` in simulation_actions.cpp
    if (a.phase < Over) a.phase = Over;
    const ObjectId load = a.other;
    const std::uint32_t ls = world_.slot(load);
    if (ls == World::kNoSlot || (a.phase >= Hook && cranes_[m.id].load != load) ||
        (a.phase < Hook && !crane_can_take(m.id, load))) {
        finish_action(m, false);
        return;
    }
    const Vec3 at = world_.position(ls);
    // World knows no heights: a guess at where the slings meet (**likely**).
    const float top = world_.kind(ls) == ObjectKind::Vehicle
                          ? 190.0f
                          : std::clamp(world_.radius_xy(ls) * 0.8f, 60.0f, 190.0f);
    switch (a.phase) {
    case Over:
        if (work_crane(m, rig, at, at.z + top, false)) a.phase = Lower;
        break;
    case Lower:
        if (!work_crane(m, rig, at, at.z + top, true)) break;
        if (!attach_load(m, load)) {
            finish_action(m, false);
            break;
        }
        hook_load(m, load, top);
        a.timer = 0.8f;
        a.phase = Hook;
        break;
    case Hook:
        cranes_[m.id].worked = tick_;
        cranes_[m.id].speed = {};
        if ((a.timer -= dt_) <= 0) {
            a.target = crane_hook(m, cranes_[m.id]);
            a.phase = Raise;
        }
        break;
    default:
        if (work_crane(m, rig, a.target, a.target.z, false)) finish_action(m, true);
        break;
    }
}

// True once the load stands at Action::target and can be let go.
bool Simulation::crane_drop_step(Mover& m, Action& a, const CraneRig& rig) {
    const CraneState* s = crane(m.id);
    const float ground = ground_height_near({a.target.x, a.target.y, world_.position(m.slot).z});
    const float height = ground + (s ? s->load_top : 0);
    if (a.phase == 0) {
        if (work_crane(m, rig, a.target, height, false)) {
            if (!crane_can_drop(m.id, a.target)) { // somebody came to stand there
                finish_action(m, false);
                return false;
            }
            a.phase = 1;
        }
        return false;
    }
    return work_crane(m, rig, a.target, height, true);
}

} // namespace oe::sim
