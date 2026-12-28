#pragma once
// Gangsters, crowds and the active shooter (docs/sim.md "Gangsters and crowds").
//
// The legacy PersonBehaviour numbers of the gangster role act here: whom a gangster attacks and
// how (shots, fists, stones, molotovs), where a guard stays (docs/legacy/behaviour.md
// "Gangsters"). Crowds are groups of people with a leader and a mood, and the active shooter
// shoots at anybody around it: both are OpenEmery extensions that scripts drive through
// `OEPolice` (docs/modding/openemery-api.md). The state is the server's own: it changes only
// through commands (cmd::SetPersonBehaviour, cmd::SetCrowd) and the tick, and scripts read it
// through the Simulation. Nothing of it is replicated: a view sees what it does (actions, shots).

#include "oe/sim/ids.hpp"
#include "oe/sim/vec.hpp"

#include <cstdint>
#include <map>
#include <vector>

namespace oe::sim {

// Legacy PersonBehaviour numbers of the gangster role (BEHAVIOUR_GANGSTER_*). The numbers of the
// roles overlap: a number means this only while the person's role is Gangster.
enum class GangsterBehaviour : std::int32_t {
    AttackAll = 0,        // shoots at everybody it sees who is not a gangster
    AttackSquad = 1,      // shoots at squad members it sees, walks into range
    GuardHostage = 2,     // stays at its post, shoots squad members that come near
    GuardPassage = 3,     // the same
    CivilArmed = 4,       // armed, behaves like a civilian (does not start a fight)
    CivilUnarmed = 5,     // unarmed, behaves like a civilian; flees among civilians when told to flee
    ThrowStones = 6,      // throws stones at squad members
    FistFight = 7,        // fights squad members with its fists
    AttackSquadSmart = 8, // shoots at squad members in its range, does not leave cover, backs off hurt
    ThrowMolotov = 9,     // throws molotovs at squad vehicles, else squad members
};
inline constexpr std::int32_t kBehaviourCivilianHostage = 2; // BEHAVIOUR_CIVILIAN_HOSTAGE

// How gangsters, crowds and active shooters behave (SimSetup::gangsters). Distances are world
// units, times seconds. The values were chosen reading a unit as 1 cm; how long a unit really is,
// is open (docs/assumptions.md). The original's numbers are not known: every value is a
// choice (docs/legacy/behaviour.md "Gangsters").
struct GangsterRules {
    // false: the behaviours are only stored, as before 2026-12-17 (scripts do everything).
    bool enabled = true;
    float scan_interval = 0.25f; // seconds between two looks of one gangster for a target
    // How far an attacking gangster sees (it needs a line of sight). Gunfights happen at any
    // distance it sees; this caps the search, for cost.
    float sight_range = 8000;
    float melee_range = 1500;   // FistFight, ThrowStones: how far they look for a squad member
    float molotov_range = 2500; // ThrowMolotov
    float guard_range = 2000;   // GuardHostage, GuardPassage: intruders within this of the post
    float guard_leash = 400;    // a guard farther than this from its post walks back
    float stone_interval = 10.5f;   // seconds between two stones of one thrower
    float molotov_interval = 20;
    float smart_backoff_health = 0.5f; // AttackSquadSmart backs off below this share of its health
    // An attacking gangster (one that has a target) makes civilians within its civils flee range
    // flee, unless a script switched that off (SetCivilsFleeing(false) or a range of 0).
    bool civils_flee_attackers = true;
    // Civilians within this of a shot (the shooter) flee from the shooter (0: off).
    float shot_panic_range = 2000;
    // Brawls (Crowd::brawl): how far a fist fighter looks for another member to hit.
    float brawl_range = 800;
    // Crowds: how much a member arrested or hurt by the squad raises the crowd's mood.
    float crowd_arrest_anger = 0.1f;
    float crowd_hurt_anger = 0.2f;
    float crowd_gather_radius = 300; // recruits walk to within this of the centre
    // The active shooter.
    float shooter_threat_range = 1200; // a squad member this near is shot before any civilian
    std::int32_t shooter_outnumbered = 3; // squad members it sees that make it give up or hold
    float shooter_surrender_health = 0.5f; // a shooter that surrenders does so below this share
    float shooter_hold_time = 45;      // seconds a cornered shooter holds its cover
    float shooter_roam_step = 1500;    // how far it walks on when it sees nobody
};

// What a rioter does (OEPolice::MakeRioter; cmd::CrowdOp::Rioter's count).
enum class RiotKind : std::uint8_t { Fists = 0, Stones = 1, Molotovs = 2, Gun = 3 };

// A group of people: a demonstration, a mob, a brawl (OEPolice::CreateCrowd).
struct Crowd {
    std::int32_t id = 0;
    ObjectId leader;
    std::vector<ObjectId> members; // sorted by id; the leader is one of them
    float mood = 0;      // 0 calm .. 1 rioting; scripts read it and decide
    float mood_rate = 0; // added per second (negative: it calms down)
    std::int32_t mood_step = 0; // the quarter of the mood last reported (event CrowdMood)
    // Idle civilians within this of the centre join (0: nobody does), up to recruit_max members.
    float recruit_radius = 0;
    std::int32_t recruit_max = 0;
    std::int8_t recruit_riot = -1;   // recruits riot as this RiotKind; -1: they only join
    bool brawl = false;              // fist fighters hit each other when no squad member is near
    float molotov_fire_chance = 1;   // a molotov of a member sets its target alight (0..1)
    float molotov_interval = 0;      // seconds between two molotovs of a member; 0: the rules'
};

// A crowd the free play director made for an EFPDemonstration, EFPRiotMob or EFPPunchFest
// (docs/sim.md "Gangsters and crowds"): what it does by itself.
struct FreeplayCrowd {
    enum class Kind : std::uint8_t { Demonstration, RiotMob, PunchFest };
    std::int32_t event = 0; // the ActiveFreeplayEvent's id
    std::int32_t crowd = 0;
    Kind kind = Kind::Demonstration;
    float rise = 0;           // mood per second while no squad member is near
    float calm = 0;           // mood per second it loses while one is
    bool escalated = false;   // the demonstration's molotov thrower has started
    bool formed = false;      // the crowd has had a second member: only then can it have ended
    double opened = 0;        // sim time the call came in
    float police_seconds = 0; // how long the police have been near (a demonstration goes home after CalmDownTime)
    std::uint32_t chant_sound = 0;
    float chant_cooldown = 0; // seconds until the next crowd chant
};

// A person that shoots at anybody around it (OEPolice::SetActiveShooter).
struct ActiveShooter {
    enum class State : std::uint8_t {
        Roaming,     // walks about and shoots whoever it sees
        Holding,     // cornered: took cover and shoots whoever comes into view
        Surrendered, // gave up: unarmed, waits for the arrest
    };
    ObjectId id;
    float radius = 3000;     // how far it looks for people
    float sight_angle = 0;   // degrees it sees ahead; 0: all round
    bool surrender = false;  // gives up when outnumbered or hurt; false: fights to the end
    State state = State::Roaming;
    std::uint64_t hold_until = 0;
    std::int32_t victims = 0; // people it brought down
};

// What the brain remembers of one gangster.
struct GangsterMemory {
    Vec3 post;            // GuardHostage, GuardPassage: where it guards
    bool has_post = false;
    std::uint64_t next_throw = 0;  // tick before which it throws nothing
    ObjectId last_target;          // its target at the last look (crowd anger, shooter victims)
    std::int8_t civils_fleeing = -1; // -1: no script said; 0 or 1: SetCivilsFleeing's value
    // A script (SetBehaviour) or the engine (rioters, free play) gave it its behaviour. Only
    // those act by themselves: a gangster nobody set is behaviour 0, ATTACKALL, and the base
    // missions place gangsters that wait for their script (**likely**; the original's default
    // is not known).
    bool behaviour_set = false;
    // The RiotKind MakeRioter gave it; -1: not a rioter (calmed, or given another behaviour).
    std::int8_t riot = -1;
    // It started a fight by itself (Simulation::engage): when it stops being a hostile gangster
    // (a script makes it a civilian or calm), that fight ends with it.
    bool engaged = false;
};

// The state of all of it (Simulation::npc()).
struct NpcState {
    std::map<std::uint32_t, GangsterMemory> memory; // by person id
    std::vector<Crowd> crowds;                      // sorted by id
    std::int32_t next_crowd = 1;
    std::vector<ActiveShooter> shooters;            // sorted by id
    std::vector<FreeplayCrowd> freeplay_crowds;

    const Crowd* crowd(std::int32_t id) const;
    Crowd* crowd(std::int32_t id);
    // The crowd the person belongs to; 0 none.
    std::int32_t crowd_of(ObjectId person) const;
    const ActiveShooter* shooter(ObjectId id) const;
    ActiveShooter* shooter(ObjectId id);
};

} // namespace oe::sim
