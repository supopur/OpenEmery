// The table of every rule a mod can change, by name (rules.hpp; docs/modding/rules.md), and the
// Simulation's side of cmd::SetRule.
#include "oe/sim/rules.hpp"

#include "oe/sim/simulation.hpp"

#include <cmath>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace oe::sim {
namespace {

struct Entry {
    RuleInfo info;
    void* (*ref)(SimSetup&); // the field: bool, std::int32_t or float, as info.type says
};

template <class T> constexpr RuleType rule_type() {
    static_assert(std::is_same_v<T, bool> || std::is_same_v<T, std::int32_t> || std::is_same_v<T, float>);
    return std::is_same_v<T, bool>    ? RuleType::Bool
           : std::is_same_v<T, float> ? RuleType::Float
                                      : RuleType::Int;
}

#define OE_RULE(name, member, unit, doc, low, high)                                                                \
    Entry {                                                                                                        \
        {name, rule_type<std::remove_cvref_t<decltype(std::declval<SimSetup&>().member)>>(), unit, doc, low,       \
         high},                                                                                                    \
            [](SimSetup& s) -> void* { return &s.member; }                                                         \
    }

const std::vector<Entry>& entries() {
    static const std::vector<Entry> list = {
        // combat
        OE_RULE("combat.instant_hits", combat.instant_hits, "0/1",
                "The original's shots: instant, always hit, nothing blocks them.", 0.0f, 1.0f),
        OE_RULE("combat.return_fire", combat.return_fire, "0/1",
                "An idle armed person that is shot at shoots back; also lets idle police take on shooters.", 0.0f, 1.0f),
        OE_RULE("combat.continuous_fire", combat.continuous_fire, "0/1",
                "A shoot action goes on until the target is down; 0: one shot per action.", 0.0f, 1.0f),
        OE_RULE("combat.object_burst", combat.object_burst, "shots",
                "Shots fired at a vehicle or object per action.", 1.0f, 1000.0f),
        OE_RULE("combat.bullet_speed", combat.bullet_speed, "units/s",
                "Speed of a shot; 0: it lands at once.", 0.0f, 1000000.0f),
        OE_RULE("combat.range", combat.range, "units",
                "Default range under instant hits.", 0.0f, 100000.0f),
        OE_RULE("combat.sight_range", combat.sight_range, "units",
                "How far a ballistic shooter engages what it sees.", 0.0f, 100000.0f),
        OE_RULE("combat.power", combat.power, "health",
                "Default damage of a hit.", 0.0f, 100000.0f),
        OE_RULE("combat.interval", combat.interval, "s",
                "Default time between shots or bursts.", 0.05f, 600.0f),
        OE_RULE("combat.accuracy", combat.accuracy, "share",
                "Default accuracy.", 0.0f, 1.0f),
        OE_RULE("combat.max_spread", combat.max_spread, "rad",
                "Largest aim error, at accuracy 0.", 0.0f, 1.2f),
        OE_RULE("combat.body_radius", combat.body_radius, "units",
                "Hit circle of a person.", 1.0f, 500.0f),
        OE_RULE("combat.block_radius", combat.block_radius, "units",
                "Smaller objects let shots pass untouched.", 0.0f, 2000.0f),
        OE_RULE("combat.aim_time", combat.aim_time, "s",
                "Time to take aim before the first shot.", 0.0f, 60.0f),
        OE_RULE("combat.rifle_range_factor", combat.rifle_range_factor, "factor",
                "Under instant hits a rifle reaches this many times the range.", 0.0f, 20.0f),
        OE_RULE("combat.person_height", combat.person_height, "units",
                "Height of a standing person for hits.", 1.0f, 1000.0f),
        OE_RULE("combat.head_height", combat.head_height, "units",
                "Hits above it are head hits.", 0.0f, 1000.0f),
        OE_RULE("combat.legs_height", combat.legs_height, "units",
                "Hits below it are leg hits.", 0.0f, 1000.0f),
        OE_RULE("combat.arm_band", combat.arm_band, "share",
                "Torso-high hits farther out than this share of the body radius hit an arm.", 0.0f, 1.0f),
        OE_RULE("combat.muzzle_height", combat.muzzle_height, "units",
                "Height of a person's gun above the ground.", 0.0f, 1000.0f),
        OE_RULE("combat.car_muzzle_height", combat.car_muzzle_height, "units",
                "Height of a gun fired from a car.", 0.0f, 1000.0f),
        OE_RULE("combat.aim_height", combat.aim_height, "units",
                "Height a shooter aims at on a standing person.", 20.0f, 1000.0f),
        OE_RULE("combat.lying_height", combat.lying_height, "units",
                "Height of a lying person.", 1.0f, 500.0f),
        OE_RULE("combat.zone_damage.none", combat.zone_damage[0], "factor",
                "Damage factor of a hit without a zone.", 0.0f, 100.0f),
        OE_RULE("combat.zone_damage.head", combat.zone_damage[1], "factor",
                "Damage factor of a hit in zone head.", 0.0f, 100.0f),
        OE_RULE("combat.zone_damage.torso", combat.zone_damage[2], "factor",
                "Damage factor of a hit in zone torso.", 0.0f, 100.0f),
        OE_RULE("combat.zone_damage.arms", combat.zone_damage[3], "factor",
                "Damage factor of a hit in zone arms.", 0.0f, 100.0f),
        OE_RULE("combat.zone_damage.legs", combat.zone_damage[4], "factor",
                "Damage factor of a hit in zone legs.", 0.0f, 100.0f),
        OE_RULE("combat.zone_bleeding.none", combat.zone_bleeding[0], "health/s",
                "Bleeding a hit without a zone starts.", 0.0f, 10000.0f),
        OE_RULE("combat.zone_bleeding.head", combat.zone_bleeding[1], "health/s",
                "Bleeding a hit in zone head starts.", 0.0f, 10000.0f),
        OE_RULE("combat.zone_bleeding.torso", combat.zone_bleeding[2], "health/s",
                "Bleeding a hit in zone torso starts.", 0.0f, 10000.0f),
        OE_RULE("combat.zone_bleeding.arms", combat.zone_bleeding[3], "health/s",
                "Bleeding a hit in zone arms starts.", 0.0f, 10000.0f),
        OE_RULE("combat.zone_bleeding.legs", combat.zone_bleeding[4], "health/s",
                "Bleeding a hit in zone legs starts.", 0.0f, 10000.0f),
        OE_RULE("combat.max_bleeding", combat.max_bleeding, "health/s",
                "Most a person can bleed.", 0.0f, 10000.0f),
        OE_RULE("combat.bleed_life_factor", combat.bleed_life_factor, "factor",
                "Share of their bleeding the injured lose as life.", 0.0f, 100.0f),
        OE_RULE("combat.vest_protection", combat.vest_protection, "share",
                "Protection of a police vest; for persons added afterwards.", 0.0f, 1.0f),
        OE_RULE("combat.vest_resistance", combat.vest_resistance, "health",
                "Shot resistance from which squad police wear a vest (0: never); for persons added afterwards.", 0.0f, 100000.0f),
        OE_RULE("combat.vest_stop", combat.vest_stop, "share",
                "A torso hit with at least this protection is stopped and does not bleed.", 0.0f, 1.0f),
        OE_RULE("combat.big_object_radius", combat.big_object_radius, "units",
                "Objects at least this wide stop a shot.", 0.0f, 100000.0f),
        OE_RULE("combat.vehicle_pass", combat.vehicle_pass, "share",
                "Above 0 vehicles are thin cover: share of power that goes through.", 0.0f, 1.0f),
        OE_RULE("combat.object_pass", combat.object_pass, "share",
                "Share of power that goes through a thin object.", 0.0f, 1.0f),
        OE_RULE("combat.min_power_share", combat.min_power_share, "share",
                "A shot weaker than this share of its power stops.", 0.0f, 1.0f),
        OE_RULE("combat.vehicle_damage", combat.vehicle_damage, "energy/power",
                "Vehicle energy a unit of power takes.", 0.0f, 100.0f),
        OE_RULE("combat.fist_power", combat.fist_power, "health",
                "Damage of a fist hit.", 0.0f, 100000.0f),
        OE_RULE("combat.fist_interval", combat.fist_interval, "s",
                "Time between fist hits.", 0.05f, 60.0f),
        OE_RULE("combat.fist_reach", combat.fist_reach, "units",
                "How near a fist fighter must be.", 1.0f, 2000.0f),
        OE_RULE("combat.fist_rounds", combat.fist_rounds, "hits",
                "Hits of a fight that does not go to the end.", 1.0f, 1000.0f),
        OE_RULE("combat.throw_range", combat.throw_range, "units",
                "How far things are thrown.", 0.0f, 100000.0f),
        OE_RULE("combat.stone_power", combat.stone_power, "health",
                "Damage of a stone.", 0.0f, 100000.0f),
        OE_RULE("combat.stone_radius", combat.stone_radius, "units",
                "How near a stone must land to hit.", 0.0f, 5000.0f),
        OE_RULE("combat.molotov_radius", combat.molotov_radius, "units",
                "Radius of a molotov when the script gives none.", 0.0f, 10000.0f),
        OE_RULE("combat.flash_radius", combat.flash_radius, "units",
                "Radius of a flash grenade.", 0.0f, 10000.0f),
        OE_RULE("combat.scan_interval", combat.scan_interval, "s",
                "How often units that shoot by themselves look for targets.", 0.05f, 60.0f),
        // combat.weapon
        OE_RULE("combat.weapon.pistol.effective_range", combat.weapons[0].effective_range, "units",
                "Beyond this the aim error grows.", 1.0f, 100000.0f),
        OE_RULE("combat.weapon.pistol.falloff", combat.weapons[0].falloff, "factor",
                "How fast the aim error grows beyond the effective range.", 0.0f, 100.0f),
        OE_RULE("combat.weapon.pistol.power_factor", combat.weapons[0].power_factor, "factor",
                "Times `combat.power` where no unit value is set.", 0.0f, 100.0f),
        OE_RULE("combat.weapon.pistol.accuracy_bonus", combat.weapons[0].accuracy_bonus, "share",
                "Added to `combat.accuracy` where no unit value is set.", -1.0f, 1.0f),
        OE_RULE("combat.weapon.pistol.vest_piercing", combat.weapons[0].vest_piercing, "share",
                "Share of a vest's protection the round defeats.", 0.0f, 1.0f),
        OE_RULE("combat.weapon.pistol.burst", combat.weapons[0].burst, "rounds",
                "Rounds in a burst.", 1.0f, 1000.0f),
        OE_RULE("combat.weapon.pistol.burst_gap", combat.weapons[0].burst_gap, "s",
                "Time between the rounds of a burst.", 0.0f, 60.0f),
        OE_RULE("combat.weapon.pistol.magazine", combat.weapons[0].magazine, "rounds",
                "Rounds until a reload (0: never reloads).", 0.0f, 100000.0f),
        OE_RULE("combat.weapon.pistol.reload", combat.weapons[0].reload, "s",
                "Time to reload.", 0.0f, 600.0f),
        OE_RULE("combat.weapon.rifle.effective_range", combat.weapons[1].effective_range, "units",
                "Beyond this the aim error grows.", 1.0f, 100000.0f),
        OE_RULE("combat.weapon.rifle.falloff", combat.weapons[1].falloff, "factor",
                "How fast the aim error grows beyond the effective range.", 0.0f, 100.0f),
        OE_RULE("combat.weapon.rifle.power_factor", combat.weapons[1].power_factor, "factor",
                "Times `combat.power` where no unit value is set.", 0.0f, 100.0f),
        OE_RULE("combat.weapon.rifle.accuracy_bonus", combat.weapons[1].accuracy_bonus, "share",
                "Added to `combat.accuracy` where no unit value is set.", -1.0f, 1.0f),
        OE_RULE("combat.weapon.rifle.vest_piercing", combat.weapons[1].vest_piercing, "share",
                "Share of a vest's protection the round defeats.", 0.0f, 1.0f),
        OE_RULE("combat.weapon.rifle.burst", combat.weapons[1].burst, "rounds",
                "Rounds in a burst.", 1.0f, 1000.0f),
        OE_RULE("combat.weapon.rifle.burst_gap", combat.weapons[1].burst_gap, "s",
                "Time between the rounds of a burst.", 0.0f, 60.0f),
        OE_RULE("combat.weapon.rifle.magazine", combat.weapons[1].magazine, "rounds",
                "Rounds until a reload (0: never reloads).", 0.0f, 100000.0f),
        OE_RULE("combat.weapon.rifle.reload", combat.weapons[1].reload, "s",
                "Time to reload.", 0.0f, 600.0f),
        OE_RULE("combat.weapon.car_rifle.effective_range", combat.weapons[2].effective_range, "units",
                "Beyond this the aim error grows.", 1.0f, 100000.0f),
        OE_RULE("combat.weapon.car_rifle.falloff", combat.weapons[2].falloff, "factor",
                "How fast the aim error grows beyond the effective range.", 0.0f, 100.0f),
        OE_RULE("combat.weapon.car_rifle.power_factor", combat.weapons[2].power_factor, "factor",
                "Times `combat.power` where no unit value is set.", 0.0f, 100.0f),
        OE_RULE("combat.weapon.car_rifle.accuracy_bonus", combat.weapons[2].accuracy_bonus, "share",
                "Added to `combat.accuracy` where no unit value is set.", -1.0f, 1.0f),
        OE_RULE("combat.weapon.car_rifle.vest_piercing", combat.weapons[2].vest_piercing, "share",
                "Share of a vest's protection the round defeats.", 0.0f, 1.0f),
        OE_RULE("combat.weapon.car_rifle.burst", combat.weapons[2].burst, "rounds",
                "Rounds in a burst.", 1.0f, 1000.0f),
        OE_RULE("combat.weapon.car_rifle.burst_gap", combat.weapons[2].burst_gap, "s",
                "Time between the rounds of a burst.", 0.0f, 60.0f),
        OE_RULE("combat.weapon.car_rifle.magazine", combat.weapons[2].magazine, "rounds",
                "Rounds until a reload (0: never reloads).", 0.0f, 100000.0f),
        OE_RULE("combat.weapon.car_rifle.reload", combat.weapons[2].reload, "s",
                "Time to reload.", 0.0f, 600.0f),
        OE_RULE("combat.weapon.gangster.effective_range", combat.weapons[3].effective_range, "units",
                "Beyond this the aim error grows.", 1.0f, 100000.0f),
        OE_RULE("combat.weapon.gangster.falloff", combat.weapons[3].falloff, "factor",
                "How fast the aim error grows beyond the effective range.", 0.0f, 100.0f),
        OE_RULE("combat.weapon.gangster.power_factor", combat.weapons[3].power_factor, "factor",
                "Times `combat.power` where no unit value is set.", 0.0f, 100.0f),
        OE_RULE("combat.weapon.gangster.accuracy_bonus", combat.weapons[3].accuracy_bonus, "share",
                "Added to `combat.accuracy` where no unit value is set.", -1.0f, 1.0f),
        OE_RULE("combat.weapon.gangster.vest_piercing", combat.weapons[3].vest_piercing, "share",
                "Share of a vest's protection the round defeats.", 0.0f, 1.0f),
        OE_RULE("combat.weapon.gangster.burst", combat.weapons[3].burst, "rounds",
                "Rounds in a burst.", 1.0f, 1000.0f),
        OE_RULE("combat.weapon.gangster.burst_gap", combat.weapons[3].burst_gap, "s",
                "Time between the rounds of a burst.", 0.0f, 60.0f),
        OE_RULE("combat.weapon.gangster.magazine", combat.weapons[3].magazine, "rounds",
                "Rounds until a reload (0: never reloads).", 0.0f, 100000.0f),
        OE_RULE("combat.weapon.gangster.reload", combat.weapons[3].reload, "s",
                "Time to reload.", 0.0f, 600.0f),
        OE_RULE("combat.weapon.smg.effective_range", combat.weapons[4].effective_range, "units",
                "Beyond this the aim error grows.", 1.0f, 100000.0f),
        OE_RULE("combat.weapon.smg.falloff", combat.weapons[4].falloff, "factor",
                "How fast the aim error grows beyond the effective range.", 0.0f, 100.0f),
        OE_RULE("combat.weapon.smg.power_factor", combat.weapons[4].power_factor, "factor",
                "Times `combat.power` where no unit value is set.", 0.0f, 100.0f),
        OE_RULE("combat.weapon.smg.accuracy_bonus", combat.weapons[4].accuracy_bonus, "share",
                "Added to `combat.accuracy` where no unit value is set.", -1.0f, 1.0f),
        OE_RULE("combat.weapon.smg.vest_piercing", combat.weapons[4].vest_piercing, "share",
                "Share of a vest's protection the round defeats.", 0.0f, 1.0f),
        OE_RULE("combat.weapon.smg.burst", combat.weapons[4].burst, "rounds",
                "Rounds in a burst.", 1.0f, 1000.0f),
        OE_RULE("combat.weapon.smg.burst_gap", combat.weapons[4].burst_gap, "s",
                "Time between the rounds of a burst.", 0.0f, 60.0f),
        OE_RULE("combat.weapon.smg.magazine", combat.weapons[4].magazine, "rounds",
                "Rounds until a reload (0: never reloads).", 0.0f, 100000.0f),
        OE_RULE("combat.weapon.smg.reload", combat.weapons[4].reload, "s",
                "Time to reload.", 0.0f, 600.0f),
        // arrest
        OE_RULE("arrest.take_hold_time", arrest.take_hold_time, "s",
                "Time the officer takes to take hold (the animation keeps its own length).", 0.0f, 60.0f),
        OE_RULE("arrest.reach", arrest.reach, "units",
                "The officer takes hold from at most this far.", 1.0f, 5000.0f),
        OE_RULE("arrest.resistance", arrest.resistance, "0/1",
                "Suspects may resist; 0: every arrest succeeds.", 0.0f, 1.0f),
        OE_RULE("arrest.fight_flag_resists", arrest.fight_flag_resists, "0/1",
                "A legacy arrest with the fight flag makes the suspect fight.", 0.0f, 1.0f),
        OE_RULE("arrest.resist_decay", arrest.resist_decay, "factor",
                "Each further resistance against one arrest is this much less likely.", 0.0f, 1.0f),
        OE_RULE("arrest.shove_time", arrest.shove_time, "s",
                "How long both stagger after a shove.", 0.0f, 60.0f),
        OE_RULE("arrest.shove_distance", arrest.shove_distance, "units",
                "How far the officer is pushed back.", 0.0f, 5000.0f),
        OE_RULE("arrest.flee_range", arrest.flee_range, "units",
                "How far a suspect that runs goes.", 0.0f, 100000.0f),
        OE_RULE("arrest.max_tries", arrest.max_tries, "times",
                "How often an officer goes after a suspect that got out of reach.", 0.0f, 1000.0f),
        OE_RULE("arrest.chase_run_factor", arrest.chase_run_factor, "factor",
                "The chasing officer runs at this many times its walking speed.", 0.1f, 10.0f),
        OE_RULE("arrest.lose_range", arrest.lose_range, "units",
                "A chased suspect is lost this far away.", 0.0f, 100000.0f),
        OE_RULE("arrest.flee_head_start", arrest.flee_head_start, "s",
                "Head start of a suspect that breaks free.", 0.0f, 60.0f),
        OE_RULE("arrest.give_up_share", arrest.give_up_share, "share",
                "Below this share of health a non-squad fighter gives up.", 0.0f, 1.0f),
        OE_RULE("arrest.give_up_time", arrest.give_up_time, "s",
                "How long it stands with its hands up.", 0.0f, 3600.0f),
        OE_RULE("arrest.strike_time", arrest.strike_time, "s",
                "How long a strike shows after a hit.", 0.0f, 10.0f),
        OE_RULE("arrest.fight_back", arrest.fight_back, "0/1",
                "An attacked gangster or squad member with nothing to do fights back.", 0.0f, 1.0f),
        OE_RULE("arrest.chase_time", arrest.chase_time, "s",
                "A fight follows a person that walks off for this long.", 0.0f, 3600.0f),
        // gangsters
        OE_RULE("gangsters.enabled", gangsters.enabled, "0/1",
                "Gangster behaviours act by themselves; 0: scripts do everything.", 0.0f, 1.0f),
        OE_RULE("gangsters.scan_interval", gangsters.scan_interval, "s",
                "How often a gangster looks for a target.", 0.05f, 60.0f),
        OE_RULE("gangsters.sight_range", gangsters.sight_range, "units",
                "How far an attacking gangster sees.", 0.0f, 100000.0f),
        OE_RULE("gangsters.melee_range", gangsters.melee_range, "units",
                "How far fist fighters and stone throwers look for the squad.", 0.0f, 100000.0f),
        OE_RULE("gangsters.molotov_range", gangsters.molotov_range, "units",
                "Range of a molotov thrower.", 0.0f, 100000.0f),
        OE_RULE("gangsters.guard_range", gangsters.guard_range, "units",
                "A guard shoots intruders this near its post.", 0.0f, 100000.0f),
        OE_RULE("gangsters.guard_leash", gangsters.guard_leash, "units",
                "A guard farther from its post walks back.", 0.0f, 100000.0f),
        OE_RULE("gangsters.stone_interval", gangsters.stone_interval, "s",
                "Time between two stones of one thrower.", 0.1f, 3600.0f),
        OE_RULE("gangsters.molotov_interval", gangsters.molotov_interval, "s",
                "Time between two molotovs of one thrower.", 0.1f, 3600.0f),
        OE_RULE("gangsters.smart_backoff_health", gangsters.smart_backoff_health, "share",
                "The smart attacker backs off below this share of health.", 0.0f, 1.0f),
        OE_RULE("gangsters.civils_flee_attackers", gangsters.civils_flee_attackers, "0/1",
                "Civilians flee from an attacking gangster.", 0.0f, 1.0f),
        OE_RULE("gangsters.shot_panic_range", gangsters.shot_panic_range, "units",
                "Civilians this near a shot flee (0: off).", 0.0f, 100000.0f),
        OE_RULE("gangsters.brawl_range", gangsters.brawl_range, "units",
                "How far a brawler looks for another to hit.", 0.0f, 100000.0f),
        OE_RULE("gangsters.crowd_arrest_anger", gangsters.crowd_arrest_anger, "mood",
                "Mood a crowd gains when a member is arrested.", 0.0f, 1.0f),
        OE_RULE("gangsters.crowd_hurt_anger", gangsters.crowd_hurt_anger, "mood",
                "Mood a crowd gains when the squad hurts a member.", 0.0f, 1.0f),
        OE_RULE("gangsters.crowd_gather_radius", gangsters.crowd_gather_radius, "units",
                "Recruits walk to within this of the centre.", 0.0f, 100000.0f),
        OE_RULE("gangsters.shooter_threat_range", gangsters.shooter_threat_range, "units",
                "A squad member this near is shot before any civilian.", 0.0f, 100000.0f),
        OE_RULE("gangsters.shooter_outnumbered", gangsters.shooter_outnumbered, "persons",
                "Squad members it sees that make an active shooter give up or hold.", 1.0f, 1000.0f),
        OE_RULE("gangsters.shooter_surrender_health", gangsters.shooter_surrender_health, "share",
                "A shooter that surrenders does so below this share of health.", 0.0f, 1.0f),
        OE_RULE("gangsters.shooter_hold_time", gangsters.shooter_hold_time, "s",
                "How long a cornered shooter holds its cover.", 0.0f, 3600.0f),
        OE_RULE("gangsters.shooter_roam_step", gangsters.shooter_roam_step, "units",
                "How far it walks on when it sees nobody.", 0.0f, 100000.0f),
        // behaviour
        OE_RULE("behaviour.legacy_escape_paths", behaviour.legacy_escape_paths, "0/1",
                "Fleeing civilians follow the script's escape path.", 0.0f, 1.0f),
        OE_RULE("behaviour.flee_range", behaviour.flee_range, "units",
                "How far a person flees when nothing says.", 0.0f, 100000.0f),
        OE_RULE("behaviour.safe_margin", behaviour.safe_margin, "units",
                "Extra distance before a fleeing person counts as safe.", 0.0f, 100000.0f),
        OE_RULE("behaviour.alert_running", behaviour.alert_running, "0/1",
                "People run instead of walk after fights and near danger.", 0.0f, 1.0f),
        OE_RULE("behaviour.squad_always_run", behaviour.squad_always_run, "0/1",
                "Squad persons run unless carrying, leading, injured or shooting. A mod's file overrides the player's option.", 0.0f, 1.0f),
        OE_RULE("behaviour.run_factor", behaviour.run_factor, "factor",
                "Running speed over ordinary walking speed.", 1.0f, 10.0f),
        OE_RULE("behaviour.fight_memory", behaviour.fight_memory, "s",
                "A person who fought keeps running this long.", 0.0f, 3600.0f),
        OE_RULE("behaviour.shot_alert_range", behaviour.shot_alert_range, "units",
                "A shot this near alerts.", 0.0f, 100000.0f),
        OE_RULE("behaviour.shot_alert_time", behaviour.shot_alert_time, "s",
                "How long a shot alerts.", 0.0f, 3600.0f),
        OE_RULE("behaviour.low_health", behaviour.low_health, "share",
                "Below this share of health people run.", 0.0f, 1.0f),
        OE_RULE("behaviour.danger_range", behaviour.danger_range, "units",
                "An armed hostile this near makes people run.", 0.0f, 100000.0f),
        OE_RULE("behaviour.police_respond_range", behaviour.police_respond_range, "units",
                "Idle armed police this near a shooter take it on (0: off).", 0.0f, 100000.0f),
        // hose
        OE_RULE("hose.hose_length", hoses.hose_length, "units",
                "How far a person can take a hose from its source.", 100.0f, 100000.0f),
        OE_RULE("hose.hose_stops_walk", hoses.hose_stops_walk, "0/1",
                "At the end of the hose the walk stops; 0: the hose comes off.", 0.0f, 1.0f),
        OE_RULE("hose.hose_pull_off", hoses.hose_pull_off, "hose lengths",
                "A standing holder loses the hose when its source is farther.", 1.0f, 10.0f),
        OE_RULE("hose.keep_hose_after_disconnect", hoses.keep_hose_after_disconnect, "0/1",
                "The person still holds the hose after taking it off.", 0.0f, 1.0f),
        OE_RULE("hose.extinguisher_seconds", hoses.extinguisher_seconds, "s",
                "Spraying time of a hand extinguisher (0: never empty).", 0.0f, 100000.0f),
        OE_RULE("hose.vehicle_stock", hoses.vehicle_stock, "items",
                "Items of each kind one object hands out (0: unlimited).", 0.0f, 100000.0f),
        OE_RULE("hose.cool_seconds", hoses.cool_seconds, "s",
                "Cooling stops by itself after this long (0: never).", 0.0f, 100000.0f),
        OE_RULE("hose.enter_vehicle_with_equipment", hoses.enter_vehicle_with_equipment, "0/1",
                "A person with equipment may get into a vehicle.", 0.0f, 1.0f),
        OE_RULE("hose.vehicle_drives_with_hoses", hoses.vehicle_drives_with_hoses, "0/1",
                "A vehicle with connected hoses can drive.", 0.0f, 1.0f),
        OE_RULE("hose.point_spacing", hoses.line.point_spacing, "units",
                "Distance between the recorded points of a hose: smaller follows the walk more closely.", 20.0f, 1000.0f),
        OE_RULE("hose.max_points", hoses.line.max_points, "points",
                "Recorded points of a hose at most.", 4.0f, 512.0f),
        OE_RULE("hose.smoothing", hoses.line.smoothing, "share",
                "How far each new point draws the one before it straight.", 0.0f, 1.0f),
        OE_RULE("hose.width", hoses.line.width, "units",
                "Width of a legacy hose or native C line; B and D lines in proportion.", 1.0f, 60.0f),
        OE_RULE("hose.draw_spacing", hoses.line.draw_spacing, "units",
                "Distance between the rings of the drawn hose near the camera: smaller is smoother.", 4.0f, 200.0f),
        OE_RULE("hose.draw_samples", hoses.line.draw_samples, "rings",
                "Rings at most in each part (about 1500 units) of a drawn hose.", 8.0f, 256.0f),
        OE_RULE("hose.tube_sides", hoses.line.tube_sides, "sides",
                "Sides of the drawn tube near the camera.", 3.0f, 32.0f),
        OE_RULE("hose.curve", hoses.line.curve, "share",
                "0: straight from point to point; 1: a smooth curve.", 0.0f, 1.0f),
        OE_RULE("hose.flat_height", hoses.line.flat_height, "share",
                "Height of an empty hose as a share of a full one.", 0.05f, 1.0f),
        OE_RULE("hose.round_bar", hoses.line.round_bar, "bar",
                "Pressure at which a hose is fully round.", 0.1f, 50.0f),
        OE_RULE("hose.pressure", hoses.line.pressure, "0/1",
                "Water runs along the hose with pressure; 0: a connected hose is full at once.", 0.0f, 1.0f),
        OE_RULE("hose.source_bar", hoses.line.source_bar, "bar",
                "Pressure of hydrants and vehicles without native water.", 0.0f, 50.0f),
        OE_RULE("hose.fill_speed", hoses.line.fill_speed, "units/s",
                "How fast water runs into an empty hose.", 10.0f, 100000.0f),
        OE_RULE("hose.drain_seconds", hoses.line.drain_seconds, "s",
                "A hose without supply empties in this time.", 0.0f, 3600.0f),
        OE_RULE("hose.friction", hoses.line.friction, "factor",
                "Friction loss along the hose against the real one.", 0.0f, 100.0f),
        OE_RULE("hose.kink_angle", hoses.line.kink_angle, "degrees",
                "A bend sharper than this is a kink (0: never).", 0.0f, 180.0f),
        OE_RULE("hose.kink_loss", hoses.line.kink_loss, "bar",
                "Pressure lost in a kink.", 0.0f, 50.0f),
        OE_RULE("hose.nozzle_bar", hoses.line.nozzle_bar, "bar",
                "No water comes out below this pressure.", 0.0f, 50.0f),
        OE_RULE("hose.surge", hoses.line.surge, "0/1",
                "Water rushing in jerks the hose and pulls it straighter; needs `hose.pressure`.", 0.0f, 1.0f),
        OE_RULE("hose.surge_straighten", hoses.line.surge_straighten, "share",
                "How hard the filling hose pulls its bends open.", 0.0f, 1.0f),
        OE_RULE("hose.surge_jerk", hoses.line.surge_jerk, "units",
                "How far the water throws the hose sideways at 8 bar.", 0.0f, 200.0f),
        OE_RULE("hose.surge_seconds", hoses.line.surge_seconds, "s",
                "Time until the hose lies still behind the front of the water.", 0.0f, 60.0f),
        OE_RULE("hose.collide", hoses.line.collide, "0/1",
                "Hoses lie round buildings and solid objects.", 0.0f, 1.0f),
        OE_RULE("hose.collide_vehicles", hoses.line.collide_vehicles, "0/1",
                "With `hose.collide`: also round standing vehicles.", 0.0f, 1.0f),
        OE_RULE("hose.collide_margin", hoses.line.collide_margin, "units",
                "Distance a hose keeps from obstacles.", 0.0f, 100.0f),
        OE_RULE("hose.collide_height", hoses.line.collide_height, "units",
                "Hoses pass under things that begin higher above them.", 0.0f, 1000.0f),
        // ladder
        OE_RULE("ladder.install_time", ladder.install_time, "s",
                "Time to set up or take in the outriggers.", 0.0f, 600.0f),
        OE_RULE("ladder.basket_time", ladder.basket_time, "s",
                "Time to raise or lower the basket.", 0.05f, 600.0f),
        OE_RULE("ladder.bucket_time", ladder.bucket_time, "s",
                "Time to raise or lower a bucket.", 0.0f, 600.0f),
        OE_RULE("ladder.enter_reach", ladder.enter_reach, "units",
                "A person gets into the basket from at most this far.", 0.0f, 10000.0f),
        OE_RULE("ladder.enter_wait", ladder.enter_wait, "s",
                "How long entering waits for the ladder to be ready.", 0.0f, 3600.0f),
        OE_RULE("ladder.install_reach", ladder.install_reach, "units",
                "A ladder installs at a house at most this far.", 0.0f, 10000.0f),
        OE_RULE("ladder.basket_height", ladder.basket_height, "units",
                "Height of the basket at a house.", 0.0f, 10000.0f),
        OE_RULE("ladder.turn_speed", ladder.turn_speed, "rad/s",
                "How fast a turntable ladder turns.", 0.01f, 100.0f),
        // response
        OE_RULE("response.siren_off_distance", response.siren_off_distance, "units",
                "This near the destination the siren goes off.", 0.0f, 100000.0f),
        OE_RULE("response.approach_speed", response.approach_speed, "share",
                "Share of top speed from there on.", 0.05f, 1.0f),
        // driving_lights
        OE_RULE("driving_lights.brake_share", driving_lights.brake_share, "share",
                "Slowing by more than this share of the braking power lights the brake lights.", 0.0f, 1.0f),
        OE_RULE("driving_lights.brake_hold", driving_lights.brake_hold, "s",
                "They stay on this long after.", 0.0f, 60.0f),
        OE_RULE("driving_lights.blinker_distance", driving_lights.blinker_distance, "units",
                "The blinker goes on this far before a turn.", 0.0f, 20000.0f),
        OE_RULE("driving_lights.blinker_turn", driving_lights.blinker_turn, "rad",
                "A turn this sharp within the span blinks.", 0.1f, 3.15f),
        OE_RULE("driving_lights.blinker_span", driving_lights.blinker_span, "units",
                "Stretch over which a turn is added up.", 0.0f, 10000.0f),
        OE_RULE("driving_lights.blinker_hold", driving_lights.blinker_hold, "s",
                "The blinker stays on this long after the turn.", 0.0f, 60.0f),
        // wounds
        OE_RULE("wounds.revival_reserve", wounds.revival_reserve, "life",
                "Life below zero before death.", 1.0f, 100000.0f),
        OE_RULE("wounds.coma_drain", wounds.coma_drain, "life/s",
                "Life lost per second in coma.", 0.0f, 10000.0f),
        OE_RULE("wounds.treatment_delay", wounds.treatment_delay, "s",
                "Treatment before it helps.", 0.0f, 600.0f),
        // weather
        OE_RULE("weather.rain_wet_seconds", weather.rain_wet_seconds, "s",
                "Heavy rain wets dry ground in this long.", 1.0f, 1000000.0f),
        OE_RULE("weather.rain_wet_base", weather.rain_wet_base, "share",
                "Rain wets the ground up to this plus its intensity.", 0.0f, 1.0f),
        OE_RULE("weather.dry_seconds", weather.dry_seconds, "s",
                "Wet ground dries in this long.", 1.0f, 1000000.0f),
        OE_RULE("weather.snow_build_seconds", weather.snow_build_seconds, "s",
                "Heavy snow covers bare ground in this long.", 1.0f, 1000000.0f),
        OE_RULE("weather.snow_melt_below", weather.snow_melt_below, "share",
                "Cover melts while snowfall is below this.", 0.0f, 1.0f),
        OE_RULE("weather.snow_melt_seconds", weather.snow_melt_seconds, "s",
                "Full cover melts in this long.", 1.0f, 1000000.0f),
        OE_RULE("weather.snow_melt_rain", weather.snow_melt_rain, "factor",
                "Rain speeds the melting by 1 + this times its intensity.", 0.0f, 100.0f),
        OE_RULE("weather.water_wet_litres", weather.water_wet_litres, "L",
                "Firefighting water that wets one cell.", 1.0f, 1000000.0f),
        OE_RULE("weather.splash_radius", weather.splash_radius, "units",
                "Radius of a water splash.", 0.0f, 10000.0f),
        OE_RULE("weather.view_seconds", weather.view_seconds, "s",
                "How often players' pictures of the ground are renewed.", 0.1f, 60.0f),
        OE_RULE("weather.vehicle_still_seconds", weather.vehicle_still_seconds, "s",
                "A vehicle standing this long collects snow.", 0.0f, 100000.0f),
        OE_RULE("weather.vehicle_still_speed", weather.vehicle_still_speed, "units/s",
                "Slower than this counts as standing.", 0.0f, 10000.0f),
        OE_RULE("weather.vehicle_snow_seconds", weather.vehicle_snow_seconds, "s",
                "Heavy snow whitens a roof in this long.", 1.0f, 1000000.0f),
        OE_RULE("weather.vehicle_melt_distance", weather.vehicle_melt_distance, "units",
                "Driving this far melts a full roof.", 1.0f, 1000000.0f),
        OE_RULE("weather.vehicle_burn_seconds", weather.vehicle_burn_seconds, "s",
                "A burning vehicle melts its roof in this long.", 0.1f, 1000000.0f),
        OE_RULE("weather.vehicle_update_seconds", weather.vehicle_update_seconds, "s",
                "How often vehicles are looked at.", 0.05f, 60.0f),
        // vehicle_body
        OE_RULE("vehicle_body.max_speed", vehicle_body.max_speed, "units/s",
                "A faster launch is refused.", 0.0f, 20000.0f),
        OE_RULE("vehicle_body.launch_timeout", vehicle_body.launch_timeout, "s",
                "A launched vehicle that meets nothing is let go.", 0.1f, 3600.0f),
        OE_RULE("vehicle_body.dynamic_timeout", vehicle_body.dynamic_timeout, "s",
                "A body still moving is stopped.", 0.1f, 3600.0f),
        OE_RULE("vehicle_body.still_speed", vehicle_body.still_speed, "units/s",
                "Slower than this counts as standing.", 0.0f, 1000.0f),
        OE_RULE("vehicle_body.still_seconds", vehicle_body.still_seconds, "s",
                "Standing this long lets a body go.", 0.0f, 60.0f),
        OE_RULE("vehicle_body.together", vehicle_body.together, "units",
                "Bodies this near are let go only when all stand.", 0.0f, 20000.0f),
        OE_RULE("vehicle_body.car_length", vehicle_body.car_length, "units",
                "Length of the usual car (for density).", 1.0f, 5000.0f),
        OE_RULE("vehicle_body.car_width", vehicle_body.car_width, "units",
                "Width of the usual car.", 1.0f, 2000.0f),
        OE_RULE("vehicle_body.car_height", vehicle_body.car_height, "units",
                "Height of the usual car.", 1.0f, 2000.0f),
        OE_RULE("vehicle_body.car_mass", vehicle_body.car_mass, "kg",
                "Mass of the usual car.", 1.0f, 100000.0f),
        OE_RULE("vehicle_body.car_centre_height", vehicle_body.car_centre_height, "units",
                "Height of its centre of mass.", 0.0f, 2000.0f),
        OE_RULE("vehicle_body.min_mass", vehicle_body.min_mass, "kg",
                "Least mass that is worked out.", 1.0f, 3000.0f),
        OE_RULE("vehicle_body.max_mass", vehicle_body.max_mass, "kg",
                "Most mass that is worked out.", 3000.0f, 1000000.0f),
        OE_RULE("vehicle_body.min_height", vehicle_body.min_height, "units",
                "Least height that is worked out.", 1.0f, 150.0f),
        OE_RULE("vehicle_body.max_height", vehicle_body.max_height, "units",
                "Most height that is worked out.", 150.0f, 2000.0f),
        OE_RULE("vehicle_body.max_crumple", vehicle_body.max_crumple, "units",
                "Most crumple zone.", 0.0f, 1000.0f),
        OE_RULE("vehicle_body.friction", vehicle_body.friction, "factor",
                "Friction of the body while on its wheels.", 0.0f, 2.0f),
        OE_RULE("vehicle_body.roof_friction", vehicle_body.roof_friction, "factor",
                "Friction on its side or roof.", 0.0f, 2.0f),
        OE_RULE("vehicle_body.grip_across", vehicle_body.grip_across, "units/s2",
                "Default tyre grip sideways.", 0.0f, 100000.0f),
        OE_RULE("vehicle_body.grip_along", vehicle_body.grip_along, "units/s2",
                "Default tyre grip along the wheels.", 0.0f, 100000.0f),
        OE_RULE("vehicle_body.max_grip", vehicle_body.max_grip, "units/s2",
                "Most grip a script can set.", 0.0f, 1000000.0f),
        OE_RULE("vehicle_body.scenery_radius", vehicle_body.scenery_radius, "units",
                "Obstacles this near a new body become solid.", 0.0f, 5000.0f),
        OE_RULE("vehicle_body.kerb", vehicle_body.kerb, "units",
                "Lower obstacles are driven over.", 0.0f, 1000.0f),
        OE_RULE("vehicle_body.impact_delta_v", vehicle_body.impact_delta_v, "units/s",
                "Softer blows are not reported.", 0.0f, 100000.0f),
        OE_RULE("vehicle_body.struck_speed", vehicle_body.struck_speed, "units/s",
                "Traffic met more gently keeps its orders.", 0.0f, 100000.0f),
        OE_RULE("vehicle_body.rail_drop", vehicle_body.rail_drop, "units",
                "A bridge deck this far above its side has a rail (set before the first body).", 0.0f, 10000.0f),
        OE_RULE("vehicle_body.rail_height", vehicle_body.rail_height, "units",
                "Height of that rail (set before the first body).", 0.0f, 1000.0f),
    };
    return list;
}

#undef OE_RULE

} // namespace

const std::vector<RuleInfo>& rule_table() {
    static const std::vector<RuleInfo> table = [] {
        std::vector<RuleInfo> out;
        out.reserve(entries().size());
        for (const Entry& e : entries()) {
            out.push_back(e.info);
        }
        return out;
    }();
    return table;
}

std::optional<std::size_t> find_rule(std::string_view name) {
    static const std::unordered_map<std::string_view, std::size_t> index = [] {
        std::unordered_map<std::string_view, std::size_t> out;
        const auto& table = rule_table();
        for (std::size_t i = 0; i < table.size(); ++i) {
            out.emplace(table[i].name, i);
        }
        return out;
    }();
    const auto it = index.find(name);
    return it == index.end() ? std::nullopt : std::optional<std::size_t>(it->second);
}

float rule_value(const SimSetup& setup, std::size_t rule) {
    if (rule >= entries().size()) {
        return 0.0f;
    }
    const Entry& e = entries()[rule];
    const void* field = e.ref(const_cast<SimSetup&>(setup)); // only read
    switch (e.info.type) {
    case RuleType::Bool:
        return *static_cast<const bool*>(field) ? 1.0f : 0.0f;
    case RuleType::Int:
        return static_cast<float>(*static_cast<const std::int32_t*>(field));
    case RuleType::Float:
        break;
    }
    return *static_cast<const float*>(field);
}

bool valid_rule_value(std::size_t rule, float value) {
    if (rule >= rule_table().size() || !std::isfinite(value)) {
        return false;
    }
    const RuleInfo& info = rule_table()[rule];
    if (value < info.min || value > info.max) {
        return false;
    }
    return info.type == RuleType::Float || value == std::floor(value);
}

void write_rule(SimSetup& setup, std::size_t rule, float value) {
    if (rule >= entries().size()) {
        return;
    }
    const Entry& e = entries()[rule];
    void* field = e.ref(setup);
    switch (e.info.type) {
    case RuleType::Bool:
        *static_cast<bool*>(field) = value != 0.0f;
        break;
    case RuleType::Int:
        *static_cast<std::int32_t*>(field) = static_cast<std::int32_t>(value);
        break;
    case RuleType::Float:
        *static_cast<float*>(field) = value;
        break;
    }
}

// --- Simulation --------------------------------------------------------------

// Copies of rules that parts of the simulation keep.
void Simulation::apply_rules() {
    WoundRules wounds = setup_.wounds;
    wounds.bleed_life_factor = setup_.combat.bleed_life_factor;
    wounds.max_bleeding = setup_.combat.max_bleeding;
    wounds.vest_protection = setup_.combat.vest_protection;
    wounds.vest_resistance = setup_.combat.vest_resistance;
    persons_.set_rules(wounds);
    body_rules_ = setup_.vehicle_body;
    weather_.set_params(setup_.weather);
    for (Hose& h : hoses_) tune_hose(h);
}

std::optional<float> Simulation::rule(std::string_view name) const {
    const auto index = find_rule(name);
    return index ? std::optional<float>(rule_value(setup_, *index)) : std::nullopt;
}

std::optional<float> Simulation::rule_default(std::string_view name) const {
    const auto index = find_rule(name);
    if (!index) {
        return std::nullopt;
    }
    const auto changed = rule_baseline_.find(*index);
    return changed != rule_baseline_.end() ? changed->second : rule_value(setup_, *index);
}

std::vector<std::string> Simulation::changed_rules() const {
    std::vector<std::string> out;
    out.reserve(rule_baseline_.size());
    for (const auto& [index, value] : rule_baseline_) {
        out.push_back(rule_table()[index].name);
    }
    return out;
}

bool Simulation::set_rule(std::string_view name, float value) {
    const auto index = find_rule(name);
    if (!index) {
        return false;
    }
    const float now = rule_value(setup_, *index);
    const auto changed = rule_baseline_.find(*index);
    const float baseline = changed != rule_baseline_.end() ? changed->second : now;
    // Going back is always allowed, also to a value the game was set up with outside the range.
    if (value != baseline && !valid_rule_value(*index, value)) {
        return false;
    }
    write_rule(setup_, *index, value);
    if (value == baseline) {
        rule_baseline_.erase(*index);
    } else {
        rule_baseline_.emplace(*index, baseline); // keeps the first one
    }
    apply_rules();
    return true;
}

} // namespace oe::sim
