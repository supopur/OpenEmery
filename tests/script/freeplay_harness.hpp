// A KH or BFERF free play in a test: the mod's own start scripts, its commands, and orders
// to units. Needs OE_GAME_DIR and the mods next to it.
#pragma once

#include "oe/script/legacy_api_table.hpp"

#include "oe/codec/legacy/e4m.hpp"
#include "oe/codec/legacy/fire.hpp"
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

namespace freeplay_test {

inline std::string folded(std::string s) {
    for (char& c : s) c = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    return s;
}

inline bool has_command(const Simulation& sim, ObjectId id, const char* command) {
    for (const ObjectCommand& c : sim.world().commands(sim.world().slot(id))) {
        if (folded(c.name) == folded(command)) return true;
    }
    return false;
}

struct FreePlay {
    vfs::Vfs vfs;
    codec::legacy::FileReader read;
    model::Map map;
    std::optional<model::FireMaterials> materials, base_materials;
    std::unique_ptr<Simulation> sim;
    std::unique_ptr<LegacyScriptHost> host;
    model::StringTable strings;
    std::vector<std::string> errors;

    // False if the mod is not there.
    bool start(const char* mod_folder) {
        if (std::getenv("OE_GAME_DIR") == nullptr) {
            MESSAGE("skipped, OE_GAME_DIR is not set");
            return false;
        }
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
        // The fire points of the map's buildings, as the viewer loads them.
        if (auto xml = read("base:Specs/materials.xml")) {
            if (auto parsed_xml = codec::legacy::read_fire_materials(*xml)) base_materials = std::move(parsed_xml->materials);
        }
        if (auto xml = read("Specs/materials.xml")) {
            if (auto parsed_xml = codec::legacy::read_fire_materials(*xml)) materials = std::move(parsed_xml->materials);
        }
        setup.fire.materials = materials ? &*materials : nullptr;
        setup.fire.base_materials = base_materials ? &*base_materials : nullptr;
        setup.fire.prototypes = codec::legacy::fire_prototypes(read, map);
        setup.fire.map_fires = codec::legacy::map_fire_objects(map);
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

} // namespace freeplay_test
