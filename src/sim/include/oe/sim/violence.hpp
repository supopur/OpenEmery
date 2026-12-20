#pragma once
// Violence: shots, fists, thrown things, aiming (docs/sim.md, "Violence").
//
// The original's shots are instant and always hit. OpenEmery offers that as a legacy option
// (CombatRules::legacy()); its default is a ballistic model: a shooter engages what it can see,
// a shot is a ray resolved in the tick it is fired, houses and big objects stop it, vehicles and
// small objects let it through weakened, the shooter misses by an aim spread that grows with
// distance per weapon, and a person is hit in a zone (head, torso, arms, legs) that sets the
// damage and the bleeding. Accuracy, power, range and rate are per-unit stats
// (model::CombatStats, an OpenEmery extension that mods can define; scripts override them per
// object). Everything here is state of the world; it changes through commands (cmd::SetCombat
// and the shooting actions).

#include "oe/core/math.hpp"
#include "oe/sim/ids.hpp"

#include <array>
#include <cstdint>
#include <variant>

namespace oe::sim {

// Where a shot hit a person (event::ShotFired::hit_zone). The numbers are a contract with the
// client (animation, blood): 0 none or not a person, 1 head, 2 torso, 3 arms, 4 legs.
enum class HitZone : std::uint8_t { None = 0, Head = 1, Torso = 2, Arms = 3, Legs = 4 };
inline constexpr std::uint8_t kHitZoneCount = 5;

// What a shooter fires (Simulation::ShotStats::weapon): a person's pistol or rifle, a getaway
// car's rifle fired out of the window, the gangsters' pistols (untrained shooters) and a
// submachine gun: a person's EQUIP_RIFLE when its long gun is LONGGUN_SMG (OEPolice::SetLongGun).
enum class WeaponKind : std::uint8_t { Pistol = 0, Rifle = 1, CarRifle = 2, Gangster = 3, Smg = 4 };
inline constexpr std::uint8_t kWeaponKindCount = 5;

// How a weapon shoots with distance (CombatRules::weapons). The values are OpenEmery's choices,
// inspired by real weapons (docs/sim.md "Violence"); 62.5 world units are about a metre.
struct WeaponProfile {
    // Within this distance the aim spread is what the accuracy gives; beyond it the spread grows
    // by `falloff` times itself for every further effective range: at twice the effective range a
    // falloff of 1 doubles the spread.
    float effective_range = 1500;
    float falloff = 1;
    // Defaults where neither a script nor the prototype set a value: times the rules' power,
    // added to the rules' accuracy.
    float power_factor = 1;
    float accuracy_bonus = 0;
    // Share of a ballistic vest's protection the round defeats (soft vests stop pistol rounds,
    // not rifle rounds).
    float vest_piercing = 0;
    // How it fires: bursts of `burst` rounds (one more or less at random from 3) `burst_gap`
    // seconds apart, then the shooter's interval as a pause; after `magazine` rounds (0: never) a
    // reload of `reload` seconds.
    std::int32_t burst = 1;
    float burst_gap = 0.3f;
    std::int32_t magazine = 0;
    float reload = 2.5f;
};

// Rules of violence for the whole game (SimSetup::combat). Distances are world units (about
// 62.5 to the metre; a person is 111 tall), times seconds.
struct CombatRules {
    // true: the original's shots (instant, always hit the target, nothing blocks them).
    bool instant_hits = false;
    // An armed person that is shot at (hit or missed) with no order to do (an empty action queue)
    // shoots back at the shooter. An OpenEmery improvement; the original does not.
    bool return_fire = true;
    // A Shoot action fires at its interval until the target is down (a person) or `object_burst`
    // shots were fired (a vehicle or object). false: one shot per action (the legacy rules).
    bool continuous_fire = true;
    std::int32_t object_burst = 3;
    float bullet_speed = 40000; // world units per second: the shot lands after distance / speed
    // Defaults of a unit's stats (model::CombatStats overrides, scripts override those).
    // `range` is the legacy rules' range; the ballistic rules engage anything the shooter can see
    // within `sight_range` (a script's SetShootRange, or the prototype's range, is an upper bound).
    float range = 2500;
    float sight_range = 20000;
    float power = 100;
    float interval = 1.5f;
    float accuracy = 0.8f;
    // Aim spread: the largest angle (radians) a shot misses by at accuracy 0; it shrinks
    // linearly to 0 at accuracy 1. The error is triangular: small errors are likelier. It is
    // drawn twice, sideways and up or down.
    float max_spread = 0.2f;
    float body_radius = 30;  // a person's hit circle (arms included)
    float block_radius = 40; // smaller objects let shots pass untouched
    float aim_time = 0.6f;   // seconds to take aim before the first shot (none while aiming)
    // The legacy rules' rifle reaches this many times farther than `range`.
    float rifle_range_factor = 2.0f;
    std::array<WeaponProfile, kWeaponKindCount> weapons{{
        // pistol (CZ 75 D): aimed fire to about 25 m, double taps, 15 rounds
        {1500, 1.0f, 1.0f, 0.0f, 0.0f, 2, 0.30f, 15, 2.2f},
        // rifle (G36): to about 200 m, defeats soft vests; short aimed bursts, 30 rounds
        {12000, 0.5f, 2.0f, 0.15f, 0.7f, 3, 0.15f, 30, 3.0f},
        // getaway car's rifle, fired from a moving car: longer bursts
        {2000, 1.5f, 2.0f, -0.2f, 0.7f, 4, 0.12f, 30, 3.5f},
        // gangster's pistol: untrained, empties it fast, reloads slowly
        {1000, 1.5f, 1.0f, -0.1f, 0.0f, 3, 0.25f, 8, 3.0f},
        // submachine gun (MP5, 9 mm): to about 70 m, soft vests stop it; fast bursts, 30 rounds
        {4500, 0.8f, 1.2f, 0.1f, 0.0f, 4, 0.08f, 30, 2.8f},
    }};
    // The body (person model units, standing). The shooter's muzzle and the point it aims at
    // (the middle of the chest) are heights above the ground; a lying person is aimed at low and
    // is hit in the torso.
    float person_height = 111;
    float head_height = 94; // hits above it are head hits
    float legs_height = 52; // hits below it are leg hits
    float arm_band = 0.6f;  // torso-high hits farther out than this share of body_radius hit an arm
    float muzzle_height = 85;
    float car_muzzle_height = 90;
    float aim_height = 72;
    float lying_height = 25;
    // Damage of a hit is the shot's power times its zone's factor; a hit starts bleeding of its
    // zone's health per second (index: HitZone).
    std::array<float, kHitZoneCount> zone_damage{{1.0f, 4.0f, 1.5f, 0.6f, 0.8f}};
    std::array<float, kHitZoneCount> zone_bleeding{{0.0f, 15.0f, 6.0f, 2.0f, 3.0f}};
    float max_bleeding = 40;        // health per second, at most
    float bleed_life_factor = 0.5f; // the injured lose this share of their bleeding as life, on top
    // Shot resistance of the prototype or a script (legacy Person::SetResistance): a hit does
    // resistance_scale / (resistance_scale + resistance) of its damage and bleeding.
    float resistance_scale = 100;
    // Ballistic vests protect the torso. A squad police prototype (SquadType 2) with at least
    // `vest_resistance` Shot resistance wears one of `vest_protection`. A torso hit whose vest
    // protection (less the round's vest_piercing) is at least `vest_stop` is stopped: only that
    // share of blunt damage is left and it does not bleed.
    float vest_protection = 0.85f;
    float vest_resistance = 100;
    float vest_stop = 0.5f;
    // Cover. Houses, vehicles and objects at least `big_object_radius` wide (footprint radius)
    // stop a shot (maintainer, 2026-12-17: cars are full cover). Smaller objects are thin: the
    // shot goes through with this share of its power and damages them; a shot below
    // `min_power_share` of its power stops. A `vehicle_pass` above 0 makes vehicles thin too.
    float big_object_radius = 300;
    float vehicle_pass = 0;
    float object_pass = 0.6f;
    float min_power_share = 0.2f;
    float vehicle_damage = 0.02f; // vehicle energy (100 at most) a unit of power takes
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
    // Units that shoot by themselves look for targets this often (seconds); what a unit can
    // see is kept as long.
    float scan_interval = 0.25f;

    // The original's behaviour: instant hits that always hit, one shot per Shoot action, no return
    // fire, no hit zones, no bleeding.
    static CombatRules legacy() {
        CombatRules r;
        r.instant_hits = true;
        r.return_fire = false;
        r.continuous_fire = false;
        r.zone_damage = {1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
        r.zone_bleeding = {};
        for (WeaponProfile& w : r.weapons) { // one shot per interval, never a reload
            w.burst = 1;
            w.magazine = 0;
        }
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
    std::int32_t burst_left = 0;       // rounds still to fire in this burst (0: a new one next)
    std::int32_t rounds_fired = 0;     // since the last reload
    bool shoot_at_psychologist = false;
    bool auto_fire_target = true; // idle hose and extinguisher users
    bool auto_target = false;          // armed units pick targets by themselves (EnableAutoTarget)
    bool auto_shoot = false;           // a getaway car with a rifle fires by itself (SetAutoShoot)
    bool has_rifle = false;            // vehicles
    bool aiming = false;               // a sniper has taken aim (Person::IsAiming)
    // Power of the shots that hit an object without energy (houses and objects; vehicles lose
    // fire energy instead). Only kept: nothing breaks yet.
    float shot_damage = 0;
};

namespace event {
// A shot was fired. `hit` is the object the shot stopped at (none: it went on to its range's
// end, or into the ground). `pierced` is the first thin cover (vehicle, small object) it went
// through on the way, at `pierce_point`.
struct ShotFired {
    ObjectId shooter, target, hit;
    Vec3 origin, impact;
    float travel = 0; // seconds the bullet took
    // Where a person was hit: 0 none (an object or nothing), else the HitZone (1 head, 2 torso,
    // 3 arms, 4 legs); with kHitZoneStopped set, a vest stopped the bullet: no wound, the view shows
    // no blood. A contract with the client (combat effects).
    std::uint8_t hit_zone = 0;
    std::uint8_t weapon = 0; // the WeaponKind fired (the client picks the sound and the look by it)
    ObjectId pierced;
    Vec3 pierce_point;
};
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

// ShotFired::hit_zone bit: a vest stopped the round.
inline constexpr std::uint8_t kHitZoneStopped = 0x80;

} // namespace oe::sim
