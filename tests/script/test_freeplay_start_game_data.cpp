// The free-play start of BFERF and KH, run unchanged: the mods' own scripts create every
// station's vehicles, give them their commands and move them to the map's spots. Needs
// OE_GAME_DIR and the mods next to it; skipped otherwise. docs/sim.md, "Free play start".

#include "oe/script/legacy_api_table.hpp"

#include "oe/codec/legacy/e4m.hpp"
#include "oe/codec/legacy/ui.hpp"
#include "oe/codec/legacy/units.hpp"
#include "oe/script/legacy_command_dispatch.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

std::string folded(std::string s) {
    for (char& c : s) c = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    return s;
}

bool has_command(const Simulation& sim, ObjectId id, const char* command) {
    for (const ObjectCommand& c : sim.world().commands(sim.world().slot(id))) {
        if (folded(c.name) == folded(command)) return true;
    }
    return false;
}

struct FreePlay {
    vfs::Vfs vfs;
    codec::legacy::FileReader read;
    model::Map map;
    std::unique_ptr<Simulation> sim;
    std::unique_ptr<LegacyScriptHost> host;
    model::StringTable strings;
    std::vector<std::string> errors;

    // False if the mod is not there.
    bool start(const char* mod_folder) {
        std::filesystem::path game = std::getenv("OE_GAME_DIR");
        if (std::filesystem::is_directory(game / "Data")) game /= "Data";
        const std::filesystem::path mod =
            std::filesystem::path(std::getenv("OE_GAME_DIR")).parent_path().parent_path() / "mods" / mod_folder;
        if (!std::filesystem::exists(mod)) {
            MESSAGE("skipped, mod not found: ", mod_folder);
            return false;
        }
        auto base = vfs::DirectoryMount::open(game);
        auto m = vfs::DirectoryMount::open(mod);
        REQUIRE(base);
        REQUIRE(m);
        vfs.add_mount("base", std::move(*base));
        vfs.add_mount("mod1", std::move(*m));
        read = [this](const std::string& p) -> std::optional<Bytes> {
            auto r = vfs.read(p);
            return r ? std::optional<Bytes>(std::move(*r)) : std::nullopt;
        };
        const auto map_bytes = read("mod:Maps/freeplay.e4m");
        REQUIRE(map_bytes);
        auto parsed = codec::legacy::read_e4m(*map_bytes);
        REQUIRE(parsed);
        map = std::move(*parsed);
        auto seats_xml = vfs.read("Specs/vehicles.xml");
        REQUIRE(seats_xml);
        auto seats = codec::legacy::read_vehicle_seats(*seats_xml);
        REQUIRE(seats);
        SimSetup setup;
        setup.freeplay = true;
        setup.units = codec::legacy::unit_prototypes(read, map, *seats);
        setup.load_prototype = [this, seats = *seats](const std::string& path) {
            return codec::legacy::prototype_data(read, path, seats);
        };
        sim = std::make_unique<Simulation>(map, setup);

        LegacyScriptHost::Options options;
        options.on_message = [this](const ScriptMessage& msg) {
            if (msg.severity == ScriptMessage::Severity::Error) {
                errors.push_back(msg.file + ":" + std::to_string(msg.line) + ": " + msg.text);
            }
        };
        auto created = LegacyScriptHost::create(vfs, std::move(options));
        REQUIRE(created);
        host = std::move(*created);
        host->set_simulation(sim.get());
        strings = codec::legacy::load_string_tables(read, "us", nullptr);
        host->set_game_string([this](std::string_view key) -> std::optional<std::string> {
            const std::string* s = strings.find(key);
            return s ? std::optional<std::string>(*s) : std::nullopt;
        });
        for (const auto& path : vfs.list()) {
            const std::string f = folded(path);
            if (f.starts_with("scripts/game/command/") && f.ends_with(".script")) {
                (void)host->load(path);
            }
        }
        for (std::size_t i = 0; i < legacy_api::kFunctionCount; ++i) legacy_api::g_call_counts[i] = 0;
        errors.clear(); // what did not load is test_legacy_scripts_game_data's business

        const auto started = host->start_mission("Scripts/Game/Mission/fp_freeplay.script");
        CAPTURE(started ? std::string() : started.error().message);
        REQUIRE(started);
        return true;
    }

    ~FreePlay() {
        if (host) host->set_simulation(nullptr);
    }

    void run(float seconds) {
        for (int i = 0; i < static_cast<int>(seconds / sim->dt()); ++i) sim->tick();
    }

    Vec3 position(ObjectId id) const { return sim->world().position(sim->world().slot(id)); }

    // A new person, vehicle or object `dx`, `dy` from `near`.
    ObjectId spawn(ObjectKind kind, const std::string& prototype, const std::string& name, ObjectId near, float dx,
                   float dy) {
        const ObjectId id = sim->world().next_id();
        const Vec3 at = near == kNoObject ? Vec3{} : position(near);
        sim->execute(cmd::Spawn{kind, prototype, name, {at.x + dx, at.y + dy, at.z}, 0, PlayerId{1}});
        run(0.1f);
        return id;
    }

    // Runs `command` of `who` on `target` and waits until every one of `busy` has done its actions.
    bool order(const char* command, ObjectId who, ObjectId target, std::vector<ObjectId> busy = {}) {
        const CommandRun r = run_command(*host, *sim, command, who, target, position(target));
        if (!r.ran) {
            MESSAGE(std::string(command), " refused: ", std::string(r.refused));
            return false;
        }
        busy.push_back(who);
        for (int i = 0; i < static_cast<int>(90 / sim->dt()); ++i) {
            sim->tick();
            bool working = false;
            for (const ObjectId id : busy) {
                const Mover* m = sim->world().mover(id);
                working = working || (m && !m->actions.empty());
            }
            if (!working && i > 30) break;
        }
        return true;
    }

    // Vehicles made since the start, by prototype name, that have `command`.
    std::map<std::string, ObjectId> with_command(const char* command) const {
        Snapshot snap;
        sim->write_snapshot(snap);
        std::map<std::string, ObjectId> out;
        for (const auto& s : snap.spawned) {
            if (s.vehicle && has_command(*sim, s.id, command)) out.emplace(s.name, s.id);
        }
        return out;
    }

    void report() {
        std::string stubs;
        for (std::size_t i = 0; i < legacy_api::kFunctionCount; ++i) {
            const auto& f = legacy_api::kFunctions[i];
            if (!f.implemented && legacy_api::g_call_counts[i] > 0) {
                stubs += std::string("\n  ") + f.signature + " x" + std::to_string(legacy_api::g_call_counts[i]);
            }
        }
        MESSAGE("stubs called:", stubs);
        std::string text;
        std::set<std::string> seen;
        for (const auto& e : errors) {
            if (seen.insert(e).second && seen.size() <= 20) text += "\n  " + e;
        }
        MESSAGE("script errors (", errors.size(), "):", text);
    }
};

} // namespace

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
    CHECK(has_command(sim, engine, "ZZ_pumpon"));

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
