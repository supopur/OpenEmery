#pragma once
// Persons: health, injuries, life, treatment, carrying (docs/sim.md, "Casualties").
//
// A person has health. Damage (fire, shots, scripts) takes health; at 0 the person is
// injured: it lies down and its life drains (InjuredLifeDrain per second).
// Contamination damages standing people. Treatment adds MedicalLifeGain per second
// instead; once life is full again the person is stable and drains no more. A patient a
// treatment has helped is tended: it drains no more when the treatment stops. At zero life
// the casualty enters coma, then dies when the revival reserve runs out.
//
// The state lives here, sorted by id; the Simulation changes it for commands and runs
// the actions (Heal, Lift, UnloadPerson) that use it.

#include "oe/model/person.hpp"
#include "oe/sim/damage_event.hpp"
#include "oe/sim/ids.hpp"
#include "oe/sim/vec.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace oe::sim {

class World;
class FireSystem;

// Legacy InjuryReason values.
enum class InjuryReason : std::uint8_t {
    Unknown = 0,
    Fire = 1,
    Shot = 2,
    Energy = 3,
    Drown = 4,
    ContamAtomic = 5,
    ContamChemical = 6,
    ContamBiological = 7,
};
inline constexpr std::uint8_t kInjuryReasonCount = 8;
std::string_view injury_reason_name(InjuryReason r);

// Legacy PersonRole values.
enum class PersonRole : std::uint8_t {
    Unknown = 0,
    Civilian = 1,
    Squad = 2,
    Gangster = 3,
    Drowning = 4,
    Animal = 5,
};
inline constexpr std::uint8_t kPersonRoleCount = 6;

// Contamination kinds, as bits (legacy ContaminationType 0, 1, 2 shifted).
enum Contamination : std::uint8_t {
    kContamAtomic = 1u << 0,
    kContamChemical = 1u << 1,
    kContamBiological = 1u << 2,
};

// A value cmd::SetPersonValue changes.
enum class PersonValue : std::uint8_t {
    Health,
    MaxHealth,
    Life,     // assignment alone never injures a standing person
    MaxLife,
    InjuredLifeDrain,
    ContaminationLifeDrain,
    MedicalLifeGain,
    Role,       // a PersonRole number
    Classified, // 0 or 1 (triage done)
    BloodPuddle,      // 0 or 1 (lies in a blood puddle)
    UpgradeLevel,     // whole number (legacy SetUpgradeLevel)
    AutoHealDistance, // distance within which the person treats casualties on its own
    GangsterSymbolDisabled, // 0 or 1 (Person::SetDisableGangsterSymbol)
    Bleeding,         // health per second it bleeds; 0 stops it
    Vest,             // ballistic vest protection 0..1 (OEPolice::SetVest); 0: none
    LongGun,          // which long gun EQUIP_RIFLE is: a LongGun number (OEPolice::SetLongGun)
    Revive, // the injury is over: stands up with full life; the dead stay dead
};
inline constexpr std::uint8_t kPersonValueCount = 16;

// Which long gun a person's EQUIP_RIFLE is (OEPolice::SetLongGun): an assault rifle (G36) or a
// submachine gun (MP5). Both draw the same rifle model; they shoot and sound differently.
// Rifle: a marksman's rifle, aimed kneeling. Smg (MP5) and Carbine (G36): light guns, aimed standing;
// the carbine's shots are the rifle's.
enum class LongGun : std::uint8_t { Rifle = 0, Smg = 1, Carbine = 2 };

// How hits wound a person (from CombatRules; Simulation sets them).
struct WoundRules {
    float bleed_life_factor = 0.5f; // the injured lose this share of their bleeding as life
    float max_bleeding = 40;        // health per second
    float vest_protection = 0.85f;  // of a vest a squad police prototype wears (see vest_resistance)
    float vest_resistance = 100;    // Shot resistance from which a squad police prototype is vested
    float revival_reserve = 30; // life below zero before death
    float coma_drain = 1;       // life per second in coma, whatever the injury drained
    float treatment_delay = 3.5f; // seconds of treatment before it helps
};

struct PersonState {
    ObjectId id;
    float health = 1000, max_health = 1000;
    float life = 1000, max_life = 1000;
    float injured_drain = 2;      // life per second while injured and unstable
    float contamination_drain = 2; // health damage per second before per-hit resistance
    float medical_gain = 10;      // life per second while treated
    std::array<float, kInjuryReasonCount> resistance{};
    InjuryReason reason = InjuryReason::Unknown;
    PersonRole role = PersonRole::Civilian;
    std::uint8_t contamination = 0; // Contamination bits
    bool injured = false;
    bool dead = false;
    bool classified = false; // triage done (a treatment started, or a script said so)
    bool gangster_symbol_disabled = false; // no gangster marker over the person (scripts set it)
    bool stable = false;     // treated until life was full: drains no more
    bool tended = false;     // a real treatment helped since the injury: no drain while unattended
    float dying = 0;         // remaining life reserve at or below zero; 0 otherwise
    bool keep_alive = false; // the current treatment only holds life (PushActionHeal's flag)
    bool paramedic_team = false, rescue_dog = false; // from the prototype
    bool blood_puddle = false;     // set when it goes down from a shot or bleeding (or by a script)
    float bleeding = 0;            // health per second lost to a wound (life while injured); 0: none
    float vest = 0;                // ballistic vest: share of a torso hit's damage it stops (0..1)
    bool vest_from_resistance = false; // the vest is the prototype's Shot resistance: not both
    LongGun long_gun = LongGun::Rifle; // what EQUIP_RIFLE is for this person
    int upgrade_level = 0;          // legacy SetUpgradeLevel (scripts' own progression, no engine effect)
    float auto_heal_distance = 0; // zero disables automatic care
    std::uint32_t idle_ticks = 0; // server only, until the next search
    std::uint64_t treatment_start = 0; // first tick of uninterrupted care, server only
    ObjectId healer;               // who treated it last
    std::uint64_t treated_tick = 0; // 1 + the tick it was last treated in; 0: never
    std::uint8_t lod_period = 1;    // ticks between its updates: its LOD tier (docs/sim.md "Simulation LOD")
    ObjectId carried_by;           // who carries it
    ObjectId carrying;             // whom it carries
    ObjectId led_by;               // the officer holding it (arrest or link); it copies the officer
    ObjectId leading;              // whom it holds
    bool arrested = false;         // arrested and not released yet (also while sitting in a car)
    // Arrests and fights (arrest.hpp; docs/sim.md "Arrests and fights").
    ObjectId arrest_by;            // the officer taking hold of it now (the arrest clip): it stands still
    float resist_chance = 0;       // how likely it resists an arrest (OEPolice); 0: never
    std::uint8_t resist_modes = 0; // ArrestResist bits it picks from; 0: all
    std::uint8_t next_outcome = 0; // ArrestOutcome forced on its next arrest; 0: roll
    float gave_up = 0;             // seconds it still stands with its hands up (lost a fight)
    ObjectId beaten_by;            // who it gave up to
    float fire_condition = 1;      // last life share the fire system reported (fire damage)

    // Behaviour (docs/sim.md, "Behaviour and fleeing"; scripts set it).
    std::int32_t squad_type = 0;   // from the prototype: 0 none, 1 fire, 2 police, 3 rescue, 4 technical
    std::int32_t behaviour = 0;    // legacy PersonBehaviour number (what it means depends on the role)
    bool fleeing = false;          // runs from `flee_from` until it is `flee_range` away
    bool hunted = false;           // bailed out of a getaway: runs from player units while any is near
    std::uint64_t alert_until = 0; // runs, not walks, until this tick (BehaviourRules alert running)
    bool flee_panic = false;       // second argument of SetFleeing (meaning unknown; stored)
    bool flee_on_path = false;     // the current flight follows the escape path
    bool never_resort = false;     // does not go back to its standard path after calming down
    bool resorting = false;        // walking back to its standard path
    bool civils_fleeing = false;   // civilians within civils_flee_range run from this person
    float civils_flee_range = 1500;
    Vec3 flee_from;
    float flee_range = 0;
    std::uint8_t flee_tries = 0;
    std::uint64_t flee_retry = 0;  // tick before which no new flight is started
    std::string escape_path;       // map path name (as scripts give it); empty: none
    std::optional<std::string> message_group{};
    bool can_be_asked = false;
    std::string standard_path;

    // Rescue dogs keep their squad role and normal injury drain.
    bool animal_casualty() const { return role == PersonRole::Animal || rescue_dog; }
    bool wounded_squad() const { return role == PersonRole::Squad && !injured && health < max_health; }
    bool drowning() const { return role == PersonRole::Drowning && !dead; }
    // Direct life assignment leaves the state alone until the injury update.
    bool in_coma = false;
    bool comatose() const { return injured && !dead && in_coma; }
};

namespace event {
// A person's health reached 0: it lies injured and its life drains.
struct PersonInjured {
    ObjectId object;
    InjuryReason reason = InjuryReason::Unknown;
};
// A person died.
struct PersonDied {
    ObjectId object;
    InjuryReason reason = InjuryReason::Unknown;
};
// A treatment brought a person back to full life (injured) or health (wounded squad).
struct PersonTreated {
    ObjectId object;
    ObjectId by;
};
} // namespace event

using PersonEvent = std::variant<event::PersonInjured, event::PersonDied, event::PersonTreated, event::DamageDone>;

class PersonSystem {
  public:
    // Adds a person; `prototype` and `traits` may be null (defaults).
    void add(ObjectId id, const model::PersonPrototype* prototype, const model::PersonTraits* traits,
             bool squad);
    // The person is now of another prototype: its role and squad data; health stays.
    void change_prototype(ObjectId id, const model::PersonPrototype& prototype);
    PersonState* find(ObjectId id);
    const PersonState* find(ObjectId id) const;
    const std::vector<PersonState>& all() const { return persons_; }
    std::vector<PersonState>& all() { return persons_; }
    std::vector<PersonState>& all_mutable() { return persons_; }

    void set_rules(const WoundRules& rules) { rules_ = rules; }
    const WoundRules& rules() const { return rules_; }
    // Whether lost health is noted (event::DamageDone), and who is doing the damage now.
    void set_damage_report(bool on) { report_ = on; }
    DamageSource& damage_source() { return source_; }
    // Hooks (hooks.hpp): how much health or life may be taken, and whether a person may collapse.
    using CollapseGate = std::function<bool(ObjectId, std::uint8_t reason)>;
    void set_damage_gate(DamageGate gate) { damage_gate_ = std::move(gate); }
    void set_collapse_gate(CollapseGate gate) { collapse_gate_ = std::move(gate); }
    // Matching resistance absorbs a fixed amount per hit. At zero health the person is injured.
    void hurt(ObjectId id, InjuryReason reason, float amount, std::vector<PersonEvent>& events);
    // A gunshot wound: hurt(Shot) and `bleed` more health per second of bleeding, both lessened
    // by the Shot resistance. The injured take no health but bleed.
    void wound(ObjectId id, float amount, float bleed, std::vector<PersonEvent>& events);
    // Injured now (health 0), life as it is. Nothing if already injured.
    void injure(ObjectId id, InjuryReason reason, std::vector<PersonEvent>& events);
    void kill(ObjectId id, InjuryReason reason, std::vector<PersonEvent>& events);
    void heal(ObjectId id, float amount, std::vector<PersonEvent>& events);
    void set_value(ObjectId id, PersonValue what, float value);
    void contaminate(ObjectId id, std::uint8_t bits, bool on);
    // Sets the resistance against one injury reason (legacy Person::SetResistance).
    void set_resistance(ObjectId id, InjuryReason reason, float value);

    // True while someone treats the person: it was treated in the tick before `tick`
    // (Simulation::tick_count() between ticks) or in it.
    bool being_treated(const PersonState& p, std::uint64_t tick) const {
        return p.treated_tick != 0 && p.treated_tick >= tick;
    }
    // Marks a treatment in this tick (the Heal action, every tick it treats); it stops bleeding.
    void treat(PersonState& p, ObjectId by, bool keep_alive, std::uint64_t tick);

    // One tick: fire damage becomes health loss (and fire collapse an injury), bleeding takes
    // health (life while injured), life drains or grows, the dead die. Persons that no longer
    // exist are dropped.
    void update(const World& world, const FireSystem& fire, std::uint64_t tick, float dt,
                std::vector<PersonEvent>& events);

  private:
    void set_dead(PersonState& p, InjuryReason reason, std::vector<PersonEvent>& events);
    void bring_down(PersonState& p, InjuryReason reason, std::vector<PersonEvent>& events);
    // bring_down() unless a hook keeps the person standing, with a small rest of health.
    void collapse(PersonState& p, InjuryReason reason, std::vector<PersonEvent>& events);
    bool may_collapse(PersonState& p, InjuryReason reason);
    void take_health(ObjectId id, InjuryReason reason, float amount, bool ask,
                     std::vector<PersonEvent>& events);
    DamageGate damage_gate_;
    CollapseGate collapse_gate_;
    void note_damage(ObjectId id, InjuryReason reason, float lost, const DamageSource& source,
                     std::vector<PersonEvent>& events) const;
    // Vest of a prototype: its own (OpenEmery), else one from a squad police Shot resistance.
    void take_vest(PersonState& p, const model::PersonPrototype& prototype) const;
    std::vector<PersonState> persons_; // sorted by id
    WoundRules rules_;
    DamageSource source_;
    bool report_ = false;
};

} // namespace oe::sim
