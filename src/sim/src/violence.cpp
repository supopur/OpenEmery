// Violence: shots, fists, thrown things, aiming (docs/sim.md, "Violence"; rules in
// violence.hpp). A shooter engages what it can see; a shot is a ray resolved in the tick it is
// fired, walked through the spatial index in short pieces: fast enough that the bullet's travel
// time is only reported. Hits wound persons through PersonSystem::wound (zone damage, vests,
// bleeding; the same health as cmd::HurtPerson), take vehicles' energy through the fire system;
// a molotov ignites through the fire system.
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cmath>
#include <type_traits>

namespace oe::sim {
namespace {

constexpr std::int32_t kPersonTypePsychologist = 9; // legacy PT_PSYCHOLOGIST
// Action::mode of a Shoot: 0 an order (it goes after the target until it can shoot), this one
// fire at a target in sight only (auto target, return fire).
constexpr std::uint8_t kShootOpportunity = 1;
constexpr float kCoverCore = 0.7f;   // of the circle around the bounds: about the inside of a square (as line_of_sight)
constexpr float kFlatObject = 15;    // objects lower than this (decals, ground pieces) stop nothing
constexpr float kVehicleHeight = 95; // a vehicle whose bounds say nothing of its height
constexpr float kShotPiece = 2000;   // length of one piece of a shot's ray walked at a time
constexpr float kStrayReach = 3000;  // a shot that misses goes on for the distance again, at least this
constexpr float kTerrainSample = 600; // sight lines look at the terrain this often (about 10 m)
constexpr int kMaxTerrainSamples = 16;
constexpr std::size_t kSightChecks = 6;     // nearest enemies a scan looks at

// An open house can have only its floor in the map bounds. A civilian
// placed on it may have no house ID until an officer takes hold. Outside
// shooters must not walk into the room to bypass the walls.
bool sheltered(const Simulation& sim, const Mover& shooter, ObjectId target, bool instant) {
    const auto& world = sim.world();
    const auto* person = world.mover(target);
    if (!person || world.kind(person->slot) != ObjectKind::Person) return false;
    if (instant) return false;
    if (person->house || shooter.house) return person->house != shooter.house;
    const Vec3 at = world.position(person->slot);
    const Vec3 from = world.position(shooter.slot);
    const float r = world.spatial().max_reach(SpatialGroup::House);
    bool covered = false;
    world.spatial().for_box(SpatialGroup::House, at.x - r, at.y - r, at.x + r, at.y + r,
                            [&](const SpatialIndex::Entry& e) {
        if (covered || world.kind(e.slot) != ObjectKind::OpenHouse ||
            (world.flags(e.slot) & (kHidden | kUnplaced))) return;
        const ObjectId house = world.id(e.slot);
        if (house == shooter.house || std::abs(at.z - world.position(e.slot).z) > 100) return;
        covered = sim.in_building(house, at, false) && !sim.in_building(house, from, false);
    });
    return covered;
}

bool is_weapon(std::uint32_t equipment) {
    return equipment == model::kEquipPistol || equipment == model::kEquipRifle;
}

// Enters a circle (centre c, radius r) on the ground at distance t along the ray from o
// (unit direction d): false if it misses, or starts inside it. `lateral` is how far the ray
// passes from the centre.
bool ray_circle(Vec3 o, Vec3 d, Vec3 c, float r, float& t, float& lateral) {
    const float ox = c.x - o.x, oy = c.y - o.y;
    const float tca = ox * d.x + oy * d.y;
    const float d2 = std::max(0.0f, ox * ox + oy * oy - tca * tca);
    if (d2 > r * r) {
        return false;
    }
    const float t0 = tca - std::sqrt(r * r - d2);
    if (t0 < 0) {
        return false; // behind the shooter, or the shooter is inside
    }
    t = t0;
    lateral = std::sqrt(d2);
    return true;
}

// Enters a rectangle on the ground (centre c, unit axis (ax, ay) along its length, half length
// hl, half width hw) at distance t along the ray: false if it misses, or starts inside it.
bool ray_box(Vec3 o, Vec3 d, Vec3 c, float ax, float ay, float hl, float hw, float& t) {
    const float rx = o.x - c.x, ry = o.y - c.y;
    const float lo[2] = {rx * ax + ry * ay, -rx * ay + ry * ax};
    const float ld[2] = {d.x * ax + d.y * ay, -d.x * ay + d.y * ax};
    const float half[2] = {hl, hw};
    float t0 = -1e30f, t1 = 1e30f;
    for (int i = 0; i < 2; ++i) {
        if (std::abs(ld[i]) < 1e-6f) {
            if (std::abs(lo[i]) > half[i]) {
                return false;
            }
            continue;
        }
        float a = (-half[i] - lo[i]) / ld[i], b = (half[i] - lo[i]) / ld[i];
        if (a > b) {
            std::swap(a, b);
        }
        t0 = std::max(t0, a);
        t1 = std::min(t1, b);
    }
    if (t0 > t1 || t0 < 0) {
        return false;
    }
    t = t0;
    return true;
}

// Height of an object above its position, from its bounds: the sphere around them is wider than
// the footprint's circle by half the height. 0: flat, or no bounds (a vehicle made without a
// model has both radii from its length and width).
float object_height(const World& w, std::uint32_t s) {
    const float r = w.radius(s), rxy = w.radius_xy(s);
    return r > rxy ? 2 * std::sqrt(r * r - rxy * rxy) : 0.0f;
}

// Where a body is hit, from the height above its feet and the distance from its middle.
HitZone body_zone(const CombatRules& r, float height, float lateral) {
    if (height >= r.head_height) {
        return HitZone::Head;
    }
    if (height < r.legs_height) {
        return HitZone::Legs;
    }
    return lateral > r.arm_band * r.body_radius ? HitZone::Arms : HitZone::Torso;
}

} // namespace

// --- Queries ------------------------------------------------------------------------

Simulation::ShotStats Simulation::shot_stats(ObjectId shooter) const {
    const CombatRules& r = setup_.combat;
    const CombatState& cs = world_.combat(shooter);
    const model::UnitPrototype* u = unit(shooter);
    const model::CombatStats* p = u ? &u->combat : nullptr;
    const Mover* m = world_.mover(shooter);
    const PersonState* me = persons_.find(shooter);
    WeaponKind weapon = WeaponKind::Pistol;
    if (!me && (cs.has_rifle || (m && m->vehicle_like()))) {
        weapon = WeaponKind::CarRifle; // vehicles fire only rifles out of the window
    } else if (m && m->equipment == model::kEquipRifle) {
        weapon = me && me->long_gun == LongGun::Smg ? WeaponKind::Smg : WeaponKind::Rifle;
    } else if (me && me->role == PersonRole::Gangster) {
        weapon = WeaponKind::Gangster;
    }
    const bool rifle = weapon == WeaponKind::Rifle || weapon == WeaponKind::CarRifle;
    const WeaponProfile& wp = r.weapons[static_cast<std::size_t>(weapon)];
    auto pick = [](float own, float proto, float fallback) {
        return own > 0 ? own : proto > 0 ? proto : fallback;
    };
    ShotStats s;
    const float range = r.instant_hits ? r.range * (rifle ? r.rifle_range_factor : 1.0f) : r.sight_range;
    s.range = pick(cs.range, p ? p->range : 0, range);
    s.power = pick(cs.power, p ? p->power : 0, r.power * wp.power_factor);
    s.interval = pick(cs.interval, p ? p->interval : 0, r.interval);
    s.accuracy = cs.accuracy >= 0                ? cs.accuracy
                 : (p && p->accuracy >= 0)       ? p->accuracy
                                                 : std::clamp(r.accuracy + wp.accuracy_bonus, 0.0f, 1.0f);
    s.weapon = weapon;
    s.effective_range = wp.effective_range;
    s.falloff = wp.falloff;
    s.vest_piercing = std::clamp(wp.vest_piercing, 0.0f, 1.0f);
    return s;
}

float Simulation::aim_spread(const ShotStats& st, float distance) const {
    float spread = (1 - std::clamp(st.accuracy, 0.0f, 1.0f)) * setup_.combat.max_spread;
    if (st.effective_range > 0 && distance > st.effective_range) {
        spread *= 1 + std::max(0.0f, st.falloff) * (distance - st.effective_range) / st.effective_range;
    }
    return std::min(spread, 1.2f); // never wider than about 70 degrees
}

std::uint64_t Simulation::scan_ticks() const {
    return std::max<std::uint64_t>(1, static_cast<std::uint64_t>(std::lround(setup_.combat.scan_interval / dt_)));
}

bool Simulation::can_see(ObjectId from, ObjectId to) const {
    const std::uint32_t a = world_.slot(from), b = world_.slot(to);
    if (a == World::kNoSlot || b == World::kNoSlot) {
        return false;
    }
    if (from == to) {
        return true;
    }
    const std::uint64_t epoch = tick_ / scan_ticks();
    if (epoch != sight_epoch_) {
        sight_cache_.clear();
        sight_epoch_ = epoch;
    }
    const std::uint64_t key = (std::uint64_t{from.value} << 32) | to.value;
    if (const auto it = sight_cache_.find(key); it != sight_cache_.end()) {
        return it->second;
    }
    const Vec3 pa = world_.position(a), pb = world_.position(b);
    bool visible = line_of_sight(world_, pa, pb);
    if (visible) {
        // A hill between the two eyes hides the target.
        const float eye = setup_.combat.muzzle_height;
        const int n = std::min(kMaxTerrainSamples, static_cast<int>(distance_xy(pa, pb) / kTerrainSample));
        for (int i = 1; i <= n && visible; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(n + 1);
            const float line = pa.z + (pb.z - pa.z) * t + eye;
            visible = ground_height_near({pa.x + (pb.x - pa.x) * t, pa.y + (pb.y - pa.y) * t, line}) <= line;
        }
    }
    sight_cache_.emplace(key, visible);
    return visible;
}

bool Simulation::sees_target(ObjectId shooter, ObjectId target) const {
    const auto* from = world_.mover(shooter);
    const auto* to = world_.mover(target);
    if (from && to && from->house != to->house) return false;
    return setup_.combat.instant_hits || can_see(shooter, target);
}

bool Simulation::target_down(ObjectId target) const {
    if (const PersonState* p = persons_.find(target)) {
        return p->injured;
    }
    const std::uint32_t s = world_.slot(target);
    return s != World::kNoSlot && world_.kind(s) == ObjectKind::Vehicle && fire_.destroyed(target);
}

ObjectId Simulation::aim_target(ObjectId shooter) const {
    const CombatState& cs = world_.combat(shooter);
    if (!cs.aim_target || cs.aim_until < tick_ || !world_.exists(cs.aim_target)) {
        return kNoObject;
    }
    if (const PersonState* t = persons_.find(cs.aim_target); t && t->injured) {
        return kNoObject;
    }
    return cs.aim_target;
}

bool Simulation::is_aiming(ObjectId person) const {
    const PersonState* p = persons_.find(person);
    return p && !p->injured && world_.combat(person).aiming;
}

std::optional<Vec3> Simulation::throw_position(ObjectId person, Vec3 target) const {
    const std::uint32_t s = world_.slot(person);
    if (s == World::kNoSlot) {
        return std::nullopt;
    }
    const Vec3 pos = world_.position(s);
    const float range = setup_.combat.throw_range;
    const float d = distance_xy(pos, target);
    if (d <= range) {
        return std::nullopt;
    }
    Vec3 spot = target + (pos - target) * (range * 0.9f / d);
    spot.z = ground_height(spot.x, spot.y);
    return spot;
}

bool Simulation::is_armed(ObjectId person) const {
    const Mover* m = world_.mover(person);
    if (!m || m->vehicle_like()) {
        return false;
    }
    if (is_weapon(m->equipment)) {
        return true;
    }
    const PersonState* p = persons_.find(person);
    return p && p->role == PersonRole::Gangster && m->equipment == 0;
}

// --- Commands -----------------------------------------------------------------------

bool Simulation::apply_violence(const CommandMessage& msg) {
    using ViolenceCommands =
        CommandSet<cmd::EquipWeapon, cmd::Shoot, cmd::FistFight, cmd::ThrowAction, cmd::AimAction, cmd::SetCombat>;
    return ViolenceCommands::visit(
        [&](const auto& c) {
            using T = std::decay_t<decltype(c)>;
            if constexpr (!ViolenceCommands::contains<T>) {
                return false;
            } else {
                auto reject = [&](std::string why) {
                    events_.push_back(event::CommandRejected{
                        msg.issuer, static_cast<std::uint16_t>(msg.command.index()), std::move(why)});
                };
                auto check_person = [&](ObjectId id) {
                    std::string reason;
                    if (!allowed(msg.issuer, id, reason)) {
                        reject(reason);
                        return false;
                    }
                    const Mover* m = world_.mover(id);
                    if (!m || m->vehicle_like() || !persons_.find(id)) {
                        reject("only a person can do this");
                        return false;
                    }
                    return true;
                };
                auto action = [](Action::Type t) {
                    Action a;
                    a.type = t;
                    return a;
                };
                if constexpr (std::is_same_v<T, cmd::EquipWeapon>) {
                    if (check_person(c.person)) {
                        Action a = action(Action::Type::EquipWeapon);
                        a.mode = c.draw ? 1 : 0;
                        push_action(c.person, a, c.insert);
                    }
                } else if constexpr (std::is_same_v<T, cmd::Shoot>) {
                    if (check_person(c.person)) {
                        if (!world_.exists(c.target) || c.target == c.person) {
                            reject("nothing to shoot at");
                        } else {
                            Action a = action(Action::Type::Shoot);
                            a.other = c.target;
                            push_action(c.person, a, c.insert);
                        }
                    }
                } else if constexpr (std::is_same_v<T, cmd::FistFight>) {
                    if (check_person(c.person)) {
                        if (!persons_.find(c.target) || c.target == c.person) {
                            reject("a person fights another person");
                        } else {
                            Action a = action(Action::Type::FistFight);
                            a.other = c.target;
                            a.mode = c.to_the_end ? 1 : 0;
                            push_action(c.person, a, c.insert);
                        }
                    }
                } else if constexpr (std::is_same_v<T, cmd::ThrowAction>) {
                    if (check_person(c.person)) {
                        Action a = action(Action::Type::Throw);
                        a.target = c.point;
                        a.mode = static_cast<std::uint8_t>(c.kind);
                        a.power = std::max(0.0f, c.power);
                        a.radius = std::max(0.0f, c.radius);
                        push_action(c.person, a, c.insert);
                    }
                } else if constexpr (std::is_same_v<T, cmd::AimAction>) {
                    if (check_person(c.person)) {
                        push_action(c.person, action(c.end ? Action::Type::AimEnd : Action::Type::PrepareAim),
                                    c.insert);
                    }
                } else if constexpr (std::is_same_v<T, cmd::SetCombat>) {
                    if (msg.issuer != kSystemPlayer) {
                        reject("only the game may do this");
                    } else if (!world_.exists(c.object) || !std::isfinite(c.value)) {
                        reject("no such object");
                    } else {
                        CombatState& s = world_.edit_combat(c.object);
                        const float v = c.value;
                        switch (c.what) {
                        case CombatValue::Range: s.range = std::max(0.0f, v); break;
                        case CombatValue::Power: s.power = std::max(0.0f, v); break;
                        case CombatValue::Interval: s.interval = std::max(0.0f, v); break;
                        case CombatValue::Accuracy: s.accuracy = v < 0 ? -1.0f : std::min(v, 1.0f); break;
                        case CombatValue::StoneLife: s.stone_life = std::max(0.0f, v); break;
                        case CombatValue::ShootAtPsychologist: s.shoot_at_psychologist = v != 0; break;
                        case CombatValue::AutoTarget:
                            s.auto_target = s.auto_fire_target = v != 0;
                            break;
                        case CombatValue::AutoShoot: s.auto_shoot = v != 0; break;
                        case CombatValue::Rifle: s.has_rifle = v != 0; break;
                        case CombatValue::PrimaryTarget: s.primary_target = c.target; break;
                        }
                    }
                }
                return true;
            }
        },
        msg.command, false);
}

// --- Actions ------------------------------------------------------------------------

void Simulation::face(Mover& m, Vec3 at) {
    m.speed = 0;
    m.heading = heading_to(world_.position(m.slot), at);
    world_.set_rotation(m.slot, rotation_z(m.heading));
    world_.set_flags(m.slot, world_.flags(m.slot) | kUpright);
}

void Simulation::arm(Mover& m) {
    if (is_weapon(m.equipment)) {
        return;
    }
    if (hose_of(m.id)) {
        disconnect_hose(m.id);
    }
    m.equipment = model::kEquipPistol;
}

bool Simulation::start_violence(Mover& m, Action& a) {
    if (m.vehicle_like()) {
        return false;
    }
    const CombatRules& r = setup_.combat;
    const Vec3 pos = world_.position(m.slot);
    switch (a.type) {
    case Action::Type::EquipWeapon:
    case Action::Type::PrepareAim:
    case Action::Type::AimEnd: return true;
    case Action::Type::Shoot: {
        const std::uint32_t ts = world_.slot(a.other);
        if (ts == World::kNoSlot || a.other == m.id || target_down(a.other) ||
            sheltered(*this, m, a.other, r.instant_hits)) {
            return false;
        }
        arm(m);
        const bool aiming = world_.combat(m.id).aiming;
        a.timer = aiming ? 0.0f : r.aim_time;
        const Vec3 tp = world_.position(ts);
        const ShotStats st = shot_stats(m.id);
        const float d = distance_xy(pos, tp);
        if (d <= st.range && sees_target(m.id, a.other)) {
            return true;
        }
        if (aiming || a.mode == kShootOpportunity) {
            return false; // a rifleman holds its place; a unit firing by itself does not give chase
        }
        // Out of range: into it. Out of sight: closer, around what is in the way.
        float gap = std::min(st.range * 0.8f, std::max(st.effective_range, 4 * r.body_radius));
        if (d <= st.range) {
            gap = std::min(gap, d * 0.5f);
        }
        const Vec3 spot = approach_point(a.other, pos, gap);
        return plan_walk(m, pos, spot) || plan_walk(m, pos, tp);
    }
    case Action::Type::FistFight: {
        const std::uint32_t ts = world_.slot(a.other);
        const PersonState* t = persons_.find(a.other);
        if (ts == World::kNoSlot || a.other == m.id || !t || t->injured) {
            return false;
        }
        if (a.phase == 0) {
            a.rounds = r.fist_rounds;
            a.timer = 0;
            a.phase = 1; // 1 on the way, 2 in reach (struggle.cpp)
        }
        const Vec3 tp = world_.position(ts);
        if (distance_xy(pos, tp) > r.fist_reach) {
            const Vec3 spot = approach_point(a.other, pos, r.fist_reach * 0.6f);
            return plan_walk(m, pos, spot) || plan_walk(m, pos, tp);
        }
        return true;
    }
    case Action::Type::Throw: {
        if (a.phase == 0) {
            a.timer = r.throw_time;
        }
        if (const auto spot = throw_position(m.id, a.target)) {
            return plan_walk(m, pos, *spot);
        }
        return true;
    }
    default: return false;
    }
}

void Simulation::violence_step(Mover& m, Action& a) {
    switch (a.type) {
    case Action::Type::EquipWeapon:
        if (a.mode != 0) {
            arm(m);
        } else {
            if (is_weapon(m.equipment)) {
                m.equipment = 0;
            }
            if (world_.combat(m.id).aiming) {
                world_.edit_combat(m.id).aiming = false;
            }
        }
        finish_action(m, true);
        break;
    case Action::Type::PrepareAim:
        if (a.phase == 0) {
            a.phase = 1;
            a.timer = setup_.combat.aim_time;
        }
        a.timer -= dt_;
        if (a.timer <= 0) {
            world_.edit_combat(m.id).aiming = true;
            finish_action(m, true);
        }
        break;
    case Action::Type::AimEnd:
        if (world_.combat(m.id).aiming) {
            world_.edit_combat(m.id).aiming = false;
        }
        finish_action(m, true);
        break;
    case Action::Type::Shoot: shoot_step(m, a); break;
    case Action::Type::FistFight: fist_step(m, a); break;
    case Action::Type::Throw: throw_step(m, a); break;
    default: finish_action(m, false); break;
    }
}

void Simulation::shoot_step(Mover& m, Action& a) {
    const CombatRules& r = setup_.combat;
    const std::uint32_t ts = world_.slot(a.other);
    if (ts == World::kNoSlot) {
        finish_action(m, false);
        return;
    }
    if (sheltered(*this, m, a.other, r.instant_hits)) {
        finish_action(m, false);
        return;
    }
    if (target_down(a.other)) {
        finish_action(m, true); // it is down: done
        return;
    }
    const ShotStats st = shot_stats(m.id);
    const Vec3 tp = world_.position(ts);
    auto in_range = [&] { return distance_xy(world_.position(m.slot), tp) <= st.range * 1.05f; };
    if (m.next < m.route.size()) { // walking into range or sight: stops as soon as it sees the target
        const bool look = tick_ % scan_ticks() == 0 && in_range() && sees_target(m.id, a.other);
        if (!look && !walk(m, 1)) {
            return;
        }
        m.route.clear();
        m.next = 0;
    }
    const Vec3 pos = world_.position(m.slot);
    if (!in_range() || !sees_target(m.id, a.other)) {
        if (world_.combat(m.id).aiming || a.mode == kShootOpportunity || ++a.tries > 3) {
            finish_action(m, false);
        } else {
            a.started = false; // walk into range or sight again
        }
        return;
    }
    face(m, tp);
    CombatState& cs = world_.edit_combat(m.id);
    cs.aim_target = a.other;
    cs.aim_until = tick_ + 2;
    if (a.timer > 0) {
        a.timer -= dt_;
        return;
    }
    if (tick_ < cs.next_shot_tick) {
        return; // the rate of fire
    }
    fire_shot(m.id, pos, a.other, tp, st);
    ++a.rounds;
    // The legacy rules fire once per action; otherwise a person is shot at until it is down, a
    // vehicle or object gets a burst.
    if (!r.continuous_fire || target_down(a.other) ||
        (!persons_.find(a.other) && a.rounds >= std::max<std::int32_t>(1, r.object_burst))) {
        finish_action(m, true);
    }
}

// fist_step: struggle.cpp (fist fights belong with arrests: docs/sim.md "Arrests and fights").

void Simulation::throw_step(Mover& m, Action& a) {
    if (m.next < m.route.size()) {
        if (!walk(m, 1)) {
            return;
        }
        m.route.clear();
        m.next = 0;
    }
    a.phase = 1;
    const CombatRules& r = setup_.combat;
    face(m, a.target);
    if (a.timer > 0) {
        a.timer -= dt_;
        return;
    }
    const Vec3 point = a.target;
    const auto kind = static_cast<ThrowKind>(a.mode);
    switch (kind) {
    case ThrowKind::Stone: {
        const float damage = a.power > 0 ? a.power : r.stone_power;
        for (const PersonState& p : persons_.all()) {
            const std::uint32_t ps = world_.slot(p.id);
            if (ps == World::kNoSlot || p.id == m.id || p.injured ||
                (world_.flags(ps) & (kHidden | kInVehicle | kInHouse))) {
                continue;
            }
            if (distance_xy(world_.position(ps), point) <= r.stone_radius + r.body_radius) {
                persons_.damage_source() = {true, m.id, static_cast<std::uint8_t>(DamageCause::Thrown), 0, false,
                                            point};
                persons_.hurt(p.id, InjuryReason::Unknown, damage, person_events_);
                persons_.damage_source() = {};
            }
        }
        break;
    }
    case ThrowKind::Molotov: {
        const float radius = a.radius > 0 ? a.radius : r.molotov_radius;
        // A negative power: a molotov that did not catch (a crowd's ChanceMolotovFire, crowds.cpp).
        const float heat = a.power > 0 ? a.power : 1000.0f;
        for (std::uint32_t s = 0; a.power >= 0 && s < world_.size(); ++s) {
            if (world_.flags(s) & (kHidden | kInVehicle)) {
                continue;
            }
            const float reach = radius + std::max(world_.radius_xy(s), 0.0f);
            if (distance_xy(world_.position(s), point) <= reach) {
                fire_.ignite(world_, world_.id(s), kNoFire, heat, fire_events_);
            }
        }
        break;
    }
    case ThrowKind::Grenade:
        if (m.equipment == model::kEquipFlashGrenade) {
            m.equipment = 0; // used up (the flash itself has no effect yet)
        }
        break;
    }
    events_.push_back(event::ThingThrown{m.id, kind, point});
    finish_action(m, true);
}

// --- Shots --------------------------------------------------------------------------

void Simulation::fire_shot(ObjectId shooter, Vec3 origin, ObjectId target, Vec3 aim, const ShotStats& st) {
    const CombatRules& r = setup_.combat;
    {
        // Bursts, the pause after them and reloads (WeaponProfile).
        const WeaponProfile& wp = r.weapons[static_cast<std::size_t>(st.weapon)];
        CombatState& cs = world_.edit_combat(shooter);
        if (cs.burst_left <= 0) {
            cs.burst_left = std::max(1, wp.burst);
            if (wp.burst >= 3) {
                cs.burst_left += static_cast<std::int32_t>(random01() * 3.0f) - 1; // one more or less
            }
        }
        --cs.burst_left;
        ++cs.rounds_fired;
        float wait = st.interval;
        if (wp.magazine > 0 && cs.rounds_fired >= wp.magazine) {
            cs.rounds_fired = 0;
            cs.burst_left = 0;
            wait = std::max(st.interval, wp.reload);
        } else if (cs.burst_left > 0) {
            wait = wp.burst_gap;
        } else if (wp.burst > 1) {
            wait = st.interval * (0.8f + 0.4f * random01()); // not a metronome
        }
        cs.next_shot_tick = tick_ + std::max<std::uint64_t>(1, static_cast<std::uint64_t>(std::ceil(wait / dt_)));
    }
    Vec3 to = aim - origin;
    to.z = 0;
    const float dist = length_xy(to);
    Vec3 dir = dist > 1e-3f ? to * (1 / dist) : Vec3{1, 0, 0};
    const PersonState* tp = persons_.find(target);
    const bool from_person = persons_.find(shooter) != nullptr;
    const auto* source = world_.mover(shooter);
    const ObjectId room = source ? source->house : kNoObject;
    const float z0 = origin.z + (from_person ? r.muzzle_height : r.car_muzzle_height);

    event::ShotFired shot;
    shot.shooter = shooter;
    shot.target = target;
    shot.weapon = static_cast<std::uint8_t>(st.weapon);
    shot.origin = {origin.x, origin.y, z0};
    HitZone zone = HitZone::None;
    bool vest_stopped = false; // a vest took the round: no wound to show
    persons_.damage_source() = {true, shooter, static_cast<std::uint8_t>(DamageCause::Shot)};
    fire_.damage_source() = persons_.damage_source();
    const std::size_t noted_persons = person_events_.size(), noted_fire = fire_events_.size();
    float power = st.power;
    float hit_t = 0;
    float slope = 0;
    if (r.instant_hits) {
        shot.hit = target;
        hit_t = dist;
        if (tp) {
            zone = HitZone::Torso;
            vest_stopped = shot_wound(target, zone, power, st);
        } else {
            shot_damage(target, power);
        }
        slope = dist > 1 ? (aim.z + (tp ? r.aim_height : 0.0f) - z0) / dist : 0.0f;
    } else {
        const float spread = aim_spread(st, dist);
        const float err_side = (random01() - random01()) * spread;
        const float err_up = (random01() - random01()) * spread;
        const float c = std::cos(err_side), sn = std::sin(err_side);
        dir = {dir.x * c - dir.y * sn, dir.x * sn + dir.y * c, 0};
        // Aimed at the chest of a person standing, low at one lying, the middle of a thing.
        const std::uint32_t tslot = world_.slot(target);
        float aim_up = r.aim_height;
        if (tp && tp->injured) {
            aim_up = r.lying_height * 0.5f;
        } else if (!tp && tslot != World::kNoSlot) {
            const float h = object_height(world_, tslot);
            aim_up = std::clamp((h > 0 ? h : kVehicleHeight) * 0.5f, 20.0f, r.aim_height);
        }
        slope = (dist > 1 ? (aim.z + aim_up - z0) / dist : 0.0f) + std::tan(err_up);
        // The ground runs straight from the shooter's feet to the target's; a shot going down
        // ends in it.
        const float ground_slope = dist > 1 ? (aim.z - origin.z) / dist : 0.0f;
        float max_t = std::min(std::max(st.range, dist + 1), dist + std::max(dist, kStrayReach));
        const float sink = slope - ground_slope;
        if (sink < 0) {
            max_t = std::min(max_t, (z0 - origin.z) / -sink);
        }
        hit_t = max_t;
        auto z_at = [&](float t) { return z0 + slope * t; };
        bool stopped = false;
        // Walks the ray a piece at a time: what it meets, nearest first.
        for (float t0 = 0; t0 < max_t && !stopped; t0 += kShotPiece) {
            const float t1 = std::min(max_t, t0 + kShotPiece);
            const Vec3 a{origin.x + dir.x * t0, origin.y + dir.y * t0, 0};
            const Vec3 b{origin.x + dir.x * t1, origin.y + dir.y * t1, 0};
            shot_scratch_.clear();
            for (const SpatialGroup group :
                 {SpatialGroup::Person, SpatialGroup::Vehicle, SpatialGroup::House, SpatialGroup::Object}) {
                const float reach = std::max(world_.spatial().max_reach(group), r.body_radius);
                world_.spatial().for_box(
                    group, std::min(a.x, b.x) - reach, std::min(a.y, b.y) - reach, std::max(a.x, b.x) + reach,
                    std::max(a.y, b.y) + reach, [&](const SpatialIndex::Entry& e) {
                        const std::uint32_t slot = e.slot;
                        const ObjectId id = world_.id(slot);
                        if (id == shooter || id == room || (world_.flags(slot) & (kHidden | kInVehicle)))
                            return;
                        if (group == SpatialGroup::Person) {
                            const auto* other = world_.mover(id);
                            if (!other || other->house != room) return;
                        } else if (room && group == SpatialGroup::Vehicle) {
                            return;
                        }
                        const Vec3 at = world_.position(slot);
                        const float rxy = world_.radius_xy(slot);
                        float t = 0, lateral = 0;
                        bool met = false;
                        switch (group) {
                        case SpatialGroup::Person:
                            met = ray_circle(origin, dir, at, r.body_radius, t, lateral);
                            break;
                        case SpatialGroup::Vehicle: {
                            const Mover* vm = world_.mover(id);
                            if (vm && vm->params.length > 0 && vm->params.width > 0) {
                                met = ray_box(origin, dir, at, std::cos(vm->heading), std::sin(vm->heading),
                                              vm->params.length * 0.5f, vm->params.width * 0.5f, t);
                            } else {
                                met = ray_circle(origin, dir, at, std::max(rxy * kCoverCore, r.body_radius), t,
                                                 lateral);
                            }
                            break;
                        }
                        case SpatialGroup::House:
                        case SpatialGroup::Object: {
                            if (group == SpatialGroup::Object && rxy < r.block_radius && id != target) {
                                return; // too small to matter
                            }
                            const float core = id == target ? std::max(rxy * kCoverCore, r.body_radius)
                                                            : rxy * kCoverCore;
                            if (id != target && distance_sq_xy(aim, at) < core * core) {
                                return; // the target stands in its circle: it is beside it, not behind
                            }
                            met = ray_circle(origin, dir, at, core, t, lateral);
                            break;
                        }
                        }
                        if (met && t >= t0 && t < t1 && t < max_t) {
                            shot_scratch_.push_back({t, lateral, slot});
                        }
                    });
            }
            std::sort(shot_scratch_.begin(), shot_scratch_.end(), [&](const ShotCandidate& x, const ShotCandidate& y) {
                return x.t < y.t || (x.t == y.t && world_.id(x.slot) < world_.id(y.slot));
            });
            for (const ShotCandidate& cand : shot_scratch_) {
                const std::uint32_t slot = cand.slot;
                const ObjectId id = world_.id(slot);
                const Vec3 at = world_.position(slot);
                const float z = z_at(cand.t);
                const ObjectKind kind = world_.kind(slot);
                if (kind == ObjectKind::Person) {
                    const PersonState* p = persons_.find(id);
                    if (!p) {
                        continue;
                    }
                    const float up = z - at.z;
                    if (p->injured || p->carried_by) {
                        if (id != target || up < 0 || up > r.lying_height) {
                            continue; // lying down: the bullet passes over
                        }
                        zone = HitZone::Torso;
                    } else {
                        if (up < 0 || up > r.person_height) {
                            continue; // over its head (or into the ground at its feet)
                        }
                        zone = body_zone(r, up, cand.lateral);
                    }
                    shot.hit = id;
                    hit_t = cand.t;
                    vest_stopped = shot_wound(id, zone, power, st);
                    stopped = true;
                    break;
                }
                // A thing: over it, the shot goes on.
                const float h = object_height(world_, slot);
                const bool vehicle = kind == ObjectKind::Vehicle;
                const bool house = kind == ObjectKind::House || kind == ObjectKind::OpenHouse;
                float top = h;
                if (vehicle) {
                    top = h > 1 ? h : kVehicleHeight;
                } else if (id == target) {
                    top = std::max(h, r.person_height); // what is aimed at can be hit
                } else if (h < kFlatObject) {
                    continue; // flat (a square, a kerb, a decal): on the ground
                }
                if (z >= at.z + top) {
                    continue;
                }
                const bool thin = !house && id != target &&
                                  (vehicle ? r.vehicle_pass > 0 : world_.radius_xy(slot) < r.big_object_radius);
                if (thin) {
                    const float pass = vehicle ? r.vehicle_pass : r.object_pass;
                    shot_damage(id, power * (1 - pass));
                    power *= pass;
                    if (!shot.pierced) {
                        shot.pierced = id;
                        shot.pierce_point = {origin.x + dir.x * cand.t, origin.y + dir.y * cand.t, z};
                    }
                    if (power >= st.power * r.min_power_share) {
                        continue; // through it
                    }
                } else {
                    shot_damage(id, power);
                }
                shot.hit = id;
                hit_t = cand.t;
                stopped = true;
                break;
            }
        }
    }
    shot.hit_zone = static_cast<std::uint8_t>(static_cast<unsigned>(zone) |
                                              (vest_stopped ? kHitZoneStopped : 0u));
    shot.impact = {origin.x + dir.x * hit_t, origin.y + dir.y * hit_t, z0 + slope * hit_t};
    shot.travel = r.instant_hits || r.bullet_speed <= 0 ? 0.0f : hit_t / r.bullet_speed;
    persons_.damage_source() = {};
    fire_.damage_source() = {};
    const auto place = [&](event::DamageDone& d) {
        d.point = d.object == shot.hit ? shot.impact : shot.pierce_point;
    };
    for (std::size_t i = noted_persons; i < person_events_.size(); ++i) {
        if (auto* d = std::get_if<event::DamageDone>(&person_events_[i])) place(*d);
    }
    for (std::size_t i = noted_fire; i < fire_events_.size(); ++i) {
        if (auto* d = std::get_if<event::DamageDone>(&fire_events_[i])) place(*d);
    }
    events_.push_back(shot);
    if (r.return_fire) {
        for (const ObjectId victim : {target, shot.hit}) {
            if (!victim || victim == shooter) {
                continue;
            }
            Mover* vm = world_.mover(victim);
            const PersonState* vp = persons_.find(victim);
            const PersonState* sp = persons_.find(shooter);
            const bool shooter_up = world_.exists(shooter) && (!sp || !sp->injured);
            if (vm && vp && !vp->injured && !vp->carried_by && !vm->vehicle && vm->actions.empty() &&
                shooter_up && is_armed(victim) && hook_allows_attack(victim, shooter, HookAttack::Shoot)) {
                Action a;
                a.type = Action::Type::Shoot;
                a.other = shooter;
                a.mode = kShootOpportunity;
                push_action(victim, a, ActionInsert::Append);
            }
        }
    }
}

bool Simulation::shot_wound(ObjectId person, HitZone zone, float power, const ShotStats& st) {
    const CombatRules& r = setup_.combat;
    const PersonState* p = persons_.find(person);
    if (!p || !std::isfinite(power) || power <= 0) {
        return false;
    }
    bool vest_stopped = false;
    const auto z = static_cast<std::size_t>(zone);
    float damage = power * r.zone_damage[z];
    // A round weakened by cover bleeds less.
    float bleed = r.zone_bleeding[z] * (st.power > 0 ? std::min(1.0f, power / st.power) : 1.0f);
    if (zone == HitZone::Torso && p->vest > 0) {
        const float stop = std::clamp(p->vest * (1 - st.vest_piercing), 0.0f, 1.0f);
        damage *= 1 - stop;
        vest_stopped = stop >= r.vest_stop;
        bleed = vest_stopped ? 0.0f : bleed * (1 - stop);
    }
    persons_.damage_source().zone = static_cast<std::uint8_t>(zone);
    persons_.wound(person, damage, bleed, person_events_);
    persons_.damage_source().zone = 0;
    return vest_stopped;
}

void Simulation::shot_damage(ObjectId object, float power) {
    if (!std::isfinite(power) || power <= 0 || persons_.find(object)) {
        return;
    }
    const std::uint32_t s = world_.slot(object);
    if (s != World::kNoSlot && world_.kind(s) == ObjectKind::Vehicle &&
        fire_.damage_energy(object, power * setup_.combat.vehicle_damage, fire_events_)) {
        return;
    }
    world_.edit_combat(object).shot_damage += power;
    // Nothing without energy loses anything, but it was hit.
    if (const DamageSource& src = fire_.damage_source(); src.hit && world_.events().has_subscribers("Damaged")) {
        fire_events_.push_back(event::DamageDone{object, src.attacker, 0, src.cause});
    }
}

// --- Units that fire by themselves -----------------------------------------------------

ObjectId Simulation::find_hostile(ObjectId shooter, const Mover& m, const ShotStats& st) const {
    const CombatState& cs = world_.combat(shooter);
    const PersonState* me = m.vehicle_like() ? nullptr : persons_.find(shooter);
    // Getaway cars belong to the criminals.
    const PersonRole mine = me ? me->role : PersonRole::Gangster;
    const bool hostile_known = mine == PersonRole::Gangster || mine == PersonRole::Squad;
    const PersonRole enemy = mine == PersonRole::Gangster ? PersonRole::Squad : PersonRole::Gangster;
    const Vec3 pos = world_.position(m.slot);
    const float range_sq = st.range * st.range;
    auto candidate = [&](const Mover& o) {
        if (o.id == shooter || o.vehicle_like() || o.house != m.house ||
            (world_.flags(o.slot) & (kHidden | kInVehicle))) {
            return static_cast<const PersonState*>(nullptr);
        }
        const PersonState* p = persons_.find(o.id);
        if (!p || p->injured || p->carried_by || distance_sq_xy(pos, world_.position(o.slot)) > range_sq) {
            return static_cast<const PersonState*>(nullptr);
        }
        return p;
    };
    if (cs.primary_target) {
        if (const Mover* o = world_.mover(cs.primary_target); o && candidate(*o) && sees_target(shooter, o->id)) {
            return cs.primary_target;
        }
    }
    if (!hostile_known) {
        return kNoObject;
    }
    // The nearest few enemies, nearest first (ties by id); the first one in sight is the target.
    std::array<std::pair<float, ObjectId>, kSightChecks> closest{};
    std::size_t n = 0;
    for (const Mover& o : world_.movers()) {
        const PersonState* p = candidate(o);
        if (!p || p->role != enemy) {
            continue;
        }
        if (!cs.shoot_at_psychologist) {
            const model::UnitPrototype* u = unit(o.id);
            if (u && u->type == kPersonTypePsychologist) {
                continue;
            }
        }
        const std::pair<float, ObjectId> item{distance_sq_xy(pos, world_.position(o.slot)), o.id};
        auto nearer = [](const std::pair<float, ObjectId>& x, const std::pair<float, ObjectId>& y) {
            return x.first < y.first || (x.first == y.first && x.second < y.second);
        };
        if (n == closest.size() && !nearer(item, closest[n - 1])) {
            continue;
        }
        std::size_t i = n < closest.size() ? n++ : n - 1;
        for (; i > 0 && nearer(item, closest[i - 1]); --i) {
            closest[i] = closest[i - 1];
        }
        closest[i] = item;
    }
    for (std::size_t i = 0; i < n; ++i) {
        if (sees_target(shooter, closest[i].second)) {
            return closest[i].second;
        }
    }
    return kNoObject;
}

void Simulation::auto_combat() {
    const auto every = scan_ticks();
    if (tick_ % every != 0) {
        return;
    }
    // People with a weapon in hand (or gangsters) that have nothing to do.
    for (Mover& m : world_.movers()) {
        if (m.vehicle_like() || m.vehicle || !m.actions.empty() || (world_.flags(m.slot) & kHidden)) {
            continue;
        }
        if (!is_weapon(m.equipment) && !is_armed(m.id)) {
            continue;
        }
        if (const PersonState* p = persons_.find(m.id); !p || p->injured || p->carried_by) {
            continue;
        }
        if (!world_.combat(m.id).auto_target) {
            continue;
        }
        const ObjectId target = find_hostile(m.id, m, shot_stats(m.id));
        if (!target || !hook_allows_attack(m.id, target, HookAttack::Shoot)) {
            continue;
        }
        CombatState& cs = world_.edit_combat(m.id);
        cs.aim_target = target;
        cs.aim_until = tick_ + every + 1;
        Action a;
        a.type = Action::Type::Shoot;
        a.other = target;
        a.mode = kShootOpportunity;
        push_action(m.id, a, ActionInsert::Append);
    }
    police_respond();
    // Getaway cars with a rifle shoot out of the window by themselves.
    std::vector<ObjectId> cars;
    for (const auto& [id, cs] : world_.combat_states()) {
        if (cs.has_rifle && cs.auto_shoot) {
            cars.push_back(id);
        }
    }
    for (const ObjectId id : cars) {
        const Mover* v = world_.mover(id);
        if (!v || !v->vehicle_like() || (world_.flags(v->slot) & kHidden)) {
            continue;
        }
        const ShotStats st = shot_stats(id);
        const ObjectId target = find_hostile(id, *v, st);
        if (!target || (tick_ >= world_.combat(id).next_shot_tick &&
                        !hook_allows_attack(id, target, HookAttack::Shoot))) {
            continue;
        }
        CombatState& cs = world_.edit_combat(id);
        cs.aim_target = target;
        cs.aim_until = tick_ + every + 1;
        if (tick_ >= cs.next_shot_tick) {
            fire_shot(id, world_.position(v->slot), target, world_.position(world_.slot(target)), st);
        }
    }
}

void Simulation::police_respond() {
    const float range = setup_.behaviour.police_respond_range;
    if (range <= 0 || !setup_.combat.return_fire || hostile_fire_.empty()) { // not under the legacy rules
        hostile_fire_.clear();
        return;
    }
    static thread_local std::vector<QueryHit> found;
    QueryFilter filter;
    filter.kinds = kQueryPersons;
    for (const auto& [shooter, at] : hostile_fire_) {
        if (!world_.exists(shooter)) {
            continue;
        }
        filter.exclude = shooter;
        query_radius(world_, at, range, filter, found);
        for (const QueryHit& hit : found) {
            const PersonState* p = persons_.find(hit.id);
            Mover* m = world_.mover(hit.id);
            if (!p || !m || p->role != PersonRole::Squad || p->dead || p->injured || p->carrying ||
                p->carried_by || p->led_by || !m->actions.empty() || m->vehicle ||
                (world_.flags(m->slot) & kHidden)) {
                continue; // busy (a player's order, a treatment) or not free to fight
            }
            const bool armed = is_weapon(m->equipment);
            bool can_draw = false;
            if (!armed && m->equipment == model::kEquipNone) {
                for (const ObjectCommand& c : world_.commands(m->slot)) {
                    can_draw = can_draw || (c.enabled && same_command_name(c.name, "DrawWeapon"));
                }
            }
            if ((!armed && !can_draw) || !sees_target(hit.id, shooter) ||
                !hook_allows_attack(hit.id, shooter, HookAttack::Shoot)) {
                continue;
            }
            if (!armed) {
                Action draw;
                draw.type = Action::Type::EquipWeapon;
                draw.mode = 1;
                push_action(hit.id, draw, ActionInsert::Append);
            }
            Action a;
            a.type = Action::Type::Shoot;
            a.other = shooter;
            push_action(hit.id, a, ActionInsert::Append);
        }
    }
    hostile_fire_.clear();
}

} // namespace oe::sim
