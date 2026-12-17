#pragma once
// Violence: shots, fists, thrown things, aiming (docs/sim.md, "Violence").
//
// The original's shots are instant and always hit. OpenEmery offers that as a legacy option
// (CombatRules::instant_hits); its default is a ballistic model: a shot is a fast ray resolved
// in the tick it is fired, objects block it, and the shooter misses by an aim spread. Accuracy,
// power, range and rate are per-unit stats (model::CombatStats, an OpenEmery extension that
// mods can define; scripts override them per object). Everything here is state of the world;
// it changes through commands (cmd::SetCombat and the shooting actions).

#include "oe/core/math.hpp"
#include "oe/sim/ids.hpp"

#include <cstdint>
#include <variant>

namespace oe::sim {

// Rules of violence for the whole game (SimSetup::combat). Distances are world units
// (1 unit = 1 cm), times seconds.
struct CombatRules {
    // true: the original's shots (instant, always hit the target, nothing blocks them).
    bool instant_hits = false;
    // An armed person that is shot at (hit or missed) with no order to do (an empty action queue)
    // shoots back at the shooter. An OpenEmery improvement; the original does not.
    bool return_fire = true;
    float bullet_speed = 40000; // only the travel time reported in the shot event
    // Defaults of a unit's stats (model::CombatStats overrides, scripts override those).
    float range = 2500;
    float power = 100;
    float interval = 1.5f;
    float accuracy = 0.8f;
    // Aim spread: the largest angle (radians) a shot misses by at accuracy 0; it shrinks
    // linearly to 0 at accuracy 1. The error is triangular: small errors are likelier.
    float max_spread = 0.2f;
    float body_radius = 30;  // a person's hit circle
    float block_radius = 40; // objects, houses and vehicles with at least this radius stop shots
    float aim_time = 0.6f;   // seconds to take aim before the first shot (none while aiming)
    // A rifle reaches, and hurts, this many times more than the defaults, and is a bit more accurate.
    float rifle_range_factor = 2.0f;
    float rifle_power_factor = 2.0f;
    float rifle_accuracy_bonus = 0.15f;
    // Fists.
    float fist_power = 40;
    float fist_interval = 0.8f;
    float fist_reach = 90;
    std::int32_t fist_rounds = 3; // hits of a fight that does not go to the end
    // Thrown things.
    float throw_range = 2000;
    float throw_time = 0.8f;    // wind-up before the throw lands
    float stone_power = 20;
    float stone_radius = 40;
    float molotov_radius = 250; // when the script gives none
    float flash_radius = 500;
    // Units that shoot by themselves look for targets this often (seconds).
    float scan_interval = 0.25f;

    // The original's behaviour: instant hits that always hit, no return fire.
    static CombatRules legacy() {
        CombatRules r;
        r.instant_hits = true;
        r.return_fire = false;
        return r;
    }
};

// What a throw is (cmd::ThrowAction).
enum class ThrowKind : std::uint8_t { Grenade = 0, Stone = 1, Molotov = 2 };

// A value of an object's CombatState that cmd::SetCombat changes.
enum class CombatValue : std::uint8_t {
    Range,                // world units; 0: the default
    Power,                // health per hit; 0: the default
    Interval,             // seconds between shots; 0: the default
    Accuracy,             // 0..1; negative: the default
    StoneLife,            // seconds a thrown stone lasts
    ShootAtPsychologist,  // 0 or 1
    AutoTarget,           // 0 or 1
    AutoShoot,            // 0 or 1 (vehicles with a rifle)
    Rifle,                // 0 or 1: a getaway car carries a rifle
    PrimaryTarget,        // the object the unit prefers to shoot at (the command's `target`)
};
inline constexpr std::uint8_t kCombatValueCount = 10;

// The combat state of one object (World::combat). Defaults for objects never changed.
struct CombatState {
    float range = 0, power = 0, interval = 0;
    float accuracy = -1;
    float stone_life = 0;
    ObjectId primary_target;
    ObjectId aim_target;               // who it aims at (valid while aim_until is not past)
    std::uint64_t aim_until = 0;       // tick the aim target is valid until
    std::uint64_t next_shot_tick = 0;  // the next tick a shot may be fired
    bool shoot_at_psychologist = false;
    bool auto_target = false;          // armed units pick targets by themselves (EnableAutoTarget)
    bool auto_shoot = false;           // a getaway car with a rifle fires by itself (SetAutoShoot)
    bool has_rifle = false;            // vehicles
    bool aiming = false;               // a sniper has taken aim (Person::IsAiming)
};

namespace event {
// A shot was fired. `hit` is the object the shot stopped at (none: it went on to its range's end).
struct ShotFired {
    ObjectId shooter, target, hit;
    Vec3 origin, impact;
    float travel = 0; // seconds the bullet took
    // Where a person was hit: 0 none (an object or nothing), 1 head, 2 torso, 3 arms, 4 legs; with
    // kHitZoneStopped set, armour (a vest) stopped the bullet: no wound, the view shows no blood.
    std::uint8_t hit_zone = 0;
};
inline constexpr std::uint8_t kHitZoneStopped = 0x80;
// A thrown thing landed.
struct ThingThrown {
    ObjectId thrower;
    ThrowKind kind = ThrowKind::Grenade;
    Vec3 point;
};
// Someone was hit by fists.
struct FistHit {
    ObjectId attacker, victim;
};
} // namespace event

} // namespace oe::sim
