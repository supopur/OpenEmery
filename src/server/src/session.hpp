#pragma once
// A game being set up: the map, the simulation, the scripts and what the server offers its
// players (the units they can call, the mod's callouts). Private to oe::server.

#include "oe/server/server.hpp"

#include "oe/model/compat.hpp"
#include "oe/model/fire_data.hpp"
#include "oe/model/terrain_types.hpp"
#include "oe/model/ui.hpp"
#include "oe/net/protocol.hpp"
#include "oe/server/profile.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace oe::server {

// Where called units arrive (docs/formats/e4m.md, "Entry points").
struct Entry {
    Vec3 position;
    Vec3 direction;
    Vec3 destination; // end of the drive in
    std::uint32_t medium = 0;       // 0 = land, 1 = water, 2 = air
    std::uint32_t vehicle_type = 0; // VehicleType or 500 = any
};

// The newest line the scripts logged (System::Log, Print, LogFile), for the clients' debug
// overlay; `seq` grows with every line.
struct ScriptLogLine {
    std::uint64_t seq = 0;
    std::string text;
};

// The units of a test squad (--squad), as prototypes.
struct Squad {
    std::string engine, ambulance, helicopter, firefighter, paramedic;
};

struct Session {
    // Builds everything and, on a free play map, runs the mod's free play script.
    static Result<std::unique_ptr<Session>> create(const vfs::Vfs& vfs, const ServerOptions& options);

    // The simulation points at these.
    std::optional<model::TerrainTypes> terrain_types;
    std::optional<model::FireMaterials> materials, base_materials;
    std::unique_ptr<sim::Simulation> simulation;
    std::uint32_t random_seed = 1; // ServerOptions::random_seed, resolved
    std::unique_ptr<script::LegacyScriptHost> scripts; // may be null
    model::UnitCatalog catalog;
    ProfileStore profile; // OEProfile's files
    model::CompatRules compat; // load_compat
    void acknowledge(sim::ObjectId unit, const std::string& command);
    using Replies = std::unordered_map<std::string, std::vector<sim::cmd::PlaySound>>;
    std::unordered_map<std::string, Replies> replies;
    std::vector<std::string> sirens;
    std::string dispatch_siren(sim::ObjectId vehicle) const;
    Squad squad;
    std::optional<Entry> entry;
    std::vector<Entry> entries;
    struct UnitRole {
        model::MoverClass movement;
        std::int32_t type;
        bool stationary_panel;
    };
    std::unordered_map<std::string, UnitRole> unit_roles;
    Vec3 centre; // of the playable area

    // Best entry point for a prototype (by its medium and VehicleType, falling back to `entry`).
    std::optional<Entry> entry_for(const std::string& prototype) const;
    std::vector<net::Callout> callouts;
    std::vector<std::string> notes;
    std::shared_ptr<ScriptLogLine> script_log = std::make_shared<ScriptLogLine>();
    bool free_play = false; // the mod's free play script runs
    bool mission = false;   // a campaign mission script runs
    // The mods' startup scripts (Scripts/OpenEmery/*.script) that loaded, in the order they ran.
    std::vector<script::ScriptId> startup_scripts;
    // Calls OnLoad() of each of them; a failing one is a note, the others still run.
    void run_startup_scripts();
};

// ASCII lower case.
std::string lower_ascii(std::string s);

} // namespace oe::server
