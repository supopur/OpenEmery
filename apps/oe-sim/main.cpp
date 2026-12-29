// oe-sim: runs the simulation on a map without drawing it.
//
//   oe-sim roads <game> [mods...] <map>   the road network: size, connected parts, streets left out
//   oe-sim bench [options] <game> [mods...] <map>
//                                        orders every vehicle and person somewhere and measures the ticks
//   oe-sim fire [options] <game> [mods...] <map>
//                                        sets fires and reports how they grow and spread (docs/fire.md)
//   oe-sim hose-bench                             kilometres of hose: cost per tick and snapshot
//   oe-sim query-bench [<game> [mods...] <map>]   spatial and route query costs
//   oe-sim drive-check [--runs N] [--seconds S] [--seed N] [--traffic] [--getaway <e4p>] [--police <e4p>]
//          [--verbose] <game> [mods...] <map>    chases on random streets: how the cars drive
//   oe-sim fire-bench [options] <game> [mods...] <map>
//                                        many fires at once: the cost of fire per tick
//   oe-sim fire-line [options] <game> [mods...]
//                                        a row of objects of one material: when each catches and burns out
//   oe-sim fire-params [--markdown]      the fire parameters and their defaults
//
// <game> is the install folder (or its Data folder); mods are mod folders, later ones
// overriding earlier ones; <map> is a virtual path such as Maps/freeplay.e4m.

#include "drive_check.hpp"
#include "fire_tools.hpp"
#include "lod_bench.hpp"
#include "hose_bench.hpp"
#include "net_bench.hpp"
#include "oe/codec/legacy/prototype_source.hpp"
#include "oe/server/map_source.hpp"
#include "oe/codec/legacy/collision.hpp"
#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/legacy/fire.hpp"
#include "oe/codec/legacy/terrain_types.hpp"
#include "oe/codec/legacy/units.hpp"
#include "oe/codec/legacy/vehicle_sizes.hpp"
#include "oe/codec/native/compat.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/pack.hpp"
#include "oe/vfs/vfs.hpp"
#include "query_bench.hpp"
#include "trip_check.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace {

using namespace oe;
using Clock = std::chrono::steady_clock;

double ms_since(Clock::time_point t) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
}

void usage() {
    std::fprintf(
        stderr,
        "usage: oe-sim roads <game> [mods...] <map> [--near x,y,r]\n"
        "       oe-sim bench [--ticks N] [--seed N] [--vehicles N] [--traffic] [--hide-named] [--no-people] "
        "[--no-vehicles] <game> [mods...] <map>\n"
        "       oe-sim bench ... [--no-lod] [--lod-camera]   (simulation LOD off; a camera over the map)\n"
        "       oe-sim lod-bench [--ticks N] [--size N] [--vehicles N] [--persons N] [--crates N] [--units N] "
        "[--only-on]\n"
        "       oe-sim net-bench [--ticks N] <game> [mods...] <map>\n"
        "       oe-sim incident-profile <game> [mods...] <map>\n"
        "       oe-sim incident-bench [--ticks N] [--seed N] <game> [mods...] <map>\n"
        "       oe-sim hose-bench\n"
        "       oe-sim query-bench [<game> [mods...] <map>]\n"
        "       oe-sim trip-check [--trips N] [--seed N] [--traffic] [--siren] [--strict] [--vehicle <e4p>] [--run N [--verbose]] "
        "<game> [mods...] <map>\n"
        "       oe-sim drive-check [--runs N] [--seconds S] [--seed N] [--traffic] [--getaway <e4p>] "
        "[--police <e4p>] [--verbose] [--run N] [--trace car|police] [--at x,y,deg [--police-at x,y,deg]] "
        "<game> [mods...] <map>\n"
        "       oe-sim fire [fire options] <game> [mods...] <map>\n"
        "       oe-sim fire-bench [fire options] <game> [mods...] <map>\n"
        "       oe-sim fire-line [fire options] [--material M] [--prototype P] [--hose A:L/s:S]\n"
        "                        [--count N] [--spacing D] [--inner R] [--outer R] <game> [mods...]\n"
        "       oe-sim fire-params [--markdown]\n"
        "fire options: --seconds S, --ignite NAME (repeatable), --ignite-count N, --houses, --seed N,\n"
        "              --params FILE, --param name=value (repeatable), --wind X,Y,SPEED, --rain 0..1, --report S, "
        "--traffic\n");
}

struct Loaded {
    model::Map map;
    std::optional<model::TerrainTypes> types;
    std::unordered_map<std::string, std::pair<float, float>> vehicle_sizes;
    std::optional<model::FireMaterials> base_materials;
    std::optional<model::FireMaterials> materials;
    std::unordered_map<std::string, model::FirePrototype> fire_prototypes;
    std::vector<model::MapFireObject> map_fires;
    // With `full` (drive-check): collision shapes and unit data as the server loads them, and the
    // file system kept for prototypes the game spawns.
    std::unordered_map<std::string, std::vector<model::CollisionShape>> collision;
    std::unordered_map<std::string, std::vector<sim::NavMesh::WalkMesh>> interior_meshes;
    std::unordered_map<std::string, model::UnitPrototype> units;
    std::unordered_map<std::string, std::pair<int, int>> seats;
    std::shared_ptr<vfs::Vfs> vfs;
};

// The setup every command shares: ground types, vehicle sizes and fire data.
sim::SimSetup make_setup(const Loaded& l) {
    sim::SimSetup setup;
    setup.compat = codec::native::built_in_compat();
    setup.terrain_types = l.types ? &*l.types : nullptr;
    setup.vehicle_sizes = l.vehicle_sizes;
    setup.fire.materials = l.materials ? &*l.materials : nullptr;
    setup.fire.base_materials = l.base_materials ? &*l.base_materials : nullptr;
    setup.fire.prototypes = l.fire_prototypes;
    setup.initial_fires = codec::legacy::initial_fires(l.map, setup.fire.prototypes);
    setup.fire.map_fires = l.map_fires;
    setup.person_traits = codec::legacy::person_traits; // map casualties drain from the start
    setup.collision = l.collision;
    setup.interior_meshes = l.interior_meshes;
    setup.units = l.units;
    if (l.vfs) {
        setup.load_prototype = [vfs = l.vfs, seats = l.seats](const std::string& path) {
            const codec::legacy::FileReader read = [&](const std::string& p) -> std::optional<Bytes> {
                auto d = vfs->read(p);
                return d ? std::optional<Bytes>(std::move(*d)) : std::nullopt;
            };
            return codec::legacy::prototype_data(read, path, seats);
        };
    }
    return setup;
}

// positional: the game folder, mod folders and (if with_map) the map's virtual path.
std::optional<Loaded> load(const std::vector<std::string>& positional, bool with_map = true,
                           const std::string& single_proto = {}, bool full = false) {
    auto shared = std::make_shared<vfs::Vfs>();
    vfs::Vfs& vfs = *shared;
    Loaded l;
    const std::size_t folders = with_map ? positional.size() - 1 : positional.size();
    for (std::size_t i = 0; i < folders; ++i) {
        std::filesystem::path dir = std::filesystem::path(std::u8string(positional[i].begin(), positional[i].end()));
        if (i == 0 && std::filesystem::is_directory(dir / "Data")) {
            dir /= "Data";
        }
        auto mount = vfs::open_mount(dir);
        if (!mount) {
            std::fprintf(stderr, "%s\n", mount.error().message.c_str());
            return std::nullopt;
        }
        vfs.add_mount(i == 0 ? "base" : "mod" + std::to_string(i), std::move(*mount));
        if (i == 0) {
            if (auto base_xml = vfs.read("Specs/materials.xml")) {
                if (auto bm = codec::legacy::read_fire_materials(*base_xml)) {
                    l.base_materials = std::move(bm->materials);
                }
            }
        }
    }
    if (auto xml = vfs.read("Specs/materials.xml")) {
        if (auto m = codec::legacy::read_fire_materials(*xml)) {
            l.materials = std::move(m->materials);
        } else {
            std::fprintf(stderr, "Specs/materials.xml: %s\n", m.error().message.c_str());
        }
    }
    if (!single_proto.empty()) {
        auto doc = codec::legacy::read_prototype_tree(
            [&vfs](const std::string& p) -> std::optional<Bytes> {
                auto data = vfs.read(p);
                return data ? std::optional<Bytes>(std::move(*data)) : std::nullopt;
            },
            single_proto);
        if (!doc) {
            std::fprintf(stderr, "%s: %s\n", single_proto.c_str(), doc.error().message.c_str());
            return std::nullopt;
        }
        std::string key = single_proto;
        for (char& c : key) {
            if (c >= 'A' && c <= 'Z') {
                c = static_cast<char>(c - 'A' + 'a');
            }
        }
        l.fire_prototypes.emplace(key, codec::legacy::fire_prototype(*doc));
    }
    if (!with_map) {
        return l;
    }
    const std::string& path = positional.back();
    auto map = server::read_map(vfs, path);
    if (!map) {
        std::fprintf(stderr, "%s: %s\n", path.c_str(), map.error().message.c_str());
        return std::nullopt;
    }
    l.map = std::move(*map);
    const codec::legacy::FileReader reader = [&](const std::string& p) -> std::optional<Bytes> {
        auto d = vfs.read(p);
        return d ? std::optional<Bytes>(std::move(*d)) : std::nullopt;
    };
    l.vehicle_sizes = codec::legacy::vehicle_sizes(reader, l.map);
    l.fire_prototypes = codec::legacy::fire_prototypes(reader, l.map);
    l.map_fires = codec::legacy::map_fire_objects(l.map);
    if (auto xml = vfs.read("Specs/terrain.xml")) {
        if (auto types = codec::legacy::read_terrain_types(*xml)) {
            l.types = std::move(*types);
        } else {
            std::fprintf(stderr, "Specs/terrain.xml: %s\n", types.error().message.c_str());
        }
    }
    if (full) {
        for (const auto& object : l.map.objects) {
            std::string key = object.prototype;
            for (char& c : key) {
                c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
            }
            if (key.empty()) {
                continue;
            }
            const bool need_collision = !l.collision.contains(key);
            const bool need_interior =
                object.kind == model::MapObjectKind::OpenHouse && !l.interior_meshes.contains(key);
            if (!need_collision && !need_interior) {
                continue;
            }
            const auto doc = codec::legacy::read_prototype_tree(reader, object.prototype);
            if (need_collision) {
                l.collision.emplace(key, doc ? codec::legacy::collision_shapes(*doc)
                                             : std::vector<model::CollisionShape>{});
            }
            if (need_interior && doc) {
                std::vector<sim::NavMesh::WalkMesh> parts;
                for (const auto& part : codec::legacy::open_house_meshes(reader, *doc)) {
                    sim::NavMesh::WalkMesh wm;
                    wm.vertices.reserve(part.mesh.vertices.size());
                    for (const auto& v : part.mesh.vertices) {
                        wm.vertices.push_back(v.position);
                    }
                    wm.indices.reserve(part.mesh.triangles.size() * 3);
                    for (const auto& t : part.mesh.triangles) {
                        wm.indices.push_back(t.vertices[0]);
                        wm.indices.push_back(t.vertices[1]);
                        wm.indices.push_back(t.vertices[2]);
                    }
                    wm.walkable = part.walkable;
                    parts.push_back(std::move(wm));
                }
                if (!parts.empty()) {
                    l.interior_meshes.emplace(std::move(key), std::move(parts));
                }
            }
        }
        if (auto xml = vfs.read("Specs/vehicles.xml")) {
            if (auto seats = codec::legacy::read_vehicle_seats(*xml)) {
                l.seats = std::move(*seats);
            }
        }
        l.units = codec::legacy::unit_prototypes(reader, l.map, l.seats);
        l.vfs = shared;
    }
    return l;
}

// Lists the spawn points: the path each feeds, its prototypes, the raw fields.
int spawns(const Loaded& l) {
    std::map<std::string, const model::MapEntity*> paths;
    for (const auto& e : l.map.entities) {
        if (e.kind == model::MapEntityKind::Path) {
            paths[vfs::fold_case(e.name)] = &e;
        }
    }
    for (const auto& e : l.map.entities) {
        if (e.kind != model::MapEntityKind::SpawnPoint) {
            continue;
        }
        const auto& path_name = e.reference;
        const auto it = paths.find(vfs::fold_case(path_name));
        std::printf("%s: path %s", e.name.c_str(),
                    it == paths.end() ? "MISSING" : (std::to_string(it->second->points.size()) + " points, mode " +
                                                     std::to_string(it->second->path_mode)).c_str());
        if (it != paths.end() && !it->second->points.empty()) {
            const auto& a = it->second->points.front();
            std::printf(" from (%.0f, %.0f)", static_cast<double>(a.x), static_cast<double>(a.y));
        }
        std::printf("\n    %s%s every %.0f, limit %.0f, speed %.1f, at (%.0f, %.0f);",
                    e.spawn.active ? "" : "(inactive) ", e.spawn.kind ? "vehicles" : "persons",
                    static_cast<double>(e.spawn.interval), static_cast<double>(e.spawn.limit),
                    static_cast<double>(e.spawn.speed), static_cast<double>(e.points.empty() ? 0 : e.points[0].x),
                    static_cast<double>(e.points.empty() ? 0 : e.points[0].y));
        for (const auto& p : e.extra.properties) {
            if (const auto* v = std::get_if<std::string>(&p.value)) {
                std::printf(" %s=%s", p.key.c_str(), v->c_str());
            }
        }
        std::printf("\n   ");
        for (const auto& c : e.spawns) {
            std::printf(" %s (%.2f)", c.prototype.c_str(), static_cast<double>(c.weight));
        }
        std::printf("\n");
    }
    return 0;
}

// `oe-sim roads ... --near x,y,r`: the road nodes and links within r of a point and what
// stands there, for reading a junction a car drove strangely at.
std::string g_near;

void print_near(const sim::Simulation& s, const std::string& where) {
    const sim::RoadGraph& g = s.roads();
    float x = 0, y = 0, r = 800;
    if (std::sscanf(where.c_str(), "%f,%f,%f", &x, &y, &r) < 2) {
        std::printf("--near wants x,y[,r]\n");
        return;
    }
    const auto& nodes = g.nodes();
    const auto& edges = g.edges();
    std::printf("road nodes within %.0f of %.0f %.0f:\n", static_cast<double>(r), static_cast<double>(x),
                static_cast<double>(y));
    for (std::uint32_t i = 0; i < nodes.size(); ++i) {
        if (std::hypot(nodes[i].x - x, nodes[i].y - y) > r) {
            continue;
        }
        std::printf("  node %u at %.0f %.0f:", i, static_cast<double>(nodes[i].x), static_cast<double>(nodes[i].y));
        for (const std::uint32_t e : g.edges_at(i)) {
            const auto o = edges[e].a == i ? edges[e].b : edges[e].a;
            std::printf(" [edge %u -> node %u at %.0f %.0f, street %u, half width %.0f, %.0f long%s]", e, o,
                        static_cast<double>(nodes[o].x), static_cast<double>(nodes[o].y), edges[e].street,
                        static_cast<double>(edges[e].half_width), static_cast<double>(edges[e].length),
                        edges[e].water ? ", water" : "");
        }
        std::printf("\n");
    }
    s.static_obstacles().near(x, y, r, [&](const sim::Obstacle& o) {
        const auto slot = s.world().slot(o.id);
        std::printf("  stands at %.0f %.0f, %.0f x %.0f, heading %.2f, height %.0f to %.0f: '%s'\n",
                    static_cast<double>(o.x), static_cast<double>(o.y), static_cast<double>(2 * o.half_length),
                    static_cast<double>(2 * o.half_width), static_cast<double>(o.heading),
                    static_cast<double>(o.z_min), static_cast<double>(o.z_max),
                    slot == sim::World::kNoSlot ? "" : s.world().prototype(slot).c_str());
    });
}

int roads(const Loaded& l) {
    sim::SimSetup setup;
    setup.compat = codec::native::built_in_compat();
    setup.terrain_types = l.types ? &*l.types : nullptr;
    sim::Simulation s(l.map, setup);
    const auto& g = s.roads();
    std::vector<std::string> names;
    for (const auto& e : l.map.entities) {
        if (e.kind == model::MapEntityKind::Street) {
            names.push_back(e.name);
        }
    }
    if (!g_near.empty()) {
        print_near(s, g_near);
        return 0;
    }
    std::printf("streets %zu, nodes %zu, edges %zu, crossings %zu, joins %zu, road parts %zu\n", g.streets(),
                g.nodes().size(), g.edges().size(), g.crossings(), g.joins(), g.components());

    // Connected parts, largest first, with their streets.
    std::vector<std::uint32_t> parent(g.nodes().size());
    std::iota(parent.begin(), parent.end(), 0u);
    std::function<std::uint32_t(std::uint32_t)> root = [&](std::uint32_t x) {
        return parent[x] == x ? x : parent[x] = root(parent[x]);
    };
    for (const auto& e : g.edges()) {
        parent[root(e.a)] = root(e.b);
    }
    struct Part {
        std::size_t nodes = 0;
        float length = 0;
        bool water = false;
        std::vector<std::uint32_t> streets;
    };
    std::map<std::uint32_t, Part> parts;
    for (std::uint32_t i = 0; i < g.nodes().size(); ++i) {
        ++parts[root(i)].nodes;
    }
    for (const auto& e : g.edges()) {
        Part& p = parts[root(e.a)];
        p.length += e.length;
        p.water = p.water || e.water;
        if (std::find(p.streets.begin(), p.streets.end(), e.street) == p.streets.end()) {
            p.streets.push_back(e.street);
        }
    }
    std::vector<Part> sorted;
    for (auto& [r, p] : parts) {
        if (!p.streets.empty()) {
            sorted.push_back(std::move(p));
        }
    }
    std::sort(sorted.begin(), sorted.end(), [](const Part& a, const Part& b) { return a.length > b.length; });
    for (const auto& p : sorted) {
        std::printf("  part: %s%zu streets, %zu nodes, %.0f units:", p.water ? "waterway, " : "", p.streets.size(),
                    p.nodes, static_cast<double>(p.length));
        for (std::size_t i = 0; i < p.streets.size() && i < 8; ++i) {
            std::printf(" %s", p.streets[i] < names.size() ? names[p.streets[i]].c_str() : "?");
        }
        std::printf("%s\n", p.streets.size() > 8 ? " ..." : "");
    }

    // The ground: cells by type, and streets that touch water.
    const auto& grid = s.grid();
    std::vector<std::size_t> by_type(grid.types().size());
    for (std::uint32_t c = 0; c < grid.width() * grid.height(); ++c) {
        ++by_type[grid.type_of_cell(c)];
    }
    std::printf("grid %ux%u cells of %.0f:", grid.width(), grid.height(), static_cast<double>(grid.cell_size()));
    for (std::size_t t = 0; t < by_type.size(); ++t) {
        if (by_type[t]) {
            std::printf(" %s %zu,", grid.types()[t].name.c_str(), by_type[t]);
        }
    }
    std::printf("\n");
    for (const auto& e : l.map.entities) {
        if (e.kind != model::MapEntityKind::Street || e.points.empty()) {
            continue;
        }
        std::size_t wet = 0, outside = 0;
        for (const auto& p : e.points) {
            const auto cell = grid.cell_at(p.x, p.y);
            wet += cell && grid.water_cell(*cell);
            outside += !cell;
        }
        if (wet || outside) {
            std::printf("  street %s: %zu points, %zu on water, %zu off the grid\n", e.name.c_str(), e.points.size(),
                        wet, outside);
        }
    }

    // Vehicles: how far from the network they stand.
    std::size_t near = 0, mid = 0, far = 0;
    for (const auto& m : s.world().movers()) {
        if (!m.vehicle_like()) {
            continue;
        }
        const auto place = g.nearest(s.world().position(m.slot), false, 1e9f);
        const float d = place ? place->distance : 1e9f;
        (d < 300 ? near : d < 4000 ? mid : far) += 1;
    }
    std::printf("vehicles within 300 of a road %zu, within 4000 %zu, farther %zu\n", near, mid, far);
    return 0;
}

struct BenchOptions {
    int ticks = 600;
    unsigned seed = 1;
    bool people = true, vehicles = true;
    std::size_t max_vehicles = 1u << 30;
    bool traffic = false;    // spawn points make NPC traffic
    bool hide_named = false; // Explicit filter for historical benchmark comparisons only.
    bool no_lod = false;     // simulation LOD off (docs/sim.md "Simulation LOD")
    bool lod_camera = false; // a camera over the middle of the map, for LOD
    bool lod_corner = false; // ... or over the corner of the map
};

// Debugging aid: an SVG of the streets, vehicles and one vehicle's route around it.
void write_scene_svg(const sim::Simulation& s, sim::ObjectId id, const char* file) {
    const sim::Mover* t = s.world().mover(id);
    if (!t) {
        return;
    }
    const Vec3 c = s.world().position(t->slot);
    constexpr float kRange = 1800, kScale = 0.3f;
    const auto X = [&](float x) { return static_cast<double>((x - c.x + kRange) * kScale); };
    const auto Y = [&](float y) { return static_cast<double>((c.y + kRange - y) * kScale); };
    std::FILE* f = std::fopen(file, "w");
    if (!f) {
        return;
    }
    const double size = static_cast<double>(2 * kRange * kScale);
    std::fprintf(f, "<svg xmlns='http://www.w3.org/2000/svg' width='%.0f' height='%.0f'>"
                    "<rect width='100%%' height='100%%' fill='#333'/>\n", size, size);
    const auto& roads = s.roads();
    for (const auto& e : roads.edges()) {
        const Vec3 a = roads.nodes()[e.a], b = roads.nodes()[e.b];
        if (std::abs(a.x - c.x) > 3 * kRange && std::abs(b.x - c.x) > 3 * kRange) {
            continue;
        }
        std::fprintf(f, "<line x1='%.1f' y1='%.1f' x2='%.1f' y2='%.1f' stroke='#666' stroke-width='%.1f' "
                        "stroke-linecap='round'/>\n",
                     X(a.x), Y(a.y), X(b.x), Y(b.y), static_cast<double>(2 * e.half_width * kScale));
        std::fprintf(f, "<line x1='%.1f' y1='%.1f' x2='%.1f' y2='%.1f' stroke='#cc0' stroke-width='1'/>\n", X(a.x),
                     Y(a.y), X(b.x), Y(b.y));
    }
    for (const auto& j : s.junctions()) {
        if (std::abs(j.centre.x - c.x) > kRange + j.radius || std::abs(j.centre.y - c.y) > kRange + j.radius) {
            continue;
        }
        const bool held = j.holder && j.seen + 1 >= s.tick_count();
        std::fprintf(f, "<circle cx='%.1f' cy='%.1f' r='%.1f' fill='none' stroke='%s' stroke-width='%d'/>\n",
                     X(j.centre.x), Y(j.centre.y), static_cast<double>(j.radius * kScale), held ? "#f80" : "#08f",
                     held ? 3 : 1);
        if (held) {
            if (const sim::Mover* h = s.world().mover(j.holder)) {
                const Vec3 hp = s.world().position(h->slot);
                std::fprintf(f, "<line x1='%.1f' y1='%.1f' x2='%.1f' y2='%.1f' stroke='#f80' stroke-width='2'/>\n",
                             X(j.centre.x), Y(j.centre.y), X(hp.x), Y(hp.y));
            }
        }
    }
    for (std::size_t k = 0; k + 1 < t->route.size(); ++k) {
        const Vec3 a = t->route[k].position, b = t->route[k + 1].position;
        std::fprintf(f, "<line x1='%.1f' y1='%.1f' x2='%.1f' y2='%.1f' stroke='%s' stroke-width='2'/>\n", X(a.x),
                     Y(a.y), X(b.x), Y(b.y), k + 1 == t->next ? "#f0f" : "#0cf");
    }
    for (const auto& m : s.world().movers()) {
        if (!m.vehicle_like()) {
            continue;
        }
        const Vec3 p = s.world().position(m.slot);
        if (std::abs(p.x - c.x) > kRange || std::abs(p.y - c.y) > kRange) {
            continue;
        }
        const char* colour = m.id == id                         ? "#f44"
                             : (s.world().flags(m.slot) & sim::kHidden) != 0 ? "#235"
                             : s.world().name(m.slot) != "Unnamed" && !s.world().name(m.slot).empty() ? "#c80"
                             : m.actions.empty()                ? "#aaa"
                                                                : "#4c4";
        const double deg = -static_cast<double>(m.heading) * 180 / 3.14159265;
        std::fprintf(f, "<g transform='translate(%.1f %.1f) rotate(%.1f)'><rect x='%.1f' y='%.1f' width='%.1f' "
                        "height='%.1f' fill='%s' fill-opacity='0.8'/><line x1='0' y1='0' x2='%.1f' y2='0' "
                        "stroke='#000'/></g>\n",
                     X(p.x), Y(p.y), deg, static_cast<double>(-m.params.length * 0.5f * kScale),
                     static_cast<double>(-m.params.width * 0.5f * kScale),
                     static_cast<double>(m.params.length * kScale), static_cast<double>(m.params.width * kScale),
                     colour, static_cast<double>(m.params.length * 0.5f * kScale));
    }
    std::fprintf(f, "</svg>\n");
    std::fclose(f);
}

int bench(const Loaded& l, const BenchOptions& o) {
    sim::SimSetup setup = make_setup(l);
    setup.seed = o.seed;
    setup.traffic = o.traffic;
    setup.lod.enabled = !o.no_lod;
    const auto t0 = Clock::now();
    sim::Simulation s(l.map, setup);
    const double build_ms = ms_since(t0);
    if (o.lod_camera) { // the camera stands over the middle of the map, as a player's would
        const auto& t = l.map.terrain;
        const float k = o.lod_corner ? 0.1f : 0.5f;
        const float cx = t.origin.x + static_cast<float>(t.width - 1) * t.spacing * k;
        const float cy = t.origin.y + static_cast<float>(t.height - 1) * t.spacing * k;
        s.submit({sim::PlayerId{1}, sim::cmd::ReportCamera{{cx, cy - 4000, 5000}, {0, 0.6f, -0.8f}}});
    }
    std::size_t vehicle_count = 0, person_count = 0;
    for (const auto& m : s.world().movers()) {
        (m.vehicle_like() ? vehicle_count : person_count) += 1;
    }
    std::printf("built in %.1f ms: %zu objects, %zu vehicles, %zu people; roads: %zu nodes, %zu edges; grid %ux%u\n",
                build_ms, s.world().size(), vehicle_count, person_count, s.roads().nodes().size(),
                s.roads().edges().size(), s.grid().width(), s.grid().height());

    // Orders: vehicles to a random road node, people to a random spot up to 1500 units away.
    std::mt19937 rng(o.seed);
    const auto& nodes = s.roads().nodes();
    std::uniform_real_distribution<float> offset(-1500, 1500);
    std::size_t ordered = 0, sent_vehicles = 0, hidden = 0;
    if (o.hide_named) {
        for (std::uint32_t slot = 0; slot < s.world().size(); ++slot) {
            std::string name = s.world().name(slot);
            std::transform(name.begin(), name.end(), name.begin(),
                           [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
            if (!name.empty() && name != "unnamed") {
                s.submit(sim::cmd::SetHidden{s.world().id(slot), true});
                ++hidden;
            }
        }
        s.tick(); // apply before ordering
        std::printf("hid %zu named objects (callout assets)\n", hidden);
        if (std::getenv("OE_SIM_DUMP")) {
            for (const auto& m : s.world().movers()) {
                if (m.vehicle_like() && !(s.world().flags(m.slot) & sim::kHidden) && s.world().name(m.slot) != "Unnamed") {
                    std::printf("  visible named vehicle #%u '%s'\n", m.id.value, s.world().name(m.slot).c_str());
                }
            }
        }
    }
    for (const auto& m : s.world().movers()) {
        if (o.hide_named && (s.world().flags(m.slot) & sim::kHidden)) {
            continue;
        }
        if (m.vehicle_like() && o.vehicles && !nodes.empty() && sent_vehicles < o.max_vehicles &&
            s.roads().nearest(s.world().position(m.slot), false, 600)) { // parked on or next to a street
            ++sent_vehicles;
            s.submit(sim::cmd::MoveTo{m.id, nodes[rng() % nodes.size()]});
            ++ordered;
        } else if (!m.vehicle_like() && o.people) {
            const Vec3 p = s.world().position(m.slot);
            s.submit(sim::cmd::MoveTo{m.id, {p.x + offset(rng), p.y + offset(rng), p.z}});
            ++ordered;
        }
    }

    // Turning per vehicle (signed, summed; to find vehicles circling) and overlaps at the end.
    // By id: traffic comes and goes.
    constexpr std::size_t kWindow = 10; // seconds
    struct Turning {
        float turned = 0, last_heading = 0, max_circling = 0;
        std::array<float, kWindow> at{};
        bool seen = false;
    };
    std::unordered_map<std::uint32_t, Turning> turning;
    std::size_t circling = 0, traffic_spawned = 0, traffic_arrived = 0, traffic_stuck = 0;
    std::vector<double> total;
    double movement_sum = 0, fire_sum = 0, physics_sum = 0;
    double planning = 0, first_ms = 0;
    std::size_t moving_sum = 0, routes = 0, failed = 0, arrived = 0;
    for (int i = 0; i < o.ticks; ++i) {
        s.tick();
        const auto& st = s.stats();
        const auto& movers = s.world().movers();
        if (const char* scene = std::getenv("OE_SIM_SCENE")) {
            // "id,tick,file.svg": draws the streets, vehicles and route around one vehicle.
            unsigned sid = 0, stick = 0;
            char file[512] = {};
            if (std::sscanf(scene, "%u,%u,%511s", &sid, &stick, file) == 3 && static_cast<unsigned>(i) == stick) {
                write_scene_svg(s, sim::ObjectId{sid}, file);
            }
        }
        if (const char* trace = std::getenv("OE_SIM_TRACE"); trace && i % 10 == 0) {
            if (const sim::Mover* t = s.world().mover(sim::ObjectId{static_cast<std::uint32_t>(std::atol(trace))})) {
                const Vec3 tp = s.world().position(t->slot);
                const Vec3 goal = t->route.empty() ? tp : t->route.back().position;
                std::printf("t=%5.1f (%7.0f,%7.0f) v=%5.0f h=%5.2f pt %u/%zu back %.1f blk %.1f ovt %.1f lane %.0f->%.0f "
                            "goal (%.0f,%.0f) actions %zu\n",
                            static_cast<double>(static_cast<float>(i) * s.dt()), static_cast<double>(tp.x),
                            static_cast<double>(tp.y), static_cast<double>(t->speed), static_cast<double>(t->heading),
                            t->next, t->route.size(), static_cast<double>(t->reverse_time),
                            static_cast<double>(t->blocked_time), static_cast<double>(t->overtake_time),
                            static_cast<double>(t->lane_offset), static_cast<double>(t->lane_target),
                            static_cast<double>(goal.x), static_cast<double>(goal.y), t->actions.size());
            }
        }
        traffic_spawned += st.traffic_spawned;
        traffic_arrived += st.traffic_arrived;
        traffic_stuck += st.traffic_stuck;
        for (const auto& m : movers) {
            if (!m.vehicle_like()) {
                continue;
            }
            Turning& t = turning[m.id.value];
            if (t.seen) {
                t.turned += sim::wrap_angle(m.heading - t.last_heading);
            }
            t.seen = true;
            t.last_heading = m.heading;
        }
        if (i % 20 == 0) { // once a second: net turning over the last 10 s
            const std::size_t slot = (static_cast<std::size_t>(i) / 20) % kWindow;
            for (auto& [id, t] : turning) {
                if (static_cast<std::size_t>(i) / 20 >= kWindow) {
                    t.max_circling = std::max(t.max_circling, std::abs(t.turned - t.at[slot]));
                }
                t.at[slot] = t.turned;
            }
        }
        for (const auto& e : s.events()) {
            if (const auto* f = std::get_if<sim::event::ActionFinished>(&e)) {
                (f->success ? arrived : failed) += 1;
            }
        }
        if (i == 0) {
            first_ms = st.total_ms;
            routes = st.routes_planned;
            planning = st.planning_ms;
            continue; // the first tick plans every route: reported apart
        }
        total.push_back(st.total_ms);
        movement_sum += st.movement_ms;
        fire_sum += st.fire_ms;
        physics_sum += st.physics_ms;
        moving_sum += st.moving;
    }
    std::printf("ordered %zu: first tick %.2f ms (%zu routes planned in %.2f ms, %.3f ms each)\n", ordered, first_ms,
                routes, planning, routes ? planning / static_cast<double>(routes) : 0.0);
    if (!total.empty()) {
        std::vector<double> sorted = total;
        std::sort(sorted.begin(), sorted.end());
        const double avg = std::accumulate(total.begin(), total.end(), 0.0) / static_cast<double>(total.size());
        auto pct = [&](double q) { return sorted[std::min(sorted.size() - 1, static_cast<std::size_t>(q * static_cast<double>(sorted.size())))]; };
        std::printf("%zu ticks (%.1f s simulated): avg %.3f ms, median %.3f, p99 %.3f, max %.3f; moving %.0f on average\n",
                    total.size(), static_cast<double>(total.size()) * s.dt(), avg, pct(0.5), pct(0.99), sorted.back(),
                    static_cast<double>(moving_sum) / static_cast<double>(total.size()));
    }
    if (!total.empty()) {
        const double n = static_cast<double>(total.size());
        std::printf("per tick on average: movement %.3f ms, fire %.3f ms, physics %.3f ms, the rest %.3f ms\n",
                    movement_sum / n, fire_sum / n, physics_sum / n,
                    (std::accumulate(total.begin(), total.end(), 0.0) - movement_sum - fire_sum - physics_sum) / n);
        const auto& lod = s.stats().lod;
        std::printf("LOD: %u interests; movers full %u, reduced %u, coarse %u; %u steps left out last tick\n",
                    lod.interests, lod.tier_count[0], lod.tier_count[1], lod.tier_count[2], lod.skipped);
    }
    std::printf("finished actions: %zu arrived, %zu failed; still moving %u\n", arrived, failed, s.stats().moving);
    std::size_t overlapping = 0;
    const auto& movers = s.world().movers();
    for (const auto& [id, t] : turning) {
        circling += t.max_circling > 3 * sim::kPi;
    }
    if (o.traffic) {
        // How far driving traffic is from the street's centre line (it keeps to its lane).
        double off_sum = 0, width_sum = 0;
        std::size_t off_n = 0;
        for (const auto& m : movers) {
            const std::uint32_t f = s.world().flags(m.slot);
            if (!m.vehicle_like() || !(f & sim::kTraffic) || std::abs(m.speed) < 100) {
                continue;
            }
            if (const auto on = s.roads().nearest(s.world().position(m.slot), false, 1000)) {
                off_sum += on->distance;
                width_sum += s.roads().edges()[on->edge].half_width;
                ++off_n;
            }
        }
        if (off_n) {
            std::printf("driving traffic: %.0f from the street centre on average (half width %.0f; %zu vehicles)\n",
                        off_sum / static_cast<double>(off_n), width_sum / static_cast<double>(off_n), off_n);
        }
        std::printf("traffic: %zu spawn points; %zu spawned, %zu reached the end of their path, %zu removed stuck, "
                    "%zu on the way\n",
                    s.spawners(), traffic_spawned, traffic_arrived, traffic_stuck, s.traffic_alive());
    }
    for (std::size_t a = 0; a < movers.size(); ++a) {
        for (std::size_t b = a + 1; b < movers.size(); ++b) {
            if (!movers[a].vehicle_like() || !movers[b].vehicle_like()) {
                continue;
            }
            const float d = sim::distance_xy(s.world().position(movers[a].slot), s.world().position(movers[b].slot));
            if (d < (movers[a].params.width + movers[b].params.width) * 0.35f) {
                ++overlapping;
            }
        }
    }
    std::printf("vehicles that turned 1.5 circles within 10 s: %zu; vehicle pairs on top of each other: %zu\n",
                circling, overlapping);
    std::size_t standing = 0, backing = 0, blocked_long = 0, at_start = 0, vehicles = 0;
    for (const auto& m : movers) {
        if (!m.vehicle_like() || m.actions.empty()) {
            continue;
        }
        ++vehicles;
        standing += std::abs(m.speed) < 5;
        backing += m.reverse_time > 0;
        blocked_long += m.blocked_time > 10;
        at_start += m.next <= 1;
        if (std::getenv("OE_SIM_DUMP") && std::abs(m.speed) < 5) {
            const Vec3 p = s.world().position(m.slot);
            std::printf("  #%u at (%.0f, %.0f) heading %.2f, point %u of %zu, blocked %.0f s, overtake %.1f, stuck %.1f\n", m.id.value,
                        static_cast<double>(p.x), static_cast<double>(p.y), static_cast<double>(m.heading), m.next,
                        m.route.size(), static_cast<double>(m.blocked_time), static_cast<double>(m.overtake_time), static_cast<double>(m.stuck_time));
            // The nearest vehicle in front.
            const Vec3 f{std::cos(m.heading), std::sin(m.heading), 0};
            const sim::Mover* best = nullptr;
            float best_d = 1e9f, best_side = 0;
            for (const auto& other : s.world().movers()) {
                if (&other == &m || !other.vehicle_like()) {
                    continue;
                }
                const Vec3 op = s.world().position(other.slot);
                const Vec3 rel{op.x - p.x, op.y - p.y, 0};
                const float ahead = rel.x * f.x + rel.y * f.y, side = rel.x * f.y - rel.y * f.x;
                if (ahead > 0 && ahead < best_d && std::abs(side) < 200) {
                    best_d = ahead;
                    best = &other;
                    best_side = side;
                }
            }
            if (best) {
                std::printf("     ahead %.0f, side %.0f: #%u %s, speed %.0f, heading %.2f, blocked %.0f s, back %.1f\n",
                            static_cast<double>(best_d), static_cast<double>(best_side), best->id.value,
                            best->actions.empty() ? "parked" : "driving", static_cast<double>(best->speed),
                            static_cast<double>(best->heading), static_cast<double>(best->blocked_time),
                            static_cast<double>(best->reverse_time));
            }
        }
    }
    std::printf("vehicles still on the way %zu: standing %zu, backing up %zu, blocked over 10 s %zu, still on the "
                "first leg %zu\n",
                vehicles, standing, backing, blocked_long, at_start);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        usage();
        return 2;
    }
    const std::string command = argv[1];
    BenchOptions bo;
    simtool::LodBenchOptions lb;
    simtool::FireOptions fo;
    const auto set_seed = [&](std::string_view text) {
        unsigned value = 0;
        const auto end = text.data() + text.size();
        const auto result = std::from_chars(text.data(), end, value);
        if (result.ec != std::errc{} || result.ptr != end) return false;
        bo.seed = fo.seed = lb.seed = value;
        return true;
    };
    if (const char* seed = std::getenv("OE_SEED"); seed && *seed && !set_seed(seed))
        std::fprintf(stderr, "Ignoring invalid OE_SEED '%s'\n", seed);
    bool markdown = false;
    simtool::DriveCheckOptions dc;
    simtool::TripCheckOptions tc;
    std::vector<std::string> positional;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--ticks") {
            bo.ticks = std::max(2, std::atoi(next().c_str()));
            lb.ticks = std::max(100, bo.ticks);
        } else if (a == "--seed") {
            if (!set_seed(next())) {
                std::fprintf(stderr, "Expected an unsigned integer for --seed\n");
                return 2;
            }
        } else if (a == "--seconds") {
            fo.seconds = std::max(0.1f, std::strtof(next().c_str(), nullptr));
            dc.seconds = fo.seconds;
        } else if (a == "--runs") {
            dc.runs = std::max(1, std::atoi(next().c_str()));
        } else if (a == "--trips") {
            tc.trips = std::max(1, std::atoi(next().c_str()));
        } else if (a == "--vehicle") {
            tc.vehicle = next();
        } else if (a == "--siren") {
            tc.siren = true;
        } else if (a == "--strict") {
            tc.strict = true;
        } else if (a == "--getaway") {
            dc.getaway = next();
        } else if (a == "--police") {
            dc.police = next();
        } else if (a == "--verbose") {
            dc.verbose = tc.verbose = true;
        } else if (a == "--run") {
            dc.only = tc.only = std::atoi(next().c_str());
        } else if (a == "--trace") {
            dc.trace = next();
        } else if (a == "--at") {
            dc.at = next();
        } else if (a == "--police-at") {
            dc.police_at = next();
        } else if (a == "--near") {
            g_near = next();
        } else if (a == "--ignite") {
            fo.ignite.push_back(next());
        } else if (a == "--ignite-count") {
            fo.ignite_count = std::max(0, std::atoi(next().c_str()));
        } else if (a == "--houses") {
            fo.houses_only = true;
        } else if (a == "--params") {
            fo.params_file = next();
        } else if (a == "--param") {
            fo.params.push_back(next());
        } else if (a == "--wind") {
            const std::string w = next();
            if (std::sscanf(w.c_str(), "%f,%f,%f", &fo.wind_x, &fo.wind_y, &fo.wind_speed) != 3) {
                std::fprintf(stderr, "--wind needs X,Y,SPEED\n");
                return 2;
            }
        } else if (a == "--rain") {
            fo.rain = std::clamp(std::strtof(next().c_str(), nullptr), 0.0f, 1.0f);
        } else if (a == "--report") {
            fo.report = std::max(0.1f, std::strtof(next().c_str(), nullptr));
        } else if (a == "--material") {
            fo.material = next();
        } else if (a == "--prototype") {
            fo.prototype = next();
        } else if (a == "--hose") {
            const std::string h = next();
            const auto c1 = h.find(':');
            const auto c2 = c1 == std::string::npos ? std::string::npos : h.find(':', c1 + 1);
            if (c1 == std::string::npos || c2 == std::string::npos) {
                std::fprintf(stderr, "--hose needs AGENT:L_PER_S:START_S, got '%s'\n", h.c_str());
                return 2;
            }
            const auto agent = sim::parse_agent(h.substr(0, c1));
            if (!agent) {
                std::fprintf(stderr, "unknown hose agent '%s'\n", h.substr(0, c1).c_str());
                return 2;
            }
            simtool::HoseSpec hs;
            hs.agent = *agent;
            hs.flow = std::strtof(h.substr(c1 + 1, c2 - c1 - 1).c_str(), nullptr);
            hs.start_s = std::strtof(h.substr(c2 + 1).c_str(), nullptr);
            fo.hoses.push_back(hs);
        } else if (a == "--count") {
            fo.count = std::max(1, std::atoi(next().c_str()));
        } else if (a == "--spacing") {
            fo.spacing = std::strtof(next().c_str(), nullptr);
        } else if (a == "--inner") {
            fo.inner = std::strtof(next().c_str(), nullptr);
        } else if (a == "--outer") {
            fo.outer = std::strtof(next().c_str(), nullptr);
        } else if (a == "--markdown") {
            markdown = true;
        } else if (a == "--vehicles") {
            bo.max_vehicles = static_cast<std::size_t>(std::max(0, std::atoi(next().c_str())));
            lb.vehicles = static_cast<int>(bo.max_vehicles);
        } else if (a == "--traffic") {
            bo.traffic = true;
            fo.traffic = true;
        } else if (a == "--no-lod") {
            bo.no_lod = true;
            fo.no_lod = true;
        } else if (a == "--lod-camera") {
            bo.lod_camera = true;
            fo.lod_camera = true;
        } else if (a == "--lod-corner") { // the camera over a corner of the map (a tenth in)
            bo.lod_camera = bo.lod_corner = true;
            fo.lod_camera = fo.lod_corner = true;
        } else if (a == "--size") {
            lb.size = std::max(1, std::atoi(next().c_str()));
        } else if (a == "--persons") {
            lb.persons = std::max(0, std::atoi(next().c_str()));
        } else if (a == "--crates") {
            lb.fires = std::max(0, std::atoi(next().c_str()));
        } else if (a == "--units") {
            lb.units = std::max(0, std::atoi(next().c_str()));
        } else if (a == "--only-on") {
            lb.only_on = true;
        } else if (a == "--hide-named") {
            bo.hide_named = true;
        } else if (a == "--no-people") {
            bo.people = false;
        } else if (a == "--no-vehicles") {
            bo.vehicles = false;
        } else if (a.starts_with("--")) {
            std::fprintf(stderr, "unknown option %s\n", a.c_str());
            usage();
            return 2;
        } else {
            positional.push_back(a);
        }
    }
    if (command == "lod-bench") {
        return simtool::lod_bench(lb);
    }
    if (command == "net-bench" && positional.size() >= 2) {
        return simtool::net_bench({positional.begin(), positional.end() - 1}, positional.back(), bo.ticks);
    }
    if (command == "hose-bench") {
        return simtool::hose_bench();
    }
    if (command == "query-bench" && positional.size() < 2) {
        return simtool::query_bench();
    }
    if (command == "fire-params") {
        return simtool::fire_params(markdown);
    }
    if (command == "fire-line") {
        if (positional.empty()) {
            if (const char* env_game = std::getenv("OE_GAME_DIR")) {
                positional.emplace_back(env_game);
            } else {
                usage();
                return 2;
            }
        }
        const auto loaded = load(positional, false, fo.prototype);
        return loaded ? simtool::fire_line(make_setup(*loaded), fo) : 1;
    }
    if (positional.size() < 2 || (command != "roads" && command != "bench" && command != "spawns" &&
                                  command != "fire" && command != "fire-bench" && command != "query-bench" &&
                                  command != "drive-check" && command != "trip-check" &&
                                  command != "incident-profile" && command != "incident-bench")) {
        usage();
        return 2;
    }
    if (command == "trip-check") {
        tc.seed = bo.seed;
        tc.traffic = bo.traffic;
        const auto full = load(positional, true, {}, true);
        return full ? simtool::trip_check(full->map, make_setup(*full), tc) : 1;
    }
    if (command == "drive-check") {
        dc.seed = bo.seed;
        dc.traffic = bo.traffic;
        const auto full = load(positional, true, {}, true);
        return full ? simtool::drive_check(full->map, make_setup(*full), dc) : 1;
    }
    const auto loaded = load(positional, true, {}, command == "incident-bench" || command == "incident-profile");
    if (!loaded) {
        return 1;
    }
    if (command == "incident-profile" || command == "incident-bench") {
        auto setup = make_setup(*loaded);
        setup.seed = bo.seed;
        std::printf("simulation seed %u\n", bo.seed);
        if (command == "incident-profile") return simtool::incident_profile(loaded->map, setup);
        setup.freeplay = true;
        setup.freeplay_params.emplace().train_cycle = 0;
        sim::Simulation s(loaded->map, setup);
        return simtool::incident_bench(s, bo.ticks);
    }
    if (command == "query-bench") {
        sim::Simulation s(loaded->map, make_setup(*loaded));
        simtool::query_bench();
        return simtool::query_bench(s);
    }
    if (command == "spawns") {
        return spawns(*loaded);
    }
    if (command == "fire") {
        return simtool::fire_run(loaded->map, make_setup(*loaded), fo);
    }
    if (command == "fire-bench") {
        return simtool::fire_bench(loaded->map, make_setup(*loaded), fo);
    }
    return command == "roads" ? roads(*loaded) : bench(*loaded, bo);
}
