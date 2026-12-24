#pragma once
// Person data: what a prototype says about a person (role, squad, resistances) and the
// traits a map gives a placed person (health, injured, life, drains, gain).
//
// Format-free: the legacy codec fills them from the prototype (.e4p) and the map's
// person record (.e4m). Field mapping: docs/formats/e4p.md ("Person data") and
// docs/formats/e4m.md ("Person traits"); how the simulation uses them: docs/sim.md,
// "Casualties".

#include <array>
#include <cstdint>
#include <optional>
#include <string>

namespace oe::model {

// Why a person was hurt, numbered as the legacy InjuryReason (INJUREREASON_*).
// Resistances are indexed by it.
inline constexpr std::size_t kInjuryReasonCount = 8;

// What a prototype says about a person.
struct PersonPrototype {
    // Legacy PersonRole: 0 unknown, 1 civilian, 2 squad, 3 gangster, 4 drowning, 5 animal.
    std::int32_t role = 1;
    // Service of a squad member: 0 none, 1 fire, 2 police, 3 ambulance, 4 technical (likely).
    std::int32_t squad_type = 0;
    std::int32_t gender = 0;      // 0 to 3; meaning unknown (1 on female doctors)
    std::int32_t animal_role = 0; // 0 none; animals 1 to 13 (13 the dog)
    // Resistance per injury reason (prototype <Resistance><Type index value>).
    std::array<float, kInjuryReasonCount> resistance{};
    bool paramedic_team = false; // two carriers with a stretcher (the paramedics)
    bool rescue_dog = false;     // the rescue dog of the ambulance service
    // OpenEmery: a ballistic vest, the share of a torso hit's damage it stops (0..1; 0 none).
    // Prototype attribute `OEVest` (docs/formats/e4p.md "Person data").
    float vest = 0;

    bool operator==(const PersonPrototype&) const = default;
};

// The traits a map gives a placed person (the editor's person traits).
struct PersonTraits {
    float health = 1000;          // 0 while injured
    float life = 1000;            // the injured's life: it drains while injured
    bool injured = false;
    std::int32_t injury_reason = 0; // InjuryReason
    float injured_life_drain = 2;      // life per second while injured
    float contamination_life_drain = 2; // standing health damage per second before resistance
    float medical_life_gain = 10;      // life per second while treated
    std::array<float, kInjuryReasonCount> resistance{};
    bool blood_puddle = false; // likely: the injured lies in a puddle of blood
    std::uint8_t role = 0;      // placed override, 0 keeps the prototype role
    std::int8_t behaviour = -1; // initial behaviour for that role, -1 keeps the default
    // Words whose meaning is unknown (offsets 0 and 4 of the record, injured bit removed).
    std::uint32_t flags = 0, state = 0;

    // Absent selects the map default. An explicit empty name disables replies.
    std::optional<std::string> message_group{};

    bool operator==(const PersonTraits&) const = default;
};

} // namespace oe::model
