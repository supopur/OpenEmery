// Free play startup with the installed mods' own scripts. Needs OE_GAME_DIR and
// the mods in reference/mods or OE_MODS_DIR. See docs/sim.md, "Free play start".

#include "freeplay_harness.hpp"
#include "oe/sim/boat_launch.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>

using namespace freeplay_test;

TEST_CASE("Norway: a loaded ambulance drives to hospital, hands over the patient and returns" *
          doctest::skip(!has_mod("Norway Mod"))) {
    FreePlay game;
    game.load_collision = true;
    REQUIRE(game.start("Norway Mod"));
    auto& sim = *game.sim;
    const auto& world = sim.world();
    std::size_t bay = 0;
    while (bay < sim.num_virtual_objects() && sim.virtual_object_name(bay) != "hospital_entrance") ++bay;
    REQUIRE(bay < sim.num_virtual_objects());
    const Vec3 at = sim.virtual_object_position(bay);
    // Use a nearby road outside the hospital. CheckPossible rejects a vehicle already in the bay.
    const auto& roads = sim.roads().nodes();
    const auto start = std::find_if(roads.begin(), roads.end(), [&](Vec3 node) {
        const auto gap = distance_xy(node, at);
        return gap > 800 && gap < 1800 && sim.grid().passable(MoverClass::Car, node.x, node.y);
    });
    REQUIRE(start != roads.end());
    const auto ambulance = game.spawn(ObjectKind::Vehicle,
                                      "mod:Prototypes/Vehicles/01 LA Ambulance/ambulance02.e4p",
                                      "ambulance", kNoObject, start->x, start->y);
    const auto team = game.spawn(ObjectKind::Person,
                                 "mod:Prototypes/Persons/01 LA Ambulance/ff_paramedic_stretcher.e4p",
                                 "team", ambulance, 0, -250);
    const auto patient = game.spawn(ObjectKind::Person, "", "patient", ambulance, 60, -250);
    sim.execute(cmd::InjurePerson{patient, InjuryReason::Shot});
    sim.execute(cmd::Lift{team, patient, ActionInsert::NewList});
    sim.execute(cmd::EnterVehicle{team, ambulance, ActionInsert::Append});
    for (int i = 0; i < static_cast<int>(30 / sim.dt()) && !world.mover(team)->vehicle; ++i) sim.tick();
    REQUIRE(sim.persons().find(team)->carrying == patient);
    REQUIRE(world.mover(team)->vehicle == ambulance);
    REQUIRE(world.mover(ambulance)->transports.size() == 1);

    const auto trip = press_command(*game.host, sim, "VcmdToHospital", ambulance);
    CAPTURE(trip.refused);
    REQUIRE(trip.ran);
    for (int i = 0; i < static_cast<int>(60 / sim.dt()) && world.mover(team)->vehicle; ++i) sim.tick();
    REQUIRE(distance_xy(game.position(ambulance), at) < 400);
    REQUIRE_FALSE(world.mover(team)->vehicle);
    REQUIRE(sim.persons().find(team)->carrying == patient);
    for (int i = 0; i < static_cast<int>(60 / sim.dt()) && !world.mover(team)->vehicle; ++i) sim.tick();
    REQUIRE(world.mover(team)->vehicle == ambulance);
    CHECK_FALSE(world.exists(patient));
    CHECK_FALSE(sim.persons().find(team)->carrying);
    CHECK(world.mover(ambulance)->transports.empty());

    // DummyGoHome runs after a short wait. With all station bays occupied the mod chooses patrol.
    for (int i = 0; i < static_cast<int>(3 / sim.dt()) && world.mover(ambulance)->actions.empty(); ++i) {
        sim.tick();
    }
    const auto& orders = world.mover(ambulance)->actions;
    REQUIRE_FALSE(orders.empty());
    const bool patrol = orders.back().command == "VcmdPatrol";
    REQUIRE((patrol || orders.back().command == "DummyCheckParked"));
    const auto departure = game.position(ambulance);
    const auto parked = [&] {
        for (std::size_t i = 0; i < sim.num_virtual_objects(); ++i) {
            if (sim.virtual_object_name(i).starts_with("fs_ambulance") &&
                sim.is_in_virtual_object(i, game.position(ambulance))) return true;
        }
        return false;
    };
    for (int i = 0; i < static_cast<int>(120 / sim.dt()); ++i) {
        const auto* vehicle = world.mover(ambulance);
        REQUIRE(vehicle);
        if (vehicle->actions.empty() || (patrol && vehicle->actions.front().type == Action::Type::FollowPath))
            break;
        sim.tick();
    }
    const auto& remaining = world.mover(ambulance)->actions;
    CAPTURE(patrol);
    CAPTURE(remaining.size());
    CAPTURE(game.position(ambulance).x);
    CAPTURE(game.position(ambulance).y);
    CHECK(distance_xy(departure, game.position(ambulance)) > 300);
    if (patrol) {
        REQUIRE_FALSE(remaining.empty());
        CHECK(remaining.front().type == Action::Type::FollowPath);
    } else {
        CHECK(remaining.empty());
        CHECK(parked());
    }
}

TEST_CASE("KH: free play starts and every station's vehicles get the mod's commands" *
          doctest::skip(!has_mod("Kralovske Hradiste mod"))) {
    FreePlay game;
    REQUIRE(game.start("Kralovske Hradiste mod"));
    game.run(90);
    game.report();
    const auto vehicles = game.with_command("VCmdEinsteigen");
    std::string names;
    for (const auto& [name, id] : vehicles) names += " " + name;
    MESSAGE(vehicles.size(), " vehicles:", names);
    CHECK(vehicles.size() > 80);
    // The mission randomly opens some doors. Check each one it marked open against its map pose.
    const auto& world = game.sim->world();
    for (const auto& o : game.map.objects) {
        const ObjectId id{o.id};
        if (world.exists(id) && has_command(*game.sim, id, "FOXOpenedDoor")) {
            CAPTURE(o.id);
            const float turned = heading_of(world.rotation(world.slot(id))) - heading_of(o.rotation);
            CHECK(wrap_angle(turned) == doctest::Approx(-110.f * kPi / 180.f).epsilon(0.001));
        }
    }
}

TEST_CASE("BFERF: the dispatch desk spawns every station's vehicles with the mod's commands" *
          doctest::skip(!has_mod("BFERF v1.0.2"))) {
    FreePlay game;
    REQUIRE(game.start("BFERF v1.0.2"));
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

// BFERF's calls are the engine's own events (Specs/fp_params_endless.xml, the director) next to the
// script events of Bieberfelde.script. Its params file comments out `<EFPBomber>` with several
// "<!-- ... -->" in a row, which the loader once read as nested comments, lost the rest of the file
// and with it the whole director: no call ever came. The desk's `estop` / the RD vehicle's `estart`
// must also bring the saved frequency back (docs/legacy/scripts-bferf.md, "Events").
TEST_CASE("BFERF: the engine's director sends calls once the stations are up" *
          doctest::skip(!has_mod("BFERF v1.0.2"))) {
    FreePlay game;
    REQUIRE(game.start("BFERF v1.0.2", true));
    // The mission script saved the file's frequency (esetzen runs on its first tick).
    game.run(1);
    CHECK(game.sim->event_frequency_factor() == doctest::Approx(2.0f));
    const ObjectId desk = game.sim->world().next_id();
    game.sim->execute(cmd::Spawn{ObjectKind::Vehicle, "mod:Prototypes/Vehicles/__Leitstand/BFE_ALL.e4p", "BFE_ALL",
                                 {0, 0, 0}, 0, PlayerId{1}});
    game.run(1);
    const Vec3 at = game.sim->world().position(game.sim->world().slot(desk));
    const CommandRun run = run_command(*game.host, *game.sim, "VCmdStartInit", desk, desk, at);
    CAPTURE(std::string(run.refused));
    REQUIRE(run.ran);
    // estop pauses the calls while the stations spawn, and the last RD01 vehicle (51_83_01) runs estart.
    game.run(5);
    CHECK(game.sim->event_frequency_factor() == doctest::Approx(0.0f));
    bool called = false;
    // Looked at every tick: a call that resolves at once (nothing to burn) would be gone a second later.
    for (int i = 0; i < static_cast<int>(300 / game.sim->dt()) && !called; ++i) {
        game.sim->tick();
        called = !game.sim->freeplay_events().empty();
    }
    CHECK(game.sim->event_frequency_factor() == doctest::Approx(2.0f));
    CHECK(called);
    for (const auto& ev : game.sim->freeplay_events()) MESSAGE("call: ", ev.type, " ", ev.key);
}

// A call of the engine's director stays open until someone deals with it: nobody sends a unit here, so
// every call must still be open half a minute after it came in, whatever its kind (a play test showed
// a demonstration "complete" on its own). Runs up to 15 minutes and watches the first calls.
TEST_CASE("BFERF: calls of the director are still open half a minute after they came in" *
          doctest::skip(!has_mod("BFERF v1.0.2"))) {
    FreePlay game;
    REQUIRE(game.start("BFERF v1.0.2", true));
    game.run(1);
    struct Seen {
        std::string type;
        double since;
        bool open = true;
    };
    std::map<std::int32_t, Seen> seen;
    std::string too_early, kinds;
    const int ticks = static_cast<int>(900 / game.sim->dt());
    for (int i = 0; i < ticks; ++i) {
        game.sim->tick();
        const double now = game.sim->time();
        for (const auto& ev : game.sim->freeplay_events()) {
            if (seen.emplace(ev.id, Seen{ev.type, now}).second) kinds += " " + ev.type;
        }
        for (auto& [id, call] : seen) {
            const bool still = std::any_of(game.sim->freeplay_events().begin(), game.sim->freeplay_events().end(),
                                           [&, key = id](const auto& ev) { return ev.id == key; });
            // The first unresolved scene occupies the only opening slot.
            // Retire each scene once it has survived the full observation window.
            if (call.open && still && now - call.since >= 30.0) {
                game.sim->execute(cmd::FinishFreeplayEvent{id, true, 0});
                call.open = false;
            }
            if (call.open && !still) {
                call.open = false;
                if (now - call.since < 30.0) {
                    too_early += " " + call.type + "#" + std::to_string(id) + " after " +
                                 std::to_string(now - call.since) + " s;";
                }
            }
        }
        if (seen.size() >= 5 && i > static_cast<int>(60 / game.sim->dt())) {
            bool all_old = true;
            for (const auto& [id, call] : seen) all_old = all_old && now - call.since >= 30.0;
            if (all_old) break;
        }
    }
    MESSAGE("calls seen:", kinds);
    CHECK_MESSAGE(too_early.empty(), "closed by themselves within 30 s:", too_early);
    CHECK(seen.size() >= 3);
}

// BFERF's own calls (Bieberfelde.script) start from `Zufallseinsatz`, which VCmdHospital runs after an
// ambulance has delivered a patient, and from the BMA monitor; no timer or engine event starts them
// (docs/legacy/scripts-bferf.md, "Events"). This runs every starter by hand, one after the other, and
// lists which of them make a call, so a starter that does nothing in OpenEmery shows up by name.
TEST_CASE("BFERF: which of the mod's own call starters make a call" *
          doctest::skip(!has_mod("BFERF v1.0.2"))) {
    FreePlay game;
    REQUIRE(game.start("BFERF v1.0.2"));
    game.run(10); // the mission's queued bmaeinsatz_initialisierung and esetzen
    const ObjectId desk = game.sim->world().next_id();
    game.sim->execute(cmd::Spawn{ObjectKind::Vehicle, "mod:Prototypes/Vehicles/__Leitstand/BFE_ALL.e4p", "BFE_ALL",
                                 {0, 0, 0}, 0, PlayerId{1}});
    game.run(1);
    const auto run_by_hand = [&](const char* name) {
        cmd::ExecuteCommand c;
        c.object = c.target = desk;
        c.command = name;
        c.check_target = false;
        game.sim->execute(c);
        game.run(2);
    };
    const char* const starters[] = {"zufall_gefahrgut", "bmaeinsatz", "oelspureinsatz", "pretteinsatz",
                                    "ruhestoerung",     "Mord",       "bombenfund",     "demo",          "GenRD",
                                    "Vermisst",         "Betrunken",  "EBox",           "EMA_A"};
    std::string started, silent;
    for (const char* name : starters) {
        const std::int32_t before = game.sim->next_freeplay_event_id();
        run_by_hand(name);
        (game.sim->next_freeplay_event_id() > before ? started : silent) += std::string(" ") + name;
        run_by_hand("EinsatzAbschliessen"); // the debug button: ends the current call, so the next may start
    }
    // feueinsatz reports its call 20..200 s after it was started (melderfeu); KT_Start gives up at
    // night (75 %) and when the house already has a patient, so it is asked up to 30 times.
    {
        const std::int32_t before = game.sim->next_freeplay_event_id();
        run_by_hand("feueinsatz");
        game.run(205);
        (game.sim->next_freeplay_event_id() > before ? started : silent) += " feueinsatz";
        run_by_hand("EinsatzAbschliessen");
    }
    {
        const std::int32_t before = game.sim->next_freeplay_event_id();
        for (int i = 0; i < 30 && game.sim->next_freeplay_event_id() == before; ++i) run_by_hand("KT_Start");
        (game.sim->next_freeplay_event_id() > before ? started : silent) += " KT_Start";
    }
    MESSAGE("calls made by:", started);
    MESSAGE("no call from:", silent);
    CHECK(!started.empty());
    game.report();
}

// KH's calls run on OECallout (the call manager registers its types at game start and the engine
// lists them on Tab). This replaces the overview desk of the old call manager (unit group 6 with a
// FOXCM<k> button per open call): a call is listed as soon as it comes in, hidden or not, with the
// place a click on its name takes the camera to (apps/oe-viewer/hud_view.cpp; the click itself is
// tested in tests/ui/test_callout_list.cpp), and what it made is shown once it is revealed.
TEST_CASE("KH: a call is on the callout list with its place before it is revealed" *
          doctest::skip(!has_mod("Kralovske Hradiste mod"))) {
    FreePlay game;
    REQUIRE(game.start("Kralovske Hradiste mod"));
    game.run(90);
    Simulation& sim = *game.sim;
    const auto units = game.with_command("VCmdEinsteigen");
    REQUIRE_FALSE(units.empty());
    const ObjectId unit = units.begin()->second;
    REQUIRE(game.ensure_callout_types(unit));
    // The old shift start (FOXCM_Schicht) and the desk (group 6) are gone: the call manager starts
    // by itself, at the game's start.
    for (std::uint32_t n = 1; n < sim.world().next_id().value; ++n) {
        if (sim.world().exists({n})) CHECK_FALSE(has_command(sim, {n}, "FOXCM_Schicht"));
    }
    for (const ObjectId desk : sim.group(6)) { // a call has no button of its own any more
        for (int k = 0; k < 21; ++k) CHECK_FALSE(has_command(sim, desk, ("FOXCM" + std::to_string(k)).c_str()));
    }
    CHECK(sim.callouts().rules().enabled);

    // A vehicle fire (call id 2) that no unit of ours is near enough to see.
    const Callout* found = game.start_call(unit, 2, true);
    REQUIRE(found);
    const std::uint32_t id = found->id;
    CAPTURE(id);
    const Vec3 place = found->place;
    CHECK(found->has_place);
    CHECK_FALSE(found->title.empty());
    CHECK(found->reported >= 0);
    CHECK(found->phase == CalloutPhase::Hidden);
    REQUIRE_FALSE(found->objects.empty());
    REQUIRE_FALSE(found->hidden_objects.empty());
    const std::vector<ObjectId> held_back = found->hidden_objects;
    for (const ObjectId made : held_back) {
        CHECK((sim.world().flags(sim.world().slot(made)) & kHidden) != 0);
    }

    // On the list, with the place the camera jumps to, though nothing of it can be seen yet.
    game.run(1);
    const auto info = game.listed(id);
    REQUIRE(info);
    CHECK_FALSE(info->revealed);
    CHECK(info->place == place);
    CHECK(std::isfinite(place.x));
    CHECK(std::isfinite(place.y));
    CHECK(std::isfinite(place.z));
    CHECK(std::hypot(place.x - sim.camera_eye().x, place.y - sim.camera_eye().y) > 100.0f);
    CHECK_FALSE(info->title.empty());
    MESSAGE("call ", id, " '", info->title, "' at ", place.x, ", ", place.y);

    // Revealed (what OECallout::Reveal asks for; a unit arriving or the delay do the same, see
    // the stolen car test): the things are shown and the list says so.
    cmd::SetCallout reveal;
    reveal.call = id;
    reveal.value = CalloutValue::Reveal;
    sim.execute(reveal);
    game.run(1.5f);
    const Callout* call = sim.callouts().find(id);
    REQUIRE(call);
    CHECK(call->phase != CalloutPhase::Hidden);
    CHECK(call->hidden_objects.empty());
    for (const ObjectId made : held_back) { // those the engine held back (not people inside a vehicle)
        if (!sim.world().exists(made)) continue;
        const std::uint32_t flags = sim.world().flags(sim.world().slot(made));
        if ((flags & (kInVehicle | kInHouse)) == 0) CHECK((flags & kHidden) == 0);
    }
    const auto shown = game.listed(id);
    REQUIRE(shown);
    CHECK(shown->revealed);
    for (const auto& e : game.errors) MESSAGE(e);
    CHECK(game.errors.empty());
}

TEST_CASE("BFERF: the quick attack gets the crew out with a hose and the fire goes out" *
          doctest::skip(!has_mod("BFERF v1.0.2"))) {
    FreePlay game;
    game.load_collision = true; // Use the station walls so the crew can reach the vehicle inside.
    REQUIRE(game.start("BFERF v1.0.2"));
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
    for (const ObjectId id : crew) {
        REQUIRE(game.order("EnterCar", id, engine));
        REQUIRE(sim.world().mover(id));
        CHECK(sim.world().mover(id)->vehicle == engine);
    }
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

TEST_CASE("BFERF: a paramedic fetches the emergency backpack from his own vehicle" *
          doctest::skip(!has_mod("BFERF v1.0.2"))) {
    FreePlay game;
    game.load_collision = true; // Use the station walls so the crew can reach the vehicle inside.
    REQUIRE(game.start("BFERF v1.0.2"));
    const ObjectId desk = game.spawn(ObjectKind::Vehicle, "mod:Prototypes/Vehicles/__Leitstand/BFE_ALL.e4p",
                                     "BFE_ALL", kNoObject, 0, 0);
    REQUIRE(game.order("VCmdStartInit", desk, desk));
    game.run(90);
    Simulation& sim = *game.sim;
    std::string name;
    ObjectId rtw = kNoObject;
    for (const auto& [n, id] : game.with_command("VCmdEinsteigen")) {
        if (n.find("_83_") != std::string::npos) {
            name = n;
            rtw = id;
            break;
        }
    }
    REQUIRE(rtw);
    // The script looks the vehicle up by the person's own name.
    const ObjectId medic = game.spawn(ObjectKind::Person, "mod:Prototypes/Persons/__ Bieberfelde/RDST_single.e4p",
                                      name, rtw, 500, 300);
    REQUIRE(has_command(sim, medic, "GetEmcase"));
    const CommandRun r = press_command(*game.host, sim, "GetEmcase", medic);
    MESSAGE("GetEmcase on ", name, ": ran ", r.ran, " ", std::string(r.refused));
    CHECK(r.ran);
    game.run(40);
    CHECK((sim.equipment(medic) & model::kEquipEmergencyCase) != 0);
    CHECK(has_command(sim, medic, "Heal"));
    game.report();
}

TEST_CASE("KH: a splitter taken from the engine can be put down" *
          doctest::skip(!has_mod("Kralovske Hradiste mod"))) {
    FreePlay game;
    game.load_collision = true; // the crew must be able to walk inside the station
    REQUIRE(game.start("Kralovske Hradiste mod"));
    game.run(90);
    Simulation& sim = *game.sim;
    const ObjectId engine = game.with_command("FOXHabeStandrohr").at("01_42_01");
    const ObjectId fireman =
        game.spawn(ObjectKind::Person, "mod:Prototypes/Persons/__ Bieberfelde/FFM.e4p", "attack", engine, 400, -300);
    REQUIRE(game.order("FOXGetVerteiler", fireman, engine));
    CHECK(sim.hose_of(fireman) != nullptr);
    const Vec3 here = game.position(fireman);
    CHECK(game.order_ground("MoveTo", fireman, {here.x, here.y + 200, here.z})); // a click on the ground
    REQUIRE(has_command(sim, fireman, "PlaceVerteiler"));
    REQUIRE(game.order("PlaceVerteiler", fireman, fireman));
    CHECK(sim.world().mover(fireman)->actions.empty());
    CHECK((sim.world().flags(sim.world().slot(fireman)) & kHidden) != 0);
    CHECK_FALSE(game.with_command("Verteiler").empty());
    game.report();
}

TEST_CASE("KH: an equipment menu opened on one firefighter is closed on the next" *
          doctest::skip(!has_mod("Kralovske Hradiste mod"))) {
    FreePlay game;
    REQUIRE(game.start("Kralovske Hradiste mod"));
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
          doctest::skip(!has_mod("Kralovske Hradiste mod"))) {
    FreePlay game;
    REQUIRE(game.start("Kralovske Hradiste mod"));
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
          doctest::skip(!has_mod("Kralovske Hradiste mod"))) {
    FreePlay game;
    game.load_collision = true; // the crew must be able to walk inside the station
    REQUIRE(game.start("Kralovske Hradiste mod"));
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

    // A standpipe: FOXUseStandrohr has a blank button and no priority, yet a right click on an
    // underground hydrant sets it (it takes only hydrants; KH's MoveTo has 200).
    const ObjectId piper = game.spawn(ObjectKind::Person, ffm, "piper", engine, 400, 300);
    const ObjectId hydrant =
        game.spawn(ObjectKind::Object, "mod:Prototypes/Objects/Street/hydrant02.e4p", "water", engine, 900, 300);
    REQUIRE(sim.is_hydrant(hydrant));
    REQUIRE(game.order("FOXGetStandrohr", piper, engine));
    REQUIRE(has_command(sim, piper, "FOXUseStandrohr"));
    CHECK(preferred(piper, hydrant) == "FOXUseStandrohr");
    CHECK(preferred(piper, kNoObject) == "MoveTo");
    const auto commandable = [&] { return (sim.world().flags(sim.world().slot(piper)) & kCommandable) != 0; };
    REQUIRE(game.order("FOXUseStandrohr", piper, hydrant));
    game.run(5);
    CHECK(has_command(sim, hydrant, "Stand"));
    // The chain ends (child 3 makes him commandable again) and he stands idle: nothing left to
    // do, no equipment. His last SwitchAnim ("putobj03_b") is a one-shot clip that the viewer
    // plays once (render::ScriptedClip), not a pose he keeps.
    const Mover* m = sim.world().mover(piper);
    REQUIRE(m);
    CHECK(m->actions.empty());
    CHECK(commandable()); // SetCommandable(false) while placing, true again at the end
    CHECK(sim.equipment(piper) == 0);
}

// The player buys BFERF's "Singleplayer LST" (BFE_ALL, an antenna) in the fire department's list;
// it must show its VCmdStartInit button, which has no CheckPossible.
TEST_CASE("BFERF: the singleplayer dispatch antenna shows its start button" *
          doctest::skip(!has_mod("BFERF v1.0.2"))) {
    FreePlay game;
    REQUIRE(game.start("BFERF v1.0.2"));
    const ObjectId desk = game.spawn(ObjectKind::Vehicle, "mod:Prototypes/Vehicles/__Leitstand/BFE_ALL.e4p",
                                     "BFE_ALL", kNoObject, 0, 0);
    const ObjectId one[] = {desk};
    std::string names;
    bool found = false;
    for (const auto& button : command_bar(*game.host, *game.sim, one)) {
        names += " " + button.name;
        found = found || folded(button.name) == "vcmdstartinit";
    }
    CAPTURE(names);
    CHECK(found);
    for (const auto& e : game.errors) MESSAGE(e);
}

static bool shows_boat_launch(FreePlay& game, ObjectId truck) {
    const auto bar = command_bar(*game.host, *game.sim, {&truck, 1});
    return std::ranges::any_of(bar, [](const auto& b) { return b.name == "TrailerDropShip"; });
}

TEST_CASE("FUBMP: dispatch a DLRG carrier, launch at a river ramp and recover the boat" *
          doctest::skip(!has_mod("FUBMP"))) {
    FreePlay game;
    game.load_collision = true;
    REQUIRE(game.start("FUBMP"));
    auto& sim = *game.sim;
    const auto& world = sim.world();
    const auto& stages = sim.landing_stages();
    REQUIRE(stages.size() == 6);
    const auto found = std::find_if(stages.begin(), stages.end(),
                                    [](const auto& s) { return s.name == "LandingPoint2"; });
    REQUIRE(found != stages.end());
    const auto& ramp = *found;
    REQUIRE(ramp.active);
    REQUIRE(ramp.trailer);
    CHECK(ramp.radius == doctest::Approx(400.363).epsilon(0.00001));
    CHECK(ramp.click_radius == doctest::Approx(408.462).epsilon(0.00001));
    for (const auto& stage : stages) {
        if (!stage.trailer) continue;
        CAPTURE(stage.name);
        const auto authored = stage.point(0.7f);
        CAPTURE(authored.x);
        CAPTURE(authored.y);
        CAPTURE(authored.z);
        CAPTURE(sim.grid().deck_height(authored.x, authored.y).value_or(0));
        CHECK(sim.water_at(authored));
        const auto target = launch_target(sim, stage);
        REQUIRE(target);
        CHECK(sim.water_at(*target));
        CHECK(sim.stage_at(true, *target, true) == &stage);
    }
    const auto click = *launch_target(sim, ramp);
    REQUIRE(sim.water_at(click));
    const auto bank = sim.landing_point(ramp, -0.7f);
    REQUIRE(bank);
    // fp_freeplay starts SpawnAll. Its RD0125 entry creates the DLRG
    // truck, then VCmdInit assigns MITBOOT from the mod's string table.
    game.run(40);
    const auto vehicles = game.with_command("MITBOOT");
    REQUIRE(vehicles.contains("16_93_01"));
    const auto truck = vehicles.at("16_93_01");
    REQUIRE_FALSE(has_command(sim, truck, "TrailerDropShip"));
    REQUIRE(game.order_ground("VCmdAlarm", truck, ramp.point(-2)));
    REQUIRE(has_command(sim, truck, "DropTrailer"));
    REQUIRE(has_command(sim, truck, "TrailerDropShip"));
    const auto& children = world.anim_state(truck).children;
    REQUIRE(children.contains("16_94_01_boot"));
    REQUIRE(children.contains("16_94_01_trailer"));
    REQUIRE(children.contains("01_79_01_boot"));
    REQUIRE(children.at("16_94_01_boot"));
    REQUIRE(children.at("16_94_01_trailer"));
    CHECK_FALSE(children.at("01_79_01_boot"));
    CHECK(shows_boat_launch(game, truck));
    CHECK_FALSE(check_target(*game.host, sim, "TrailerDropShip", truck, {}, *bank).valid);
    CHECK_FALSE(check_target(*game.host, sim, "TrailerDropShip", truck, {}, ramp.point(2)).valid);
    REQUIRE(check_target(*game.host, sim, "TrailerDropShip", truck, {}, click).valid);
    const auto start = game.position(truck);
    CAPTURE(start.x);
    CAPTURE(start.y);
    REQUIRE(game.order_ground("TrailerDropShip", truck, click));
    // A cross-map response can still be driving after the harness's
    // 90-second wait. Watch for completion before inspecting the ramp.
    REQUIRE(world.mover(truck));
    for (int i = 0; i < static_cast<int>(180 / sim.dt()) && !world.mover(truck)->actions.empty(); ++i)
        sim.tick();
    REQUIRE(world.mover(truck));
    const auto parked = game.position(truck);
    CAPTURE(parked.x);
    CAPTURE(parked.y);
    CAPTURE(parked.z);
    const auto heading = world.mover(truck)->heading;
    CAPTURE(heading);
    CHECK(world.mover(truck)->actions.empty());
    CHECK(distance_xy(parked, ramp.centre) <= ramp.radius);
    CHECK(std::cos(world.mover(truck)->heading) * ramp.direction.x +
          std::sin(world.mover(truck)->heading) * ramp.direction.y == doctest::Approx(-1).epsilon(0.001));
    for (const auto& error : game.errors) MESSAGE(error);
    const auto boats = game.with_command("ShipUpWater");
    REQUIRE(boats.contains("16_94_01"));
    const auto boat = boats.at("16_94_01");
    REQUIRE(world.mover(boat));
    CHECK(world.mover(boat)->params.mover_class == MoverClass::Boat);
    CHECK(world.mover(boat)->max_passengers == 4);
    CHECK(world.mover(boat)->max_transports == 1);
    CHECK(world.owner(world.slot(boat)) == world.owner(world.slot(truck)));
    CHECK_FALSE(world.anim_state(truck).children.at("16_94_01_boot"));
    CHECK(world.anim_state(truck).children.at("16_94_01_trailer"));
    CHECK_FALSE(shows_boat_launch(game, truck));
    CHECK_FALSE(check_target(*game.host, sim, "TrailerDropShip", truck, {}, click).valid);
    CHECK_FALSE(run_command(*game.host, sim, "TrailerDropShip", truck, {}, click).ran);
    REQUIRE(world.mover(truck)->actions.empty());
    const auto afloat = game.position(boat);
    REQUIRE(sim.water_at(afloat));
    CHECK(sim.stage_at(true, afloat, false) == &ramp);
    const auto surface = sim.water_height(afloat.x, afloat.y);
    REQUIRE(surface);
    CHECK(afloat.z == doctest::Approx(*surface));
    // The mod requires a passenger before accepting MoveTo. Bring a
    // DLRG responder from the bank and let the mod board them and update P1.
    std::size_t site = 0;
    while (site < sim.num_virtual_objects() && sim.virtual_object_name(site) != "Dive04") ++site;
    REQUIRE(site < sim.num_virtual_objects());
    auto destination = sim.virtual_object_position(site);
    const auto level = sim.water_height(destination.x, destination.y);
    REQUIRE(level);
    destination.z = *level;
    REQUIRE(sim.water_at(destination));
    CHECK_FALSE(check_target(*game.host, sim, "MoveTo", boat, {}, destination).valid);
    auto shore = ramp.point(-1.5f);
    shore.z = sim.ground_height(shore.x, shore.y);
    REQUIRE_FALSE(sim.water_at(shore));
    const auto pilot = world.next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "mod:Prototypes/Persons/__ FuchsRD/DLRG_M_B.e4p",
                           "pilot", shore, 0, PlayerId{1}});
    REQUIRE(has_command(sim, pilot, "EnterCar"));
    REQUIRE(has_command(sim, pilot, "Dive"));
    REQUIRE_FALSE(has_command(sim, pilot, "FOX_Bin_Taucher"));
    REQUIRE(game.order("EnterCar", pilot, boat));
    REQUIRE(world.mover(pilot));
    const auto boarded = game.position(pilot);
    CAPTURE(boarded.x);
    CAPTURE(boarded.y);
    REQUIRE(world.mover(pilot)->vehicle == boat);
    CHECK(world.anim_state(boat).children.at("p1"));
    REQUIRE(game.order_ground("MoveTo", boat, destination));
    const auto moved = game.position(boat);
    CAPTURE(moved.x);
    CAPTURE(moved.y);
    CHECK(distance_xy(moved, afloat) > 100);
    CHECK(distance_xy(moved, destination) < sim.grid().cell_size());
    CHECK(moved.z == doctest::Approx(*level));
    sim.execute(cmd::LeaveVehicle{pilot});
    game.run(1);
    REQUIRE(world.mover(pilot)->vehicle == boat);
    CHECK(world.mover(boat)->passengers == std::vector{pilot});
    CHECK(world.anim_state(boat).children.at("p1"));
    REQUIRE(game.order("ShipUpWater", boat, truck, {truck}));
    CHECK_FALSE(world.exists(boat));
    REQUIRE(world.mover(pilot));
    CHECK_FALSE(world.mover(pilot)->vehicle);
    CHECK_FALSE(sim.inside_water(pilot));
    CHECK(world.anim_state(truck).children.at("16_94_01_boot"));
    CHECK((world.flags(world.slot(truck)) & kCommandable) != 0);
    CHECK(shows_boat_launch(game, truck));
    CHECK(check_target(*game.host, sim, "TrailerDropShip", truck, {}, click).valid);
}

TEST_CASE("FUBMP: a fire service truck hitches, launches and returns a loaded trailer" *
          doctest::skip(!has_mod("FUBMP"))) {
    FreePlay game;
    game.load_collision = true;
    REQUIRE(game.start("FUBMP"));
    auto& sim = *game.sim;
    const auto& world = sim.world();
    // The mod's SpawnAll initializes the truck and trailer from FF0111
    // and FF0115. The trailer prototype has no commands before VCmdInit.
    game.run(40);
    const auto trucks = game.with_command("GetTrailer");
    const auto trailers = game.with_command("IsTrailer");
    REQUIRE(trucks.contains("01_74_01"));
    REQUIRE(trailers.contains("01_79_01"));
    const auto truck = trucks.at("01_74_01");
    const auto trailer = trailers.at("01_79_01");
    const auto yard = game.position(trailer) + Vec3{0, 800, 0}; // trailer's station turnaround
    REQUIRE(game.order_ground("VCmdAlarm", truck, yard));
    REQUIRE(has_command(sim, truck, "ALARM_DUMMY"));
    REQUIRE(game.order("GetTrailer", truck, trailer, {trailer}));
    // At 90 seconds the station approach can still be in progress. Wait for
    // the queued handover and trailer removal, with the same bound as dispatch.
    for (int i = 0; i < static_cast<int>(180 / sim.dt()) &&
                    (!world.mover(truck)->actions.empty() ||
                     (world.mover(trailer) && !world.mover(trailer)->actions.empty())); ++i)
        sim.tick();
    REQUIRE(world.mover(truck));
    REQUIRE(world.mover(truck)->actions.empty());
    REQUIRE_FALSE(world.exists(trailer));
    CHECK_FALSE(has_command(sim, truck, "GetTrailer"));
    REQUIRE(has_command(sim, truck, "DropTrailer"));
    REQUIRE(has_command(sim, truck, "TrailerDropShip"));
    CHECK(world.anim_state(truck).children.at("01_79_01_trailer"));
    CHECK(world.anim_state(truck).children.at("01_79_01_boot"));
    CHECK_FALSE(world.anim_state(truck).children.at("16_94_01_boot"));
    const auto& stages = sim.landing_stages();
    const auto ramp = std::find_if(stages.begin(), stages.end(),
                                   [](const auto& s) { return s.name == "LandingPoint1"; });
    REQUIRE(ramp != stages.end());
    const auto click = launch_target(sim, *ramp);
    REQUIRE(click);
    REQUIRE(game.order_ground("TrailerDropShip", truck, *click));
    for (int i = 0; i < static_cast<int>(180 / sim.dt()) && !world.mover(truck)->actions.empty(); ++i)
        sim.tick();
    const auto parked = game.position(truck);
    CAPTURE(parked.x);
    CAPTURE(parked.y);
    REQUIRE(world.mover(truck));
    const auto heading = world.mover(truck)->heading;
    CAPTURE(heading);
    CHECK(world.mover(truck)->actions.empty());
    CHECK(distance_xy(parked, ramp->centre) <= ramp->radius);
    const auto boats = game.with_command("ShipUpWater");
    REQUIRE(boats.contains("01_79_01"));
    const auto boat = boats.at("01_79_01");
    REQUIRE(world.mover(boat));
    CHECK(world.mover(boat)->max_passengers == 5);
    CHECK(world.mover(boat)->max_transports == 2);
    CHECK(world.owner(world.slot(boat)) == world.owner(world.slot(truck)));
    CHECK_FALSE(world.anim_state(truck).children.at("01_79_01_boot"));
    CHECK_FALSE(shows_boat_launch(game, truck));
    const auto afloat = game.position(boat);
    REQUIRE(sim.water_at(afloat));
    CHECK(sim.stage_at(true, afloat, false) == &*ramp);
    const auto surface = sim.water_height(afloat.x, afloat.y);
    REQUIRE(surface);
    CHECK(afloat.z == doctest::Approx(*surface));
    REQUIRE(game.order("ShipUpWater", boat, truck, {truck}));
    CHECK_FALSE(world.exists(boat));
    REQUIRE(world.anim_state(truck).children.at("01_79_01_boot"));
    CHECK(shows_boat_launch(game, truck));
    const auto expected = world.next_id();
    REQUIRE(game.order("DropTrailer", truck, truck));
    const auto detached = game.with_command("IsTrailer");
    REQUIRE(detached.contains("01_79_01"));
    const auto returned = detached.at("01_79_01");
    CHECK(returned != trailer);
    CHECK(returned == expected);
    REQUIRE(world.anim_state(returned).children.contains("boot"));
    CHECK(world.anim_state(returned).children.at("boot"));
    CHECK_FALSE(has_command(sim, truck, "TrailerDropShip"));
    CHECK(has_command(sim, truck, "GetTrailer"));
}

TEST_CASE("FUBMP: OnExplode vetoes vehicle explosions in freeplay" *
          doctest::skip(!has_mod("FUBMP"))) {
    const std::filesystem::path game = std::getenv("OE_GAME_DIR");
    const auto folder = mod_path("FUBMP");
    vfs::Vfs vfs;
    auto base = vfs::DirectoryMount::open(game / "Data");
    auto mod = vfs::DirectoryMount::open(folder);
    REQUIRE(base);
    REQUIRE(mod);
    vfs.add_mount("base", std::move(*base));
    vfs.add_mount("mod", std::move(*mod));
    SimSetup setup;
    setup.freeplay = true;
    Simulation sim(setup);
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    // Load only the mission object. OnLoad expects the entire station layout.
    const char* path = nullptr;
    SUBCASE("single player") { path = "Scripts/Game/Mission/fp_freeplay.script"; }
    SUBCASE("multiplayer") { path = "Scripts/Game/Mission/mp_freeplay.script"; }
    REQUIRE(path);
    const auto sid = (*host)->load(path);
    REQUIRE_MESSAGE(sid, sid.error().message);
    const auto car = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "car", {}, 0, kNoPlayer});
    sim.execute(cmd::Explode{car});
    sim.tick();
    REQUIRE(sim.mission_calls_made(MissionCall::Kind::Explode) == 1);
    for (const auto& event : sim.events()) CHECK_FALSE(std::holds_alternative<event::Exploded>(event));
}

TEST_CASE("KH Next Gen: police station vehicles finish turning into tight bays" *
          doctest::skip(!has_mod("Kralovske Hradiste Next Gen"))) {
    FreePlay game;
    game.load_collision = true;
    REQUIRE(game.start("Kralovske Hradiste Next Gen"));
    game.run(90);
    const auto& world = game.sim->world();
    int checked = 0;
    for (std::uint32_t s = 0; s < world.size(); ++s) {
        if (world.kind(s) != ObjectKind::Vehicle) continue;
        const std::string_view name = world.name(s);
        if (name.rfind("PP_10_", 0) != 0 || name == "PP_10_10") continue;
        const float h = heading_of(world.rotation(s)) * 180.0f / kPi;
        const float expected =
            (name == "PP_10_01" || name == "PP_10_02" || name == "PP_10_03" || name == "PP_10_04") ? 0.0f : -90.0f;
        CAPTURE(name);
        CHECK(h == doctest::Approx(expected).epsilon(1.0f));
        ++checked;
    }
    CHECK(checked == 10);
    CHECK(game.errors.empty());
}

TEST_CASE("Rosenburg: initialize the roll containers and load, unload and deploy a portable pump" *
          doctest::skip(!has_mod("ROBMP"))) {
    FreePlay game;
    game.load_collision = true;
    REQUIRE(game.start("ROBMP"));
    game.run(30);
    auto& sim = *game.sim;
    const auto& world = sim.world();
    Snapshot snap;
    sim.write_snapshot(snap);
    ObjectId pump_cart{}, truck{};
    int carts = 0;
    for (const auto& unit : snap.spawned) {
        if (unit.name == "54_73_01" && unit.vehicle) truck = unit.id;
        if (!unit.name.starts_with("RC_")) continue;
        CAPTURE(unit.name);
        ++carts;
        CHECK(has_command(sim, unit.id, "VCmdDebug"));
        const auto helper = std::find_if(game.map.objects.begin(), game.map.objects.end(),
                                         [&](const auto& o) { return o.name == "P_" + unit.name; });
        REQUIRE(helper != game.map.objects.end());
        const Vec3 at = game.position(unit.id);
        CHECK(at.x == doctest::Approx(helper->position.x));
        CHECK(at.y == doctest::Approx(helper->position.y));
        if (unit.name == "RC_TS_01") pump_cart = unit.id;
    }
    REQUIRE(carts == 10);
    REQUIRE(pump_cart);
    REQUIRE(truck);

    // Stage a dispatched truck outside its bay. The lift refuses to load in the garage.
    const ObjectId crew = game.spawn(ObjectKind::Person, "mod:Prototypes/Persons/__ Rosenburg/FWM.e4p",
                                     "54_73_01", pump_cart, 80, 0);
    sim.execute(cmd::SetPosition{truck, game.position(truck) + Vec3{1000, 0, 0}});
    sim.execute(cmd::AssignCommand{truck, "ALARM_DUMMY"});
    REQUIRE(game.order("DriveAwayPerson", crew, pump_cart));
    REQUIRE(sim.persons().find(crew));
    REQUIRE(sim.persons().find(crew)->leading == pump_cart);
    REQUIRE(game.order("PutInCar", crew, truck));
    game.run(25);
    REQUIRE((world.flags(world.slot(pump_cart)) & kInVehicle) != 0);
    REQUIRE(game.order("RCRemoveFromVehicle", truck, truck));
    game.run(10);
    REQUIRE((world.flags(world.slot(pump_cart)) & kInVehicle) == 0);
    REQUIRE(game.order("RCPlaceTS", pump_cart, pump_cart));
    game.run(5);
    const auto pumps = game.with_command("FOXTSOpen");
    REQUIRE(pumps.contains("TS"));
    const ObjectId pump = pumps.at("TS");
    REQUIRE(game.order("RCPlaceTS", pump_cart, pump));
    CHECK_FALSE(world.exists(pump));
    game.report();
    CHECK(game.errors.empty());
}

TEST_CASE("Rosenburg: two stations answer a call and a staffed engine reaches the incident" *
          doctest::skip(!has_mod("ROBMP"))) {
    FreePlay game;
    game.load_collision = true;
    // With this seed the installed 1.1 mod starts with incident 13, alarm list 21+31.
    seed_script_random(1);
    REQUIRE(game.start("ROBMP"));
    game.run(30);
    auto& sim = *game.sim;
    const auto& world = sim.world();
    for (int i = 1; i <= 6; ++i) {
        CAPTURE(i);
        REQUIRE(sim.group(i).size() == 1);
    }
    const auto desk = sim.group(6).front();
    const auto board = sim.group(5).front();
    const auto station = sim.group(2).front();
    REQUIRE(has_command(sim, desk, "FOXCMStart"));
    REQUIRE(game.order("FOXCMStart", desk, desk));
    game.run(120);
    REQUIRE(has_command(sim, board, "place_52_42_01"));
    REQUIRE(has_command(sim, board, "place_53_42_01"));
    Snapshot snap;
    sim.write_snapshot(snap);
    ObjectId engine{}, incident{};
    bool driver = false, second_station = false;
    for (const auto& unit : snap.spawned) {
        if (unit.name == "FOXCM WAIT OBJECT") incident = unit.id;
        if (unit.name == "52_42_01" && unit.vehicle) engine = unit.id;
        if (!unit.name.starts_with("FFPerson") || !has_command(sim, unit.id, "FFenc")) continue;
        if (unit.name.starts_with("FFPerson2") && has_command(sim, unit.id, "FFencMA")) driver = true;
        if (unit.name.starts_with("FFPerson3")) second_station = true;
    }
    REQUIRE(driver);
    REQUIRE(second_station);
    REQUIRE(incident);
    REQUIRE(engine);
    const auto destination = game.position(incident);
    REQUIRE(game.order_ground("place_52_42_01", board, destination));
    REQUIRE(game.order("ROBAusrucken", station, station));
    // Dispatch includes crew boarding and the drive across town. Wait for
    // arrival, keeping the distance check even if the order ends early.
    for (int second = 0; second < 240; ++second) {
        REQUIRE(world.mover(engine));
        if (distance_xy(game.position(engine), destination) < 300 && world.mover(engine)->actions.empty()) break;
        game.run(1);
    }
    REQUIRE(world.mover(engine));
    CHECK(distance_xy(game.position(engine), destination) < 300);
    const auto crew = world.mover(engine)->passengers;
    REQUIRE_FALSE(crew.empty());
    REQUIRE(game.order("EmptyCar", engine, engine));
    game.run(15);
    CHECK(world.mover(engine)->passengers.empty());
    for (const auto id : crew) {
        REQUIRE(world.exists(id));
        CHECK((world.flags(world.slot(id)) & (kHidden | kInVehicle)) == 0);
    }
    game.report();
    CHECK(game.errors.empty());
}

TEST_CASE("Elisa City: free play hides the staged callouts" * doctest::skip(!has_mod("Elisa City"))) {
    FreePlay game;
    REQUIRE(game.start("Elisa City"));
    const auto& world = game.sim->world();
    std::map<ObjectId, float> life;
    ObjectId wreck, occupant;
    for (const auto& person : game.sim->persons().all()) {
        if (!person.injured) continue;
        const auto slot = world.slot(person.id);
        CAPTURE(world.name(slot));
        CHECK((world.flags(slot) & kHidden) != 0);
        life.emplace(person.id, person.life);
        if (!world.name(slot).starts_with("Entrap_")) continue;
        const auto vehicle = world.mover(person.id)->vehicle;
        REQUIRE(world.mover(vehicle));
        CHECK(world.mover(vehicle)->enclosed_person == person.id);
        CHECK((world.flags(world.slot(vehicle)) & kHidden) != 0);
        wreck = vehicle;
        occupant = person.id;
    }
    REQUIRE(wreck);
    REQUIRE(occupant);

    game.run(2);
    for (const auto& [id, initial] : life) {
        REQUIRE(game.sim->persons().find(id));
        CAPTURE(world.name(world.slot(id)));
        CHECK(game.sim->persons().find(id)->life == initial);
    }

    game.sim->execute(cmd::SetHidden{wreck, false});
    CHECK((world.flags(world.slot(wreck)) & kHidden) == 0);
    CHECK(world.mover(occupant)->vehicle == wreck);
    CHECK((world.flags(world.slot(occupant)) & kHidden) != 0);
    game.sim->execute(cmd::RemoveEnclosedPerson{wreck});
    game.sim->tick();
    CHECK_FALSE(world.mover(wreck)->enclosed_person);
    CHECK_FALSE(world.mover(occupant)->vehicle);
    CHECK((world.flags(world.slot(occupant)) & (kHidden | kInVehicle)) == 0);
    CHECK(game.sim->persons().find(occupant)->injured);
}

TEST_CASE("BFERF: DLK crew board from the cab side, climb out and pack up to drive" *
          doctest::skip(!has_mod("BFERF v1.0.2"))) {
    FreePlay game;
    game.load_collision = true;
    REQUIRE(game.start("BFERF v1.0.2"));
    auto& sim = *game.sim;
    const auto& roads = sim.roads().nodes();
    const auto start = std::ranges::find_if(roads, [&](Vec3 at) {
        return sim.grid().line_passable(MoverClass::SquadCar, at, at + Vec3{900, 0, 0}) &&
               sim.grid().line_passable(MoverClass::Squad, at - Vec3{700, 0, 0}, at + Vec3{650, 200, 0});
    });
    REQUIRE(start != roads.end());
    const auto truck = game.spawn(ObjectKind::Vehicle, "mod:Prototypes/Vehicles/__ Feuerwehr/DLK_01_1.e4p",
                                  "01_33_01", kNoObject, start->x, start->y);
    constexpr auto crew = "mod:Prototypes/Persons/__ Bieberfelde/FFM.e4p";
    const auto driver = game.spawn(ObjectKind::Person, crew, "01_33_01", truck, 0, 0);
    sim.execute(cmd::AddPassenger{truck, driver});
    REQUIRE(sim.world().mover(driver)->vehicle == truck);
    // The basket hangs in front of the cab: the script sends a firefighter standing beside it there.
    const auto ff = game.spawn(ObjectKind::Person, crew, "01_33_01", truck, 650, 200);
    REQUIRE(has_command(sim, ff, "EnterBasket"));
    REQUIRE(game.order("EnterBasket", ff, truck, {truck}));
    REQUIRE(sim.world().ladder(truck).installed);
    REQUIRE(sim.in_basket(ff));
    CHECK(sim.world().anim_state(truck).animation == "dlk_support_out");
    CHECK(has_command(sim, truck, "ZZ_empty")); // ZZ_Schnitt registered the basket connection.
    const auto destination = game.position(truck) + Vec3{600, 0, 0};
    CHECK_FALSE(check_target(*game.host, sim, "MoveTo", truck, kNoObject, destination).valid);
    CHECK(has_command(sim, ff, "BasketDown"));
    REQUIRE(game.order_ground("BasketDown", ff, game.position(truck) + Vec3{-700, 200, 0}));
    CHECK_FALSE(sim.in_basket(ff));
    REQUIRE(game.order_ground("MoveTo", truck, destination));
    CHECK_FALSE(sim.world().ladder(truck).installed);
    CHECK(sim.world().anim_state(truck).animation == "dlk_support_in");
    CAPTURE(start->x);
    CAPTURE(start->y);
    CHECK(game.position(truck).x > start->x + 200);
}

TEST_CASE("BFERF: rescue dog follows the handler, searches, returns and boards the van" *
          doctest::skip(!has_mod("BFERF v1.0.2"))) {
    FreePlay game;
    REQUIRE(game.start("BFERF v1.0.2"));
    auto& sim = *game.sim;
    const auto& world = sim.world();
    const auto& roads = sim.roads().nodes();
    const auto start = std::ranges::find_if(roads, [&](Vec3 at) {
        return sim.grid().line_passable(MoverClass::Squad, at - Vec3{600, 0, 0}, at + Vec3{1900, 0, 0});
    });
    REQUIRE(start != roads.end());
    const auto van = game.spawn(ObjectKind::Vehicle,
                                "mod:Prototypes/Vehicles/__RD_LANDKREIS/RHuF_BFE_RD_559_1.e4p",
                                "51_59_01", kNoObject, start->x, start->y);
    constexpr auto crew = "mod:Prototypes/Persons/__ Bieberfelde/RHF_JUH.e4p";
    const auto handler = game.spawn(ObjectKind::Person, crew, "51_59_01", van, 400, 0);
    constexpr auto rescue = "mod:Prototypes/Persons/Ambulance/rescuedog.e4p";
    const auto dog = game.spawn(ObjectKind::Person, rescue, "51_59_01", van, 0, 0);
    const auto second = game.spawn(ObjectKind::Person, rescue, "51_59_01", van, 0, 0);
    REQUIRE(sim.persons().find(dog));
    REQUIRE(sim.persons().find(dog)->rescue_dog);
    sim.execute(cmd::SetMaxTransports{van, 2});
    sim.execute(cmd::AddTransport{van, dog});
    sim.execute(cmd::AddTransport{van, second});
    REQUIRE(world.mover(dog)->vehicle == van);
    REQUIRE(game.order("GetDog", handler, van, {dog}));
    REQUIRE_FALSE(world.mover(dog)->vehicle);
    REQUIRE(world.mover(handler)->linked == dog);
    REQUIRE(sim.persons().find(handler)->leading == dog);
    REQUIRE(sim.persons().find(dog)->led_by == handler);
    CHECK(world.mover(second)->vehicle == van);
    CHECK(has_command(sim, handler, "SendDog"));
    CHECK(has_command(sim, handler, "CallDog"));
    CHECK(has_command(sim, handler, "RemDog"));
    const Vec3 goal = game.position(van) + Vec3{900, 0, 0};
    REQUIRE(game.order_ground("MoveTo", handler, goal));
    CHECK(distance_xy(game.position(handler), goal) < 150);
    CHECK(distance_xy(game.position(dog), goal) < 250);

    const auto victim = game.spawn(ObjectKind::Person, crew, "victim", van, 1800, 0);
    sim.execute(cmd::InjurePerson{victim, InjuryReason::Shot});
    REQUIRE(game.order("SendDog", handler, handler, {dog}));
    CHECK_FALSE(sim.persons().find(handler)->leading);
    CHECK(distance_xy(game.position(dog), game.position(victim)) < 300);
    REQUIRE(game.order("CallDog", handler, handler, {dog}));
    CHECK(sim.persons().find(handler)->leading == dog);
    REQUIRE(game.order("RemDog", handler, van, {dog}));
    CHECK(world.mover(dog)->vehicle == van);
    CHECK(world.mover(van)->transports.size() == 2);
    CHECK_FALSE(sim.persons().find(handler)->leading);
    CHECK_FALSE(sim.persons().find(dog)->led_by);
}

TEST_CASE("FUBMP: a BFT walks off the bank, dives at Dive04, lifts a casualty and swims ashore" *
          doctest::skip(!has_mod("FUBMP"))) {
    FreePlay game;
    game.load_collision = true;
    REQUIRE(game.start("FUBMP"));
    auto& sim = *game.sim;
    const auto& world = sim.world();
    std::size_t site = 0;
    while (site < sim.num_virtual_objects() && sim.virtual_object_name(site) != "Dive04") ++site;
    REQUIRE(site < sim.num_virtual_objects());
    Vec3 click = sim.virtual_object_position(site);
    const auto z = sim.water_height(click.x, click.y);
    REQUIRE(z);
    click.z = *z;
    REQUIRE(sim.is_submergible(click));
    // A Squad cell can be a flooded street or the deck of a structure.
    // Stage on a dry walkable bank outside the mapped water polygon.
    std::optional<Vec3> shore;
    float nearest = 2000;
    const auto& grid = sim.grid();
    for (std::uint32_t cell = 0; cell < grid.width() * grid.height(); ++cell) {
        auto at = grid.cell_center(cell);
        const float gap = distance_xy(at, click);
        if (gap >= nearest || !grid.passable(MoverClass::Squad, at.x, at.y)) continue;
        at.z = sim.ground_height(at.x, at.y);
        if (sim.water_at(at) || grid.deck_height(at.x, at.y)) continue;
        shore = at;
        nearest = gap;
    }
    REQUIRE(shore);
    const Vec3 bank = *shore;
    REQUIRE_FALSE(sim.water_at(bank));
    const auto diver = world.next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "mod:Prototypes/Persons/__ Bieberfelde/BFT.e4p",
                           "rescuer", bank, 0, PlayerId{1}});
    REQUIRE(has_command(sim, diver, "Dive"));
    REQUIRE(has_command(sim, diver, "FOX_Bin_Taucher"));
    REQUIRE_FALSE(sim.inside_water(diver));
    // Stage the mod's enclosure format. Its search identifies occupants by
    // name, command and flag, independently of the engine's enclosed_person.
    const auto submerged = sim.virtual_object_position(site);
    const auto wreck = world.next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "mod:Prototypes/Vehicles/Wrecks/carwreck03.e4p",
                           "submerged_car", submerged, 0, kNoPlayer});
    const auto victim = world.next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "mod:Prototypes/Persons/Civil/civilman01.e4p",
                           "submerged_car_P", submerged, 0, kNoPlayer});
    sim.execute(cmd::SetPersonValue{victim, PersonValue::Role, static_cast<float>(PersonRole::Drowning)});
    sim.execute(cmd::SetObjectFlags{wreck, sim.object_flags(wreck) | 1u});
    sim.execute(cmd::SetObjectFlags{victim, sim.object_flags(victim) | 8192u});
    sim.execute(cmd::AssignCommand{wreck, "FOXTHPENC1"});
    sim.execute(cmd::AssignCommand{victim, "FOXTHPENC1"});
    REQUIRE((world.flags(world.slot(victim)) & kHidden) != 0);
    const auto dive = run_command(*game.host, sim, "Dive", diver, {}, click);
    CAPTURE(dive.refused);
    REQUIRE(dive.ran);
    const auto& queue = world.mover(diver)->actions;
    REQUIRE(queue.size() >= 2);
    CHECK(queue[0].type == Action::Type::Move);
    CHECK(queue[1].type == Action::Type::ExecuteCommand);
    bool descent = false, ascent = false;
    bool held_hidden = false, revealed = false;
    int under = 0;
    for (int tick = 0; tick < static_cast<int>(90 / sim.dt()); ++tick) {
        sim.tick();
        const auto& current = world.mover(diver)->actions;
        if (current.empty()) break;
        const auto& a = current.front();
        if (a.type != Action::Type::WaterAir || !a.started) continue;
        REQUIRE(sim.is_in_virtual_object(site, game.position(diver)));
        REQUIRE((sim.object_flags(victim) & 8192u) == 0);
        if (world.flags(world.slot(victim)) & kHidden) held_hidden = true;
        else revealed = true;
        CHECK(game.position(diver).z == doctest::Approx(*z));
        if (sim.animation_name(a.path) == "diverdown") descent = true;
        if (sim.animation_name(a.path) == "diverup") ascent = true;
        if ((world.flags(world.slot(diver)) & kHidden) != 0) ++under;
    }
    for (const auto& error : game.errors) MESSAGE(error);
    REQUIRE(world.mover(diver)->actions.empty());
    CHECK(descent);
    CHECK(ascent);
    CHECK(std::abs(static_cast<float>(under) * sim.dt() - 15) <= sim.dt());
    REQUIRE(sim.inside_water(diver));
    REQUIRE((world.flags(world.slot(diver)) & kHidden) == 0);
    REQUIRE(has_command(sim, wreck, "FOXDummyHasZugang"));
    CHECK_FALSE(has_command(sim, wreck, "FOXTHPENC1"));
    CHECK((sim.object_flags(wreck) & 1u) == 0);
    REQUIRE(has_command(sim, victim, "FOXCMWATER"));
    REQUIRE(held_hidden);
    REQUIRE(revealed);
    REQUIRE((world.flags(world.slot(victim)) & kHidden) == 0);
    REQUIRE(sim.water_at(game.position(victim)));
    CHECK(game.position(victim).z == doctest::Approx(*z));
    REQUIRE(sim.persons().find(victim)->injured);
    REQUIRE(game.order("Lift", diver, victim));
    REQUIRE(sim.persons().find(victim)->carried_by == diver);
    CHECK_FALSE(check_target(*game.host, sim, "UnloadPerson", diver, diver, click).valid);
    REQUIRE(game.order_ground("MoveTo", diver, bank));
    REQUIRE_FALSE(sim.inside_water(diver));
    CHECK(distance_xy(game.position(diver), bank) < sim.grid().cell_size());
    REQUIRE(game.order("UnloadPerson", diver, diver));
    CHECK_FALSE(sim.persons().find(victim)->carried_by);
    CHECK_FALSE(sim.persons().find(victim)->drowning());
    CHECK(sim.persons().find(victim)->injured);
}

TEST_CASE("FUBMP: a commandless TLF monitor auto-targets with the mod's action and flow" *
          doctest::skip(!has_mod("FUBMP"))) {
    FreePlay game;
    REQUIRE(game.start("FUBMP"));
    auto& sim = *game.sim;
    REQUIRE(game.host->find_command("Extinguish"));
    const auto target = game.spawn(ObjectKind::Vehicle, "mod:Prototypes/Vehicles/__RD_LANDKREIS/BGF_DLRG_1.e4p",
                                   "burning", {}, 0, 0);
    const auto monitor = game.spawn(ObjectKind::Vehicle, "mod:Prototypes/Vehicles/__ Feuerwehr/TLF_WERFER.e4p",
                                    "monitor", target, 500, 0);
    REQUIRE(sim.vehicle_type(monitor) == 8);
    REQUIRE_FALSE(has_command(sim, monitor, "Extinguish"));
    sim.execute(cmd::SetCombat{monitor, CombatValue::AutoTarget, 0, {}});
    sim.execute(cmd::Ignite{target, {}, 0});
    game.run(1);
    REQUIRE(sim.fire().is_burning(target));
    REQUIRE(sim.world().mover(monitor)->actions.empty());
    sim.execute(cmd::SetCombat{monitor, CombatValue::AutoTarget, 1, {}});
    bool sprayed = false;
    for (int tick = 0; tick < static_cast<int>(5 / sim.dt()); ++tick) {
        sim.tick();
        const auto& queue = sim.world().mover(monitor)->actions;
        if (queue.empty() || queue.front().type != Action::Type::Extinguish) continue;
        const auto& a = queue.front();
        CHECK(a.other == target);
        CHECK(a.auto_extinguish);
        CHECK(action_class_name(a) == "EActionExtinguish");
        CHECK(a.value == doctest::Approx(18 * sim.fire().params().legacy_flow_per_energy));
        Snapshot frame;
        sim.write_snapshot(frame);
        for (const auto& jet : frame.agent_jets) {
            if (jet.source != monitor) continue;
            CHECK(jet.flow == doctest::Approx(a.value));
            sprayed = true;
        }
        if (sprayed) break;
    }
    for (const auto& error : game.errors) MESSAGE(error);
    REQUIRE(sprayed);
    sim.execute(cmd::SetCombat{monitor, CombatValue::AutoTarget, 0, {}});
    game.run(1);
    CHECK(sim.world().mover(monitor)->actions.empty());
}

TEST_CASE("FUBMP: a connected hand line attacks in place at the mod's hose flow" *
          doctest::skip(!has_mod("FUBMP"))) {
    FreePlay game;
    REQUIRE(game.start("FUBMP"));
    auto& sim = *game.sim;
    const auto target = game.spawn(ObjectKind::Vehicle, "mod:Prototypes/Vehicles/__RD_LANDKREIS/BGF_DLRG_1.e4p",
                                   "burning", {}, 0, 0);
    const auto ff = game.spawn(ObjectKind::Person, "mod:Prototypes/Persons/__ Bieberfelde/FFM.e4p",
                               "firefighter", target, 0, 400);
    const auto source = game.spawn(ObjectKind::Object, "mod:Prototypes/Objects/Street/hydrant02.e4p",
                                   "water", ff, 0, 80);
    REQUIRE(sim.is_hydrant(source));
    sim.execute(cmd::SetEquipment{ff, model::kEquipFireHose});
    sim.execute(cmd::UseEquipment{ff, source, 0, {}, 0, ActionInsert::NewList});
    game.run(1);
    REQUIRE(sim.hose_of(ff));
    REQUIRE(sim.hose_of(ff)->source == source);
    const auto start = game.position(ff);
    sim.execute(cmd::SetCombat{ff, CombatValue::AutoTarget, 1, {}});
    sim.execute(cmd::Ignite{target, {}, 0});
    bool sprayed = false;
    for (int tick = 0; tick < static_cast<int>(5 / sim.dt()); ++tick) {
        sim.tick();
        REQUIRE(distance_xy(game.position(ff), start) < 0.01f);
        Snapshot frame;
        sim.write_snapshot(frame);
        for (const auto& jet : frame.agent_jets) {
            if (jet.source != ff) continue;
            const auto& q = sim.world().mover(ff)->actions;
            REQUIRE_FALSE(q.empty());
            CHECK(q.front().auto_extinguish);
            CHECK(q.front().other == target);
            CHECK(action_class_name(q.front()) == "EActionExtinguish");
            CHECK(jet.flow == doctest::Approx(5 * sim.fire().params().legacy_flow_per_energy));
            sprayed = true;
        }
        if (sprayed) break;
    }
    REQUIRE(sprayed);
}

TEST_CASE("Beaverhead: a pumped hand line draws water from the engine's tank" *
          doctest::skip(!has_mod("Beaverhead County Modification V1.5"))) {
    FreePlay game;
    REQUIRE(game.start("Beaverhead County Modification V1.5"));
    auto& sim = *game.sim;
    const auto engine = game.spawn(ObjectKind::Vehicle,
                                   "mod:Prototypes/Vehicles/02 LA Fire Department/fire_engine1.e4p", "engine", {}, 0, 0);
    REQUIRE(has_command(sim, engine, "VcmdPumpSwitch"));
    // The free play scanner finds new vehicles every 30 s and staggers their first tank updates.
    for (int i = 0; i < static_cast<int>(90 / sim.dt()) && !has_command(sim, engine, "DummyWater100Perc"); ++i)
        sim.tick();
    REQUIRE(has_command(sim, engine, "VcmdWaterSupply"));
    REQUIRE(has_command(sim, engine, "DummyWater100Perc"));

    const char* crew = "mod:Prototypes/Persons/02 LA Fire Department/ff_emt.e4p";
    const auto pump = game.spawn(ObjectKind::Person, crew, "operator", engine, 0, -180);
    const auto ff = game.spawn(ObjectKind::Person, crew, "attack", engine, 0, 180);
    REQUIRE(game.order("PcmdPumpSwitch", pump, engine));
    REQUIRE(has_command(sim, engine, "DummyPumpEnabled"));
    REQUIRE(game.order("GetFirehose", ff, engine));
    REQUIRE(game.order("AttachFireHose", ff, engine));
    REQUIRE(sim.hose_of(ff));
    REQUIRE(sim.hose_of(ff)->source == engine);

    // Cooling keeps the line flowing across updates. The immediate reply is a band.
    // The helper reports gallons on its next update, with the percentage from before the debit.
    const auto target = game.spawn(ObjectKind::Vehicle,
                                   "mod:Prototypes/Vehicles/02 LA Fire Department/brush_truck.e4p", "target", ff, 0, 500);
    sim.execute(cmd::CoolAction{ff, target});
    for (const auto* expected : {"Water level: 994 gal. (100%)", "Water level: 988 gal. (99%)"}) {
        REQUIRE(press_command(*game.host, sim, "VcmdWaterSupply", engine).ran);
        for (int i = 0; i < static_cast<int>(3 / sim.dt()) && has_command(sim, engine, "DummyCheckWaterSupply"); ++i)
            sim.tick();
        REQUIRE_FALSE(sim.messages().empty());
        CHECK(sim.messages().back().text == expected);
    }
    REQUIRE(has_command(sim, engine, "DummyPumpEnabled"));
    CHECK_FALSE(has_command(sim, engine, "DummyWater100Perc"));

    // The button changes only after the tank has fallen below 80%.
    for (int i = 0; i < static_cast<int>(80 / sim.dt()) && !has_command(sim, engine, "DummyWater80Perc"); ++i)
        sim.tick();
    REQUIRE(has_command(sim, engine, "DummyWater80Perc"));
    REQUIRE(press_command(*game.host, sim, "VcmdWaterSupply", engine).ran);
    CHECK(sim.messages().back().text == "Water level: around 80%.");
    const auto bar = command_bar(*game.host, sim, {&engine, 1});
    CHECK(std::ranges::any_of(bar, [](const auto& button) { return button.icon == "water80"; }));
}
