// Unit kind queries: Vehicle::IsPolice/IsAmbulance/IsFirefighter/IsThw/IsCivilCar and
// Person::IsDoctor/IsEngineer/IsFireFighterABC/IsPolarBear/GetGender/GetPersonType.
// Reads from sim::World / sim::Simulation unit prototypes (no state mutation).
#include "api/bridge.hpp"

#include "legacy_api.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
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
           u->person->animal_role == 12;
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

    // Person .e4p files do not carry TaskType; infer PersonType from prototype
    // squad_type, commands, resistances, and prototype path (likely).
    const std::string_view proto = s->world().prototype(slot);
    if (u->person->paramedic_team) {
        return PT_PARAMEDIC;
    }
    if (has_command(*u, "SendDog") || has_command(*u, "CallDog") || contains_ci(proto, "leaderrescuedog")) {
        return PT_LEADERRESCUEDOG;
    }
    if (has_command(*u, "Heal") || has_command(*u, "ICH_BIN_NA") || contains_ci(proto, "doctor")) {
        return PT_DOCTOR;
    }
    if (has_command(*u, "Repair") || contains_ci(proto, "engineer")) {
        return PT_ENGINEER;
    }
    if (has_command(*u, "Dive") || contains_ci(proto, "diver")) {
        return PT_DIVER;
    }
    if (has_command(*u, "Aim") || has_command(*u, "AimedShot") || contains_ci(proto, "sharpshooter")) {
        return PT_SHARPSHOOTER;
    }
    if (has_command(*u, "DrawWeapon") || has_command(*u, "Shoot") || contains_ci(proto, "shooter")) {
        return PT_SHOOTER;
    }
    if (has_command(*u, "Negotiate") || contains_ci(proto, "profiler")) {
        return PT_PSYCHOLOGIST;
    }
    if (has_command(*u, "ScoutHouse") || contains_ci(proto, "scout")) {
        return PT_SCOUT;
    }
    if (u->person->squad_type == 3 &&
        (has_command(*u, "Lift") || has_command(*u, "UnloadPerson") || has_command(*u, "GetPatient") ||
         has_command(*u, "ICH_BIN_RA") || contains_ci(proto, "paramedic"))) {
        return PT_PARAMEDIC;
    }
    if (u->person->squad_type == 2 &&
        (has_command(*u, "Arrest") || has_command(*u, "Halt") || has_command(*u, "Redirect") ||
         contains_ci(proto, "policeman"))) {
        return PT_POLICEMEN;
    }
    if (u->person->squad_type == 1) {
        const bool has_contam_res =
            u->person->resistance[5] > 0.0f || u->person->resistance[6] > 0.0f || u->person->resistance[7] > 0.0f;
        const bool has_hose_cmd = has_command(*u, "GetFirehose") || has_command(*u, "AttachFireHose");
        if (contains_ci(proto, "abc") ||
            (!has_hose_cmd && (has_command(*u, "Extinguish") || has_command(*u, "Cool")) && has_contam_res)) {
            return PT_FIREFIGHTER_ABC;
        }
        if (contains_ci(proto, "mask") || (has_hose_cmd && !has_command(*u, "PickUp") && !contains_ci(proto, "norm"))) {
            return PT_FIREFIGHTER_MASK;
        }
        if (has_command(*u, "Extinguish") || has_hose_cmd || has_command(*u, "Cool") ||
            contains_ci(proto, "firefighter")) {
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
