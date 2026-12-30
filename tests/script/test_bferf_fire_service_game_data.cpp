// BFERF's fire service in free play, with the mod's own scripts: supply hoses on a turntable ladder,
// distributors, the group leader's pack-up order, traffic signs and the ladder's basket.
#include "freeplay_harness.hpp"

#include "oe/model/vehicle_type.hpp"

#include <algorithm>
#include <cmath>

using namespace freeplay_test;

namespace {

constexpr const char* kMod = "BFERF v1.0.2";
constexpr const char* kCrew = "mod:Prototypes/Persons/__ Bieberfelde/FFM.e4p";
constexpr const char* kLadder = "mod:Prototypes/Vehicles/__ Feuerwehr/DLK_01_1.e4p";
constexpr const char* kEngine = "mod:Prototypes/Vehicles/__ Feuerwehr/HLF_01_1.e4p";

struct Scene : FreePlay {
    Vec3 ground{};
    // An open place by a road, 1900 long and 1400 wide.
    bool open() {
        load_collision = true;
        if (!start(kMod)) return false;
        const auto& roads = sim->roads().nodes();
        const auto found = std::ranges::find_if(roads, [&](Vec3 at) {
            const float level = sim->ground_height(at.x, at.y);
            for (float x = -900; x <= 1000; x += 100) {
                for (float y = -600; y <= 600; y += 100) {
                    if (std::abs(sim->ground_height(at.x + x, at.y + y) - level) > 60) return false;
                }
            }
            for (float y = -600; y <= 600; y += 200) {
                if (!sim->grid().line_passable(MoverClass::Squad, at + Vec3{-900, y, 0}, at + Vec3{1000, y, 0})) return false;
            }
            return sim->grid().line_passable(MoverClass::SquadCar, at, at + Vec3{900, 0, 0});
        });
        REQUIRE(found != roads.end());
        ground = *found;
        return true;
    }
    ObjectId make(ObjectKind kind, const char* proto, const char* name, float x, float y) {
        const auto id = spawn(kind, proto, name, kNoObject, ground.x + x, ground.y + y);
        Vec3 at = position(id);
        at.z = sim->ground_height(at.x, at.y);
        sim->execute(cmd::SetPosition{id, at});
        return id;
    }
    std::vector<ObjectId> named(std::string_view name, ObjectKind kind) const {
        std::vector<ObjectId> out;
        const World& w = sim->world();
        for (std::uint32_t s = 0; s < w.size(); ++s) {
            if (w.kind(s) == kind && w.name(s) == name) out.push_back(w.id(s));
        }
        return out;
    }
};

} // namespace

TEST_CASE("BFERF: the traffic signs behind a vehicle go when the vehicle does" * doctest::skip(!has_mod(kMod))) {
    Scene game;
    REQUIRE(game.open());
    const auto car = game.make(ObjectKind::Vehicle, kEngine, "01_46_01", 0, 0);
    game.sim->execute(cmd::AssignCommand{car, "ALARM_DUMMY"});
    REQUIRE(game.order("VcmdDirectionalLightsOn", car, car));
    game.run(3);
    REQUIRE(game.named("pRedirect", ObjectKind::Object).size() == 1);
    REQUIRE(game.named("DummyRedirect", ObjectKind::Object).size() == 1);
    game.sim->execute(cmd::DeleteOwner{car, ActionInsert::NewList});
    game.run(4);
    CHECK_FALSE(game.sim->world().exists(car));
    CHECK(game.named("pRedirect", ObjectKind::Object).empty());
    CHECK(game.named("DummyRedirect", ObjectKind::Object).empty());
}

TEST_CASE("BFERF: a supply hose is taken off a turntable ladder again" * doctest::skip(!has_mod(kMod))) {
    Scene game;
    REQUIRE(game.open());
    const auto engine = game.make(ObjectKind::Vehicle, kEngine, "01_46_01", -200, 300);
    const auto ladder = game.make(ObjectKind::Vehicle, kLadder, "01_33_01", 300, -300);
    const auto ff = game.make(ObjectKind::Person, kCrew, "01_46_01", -200, 0);
    for (const auto id : {engine, ladder}) game.sim->execute(cmd::AssignCommand{id, "ALARM_DUMMY"});
    REQUIRE(game.order("GetFirehose", ff, engine));
    REQUIRE(game.order("AttachFireHose", ff, engine));
    CHECK(game.order("attachfirehose_wv", ff, ladder));
    game.run(3);
    REQUIRE(has_command(*game.sim, ladder, "has_wv"));
    ObjectId free;
    for (const auto id : game.named("01_46_01", ObjectKind::Person)) {
        if (!(game.sim->world().flags(game.sim->world().slot(id)) & kHidden)) free = id;
    }
    REQUIRE(free);
    // BFERF drops the queued RemoveFirehose of an engine that is not pumping (deaktivateext).
    game.sim->execute(cmd::AssignCommand{engine, "ZZ_pumpon"});
    CHECK(run_command(*game.host, *game.sim, "RemoveFirehose", free, ladder, game.position(ladder)).ran);
    game.run(24);
    CHECK_FALSE(has_command(*game.sim, ladder, "has_wv"));
    CHECK(game.sim->hoses().empty());
}

TEST_CASE("BFERF: picking a distributor up again" * doctest::skip(!has_mod(kMod))) {
    Scene game;
    REQUIRE(game.open());
    const auto engine = game.make(ObjectKind::Vehicle, kEngine, "01_46_01", -200, 300);
    const auto ff = game.make(ObjectKind::Person, kCrew, "01_46_01", -200, 0);
    game.sim->execute(cmd::AssignCommand{engine, "ALARM_DUMMY"});
    REQUIRE(game.order("GetFirehose", ff, engine));
    REQUIRE(game.order("AttachFireHose", ff, engine));
    REQUIRE(game.order_ground("MoveTo", ff, game.ground + Vec3{500, -300, 0}));
    CHECK(game.order("PlaceVerteiler", ff, ff));
    game.run(3);
    ObjectId distributor, free;
    for (const auto id : game.named("01_46_01", ObjectKind::Vehicle)) if (id != engine) distributor = id;
    for (const auto id : game.named("01_46_01", ObjectKind::Person)) {
        if (!(game.sim->world().flags(game.sim->world().slot(id)) & kHidden)) free = id;
    }
    REQUIRE(distributor);
    REQUIRE(free);
    CHECK(game.order("PickUp", free, distributor));
    game.run(5);
    // The firefighter holds the hose again: nobody hidden stays behind with it.
    REQUIRE(game.sim->hoses().size() == 1);
    const auto holder = game.sim->hoses().front().holder;
    CHECK((game.sim->world().flags(game.sim->world().slot(holder)) & kHidden) == 0);
    CHECK_FALSE(game.sim->world().exists(distributor));
}

TEST_CASE("BFERF: the group leader's pack-up order" * doctest::skip(!has_mod(kMod))) {
    Scene game;
    REQUIRE(game.open());
    const auto engine = game.make(ObjectKind::Vehicle, kEngine, "01_46_01", -200, 300);
    const auto ff = game.make(ObjectKind::Person, kCrew, "01_46_01", -200, 0);
    const auto second = game.make(ObjectKind::Person, kCrew, "01_46_01", 300, 0);
    const auto leader = game.make(ObjectKind::Person, kCrew, "01_46_01", 100, -300);
    game.sim->execute(cmd::AssignCommand{engine, "ALARM_DUMMY"});
    game.sim->execute(cmd::AssignCommand{leader, "GFAbbauen"});
    game.sim->execute(cmd::SetMaxPassengers{engine, 9}); // the mod does it when the engine reaches its station
    REQUIRE(game.order("GetFirehose", ff, engine));
    REQUIRE(game.order("AttachFireHose", ff, engine));
    REQUIRE(game.order_ground("MoveTo", ff, game.ground + Vec3{500, -300, 0}));
    CHECK(game.order("PlaceVerteiler", ff, ff));
    game.run(3);
    CHECK(run_command(*game.host, *game.sim, "GFAbbauen", leader, leader, game.position(leader)).ran);
    game.run(96);
    CHECK(game.sim->hoses().empty());
    for (const auto id : {second, leader}) {
        REQUIRE(game.sim->world().mover(id));
        CHECK(game.sim->world().mover(id)->vehicle == engine);
    }
}

TEST_CASE("BFERF: a firefighter boards the ladder's basket at the front and turns it" * doctest::skip(!has_mod(kMod))) {
    Scene game;
    REQUIRE(game.open());
    auto& sim = *game.sim;
    const auto truck = game.make(ObjectKind::Vehicle, kLadder, "01_33_01", 0, 0);
    const auto ff = game.make(ObjectKind::Person, kCrew, "01_33_01", -400, 300);
    REQUIRE(game.order("EnterBasket", ff, truck, {truck}));
    REQUIRE(sim.in_basket(ff));
    CHECK(game.position(ff).x > game.position(truck).x + 200); // over the front bumper
    CHECK(game.position(ff).z > game.position(truck).z + 60);  // on the basket's floor
    const auto rest = sim.ladder_pose(truck);
    REQUIRE(rest);
    CHECK(rest->out == 1);
    CHECK(rest->turn == doctest::Approx(0));
    const auto target = game.make(ObjectKind::Vehicle, kEngine, "burning", -100, 600);
    sim.execute(cmd::TurnBase{ff, game.position(target), ActionInsert::NewList});
    game.run(0.5f);
    const float early = sim.ladder_pose(truck)->turn;
    CHECK(early > 0.1f); // it swings round, not jumps
    CHECK(early < 0.5f);
    game.run(5);
    CHECK(sim.ladder_pose(truck)->turn > 1.2f);
    CHECK(game.position(ff).y > game.position(truck).y + 250); // it carries its person
}

TEST_CASE("BFERF: the downgrade command swaps a vehicle for its older variant" * doctest::skip(!has_mod(kMod))) {
    const char* spawned = nullptr;
    const char* name = nullptr;
    std::string older;
    // The path as the mod's Strings/Bieberfelde.xml spells it (RD024, POL011); the script's differs in case.
    SUBCASE("ambulance of station 2") {
        spawned = "mod:Prototypes/Vehicles/__RD_Feuerwehr/RTW_BFE_FW_182_1.e4p";
        name = "02_83_01";
        older = "rtw_bfe_fw_182_2.e4p";
    }
    SUBCASE("patrol car") {
        spawned = "mod:Prototypes/Vehicles/__ Polizei/STW_01_1.e4p";
        name = "PP_10_21";
        older = "stw_01_2.e4p";
    }
    Scene game;
    REQUIRE(game.open());
    const ObjectId old = game.make(ObjectKind::Vehicle, spawned, name, 0, 0);
    const Vec3 at = game.position(old);
    game.sim->execute(cmd::SetMoney{5000});
    // The patrol car gets it from the init script (PP_10_21_ac_2), the ambulance from its prototype.
    game.sim->execute(cmd::AssignCommand{old, "VCmdUpgrade"});
    REQUIRE(run_command(*game.host, *game.sim, "VCmdUpgrade", old, old, at).ran);
    game.run(2);
    CHECK_FALSE(game.sim->world().exists(old));
    CHECK(game.sim->money() == 4900); // <name>_Kosten
    const auto now = game.named(name, ObjectKind::Vehicle);
    REQUIRE(now.size() == 1);
    CHECK(folded(std::string(game.sim->world().prototype(game.sim->world().slot(now[0])))).ends_with(older));
    CHECK(distance_xy(game.position(now[0]), at) < 100);
    CHECK((game.sim->world().flags(game.sim->world().slot(now[0])) & kHidden) == 0);
}

TEST_CASE("BFERF: a patient transport is fetched from the house and driven off without a doctor" * doctest::skip(!has_mod(kMod))) {
    Scene game;
    REQUIRE(game.open());
    const World& w = game.sim->world();
    const ObjectId dispatcher = game.make(ObjectKind::Vehicle, kEngine, "dispatcher", 0, 0);
    game.sim->execute(cmd::AssignCommand{dispatcher, "KT_Start"});
    // The script rolls a hospital or a private address, and a repeated address gives no new call.
    std::vector<ObjectId> patients;
    for (int i = 0; i < 6 && patients.empty(); ++i) {
        (void)run_command(*game.host, *game.sim, "KT_Start", dispatcher, dispatcher, game.position(dispatcher));
        patients = game.named("Patient_KT", ObjectKind::Person);
    }
    REQUIRE_FALSE(patients.empty());
    const ObjectId patient = patients.front();
    const auto person = [&] { return *game.sim->persons().find(patient); };
    const float life = person().life;
    CHECK(life >= 900);
    game.run(20);
    CHECK(person().life == life);
    // It waits inside: injured in the same call, it still hides, and nobody can lift it off the street.
    CHECK((w.flags(w.slot(patient)) & kHidden) != 0);

    ObjectId house;
    for (const char* name : {"PolEinsatz", "KH_KT"}) {
        for (const ObjectId id : game.named(name, ObjectKind::House)) {
            if (w.find_command(w.slot(id), "KTEinsatz")) house = id;
        }
    }
    REQUIRE(house);
    const Vec3 at = game.position(patient) - game.ground;
    const char* car_name = "11_85_01";
    std::vector<Vec3> streets = game.sim->roads().nodes();
    const Vec3 door = game.position(patient);
    std::ranges::sort(streets, {}, [&](Vec3 node) { return distance_xy(node, door); });
    const Vec3 street = streets.front() - game.ground;
    const auto car = game.make(ObjectKind::Vehicle, "mod:Prototypes/Vehicles/__RD_LANDKREIS/KTW_BFE_RD_303_1.e4p",
                               car_name, street.x, street.y);
    // The nearest place where the car really fits, along the street or across it.
    bool parked = false;
    for (std::size_t i = 0; i < 40 && !parked; ++i) {
        for (const float heading : {0.0f, 1.57f}) {
            const auto free = game.sim->free_places(car, std::span{&streets[i], 1}, streets[i], heading, 0);
            if (parked || !free.front()) continue;
            game.sim->execute(cmd::SetPosition{car, *free.front()});
            game.sim->execute(cmd::SetHeading{car, heading});
            parked = true;
        }
    }
    REQUIRE(parked);
    const auto crew = game.make(ObjectKind::Person, "mod:Prototypes/Persons/__ Bieberfelde/RDKTW.e4p", car_name,
                                at.x + 500, at.y + 300);
    const auto second = game.make(ObjectKind::Person, "mod:Prototypes/Persons/__ Bieberfelde/RDKTW_single.e4p",
                                  car_name, at.x + 900, at.y + 300);
    game.sim->execute(cmd::AssignCommand{car, "ALARM_DUMMY"});
    for (const char* flag : {"PcmdStretcherVehicle", "ICH_HABE_STRETCHER"}) {
        game.sim->execute(cmd::AssignCommand{crew, flag});
    }
    // A right click on the closed house enters it; walking there does not outrank that.
    const auto click = scenery_click(*game.host, *game.sim, "", crew, std::span{&house, 1}, game.position(house));
    CHECK(click.target == house);
    CHECK(click.command == "EnterHouse");
    REQUIRE(run_command(*game.host, *game.sim, "EnterHouse", crew, house, game.position(house)).ran);
    for (int i = 0; i < 12 && !(game.sim->persons().find(crew)->carrying && w.mover(crew)->actions.empty()); ++i) {
        game.run(10);
    }
    REQUIRE(game.sim->persons().find(crew)->carrying == patient);
    CHECK(static_cast<float>(w.user_data(w.slot(patient))) > 400); // below, BFERF asks for a doctor
    CHECK(person().life == life);

    REQUIRE(run_command(*game.host, *game.sim, "EnterCar", second, car, game.position(car)).ran);
    REQUIRE(run_command(*game.host, *game.sim, "EnterCar", crew, car, game.position(car)).ran);
    const auto aboard = [&](ObjectId id) { return w.mover(id)->vehicle == car; };
    for (int i = 0; i < 12 && !(aboard(crew) && aboard(second)); ++i) game.run(10);
    CHECK(aboard(second));
    CHECK(aboard(crew));
    game.run(5);
    const Vec3 loaded = game.position(car);
    REQUIRE(run_command(*game.host, *game.sim, "VCmdHospital", car, car, loaded).ran);
    for (int i = 0; i < 6 && distance_xy(game.position(car), loaded) < 500; ++i) game.run(10);
    CHECK(distance_xy(game.position(car), loaded) > 500);
    CHECK(person().life == life);
}

TEST_CASE("BFERF: resetting a fire alarm silences it" * doctest::skip(!has_mod(kMod))) {
    Scene game;
    REQUIRE(game.open());
    ObjectId alarm;
    for (const auto& m : game.sim->world().movers()) {
        if (game.sim->vehicle_type(m.id) == model::vehicle_type::kBulldozer) alarm = m.id;
    }
    REQUIRE(alarm);
    const auto loops = [&] {
        return std::ranges::count_if(game.sim->sounds(), [&](const ScriptSound& s) { return s.loop && s.object == alarm; });
    };
    // The scripts queue these on the alarm without a target check, which always refuses.
    const auto order = [&](const char* name) {
        cmd::ExecuteCommand c;
        c.object = c.target = alarm;
        c.command = name;
        c.check_target = false;
        game.sim->execute(c);
        game.run(1);
    };
    game.run(5); // the start-up scripts arm and hide it first
    order("bmaeinsatz_alarm");
    CHECK(loops() == 1);
    order("bmaeinsatz_reset");
    game.run(6);
    CHECK(loops() == 0);
}

TEST_CASE("BFERF: absorbent and brush clear an oil stain" * doctest::skip(!has_mod(kMod))) {
    Scene game;
    REQUIRE(game.open());
    const World& w = game.sim->world();
    const auto ff = game.make(ObjectKind::Person, kCrew, "01_46_01", 0, 0);
    const auto stain = game.make(ObjectKind::Vehicle, "mod:Prototypes/Vehicles/wFreeplay/Oelspur.e4p", "Oelspur", 300, 0);
    game.sim->execute(cmd::AssignCommand{stain, "DummyIsOelspur"});
    const auto dusty = [&] {
        Snapshot now;
        game.sim->write_snapshot(now);
        return std::ranges::any_of(now.effects, [](const auto& e) { return e.kind == model::PlacedKind::Dust; });
    };
    const auto prototype = [&] { return folded(std::string(w.prototype(w.slot(stain)))); };
    const auto work = [&](const char* command, const char* clip) {
        game.sim->execute(cmd::AssignCommand{ff, command});
        REQUIRE(run_command(*game.host, *game.sim, command, ff, stain, game.position(stain)).ran);
        game.run(6);
        CHECK(game.sim->animation_name(w.mover(ff)->animation) == std::string(clip));
        CHECK(dusty());
        game.run(14);
        CHECK_FALSE(dusty());
    };
    work("UseBindemittel", "usesaw");
    CHECK(prototype().ends_with("oelspurb.e4p"));
    CHECK((w.flags(w.slot(stain)) & kHidden) == 0);
    work("UseBesen", "useobjmidloop");
    CHECK((w.flags(w.slot(stain)) & kHidden) != 0);
}

TEST_CASE("BFERF: the recovery crane lifts a car and sets it down elsewhere" * doctest::skip(!has_mod(kMod))) {
    Scene game;
    REQUIRE(game.open());
    const World& w = game.sim->world();
    const auto crane = game.make(ObjectKind::Vehicle, "mod:Prototypes/Vehicles/__ Feuerwehr/KRAN_7_71_1_Aufgebaut.e4p",
                                 "07_71_01", 0, 0);
    const auto car = game.make(ObjectKind::Vehicle, kEngine, "wreck", 750, 250);
    REQUIRE(game.sim->crane_rig(crane));
    game.sim->execute(cmd::SetFireValue{car, {}, FireValue::Energy, 0});
    const auto idle = [&] { return w.mover(crane)->actions.empty(); };
    REQUIRE(run_command(*game.host, *game.sim, "LiftWithCrane", crane, car, game.position(car)).ran);
    for (int i = 0; i < 60 && !(idle() && w.mover(car)->loaded_on); ++i) game.run(1);
    REQUIRE(w.mover(car)->loaded_on == crane);
    CHECK(game.position(car).z > game.ground.z + 100);
    const Vec3 to = game.ground + Vec3{500, -550, 0};
    REQUIRE(run_command(*game.host, *game.sim, "DropWithCrane", crane, kNoObject, to).ran);
    game.run(2);
    CHECK(w.mover(car)->loaded_on == crane); // it swings over first
    for (int i = 0; i < 60 && w.mover(car)->loaded_on; ++i) game.run(1);
    CHECK_FALSE(w.mover(car)->loaded_on);
    CHECK(distance_xy(game.position(car), to) < 60);
}
