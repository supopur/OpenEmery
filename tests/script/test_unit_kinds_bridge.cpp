// Vehicle and person kind queries through the legacy script API against a bound
// oe::sim::Simulation: Vehicle::IsPolice/IsAmbulance/IsFirefighter/IsThw/IsCivilCar
// and Person::IsDoctor/IsEngineer/IsFireFighterABC/IsPolarBear/GetGender/GetPersonType.
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdint>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

SimSetup make_setup() {
    SimSetup s;

    auto add_vehicle = [&](const char* proto, std::int32_t vt) {
        model::UnitPrototype u;
        u.type = vt;
        s.units[proto] = u;
        s.vehicle_sizes[proto] = {300, 120};
    };
    add_vehicle("v_tlf.e4p", 8);       // VT_FIREFIGHTERS_TLF
    add_vehicle("v_gtf.e4p", 200);     // VT_FIREFIGHTERS_GTF
    add_vehicle("v_stw.e4p", 17);      // VT_POLICE_STW
    add_vehicle("v_gtw.e4p", 300);     // VT_POLICE_GTW
    add_vehicle("v_rtw.e4p", 24);      // VT_AMBULANCE_RTW
    add_vehicle("v_transevac.e4p", 400); // VT_AMBULANCE_TRANSEVAC
    add_vehicle("v_bkf.e4p", 1);       // VT_THW_FGRR_BKF
    add_vehicle("v_dozer.e4p", 100);   // VT_THW_FGRR_RL
    add_vehicle("v_civil.e4p", 0);     // VT_NOSQUAD
    add_vehicle("v_taxi.e4p", 25);     // VT_TAXI
    add_vehicle("v_tvheli.e4p", 29);   // VT_TV_HELI

    auto add_person = [&](const char* proto, std::int32_t role, std::int32_t squad, std::int32_t gender,
                          std::vector<std::string> cmds, bool paramedic_team = false, std::int32_t animal_role = 0) {
        model::UnitPrototype u;
        u.commands = std::move(cmds);
        model::PersonPrototype p;
        p.role = role;
        p.squad_type = squad;
        p.gender = gender;
        p.paramedic_team = paramedic_team;
        p.animal_role = animal_role;
        u.person = p;
        s.units[proto] = std::move(u);
    };

    add_person("p_doc.e4p", 2, 3, 1, {"MoveTo", "Heal", "EnterCar"});
    add_person("p_eng.e4p", 2, 4, 0, {"MoveTo", "Repair", "Use"});
    add_person("p_abc.e4p", 2, 1, 0, {"MoveTo", "Extinguish", "Cool"});
    s.units["p_abc.e4p"].person->resistance[5] = 1.0f; // atomic contamination
    add_person("p_mask.e4p", 2, 1, 0, {"MoveTo", "GetFirehose", "Extinguish"});
    add_person("p_norm.e4p", 2, 1, 0, {"MoveTo", "GetFirehose", "Extinguish", "PickUp"});
    add_person("p_diver.e4p", 2, 1, 0, {"MoveTo", "Dive", "Lift"});
    add_person("p_cop.e4p", 2, 2, 0, {"MoveTo", "Arrest", "Halt"});
    add_person("p_shooter.e4p", 2, 2, 0, {"MoveTo", "DrawWeapon", "Shoot"});
    add_person("p_sniper.e4p", 2, 2, 0, {"MoveTo", "Aim", "AimedShot"});
    add_person("p_psych.e4p", 2, 2, 0, {"MoveTo", "Negotiate"});
    add_person("p_scout.e4p", 2, 2, 0, {"MoveTo", "ScoutHouse"});
    add_person("p_para.e4p", 2, 3, 0, {"MoveTo", "Lift", "UnloadPerson"}, true);
    add_person("p_dogleader.e4p", 2, 3, 0, {"MoveTo", "SendDog", "CallDog"});
    add_person("p_child.e4p", 1, 0, 2, {});
    add_person("p_bear.e4p", 5, 0, 3, {}, false, 12);
    // Types that only compat.toml's lists give; a name alone gives none.
    add_person("p_marked.e4p", 2, 2, 0, {"MoveTo", "MarkedScout"});
    add_person("p_by_path.e4p", 2, 2, 0, {"MoveTo"});
    add_person("p_profiler_unlisted.e4p", 2, 2, 0, {"MoveTo"});
    s.compat.lists["person_scout_commands"] = {"markedscout"};
    s.compat.lists["person_psychologist_prototypes"] = {"BY_PATH"};

    return s;
}

void spawn(Simulation& sim, ObjectKind kind, const char* proto, const char* name) {
    sim.execute(cmd::Spawn{kind, proto, name, {100, 100, 0}, 0, PlayerId{1}});
}

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

const char* kScript = R"(
int TestVehicles()
{
    GameObjectList l_tlf("v_tlf");
    Vehicle tlf(l_tlf.GetObject(0));
    if (!tlf.IsFirefighter() || tlf.IsPolice() || tlf.IsAmbulance() || tlf.IsThw() || tlf.IsCivilCar())
        return -1;

    GameObjectList l_gtf("v_gtf");
    Vehicle gtf(l_gtf.GetObject(0));
    if (!gtf.IsFirefighter() || gtf.IsCivilCar())
        return -2;

    GameObjectList l_stw("v_stw");
    Vehicle stw(l_stw.GetObject(0));
    if (!stw.IsPolice() || stw.IsFirefighter() || stw.IsAmbulance() || stw.IsThw() || stw.IsCivilCar())
        return -3;

    GameObjectList l_gtw("v_gtw");
    Vehicle gtw(l_gtw.GetObject(0));
    if (!gtw.IsPolice() || gtw.IsCivilCar())
        return -4;

    GameObjectList l_rtw("v_rtw");
    Vehicle rtw(l_rtw.GetObject(0));
    if (!rtw.IsAmbulance() || rtw.IsPolice() || rtw.IsFirefighter() || rtw.IsThw() || rtw.IsCivilCar())
        return -5;

    GameObjectList l_te("v_transevac");
    Vehicle te(l_te.GetObject(0));
    if (!te.IsAmbulance() || te.IsCivilCar())
        return -6;

    GameObjectList l_bkf("v_bkf");
    Vehicle bkf(l_bkf.GetObject(0));
    if (!bkf.IsThw() || bkf.IsPolice() || bkf.IsFirefighter() || bkf.IsAmbulance() || bkf.IsCivilCar())
        return -7;

    GameObjectList l_doz("v_dozer");
    Vehicle doz(l_doz.GetObject(0));
    if (!doz.IsThw() || doz.IsCivilCar())
        return -8;

    GameObjectList l_civ("v_civil");
    Vehicle civ(l_civ.GetObject(0));
    if (!civ.IsCivilCar() || civ.IsFirefighter() || civ.IsPolice() || civ.IsAmbulance() || civ.IsThw())
        return -9;

    GameObjectList l_tax("v_taxi");
    Vehicle tax(l_tax.GetObject(0));
    if (!tax.IsCivilCar() || tax.IsPolice())
        return -10;

    GameObjectList l_hel("v_tvheli");
    Vehicle hel(l_hel.GetObject(0));
    if (!hel.IsCivilCar() || hel.IsAmbulance())
        return -11;

    Vehicle empty;
    if (!empty.IsCivilCar() || empty.IsFirefighter() || empty.IsPolice() || empty.IsAmbulance() || empty.IsThw())
        return -12;

    return 1;
}

int TestVehicleRoleChanges()
{
    GameObjectList cars("v_stw");
    Vehicle car(cars.GetObject(0));
    car.SetVehicleRole(VT_POLICE_GETAWAY);
    if (!car.IsPolice() || !cars.ContainsSquad() || cars.ContainsPoliceSquad()) return -1;
    car.SetVehicleRole(VT_GANGSTER_GETAWAY);
    if (car.IsPolice() || !car.IsCivilCar() || cars.ContainsPoliceSquad()) return -2;
    if (cars.ContainsSquad() || cars.ContainsNonSquad()) return -3;
    car.SetVehicleRole(VT_FIREFIGHTERS_ASF);
    if (!car.IsThw() || car.IsFirefighter() || !cars.ContainsSquad()) return -4;
    car.SetVehicleRole(VT_FIREFIGHTERS_DEKONP);
    if (car.IsThw() || !car.IsFirefighter()) return -5;
    car.SetVehicleRole(VT_AMBULANCE_ITW);
    if (!car.IsAmbulance() || car.IsFirefighter()) return -6;
    car.SetVehicleRole(VT_POLICE_SW);
    if (car.IsAmbulance() || !car.IsPolice() || !cars.ContainsPoliceSquad()) return -7;
    return 1;
}

int TestPersons()
{
    GameObjectList l_doc("p_doc");
    Person doc(l_doc.GetObject(0));
    if (!doc.IsDoctor() || doc.IsEngineer() || doc.IsFireFighterABC() || doc.IsPolarBear())
        return -1;
    PersonList doctors = Game::GetDoctors();
    PersonList firefighters = Game::GetFirefighters();
    PersonList paramedics = Game::GetParamedics();
    if (doctors.GetNumPersons() != 1 || firefighters.GetNumPersons() != 3 || paramedics.GetNumPersons() != 1)
        return -90;
    if (doc.GetPersonType() != PT_DOCTOR || doc.GetGender() != GENDER_FEMALE)
        return -2;

    GameObjectList l_eng("p_eng");
    Person eng(l_eng.GetObject(0));
    if (!eng.IsEngineer() || eng.IsDoctor() || eng.GetPersonType() != PT_ENGINEER || eng.GetGender() != GENDER_MALE)
        return -3;

    GameObjectList l_abc("p_abc");
    Person abc(l_abc.GetObject(0));
    if (!abc.IsFireFighterABC() || abc.GetPersonType() != PT_FIREFIGHTER_ABC)
        return -4;

    GameObjectList l_mask("p_mask");
    Person mask(l_mask.GetObject(0));
    if (mask.GetPersonType() != PT_FIREFIGHTER_MASK || mask.IsFireFighterABC())
        return -5;

    GameObjectList l_norm("p_norm");
    Person norm(l_norm.GetObject(0));
    if (norm.GetPersonType() != PT_FIREFIGHTER_NORMAL)
        return -6;

    GameObjectList l_div("p_diver");
    if (Person(l_div.GetObject(0)).GetPersonType() != PT_DIVER)
        return -7;

    GameObjectList l_cop("p_cop");
    if (Person(l_cop.GetObject(0)).GetPersonType() != PT_POLICEMEN)
        return -8;

    GameObjectList l_sho("p_shooter");
    if (Person(l_sho.GetObject(0)).GetPersonType() != PT_SHOOTER)
        return -9;

    GameObjectList l_sni("p_sniper");
    if (Person(l_sni.GetObject(0)).GetPersonType() != PT_SHARPSHOOTER)
        return -10;

    GameObjectList l_psy("p_psych");
    if (Person(l_psy.GetObject(0)).GetPersonType() != PT_PSYCHOLOGIST)
        return -11;

    GameObjectList l_sco("p_scout");
    if (Person(l_sco.GetObject(0)).GetPersonType() != PT_SCOUT)
        return -12;

    GameObjectList l_par("p_para");
    if (Person(l_par.GetObject(0)).GetPersonType() != PT_PARAMEDIC)
        return -13;

    GameObjectList l_dog("p_dogleader");
    if (Person(l_dog.GetObject(0)).GetPersonType() != PT_LEADERRESCUEDOG)
        return -14;

    GameObjectList l_chi("p_child");
    Person chi(l_chi.GetObject(0));
    if (chi.GetPersonType() != PT_NOSQUAD || chi.GetGender() != GENDER_CHILD || chi.IsPolarBear())
        return -15;

    GameObjectList l_bea("p_bear");
    Person bea(l_bea.GetObject(0));
    if (!bea.IsPolarBear() || bea.GetGender() != GENDER_ANIMAL || bea.GetPersonType() != PT_NOSQUAD)
        return -16;

    GameObjectList l_marked("p_marked");
    if (Person(l_marked.GetObject(0)).GetPersonType() != PT_SCOUT)
        return -19;
    GameObjectList l_path("p_by_path");
    if (Person(l_path.GetObject(0)).GetPersonType() != PT_PSYCHOLOGIST)
        return -20;
    GameObjectList l_unlisted("p_profiler_unlisted");
    if (Person(l_unlisted.GetObject(0)).GetPersonType() != PT_UNKNOWN)
        return -21;

    Person empty;
    if (empty.IsDoctor() || empty.IsEngineer() || empty.IsFireFighterABC() || empty.IsPolarBear())
        return -17;
    if (empty.GetPersonType() != PT_NOSQUAD || empty.GetGender() != GENDER_MALE)
        return -18;

    return 1;
}
)";

} // namespace

TEST_CASE("script: Vehicle and Person kind queries match prototypes") {
    Simulation sim(make_setup());
    spawn(sim, ObjectKind::Vehicle, "v_tlf.e4p", "v_tlf");
    spawn(sim, ObjectKind::Vehicle, "v_gtf.e4p", "v_gtf");
    spawn(sim, ObjectKind::Vehicle, "v_stw.e4p", "v_stw");
    spawn(sim, ObjectKind::Vehicle, "v_gtw.e4p", "v_gtw");
    spawn(sim, ObjectKind::Vehicle, "v_rtw.e4p", "v_rtw");
    spawn(sim, ObjectKind::Vehicle, "v_transevac.e4p", "v_transevac");
    spawn(sim, ObjectKind::Vehicle, "v_bkf.e4p", "v_bkf");
    spawn(sim, ObjectKind::Vehicle, "v_dozer.e4p", "v_dozer");
    spawn(sim, ObjectKind::Vehicle, "v_civil.e4p", "v_civil");
    spawn(sim, ObjectKind::Vehicle, "v_taxi.e4p", "v_taxi");
    spawn(sim, ObjectKind::Vehicle, "v_tvheli.e4p", "v_tvheli");

    spawn(sim, ObjectKind::Person, "p_doc.e4p", "p_doc");
    spawn(sim, ObjectKind::Person, "p_eng.e4p", "p_eng");
    spawn(sim, ObjectKind::Person, "p_abc.e4p", "p_abc");
    spawn(sim, ObjectKind::Person, "p_mask.e4p", "p_mask");
    spawn(sim, ObjectKind::Person, "p_norm.e4p", "p_norm");
    spawn(sim, ObjectKind::Person, "p_diver.e4p", "p_diver");
    spawn(sim, ObjectKind::Person, "p_cop.e4p", "p_cop");
    spawn(sim, ObjectKind::Person, "p_shooter.e4p", "p_shooter");
    spawn(sim, ObjectKind::Person, "p_sniper.e4p", "p_sniper");
    spawn(sim, ObjectKind::Person, "p_psych.e4p", "p_psych");
    spawn(sim, ObjectKind::Person, "p_scout.e4p", "p_scout");
    spawn(sim, ObjectKind::Person, "p_para.e4p", "p_para");
    spawn(sim, ObjectKind::Person, "p_dogleader.e4p", "p_dogleader");
    spawn(sim, ObjectKind::Person, "p_child.e4p", "p_child");
    spawn(sim, ObjectKind::Person, "p_bear.e4p", "p_bear");
    spawn(sim, ObjectKind::Person, "p_marked.e4p", "p_marked");
    spawn(sim, ObjectKind::Person, "p_by_path.e4p", "p_by_path");
    spawn(sim, ObjectKind::Person, "p_profiler_unlisted.e4p", "p_profiler_unlisted");

    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("test_unit_kinds.script", kScript);
    REQUIRE_MESSAGE(sid, sid.error().message);

    CHECK(call_int(host, *sid, "TestVehicles") == 1);
    CHECK(call_int(host, *sid, "TestVehicleRoleChanges") == 1);
    CHECK(call_int(host, *sid, "TestPersons") == 1);
    host.set_simulation(nullptr);
}
