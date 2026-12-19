// Fire on the game's own freeplay map and on the test mods' freeplay maps: the fire
// data loads, houses catch fire, fires spread and burn down, and the snapshot's
// emitters are sane. Needs OE_GAME_DIR; skipped otherwise. Mods are looked for in
// OE_MODS_DIR, or else in reference/mods next to the game, and skipped if missing.

#include "oe/codec/legacy/e4m.hpp"
#include "oe/codec/legacy/fire.hpp"
#include "oe/codec/legacy/freeplay.hpp"
#include "oe/codec/legacy/units.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <optional>

using namespace oe;
using namespace oe::sim;

namespace {

std::filesystem::path mods_dir() {
    if (const char* d = std::getenv("OE_MODS_DIR")) {
        return d;
    }
    return std::filesystem::path(std::getenv("OE_GAME_DIR")).parent_path().parent_path() / "mods";
}

// Game data with an optional mod over it, plus base materials before the mod overrides them.
struct Mounted {
    vfs::Vfs vfs;
    model::FireMaterials base_materials;
};

std::optional<Mounted> mount(const std::filesystem::path& mod) {
    Mounted out;
    auto base = vfs::DirectoryMount::open(std::filesystem::path(std::getenv("OE_GAME_DIR")) / "Data");
    REQUIRE(base.ok());
    out.vfs.add_mount("base", std::move(*base));
    auto base_xml = out.vfs.read("Specs/materials.xml");
    REQUIRE(base_xml.ok());
    auto parsed_base = codec::legacy::read_fire_materials(*base_xml);
    REQUIRE(parsed_base.ok());
    out.base_materials = std::move(parsed_base->materials);
    if (!mod.empty()) {
        auto m = vfs::DirectoryMount::open(mod);
        if (!m.ok()) {
            return std::nullopt;
        }
        out.vfs.add_mount("mod", std::move(*m));
    }
    return out;
}

void burn_freeplay(const Mounted& mounted, std::size_t min_houses) {
    const vfs::Vfs& v = mounted.vfs;
    auto data = v.read("Maps/freeplay.e4m");
    REQUIRE(data.ok());
    auto map = codec::legacy::read_e4m(*data);
    REQUIRE(map.ok());
    auto xml = v.read("Specs/materials.xml");
    REQUIRE(xml.ok());
    auto materials = codec::legacy::read_fire_materials(*xml);
    REQUIRE(materials.ok());
    CHECK(materials->bad_values == 0);

    SimSetup setup;
    setup.fire.materials = &materials->materials;
    setup.fire.base_materials = &mounted.base_materials;
    setup.fire.prototypes = codec::legacy::fire_prototypes(
        [&](const std::string& p) -> std::optional<Bytes> {
            auto d = v.read(p);
            return d.ok() ? std::optional<Bytes>(std::move(*d)) : std::nullopt;
        },
        *map);
    setup.fire.map_fires = codec::legacy::map_fire_objects(*map);
    Simulation sim(*map, setup);

    std::vector<ObjectId> houses;
    for (std::uint32_t s = 0; s < sim.world().size(); ++s) {
        const ObjectKind k = sim.world().kind(s);
        if ((k == ObjectKind::House || k == ObjectKind::OpenHouse) &&
            sim.fire().num_fire_children(sim.world().id(s)) > 0) {
            houses.push_back(sim.world().id(s));
        }
    }
    MESSAGE(sim.fire().size(), " fires, ", houses.size(), " houses with fire children");
    REQUIRE(houses.size() >= min_houses);

    // Every 10th house set burning, for 15 minutes (real building burnout timescale).
    std::size_t lit = 0;
    for (std::size_t i = 0; i < houses.size(); i += 10) {
        sim.execute(cmd::Ignite{houses[i], {}, 0});
        CHECK(sim.fire().is_burning(houses[i]));
        ++lit;
    }
    std::size_t caught = 0, full = 0;
    Snapshot snap;
    for (int t = 0; t < 20 * 900; ++t) {
        sim.tick();
        for (const auto& e : sim.events()) {
            caught += std::holds_alternative<event::Ignited>(e) ? 1 : 0;
            if (const auto* b = std::get_if<event::BurnStatusChanged>(&e)) {
                full += b->status == BurnStatus::FullBurned ? 1 : 0;
            }
        }
        if (t % 400 == 0) {
            sim.write_snapshot(snap);
            for (const auto& em : snap.fire_emitters) {
                REQUIRE(std::isfinite(em.position.x));
                REQUIRE(em.intensity >= 0);
                REQUIRE(em.intensity <= 1);
                REQUIRE(em.smoke >= 0);
                REQUIRE(em.smoke <= 1);
            }
        }
    }
    MESSAGE(lit, " houses set burning; after 15 minutes ", caught, " fires caught, ", full,
            " objects fully burned");
    CHECK(caught > lit);
    CHECK(full >= 1);
    sim.execute(cmd::ExtinguishAll{});
    CHECK(sim.fire().num_burning_objects() == 0);
}

} // namespace

TEST_CASE("fire on the base game's freeplay map" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto v = mount({});
    REQUIRE(v);
    burn_freeplay(*v, 50);
}

TEST_CASE("fire on the test mods' freeplay maps" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    for (const char* folder : {"BFERF v1.0.2", "Kralovske Hradiste mod"}) {
        auto v = mount(mods_dir() / folder);
        if (!v || !v->vfs.read("Maps/freeplay.e4m").ok()) {
            MESSAGE(folder, " missing, skipped");
            continue;
        }
        CAPTURE(folder);
        burn_freeplay(*v, 30);
    }
}

TEST_CASE("sim freeplay: civilian breakdowns use the base and mod cars and mode parameters" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    for (const std::string folder : {"", "BFERF v1.0.2", "Kralovske Hradiste mod"}) {
        CAPTURE(folder);
        auto data = mount(folder.empty() ? std::filesystem::path{} : mods_dir() / folder);
        if (!data) continue;
        const auto read = [&](const std::string& path) -> std::optional<Bytes> {
            auto bytes = data->vfs.read(path);
            return bytes.ok() ? std::optional<Bytes>(std::move(*bytes)) : std::nullopt;
        };
        auto bytes = read("Maps/freeplay.e4m");
        REQUIRE(bytes);
        auto map = codec::legacy::read_e4m(*bytes);
        REQUIRE(map.ok());
        // Keep the placed vehicles, their assigned paths and the traffic spawners.
        std::erase_if(map->objects, [](const auto& o) { return o.kind != model::MapObjectKind::Vehicle; });
        auto xml = read("Specs/fp_params_endless.xml");
        REQUIRE(xml);
        auto params = codec::legacy::read_freeplay_params(*xml);
        REQUIRE(params.ok());
        std::erase_if(params->events, [](const auto& e) { return e.name != "EFPEventCivilcarDefect"; });
        REQUIRE(params->events.size() == 1);
        CHECK(params->events.front().param_float("AverageTimeTillExplode", 0) > 0);
        params->initial_event_wait_duration = 0;
        params->max_idle_duration = 0;
        params->min_duration_between_events = 0;
        params->global_event_frequency_factor = 1;
        SimSetup setup;
        setup.freeplay = true;
        setup.traffic = true;
        setup.freeplay_params = std::move(*params);
        setup.units = codec::legacy::unit_prototypes(read, *map);
        auto materials_xml = read("Specs/materials.xml");
        REQUIRE(materials_xml);
        auto materials = codec::legacy::read_fire_materials(*materials_xml);
        REQUIRE(materials.ok());
        setup.fire.materials = &materials->materials;
        setup.fire.base_materials = &data->base_materials;
        setup.fire.prototypes = codec::legacy::fire_prototypes(read, *map);
        Simulation sim(*map, setup);
        for (int i = 0; i < 100 && sim.freeplay_events().empty(); ++i) sim.tick();
        REQUIRE(sim.freeplay_events().size() == 1);
        const auto car = sim.freeplay_events().front().target;
        CHECK(sim.fire().is_burning(car));
        CHECK_FALSE(sim.is_player_unit(car));
        CHECK_FALSE(sim.world().name(sim.world().slot(car)).starts_with("FCM_"));
        CHECK(sim.world().mover(car)->actions.empty());
    }
}
