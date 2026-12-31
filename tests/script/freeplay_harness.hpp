// A KH or BFERF free play in a test: the mod's own start scripts, its commands, and orders
// to units. Needs OE_GAME_DIR and the mods next to it.
#pragma once

#include "oe/script/legacy_api_table.hpp"

#include "oe/codec/legacy/collision.hpp"
#include "oe/codec/legacy/e4m.hpp"
#include "oe/codec/legacy/prototype_source.hpp"
#include "oe/codec/legacy/fire.hpp"
#include "oe/codec/legacy/freeplay.hpp"
#include "oe/codec/legacy/terrain_types.hpp"
#include "oe/codec/legacy/ui.hpp"
#include "oe/codec/legacy/units.hpp"
#include "oe/codec/native/compat.hpp"
#include "oe/script/legacy_command_dispatch.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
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

// Only call with OE_GAME_DIR set.
inline std::filesystem::path mod_path(const char* mod_folder) {
    if (const char* mods = std::getenv("OE_MODS_DIR")) return std::filesystem::path(mods) / mod_folder;
    return std::filesystem::path(std::getenv("OE_GAME_DIR")).parent_path().parent_path() / "mods" / mod_folder;
}

// Whether FreePlay::start would find the mod, for doctest::skip: a test of a missing mod then
// shows as skipped instead of passing.
inline bool has_mod(const char* mod_folder) {
    const char* game = std::getenv("OE_GAME_DIR");
    if (game == nullptr) return false;
    if (std::getenv("OE_KH_DIR") && std::string_view(mod_folder) == "Kralovske Hradiste mod") return true;
    return std::filesystem::is_directory(mod_path(mod_folder));
}

struct FreePlay {
    vfs::Vfs vfs;
    codec::legacy::FileReader read;
    model::Map map;
    std::optional<model::FireMaterials> materials, base_materials;
    std::optional<model::TerrainTypes> terrain_types;
    std::unique_ptr<Simulation> sim;
    std::unique_ptr<LegacyScriptHost> host;
    model::StringTable strings;
    std::vector<std::string> errors;
    bool load_collision = false;

    // False if the mod is not there. With `director`, the mod's Specs/fp_params_endless.xml is loaded
    // as the server does, so the engine's own event director runs (off by default: the tests that
    // run the mod's scripts for a while do not want calls coming in).
    bool start(const char* mod_folder, bool director = false) {
        if (std::getenv("OE_GAME_DIR") == nullptr) {
            MESSAGE("skipped, OE_GAME_DIR is not set");
            return false;
        }
        std::filesystem::path game = std::getenv("OE_GAME_DIR");
        if (std::filesystem::is_directory(game / "Data")) game /= "Data";
        std::filesystem::path mod = mod_path(mod_folder);
        // The KH integration scenarios exercise the OECallout port, which may be
        // installed separately from the unchanged historical mod used for codec tests.
        if (const char* kh = std::getenv("OE_KH_DIR");
            kh && std::string_view(mod_folder) == "Kralovske Hradiste mod") {
            mod = std::filesystem::path(kh);
            REQUIRE(std::filesystem::is_directory(mod));
        }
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
        setup.compat = codec::native::built_in_compat();
        setup.person_traits = codec::legacy::person_traits;
        if (director) {
            const auto params_bytes = vfs.read("Specs/fp_params_endless.xml");
            REQUIRE(params_bytes);
            auto params = codec::legacy::read_freeplay_params(*params_bytes);
            CAPTURE(params ? std::string() : params.error().message);
            REQUIRE(params);
            setup.freeplay_params = std::move(*params);
        }
        // Use the server's wall shapes for tests that walk into a station. The fallback
        // footprint treats the entire building as solid, including the garage bays.
        if (load_collision) {
            setup.person_actions = codec::legacy::equipment_profiles(read, {}, {}).actions;
            // An object's surface can block movement even when the point below it is walkable.
            if (const auto xml = vfs.read("Specs/terrain.xml")) {
                auto types = codec::legacy::read_terrain_types(*xml);
                REQUIRE(types);
                terrain_types = std::move(*types);
                setup.terrain_types = &*terrain_types;
            }
            for (const auto& object : map.objects) {
                const auto key = folded(object.prototype);
                if (key.empty() || setup.collision.contains(key)) continue;
                auto& shapes = setup.collision[key];
                if (const auto doc = codec::legacy::read_prototype_tree(read, object.prototype)) {
                    shapes = codec::legacy::collision_shapes(*doc);
                }
            }
        }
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
        setup.initial_fires = codec::legacy::initial_fires(map, setup.fire.prototypes);
        setup.fire.map_fires = codec::legacy::map_fire_objects(map);
        sim = std::make_unique<Simulation>(map, setup);

        LegacyScriptHost::Options options;
        options.engine = true; // as the game does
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
        return order_at(command, who, target, position(target), std::move(busy));
    }

    // The same on the ground at `at` (a click on the floor).
    bool order_ground(const char* command, ObjectId who, Vec3 at) { return order_at(command, who, kNoObject, at); }

    bool order_at(const char* command, ObjectId who, ObjectId target, Vec3 at, std::vector<ObjectId> busy = {}) {
        const CommandRun r = run_command(*host, *sim, command, who, target, at);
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

    // ---- Callouts (OECallout). KH registers its call types when its game loop starts and lists
    // them by id; the debug HUD, FOXPOL and others start one through the mod's own FOXCMInsertCall.

    // True once the mod's call types are registered; runs its FOXCMInit (idempotent) if they are not.
    bool ensure_callout_types(ObjectId any) {
        if (sim->callouts().types().empty()) {
            cmd::ExecuteCommand init; // not a unit's command: the mod queues it on its game loop object
            init.object = init.target = any;
            init.command = "FOXCMInit";
            init.check_target = false;
            sim->execute(init);
            run(3);
        }
        return !sim->callouts().types().empty();
    }

    // The call type the mod keeps for a call id ("" if there is none).
    std::string callout_type_of(int id) const {
        const std::string* name =
            sim->world().data().get_string(DataOwner::global(), "kh.calltype." + std::to_string(id));
        return name ? *name : std::string();
    }

    // Starts the call with this id as the debug HUD does (FOXCMInsertCall, id + 1000 * place number)
    // and returns the new call, or nullptr. The mod may refuse (no free place for it), so it asks
    // up to `tries` times. With `hidden`, a call that a unit of ours is already close enough to see
    // is ended again and another one is asked for.
    const Callout* start_call(ObjectId by, int id, bool hidden = false, int tries = 8) {
        const std::string type = callout_type_of(id);
        if (type.empty()) return nullptr;
        for (int place = 1; place <= tries; ++place) {
            const std::uint32_t first = sim->callouts().next_id();
            cmd::ExecuteCommand insert;
            insert.object = insert.target = by;
            insert.command = "FOXCMInsertCall";
            insert.child_id = id + 1000 * place;
            insert.check_target = false;
            sim->execute(insert);
            run(3);
            std::uint32_t seen = 0;
            for (const auto& [number, call] : sim->callouts().calls()) {
                if (number >= first && call.type == type) seen = number;
            }
            if (seen == 0) continue;
            const Callout* call = sim->callouts().find(seen);
            if (!hidden || call->phase == CalloutPhase::Hidden) return call;
            end_call(seen); // a unit is near already: the things are in plain view
        }
        return nullptr;
    }

    void end_call(std::uint32_t call) {
        cmd::SetCallout end;
        end.call = call;
        end.value = CalloutValue::End;
        end.integer = 0;
        sim->execute(end);
        run(1);
    }

    // The call's line in the list every player sees (nullptr if it is not listed yet).
    std::optional<CalloutInfo> listed(std::uint32_t call) const {
        Snapshot snap;
        sim->write_snapshot(snap);
        if (snap.callouts) {
            for (const CalloutInfo& info : *snap.callouts) {
                if (info.id == call) return info;
            }
        }
        return std::nullopt;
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
