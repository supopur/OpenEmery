#pragma once
// A game being set up: the map, the simulation, the scripts and what the server offers its
// players (the units they can call, the mod's callouts). Private to oe::server.

#include "oe/server/server.hpp"

#include "oe/model/fire_data.hpp"
#include "oe/model/terrain_types.hpp"
#include "oe/model/ui.hpp"
#include "oe/net/protocol.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace oe::server {

// Where called units arrive (docs/formats/e4m.md, "Entry points").
struct Entry {
    Vec3 position;
    Vec3 direction;
    float distance = 0;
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
    std::unique_ptr<script::LegacyScriptHost> scripts; // may be null
    model::UnitCatalog catalog;
    Squad squad;
    std::optional<Entry> entry;
    Vec3 centre; // of the playable area
    std::vector<net::Callout> callouts;
    std::vector<std::string> notes;
    bool free_play = false; // the mod's free play script runs
    bool mission = false;   // a campaign mission script runs
};

// ASCII lower case.
std::string lower_ascii(std::string s);

} // namespace oe::server
