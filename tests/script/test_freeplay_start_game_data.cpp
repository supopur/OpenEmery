// The free-play start of BFERF and KH, run unchanged: the mods' own scripts create every
// station's vehicles, give them their commands and move them to the map's spots. Needs
// OE_GAME_DIR and the mods next to it; skipped otherwise. docs/sim.md, "Free play start".

#include "freeplay_harness.hpp"

using namespace freeplay_test;

TEST_CASE("KH: free play starts and every station's vehicles get the mod's commands" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    FreePlay game;
    if (!game.start("Kralovske Hradiste mod")) return;
    game.run(90);
    game.report();
    const auto vehicles = game.with_command("VCmdEinsteigen");
    std::string names;
    for (const auto& [name, id] : vehicles) names += " " + name;
    MESSAGE(vehicles.size(), " vehicles:", names);
    CHECK(vehicles.size() > 80);
}

TEST_CASE("BFERF: the dispatch desk spawns every station's vehicles with the mod's commands" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    FreePlay game;
    if (!game.start("BFERF v1.0.2")) return;
    // The player calls BFE_ALL from the fire department's list and runs its command.
    const ObjectId desk = game.sim->world().next_id();
    game.sim->execute(cmd::Spawn{ObjectKind::Vehicle, "mod:Prototypes/Vehicles/__Leitstand/BFE_ALL.e4p", "BFE_ALL",
                                 {0, 0, 0}, 0, PlayerId{1}});
    game.run(1);
    const Vec3 at = game.sim->world().position(game.sim->world().slot(desk));
    const CommandRun run = run_command(*game.host, *game.sim, "VCmdStartInit", desk, desk, at);
    CAPTURE(std::string(run.refused));
    REQUIRE(run.ran);
    game.run(90);
    game.report();
    const auto vehicles = game.with_command("VCmdEinsteigen");
    std::string names;
    for (const auto& [name, id] : vehicles) names += " " + name;
    MESSAGE(vehicles.size(), " vehicles:", names);
    CHECK(vehicles.size() > 60);
}

TEST_CASE("KH: a call's button on the overview desk moves the camera" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    FreePlay game;
    if (!game.start("Kralovske Hradiste mod")) return;
    game.run(90);
    // The dispatcher starts the watch; the call manager starts calls by itself.
    ObjectId lead = kNoObject;
    for (std::uint32_t n = 1; n < game.sim->world().next_id().value && lead == kNoObject; ++n) {
        if (game.sim->world().exists({n}) && has_command(*game.sim, {n}, "FOXCM_Schicht")) lead = {n};
    }
    REQUIRE(lead != kNoObject);
    CHECK(run_command(*game.host, *game.sim, "FOXCM_Schicht", lead, lead, {}).ran);
    game.run(200);

    // Unit group 6 holds the overview desk, which gets a button for each open call.
    ObjectId desk = kNoObject;
    std::string call;
    for (const ObjectId id : game.sim->group(6)) {
        for (int k = 0; k < 21 && call.empty(); ++k) {
            const std::string name = "FOXCM" + std::to_string(k);
            if (has_command(*game.sim, id, name.c_str())) {
                desk = id;
                call = name;
            }
        }
    }
    REQUIRE(desk != kNoObject);
    const ObjectId one[] = {desk};
    (void)command_bar(*game.host, *game.sim, one); // as the window does before a click
    const std::size_t before_messages = game.sim->messages().size();
    const oe::Vec3 before = game.sim->camera_eye();
    CHECK(run_command(*game.host, *game.sim, call, desk, desk, {}).ran);
    game.run(2);
    const oe::Vec3 after = game.sim->camera_eye();
    CHECK(std::hypot(after.x - before.x, after.y - before.y) > 100.0f);
    std::string text;
    for (std::size_t k = before_messages; k < game.sim->messages().size(); ++k) {
        text += " | " + game.sim->messages()[k].text;
    }
    MESSAGE(call, " messages:", text);
}

TEST_CASE("KH: a hydrant supplies the engine, its pump feeds the hose and the fire goes out" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    FreePlay game;
    if (!game.start("Kralovske Hradiste mod")) return;
    game.run(90);
    Simulation& sim = *game.sim;
    const ObjectId engine = game.with_command("FOXHabeStandrohr").at("01_42_01");
    const char* fireman = "mod:Prototypes/Persons/__ Bieberfelde/FFM.e4p";
    const ObjectId hydrant = game.spawn(ObjectKind::Object, "mod:Prototypes/Objects/Street/hydrant01.e4p",
                                        "hydrant", engine, 900, 600);
    const ObjectId supply = game.spawn(ObjectKind::Person, fireman, "supply", engine, 500, 300);
    const ObjectId attack = game.spawn(ObjectKind::Person, fireman, "attack", engine, 400, -300);
    const ObjectId pump = game.spawn(ObjectKind::Person, fireman, "pump", engine, -500, 300);

    // The mod's equipment menus open as a side effect of CheckTarget, which then says no.
    const auto menu = [&](ObjectId who) {
        (void)run_command(*game.host, sim, "FOXEG1", who, who, game.position(who));
        game.run(0.5f);
    };

    // "Put equipment back" empties the hands.
    menu(supply);
    CHECK(game.order("FOXGetStandrohr", supply, engine));
    CHECK(sim.equipment(supply) != 0);
    CHECK(game.order("RemoveEquipment", supply, supply));
    CHECK(sim.equipment(supply) == 0);

    menu(supply);
    CHECK(game.order("FOXGetBSchlauch", supply, engine));
    CHECK(game.order("AttachFireHose", supply, hydrant));
    CHECK(game.order("attachfirehose_wv", supply, engine));
    CHECK(has_command(sim, engine, "has_wv"));

    menu(attack);
    CHECK(game.order("GetFirehose", attack, engine));
    CHECK(game.order("AttachFireHose", attack, engine));
    CHECK(sim.hose_of(attack) != nullptr);

    // A dispatched engine (the mod's water loop looks at those) and its operator.
    sim.execute(cmd::AssignCommand{engine, "ALARM_DUMMY"});
    sim.execute(cmd::AssignCommand{pump, "PcmdPumpSwitch"});
    CHECK(game.order("PcmdPumpSwitch", pump, engine));
    game.run(5);
    // KH keeps "the pump runs" as data on the engine (it was the command ZZ_pumpon before 80fdbff).
    bool pump_on = false;
    CHECK(sim.world().data().get_bool(DataOwner::of(engine), "kh.water.pump_on", pump_on));
    CHECK(pump_on);

    const ObjectId car = game.spawn(ObjectKind::Vehicle, sim.world().prototype(sim.world().slot(engine)),
                                    "burning", engine, 900, -900);
    sim.execute(cmd::Ignite{car, {}, 0});
    game.run(8);
    REQUIRE(sim.fire().is_burning(car));
    CHECK(game.order("Extinguish", attack, car));
    game.run(60);
    CHECK_FALSE(sim.fire().is_burning(car));
}

TEST_CASE("BFERF: the quick attack gets the crew out with a hose and the fire goes out" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    FreePlay game;
    if (!game.start("BFERF v1.0.2")) return;
    const ObjectId desk = game.spawn(ObjectKind::Vehicle, "mod:Prototypes/Vehicles/__Leitstand/BFE_ALL.e4p",
                                     "BFE_ALL", kNoObject, 0, 0);
    REQUIRE(game.order("VCmdStartInit", desk, desk));
    game.run(90);
    Simulation& sim = *game.sim;
    const ObjectId engine = game.with_command("VCmdEinsteigen").at("01_46_01");
    std::vector<ObjectId> crew;
    for (int k = 0; k < 2; ++k) {
        // The mod lets only a vehicle's own crew (same name) use its outlets.
        crew.push_back(game.spawn(ObjectKind::Person, "mod:Prototypes/Persons/__ Bieberfelde/FFM.e4p", "01_46_01",
                                  engine, 400, 300.0f * static_cast<float>(k)));
    }
    for (const ObjectId id : crew) CHECK(game.order("EnterCar", id, engine));
    sim.execute(cmd::AssignCommand{crew[1], "PcmdPumpSwitch"});
    sim.execute(cmd::AssignCommand{engine, "ALARM_DUMMY"});

    CHECK(game.order("Schnellangriff", engine, engine, crew));
    game.run(5);
    CHECK(sim.hose_of(crew[0]) != nullptr);
    CHECK(has_command(sim, engine, "ZZ_pumpon"));

    const ObjectId car = game.spawn(ObjectKind::Vehicle, sim.world().prototype(sim.world().slot(engine)),
                                    "burning", engine, 1500, 800);
    sim.execute(cmd::Ignite{car, {}, 0});
    game.run(8);
    REQUIRE(sim.fire().is_burning(car));
    CHECK(game.order("Extinguish", crew[0], car));
    game.run(60);
    CHECK_FALSE(sim.fire().is_burning(car));
}

TEST_CASE("KH: a splitter taken from the engine can be put down" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    FreePlay game;
    if (!game.start("Kralovske Hradiste mod")) return;
    game.run(90);
    Simulation& sim = *game.sim;
    const ObjectId engine = game.with_command("FOXHabeStandrohr").at("01_42_01");
    const ObjectId fireman =
        game.spawn(ObjectKind::Person, "mod:Prototypes/Persons/__ Bieberfelde/FFM.e4p", "attack", engine, 400, -300);
    REQUIRE(game.order("FOXGetVerteiler", fireman, engine));
    CHECK(sim.hose_of(fireman) != nullptr);
    CHECK(game.order("MoveTo", fireman, fireman));
    REQUIRE(has_command(sim, fireman, "PlaceVerteiler"));
    REQUIRE(game.order("PlaceVerteiler", fireman, fireman));
    CHECK(sim.world().mover(fireman)->actions.empty());
    CHECK((sim.world().flags(sim.world().slot(fireman)) & kHidden) != 0);
    CHECK_FALSE(game.with_command("Verteiler").empty());
    game.report();
}

TEST_CASE("KH: an equipment menu opened on one firefighter is closed on the next" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    FreePlay game;
    if (!game.start("Kralovske Hradiste mod")) return;
    game.run(90);
    Simulation& sim = *game.sim;
    const ObjectId engine = game.with_command("FOXHabeStandrohr").at("01_42_01");
    const char* prototype = "mod:Prototypes/Persons/__ Bieberfelde/FFM.e4p";
    const ObjectId a = game.spawn(ObjectKind::Person, prototype, "a", engine, 400, -300);
    const ObjectId b = game.spawn(ObjectKind::Person, prototype, "b", engine, 500, -300);
    const auto bar = [&](ObjectId unit) {
        const ObjectId one[] = {unit};
        std::string names;
        for (const auto& button : command_bar(*game.host, sim, one)) names += " " + button.name;
        return names;
    };
    const auto select = [&](ObjectId unit, bool on) {
        sim.execute(cmd::SetSelected{unit, on});
        game.run(0.1f);
    };
    select(b, true);
    const std::string closed = bar(b);
    select(b, false);
    select(a, true);
    for (int k = 0; k < 3 && bar(a) == closed; ++k) {
        (void)run_command(*game.host, sim, "FOXEG1", a, a, game.position(a));
        game.run(0.1f);
    }
    const std::string open = bar(a);
    MESSAGE("closed:", closed, "\nopen:", open);
    CHECK(open != closed);
    CHECK(bar(a) == open); // it stays open for its owner
    select(a, false);
    select(b, true);
    CHECK(bar(b) == closed);
}

TEST_CASE("KH: a crew member gets the commands of the role their prototype changes to" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    FreePlay game;
    if (!game.start("Kralovske Hradiste mod")) return;
    Simulation& sim = *game.sim;
    const ObjectId man = game.spawn(ObjectKind::Person, "mod:Prototypes/Persons/__ Bieberfelde/FFM.e4p", "crew",
                                    kNoObject, 0, 0);
    REQUIRE(has_command(sim, man, "FOXEG1"));
    // As VehicleOut does for the machinist when the engine leaves the station.
    sim.execute(cmd::ChangePrototype{man, "mod:Prototypes/Persons/__ Bieberfelde/FFI.e4p"});
    game.run(0.1f);
    CHECK(has_command(sim, man, "PcmdPumpSwitch"));
    CHECK(has_command(sim, man, "FOXGeneratorStarten"));
    CHECK_FALSE(has_command(sim, man, "FOXEG1"));
    REQUIRE(sim.persons().find(man));
    CHECK(sim.persons().find(man)->role == PersonRole::Squad);
}

TEST_CASE("KH: the default order on ground, vehicle and splitter is what the scripts rank highest" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    FreePlay game;
    if (!game.start("Kralovske Hradiste mod")) return;
    game.run(90);
    Simulation& sim = *game.sim;
    const ObjectId engine = game.with_command("FOXHabeStandrohr").at("01_42_01");
    const char* ffm = "mod:Prototypes/Persons/__ Bieberfelde/FFM.e4p";
    const ObjectId man = game.spawn(ObjectKind::Person, ffm, "attack", engine, 400, -300);
    const ObjectId other = game.spawn(ObjectKind::Person, ffm, "other", engine, 500, -300);
    const auto preferred = [&](ObjectId unit, ObjectId target) {
        const Vec3 at = target ? game.position(target) : game.position(unit) + Vec3{300, 0, 0};
        return default_command(*game.host, sim, unit, target, at);
    };
    CHECK(preferred(man, kNoObject) == "MoveTo"); // its first command is an equipment menu
    CHECK(preferred(man, engine) == "EnterCar");

    // The splitter taken from the engine, put down away from it: the hose ends at it.
    REQUIRE(game.order("FOXGetVerteiler", man, engine));
    REQUIRE(run_command(*game.host, sim, "MoveTo", man, kNoObject, game.position(man) + Vec3{700, 400, 0}).ran);
    game.run(20);
    REQUIRE(game.order("PlaceVerteiler", man, man));
    game.run(2);
    const auto splitters = game.with_command("Verteiler");
    REQUIRE_FALSE(splitters.empty());
    const ObjectId splitter = splitters.begin()->second;
    Snapshot snap;
    sim.write_snapshot(snap);
    REQUIRE(snap.hoses.size() == 1);
    const Vec3 gap = snap.hoses[0].to - game.position(splitter);
    CHECK(std::hypot(gap.x, gap.y) < 60.0f);
    CHECK_FALSE(snap.hoses[0].in_hand); // lies into the splitter, no hand to reach up to

    // With a hose in hand, a click on the splitter or the engine connects it.
    REQUIRE(game.order("GetFirehose", other, engine));
    CHECK(preferred(other, splitter) == "AttachFireHose");
    CHECK(preferred(other, engine) == "AttachFireHose");
    CHECK(preferred(other, kNoObject) == "MoveTo");
}
