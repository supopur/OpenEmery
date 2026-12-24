// Unit kind queries: Vehicle::IsPolice/IsAmbulance/IsFirefighter/IsThw/IsCivilCar and
// Person::IsDoctor/IsEngineer/IsFireFighterABC/IsPolarBear/GetGender/GetPersonType.
// Reads from sim::World / sim::Simulation unit prototypes (no state mutation).
#include "api/bridge.hpp"

#include "legacy_api.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>

namespace oe::legacy_api {
namespace {

const model::UnitPrototype* vehicle_unit(const Actor& a) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(a);
    if (!s || !id) {
        return nullptr;
    }
    const std::uint32_t slot = s->world().slot(id);
    if (slot == sim::World::kNoSlot || s->world().kind(slot) != sim::ObjectKind::Vehicle) {
        return nullptr;
    }
    return s->unit(id);
}

const model::UnitPrototype* person_unit(const Actor& a, sim::Simulation*& s_out, sim::ObjectId& id_out,
                                        std::uint32_t& slot_out) {
    s_out = bridge::simulation();
    id_out = bridge::as_object(a);
    if (!s_out || !id_out) {
        return nullptr;
    }
    slot_out = s_out->world().slot(id_out);
    if (slot_out == sim::World::kNoSlot || s_out->world().kind(slot_out) != sim::ObjectKind::Person) {
        return nullptr;
    }
    return s_out->unit(id_out);
}

bool contains_ci(std::string_view haystack, std::string_view needle) {
    if (needle.empty() || haystack.size() < needle.size()) {
        return false;
    }
    const auto lower = [](unsigned char c) { return static_cast<char>(std::tolower(c)); };
    auto it = std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end(),
                          [&](char a, char b) { return lower(static_cast<unsigned char>(a)) == lower(static_cast<unsigned char>(b)); });
    return it != haystack.end();
}

bool has_command(const model::UnitPrototype& u, std::string_view cmd) {
    return std::any_of(u.commands.begin(), u.commands.end(),
                       [&](const std::string& c) { return bridge::equal_ci(c, cmd); });
}

// The person has one of these commands.
bool has_any(const model::UnitPrototype& u, std::initializer_list<std::string_view> commands) {
    return std::any_of(commands.begin(), commands.end(),
                       [&](std::string_view c) { return has_command(u, c); });
}

// What compat.toml [lists] adds for a person type, beyond the original's command names:
// person_<type>_commands (commands that give it) and person_<type>_prototypes (parts of
// prototype paths that do, for prototypes whose commands leave the type open).
bool listed(const model::CompatRules& compat, const model::UnitPrototype& u, std::string_view prototype,
            std::string_view type) {
    const std::string key = "person_" + std::string(type);
    const auto any = [&](const char* suffix, const auto& matches) {
        const auto it = compat.lists.find(key + suffix);
        return it != compat.lists.end() && std::any_of(it->second.begin(), it->second.end(), matches);
    };
    return any("_commands", [&](const std::string& c) { return has_command(u, c); }) ||
           any("_prototypes", [&](const std::string& part) { return contains_ci(prototype, part); });
}

bool is_thw_type(VehicleType vt) {
    return vt == VT_THW_FGRR_BKF || vt == VT_THW_FGRB_BLF || vt == VT_THW_FGRI_EKW ||
           vt == VT_THW_FGRR_RL || vt == VT_THW_FGRR_TRL || vt == VT_THW_FGRT_BH;
}

bool is_firefighter_type(VehicleType vt) {
    return (vt >= VT_FIREFIGHTERS_ASF && vt <= VT_FIREFIGHTERS_TFMB) || vt == VT_FIREFIGHTERS_GTF;
}

bool is_police_type(VehicleType vt) {
    return (vt >= VT_POLICE_SW && vt <= VT_POLICE_GETAWAY) || vt == VT_POLICE_GTW;
}

bool is_ambulance_type(VehicleType vt) {
    return (vt >= VT_AMBULANCE_ITW && vt <= VT_AMBULANCE_RTW) || vt == VT_AMBULANCE_TRANSEVAC;
}

} // namespace

// --- Vehicle -----------------------------------------------------------------

bool Vehicle::IsFirefighter() const {
    const model::UnitPrototype* u = vehicle_unit(*this);
    return u && is_firefighter_type(static_cast<VehicleType>(u->type));
}

bool Vehicle::IsAmbulance() const {
    const model::UnitPrototype* u = vehicle_unit(*this);
    return u && is_ambulance_type(static_cast<VehicleType>(u->type));
}

bool Vehicle::IsThw() const {
    const model::UnitPrototype* u = vehicle_unit(*this);
    return u && is_thw_type(static_cast<VehicleType>(u->type));
}

bool Vehicle::IsPolice() const {
    const model::UnitPrototype* u = vehicle_unit(*this);
    return u && is_police_type(static_cast<VehicleType>(u->type));
}

bool Vehicle::IsCivilCar() const {
    const model::UnitPrototype* u = vehicle_unit(*this);
    if (!u) {
        return false;
    }
    const auto vt = static_cast<VehicleType>(u->type);
    return vt == VT_NOSQUAD || (vt >= VT_TAXI && vt <= VT_TV_HELI);
}

// --- Person ------------------------------------------------------------------

PersonGender Person::GetGender() const {
    sim::Simulation* s = nullptr;
    sim::ObjectId id;
    std::uint32_t slot = sim::World::kNoSlot;
    const model::UnitPrototype* u = person_unit(*this, s, id, slot);
    if (!u || !u->person) {
        return GENDER_MALE;
    }
    const std::int32_t g = u->person->gender;
    return g >= 0 && g <= 3 ? static_cast<PersonGender>(g) : GENDER_MALE;
}

bool Person::IsPolarBear() const {
    sim::Simulation* s = nullptr;
    sim::ObjectId id;
    std::uint32_t slot = sim::World::kNoSlot;
    const model::UnitPrototype* u = person_unit(*this, s, id, slot);
    if (!u || !u->person) {
        return false;
    }
    // Base game bear01.e4p has Role=5 (Animal) and AnimalRole=12 (likely).
    return u->person->role == static_cast<std::int32_t>(sim::PersonRole::Animal) &&
           u->person->animal_role == BEHAVIOUR_ANIMAL_POLARBEAR;
}

PersonType Person::GetPersonType() const {
    sim::Simulation* s = nullptr;
    sim::ObjectId id;
    std::uint32_t slot = sim::World::kNoSlot;
    const model::UnitPrototype* u = person_unit(*this, s, id, slot);
    if (!u || !u->person) {
        return PT_NOSQUAD;
    }

    const sim::PersonState* ps = s->persons().find(id);
    const sim::PersonRole role = ps ? ps->role : static_cast<sim::PersonRole>(u->person->role);
    if (role != sim::PersonRole::Squad) {
        return PT_NOSQUAD;
    }

    if (u->type >= static_cast<std::int32_t>(PT_ENGINEER) &&
        u->type <= static_cast<std::int32_t>(PT_LEADERRESCUEDOG)) {
        return static_cast<PersonType>(u->type);
    }

    // Person .e4p files do not carry TaskType; infer PersonType from the squad,
    // the commands and the resistances (likely), and from compat.toml's lists.
    const std::string_view proto = s->world().prototype(slot);
    const auto marked = [&](std::string_view type) { return listed(s->compat_rules(), *u, proto, type); };
    if (u->person->paramedic_team) {
        return PT_PARAMEDIC;
    }
    if (has_any(*u, {"SendDog", "CallDog"}) || marked("leader_rescue_dog")) {
        return PT_LEADERRESCUEDOG;
    }
    if (has_any(*u, {"Heal"}) || marked("doctor")) {
        return PT_DOCTOR;
    }
    if (has_any(*u, {"Repair"}) || marked("engineer")) {
        return PT_ENGINEER;
    }
    if (has_any(*u, {"Dive"}) || marked("diver")) {
        return PT_DIVER;
    }
    if (has_any(*u, {"Aim", "AimedShot"}) || marked("sharpshooter")) {
        return PT_SHARPSHOOTER;
    }
    if (has_any(*u, {"DrawWeapon", "Shoot"}) || marked("shooter")) {
        return PT_SHOOTER;
    }
    if (has_any(*u, {"Negotiate"}) || marked("psychologist")) {
        return PT_PSYCHOLOGIST;
    }
    if (has_any(*u, {"ScoutHouse"}) || marked("scout")) {
        return PT_SCOUT;
    }
    // The squad services are numbered as their squad behaviours.
    const std::int32_t squad = u->person->squad_type;
    if (squad == BEHAVIOUR_SQUAD_RESCUE &&
        (has_any(*u, {"Lift", "UnloadPerson", "GetPatient"}) || marked("paramedic"))) {
        return PT_PARAMEDIC;
    }
    if (squad == BEHAVIOUR_SQUAD_POLICE && (has_any(*u, {"Arrest", "Halt", "Redirect"}) || marked("police"))) {
        return PT_POLICEMEN;
    }
    if (squad == BEHAVIOUR_SQUAD_FIREFIGHTER) {
        const auto& resistance = u->person->resistance;
        const bool has_contam_res = resistance[INJUREREASON_CONTAM_ATOM] > 0.0f ||
                                    resistance[INJUREREASON_CONTAM_CHEM] > 0.0f ||
                                    resistance[INJUREREASON_CONTAM_BIO] > 0.0f;
        const bool has_hose_cmd = has_any(*u, {"GetFirehose", "AttachFireHose"});
        const bool extinguishes = has_any(*u, {"Extinguish", "Cool"});
        if (marked("firefighter_abc") || (!has_hose_cmd && extinguishes && has_contam_res)) {
            return PT_FIREFIGHTER_ABC;
        }
        if (marked("firefighter_mask") ||
            (has_hose_cmd && !has_command(*u, "PickUp") && !marked("firefighter_normal"))) {
            return PT_FIREFIGHTER_MASK;
        }
        if (extinguishes || has_hose_cmd || marked("firefighter_normal")) {
            return PT_FIREFIGHTER_NORMAL;
        }
    }
    return PT_UNKNOWN;
}

bool Person::IsDoctor() const {
    return GetPersonType() == PT_DOCTOR;
}

bool Person::IsEngineer() const {
    return GetPersonType() == PT_ENGINEER;
}

bool Person::IsFireFighterABC() const {
    return GetPersonType() == PT_FIREFIGHTER_ABC;
}

} // namespace oe::legacy_api
