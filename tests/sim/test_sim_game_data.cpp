// The simulation on the game's own maps and on the test mods' maps.
// Needs OE_GAME_DIR; skipped otherwise. Mod maps are looked for in OE_MODS_DIR, or
// else in the reference/mods folder next to the game (docs/compatibility.md). A test
// with none of its mods shows as skipped; one that also covers other data says which
// mod it left out.

#include "oe/codec/legacy/e4m.hpp"
#include "oe/codec/legacy/terrain_types.hpp"
#include "oe/codec/legacy/units.hpp"
#include "oe/codec/native/compat.hpp"
#include "oe/model/vehicle_type.hpp"
#include "oe/sim/queries.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"
#include "oe/vfs/vfs.hpp"
#include "oe/vfs/path.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <vector>

using namespace oe;
using namespace oe::sim;

namespace {

std::filesystem::path game_data() {
    const std::filesystem::path root = std::getenv("OE_GAME_DIR");
    return std::filesystem::is_directory(root / "Data") ? root / "Data" : root;
}

std::optional<vfs::Vfs> mount(const std::filesystem::path& dir) {
    auto m = vfs::DirectoryMount::open(dir);
    if (!m.ok()) {
        return std::nullopt;
    }
    vfs::Vfs v;
    v.add_mount("base", std::move(*m));
    return v;
}

std::filesystem::path mods_dir() {
    if (const char* d = std::getenv("OE_MODS_DIR")) {
        return d;
    }
    return std::filesystem::path(std::getenv("OE_GAME_DIR")).parent_path().parent_path() / "mods";
}

// The folder of a Montana mod that has the mission script's free play map, or empty.
// Only call with OE_GAME_DIR or OE_MODS_DIR set.
std::filesystem::path montana_dir() {
    for (const char* name : {"Montana", "Montana Mod 2.5 Public"}) {
        const auto dir = mods_dir() / name;
        if (std::filesystem::exists(dir / "Maps" / "00_missionscript_freeplay.e4m")) return dir;
    }
    return {};
}

bool has_freeplay_test_mod() {
    return std::filesystem::exists(mods_dir() / "Kralovske Hradiste mod") ||
           std::filesystem::exists(mods_dir() / "BFERF v1.0.2");
}

struct Loaded {
    model::Map map;
    std::optional<model::TerrainTypes> types;
};

std::optional<Loaded> load(const vfs::Vfs& v, const char* map_path) {
    auto data = v.read(map_path);
    if (!data.ok()) {
        return std::nullopt;
    }
    auto map = codec::legacy::read_e4m(*data);
    REQUIRE(map.ok());
    Loaded l{std::move(*map), std::nullopt};
    if (auto xml = v.read("Specs/terrain.xml"); xml.ok()) {
        auto types = codec::legacy::read_terrain_types(*xml);
        REQUIRE(types.ok());
        l.types = std::move(*types);
    }
    return l;
}

// Sends every vehicle to a road point some way off, and checks that most get a route.
void drive_everyone(const Loaded& l, std::size_t min_streets) {
    SimSetup setup;
    setup.terrain_types = l.types ? &*l.types : nullptr;
    Simulation sim(l.map, setup);
    const auto& roads = sim.roads();
    CHECK(roads.streets() >= min_streets);
    CHECK(roads.edges().size() > roads.streets());
    MESSAGE("streets ", roads.streets(), ", nodes ", roads.nodes().size(), ", edges ", roads.edges().size(),
            ", crossings ", roads.crossings(), ", joins ", roads.joins(), ", components ", roads.components());

    std::vector<ObjectId> vehicles;
    for (const auto& m : sim.world().movers()) {
        if (m.vehicle_like()) {
            vehicles.push_back(m.id);
        }
    }
    REQUIRE_FALSE(vehicles.empty());
    // Targets: road nodes, each vehicle to one a fixed stride away in the node list.
    const auto& nodes = roads.nodes();
    for (std::size_t i = 0; i < vehicles.size(); ++i) {
        sim.submit(cmd::MoveTo{vehicles[i], nodes[(i * 7919 + 13) % nodes.size()]});
    }
    sim.tick();
    std::size_t failed = 0;
    std::size_t walkers_failed = 0; // placed pedestrians start their map paths on this tick
    for (const auto& e : sim.events()) {
        if (const auto* f = std::get_if<event::ActionFinished>(&e)) {
            failed += !f->success;
            walkers_failed += !f->success && std::find(vehicles.begin(), vehicles.end(), f->object) == vehicles.end();
        }
    }
    CHECK(walkers_failed == 0);
    MESSAGE(vehicles.size(), " vehicles, ", failed, " found no route; first tick ", sim.stats().total_ms, " ms");
    CHECK(failed * 4 < vehicles.size());
    double worst = 0;
    for (int i = 0; i < 100; ++i) {
        sim.tick();
        worst = std::max(worst, sim.stats().total_ms);
    }
    MESSAGE("worst of 100 ticks: ", worst, " ms");
}

} // namespace

TEST_CASE("sim: the base game's maps" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto v = mount(game_data());
    REQUIRE(v);
    auto types = codec::legacy::read_terrain_types(*v->read("Specs/terrain.xml"));
    REQUIRE(types.ok());
    CHECK(types->types.size() >= 20);
    const auto* land = types->find("land");
    REQUIRE(land);
    CHECK(land->speed_of(MoverClass::Civilian) == doctest::Approx(1));
    CHECK(land->speed_of(MoverClass::Car) == doctest::Approx(0.5));
    REQUIRE(types->find("Barricade"));
    CHECK(types->find("Barricade")->speed_of(MoverClass::Car) == 0);

    for (const char* path : {"Maps/freeplay.e4m", "Maps/m05.e4m"}) {
        CAPTURE(path);
        auto l = load(*v, path);
        REQUIRE(l);
        // Every street has one width per point.
        for (const auto& e : l->map.entities) {
            if (e.kind == model::MapEntityKind::Street && !e.points.empty()) {
                CHECK(e.widths.size() == e.points.size());
            }
        }
        drive_everyone(*l, 10);
    }
}

TEST_CASE("sim: the test mods' freeplay maps" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr || !has_freeplay_test_mod())) {
    for (const char* mod : {"Kralovske Hradiste mod", "BFERF v1.0.2"}) {
        CAPTURE(mod);
        const auto dir = mods_dir() / mod;
        if (!std::filesystem::exists(dir)) {
            MESSAGE("skipped, not found: ", mod);
            continue;
        }
        auto v = mount(dir);
        REQUIRE(v);
        auto l = load(*v, "Maps/freeplay.e4m");
        REQUIRE(l);
        drive_everyone(*l, 50);
    }
}

TEST_CASE("sim queries: on the base game's freeplay map" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto v = mount(game_data());
    REQUIRE(v);
    auto l = load(*v, "Maps/freeplay.e4m");
    REQUIRE(l);
    SimSetup setup;
    setup.terrain_types = l->types ? &*l->types : nullptr;
    Simulation sim(l->map, setup);
    const World& w = sim.world();
    REQUIRE(w.size() > 100);
    REQUIRE(w.spatial().size() == w.size());

    std::vector<ObjectId> vehicles;
    for (const auto& m : w.movers()) {
        if (m.vehicle_like()) {
            vehicles.push_back(m.id);
        }
    }
    REQUIRE_FALSE(vehicles.empty());
    const auto& nodes = sim.roads().nodes();
    REQUIRE_FALSE(nodes.empty());
    for (std::size_t i = 0; i < vehicles.size(); ++i) {
        sim.submit(cmd::MoveTo{vehicles[i], nodes[(i * 7919 + 13) % nodes.size()]});
    }
    for (int i = 0; i < 100; ++i) {
        sim.tick();
    }

    // Around places all over the map, the index and a look at everything agree.
    std::vector<QueryHit> out;
    for (std::size_t n = 0; n < 50; ++n) {
        CAPTURE(n);
        const Vec3 at = nodes[(n * 997) % nodes.size()];
        for (const std::uint32_t kinds : {std::uint32_t{kQueryAllKinds}, std::uint32_t{kQueryVehicles}}) {
            QueryFilter f;
            f.kinds = kinds;
            query_radius(w, at, 2000, f, out);
            std::size_t expected = 0;
            for (std::uint32_t s = 0; s < w.size(); ++s) {
                const bool wanted = kinds == kQueryAllKinds || w.kind(s) == ObjectKind::Vehicle;
                expected +=
                    wanted && (w.flags(s) & kHidden) == 0 && distance_sq_xy(at, w.position(s)) <= 2000 * 2000;
            }
            CHECK(out.size() == expected);
            CHECK(std::is_sorted(out.begin(), out.end(), [](const QueryHit& a, const QueryHit& b) {
                return a.distance_sq < b.distance_sq;
            }));
        }
    }
    // Most vehicles can be driven somewhere, and one of them is the nearest by road.
    const Vec3 to = nodes[nodes.size() / 2];
    std::size_t reachable = 0, asked = 0;
    for (std::size_t i = 0; i < vehicles.size() && i < 16; ++i, ++asked) {
        reachable += sim.driving_distance(vehicles[i], to) >= 0;
    }
    CHECK(reachable * 2 > asked);
    QueryFilter f;
    f.kinds = kQueryVehicles;
    CHECK(sim.nearest_by_road(to, f, 8) != kNoObject);
    std::size_t clear = 0;
    for (std::size_t i = 0; i < 100; ++i) {
        clear += line_of_sight(w, nodes[(i * 31) % nodes.size()], nodes[(i * 31 + 1) % nodes.size()]);
    }
    MESSAGE(clear, " of 100 neighbouring road points see each other");
}

TEST_CASE("sim freeplay: prepared accident layouts in base, BFERF and KH" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    const auto check = [](const std::filesystem::path& path, std::size_t scenes, std::size_t trapped) {
        CAPTURE(path);
        if (!std::filesystem::exists(path)) {
            MESSAGE("skipped, not found: ", path);
            return;
        }
        auto v = mount(path);
        REQUIRE(v);
        auto data = load(*v, "Maps/freeplay.e4m");
        REQUIRE(data);
        SimSetup setup;
        setup.freeplay = true;
        setup.start_placed_paths = false;
        setup.person_traits = codec::legacy::person_traits;
        auto& fp = setup.freeplay_params.emplace();
        fp.initial_event_wait_duration = 0;
        fp.min_duration_between_events = 0;
        fp.max_idle_duration = 0;
        fp.rating.upper_limit_hard = 100000;
        auto& accident = fp.events.emplace_back();
        accident.name = "EFPEventCarAccident";
        accident.enabled = true;
        accident.average_frequency = 100000;
        // Stress every layout at once. Allow parallel accidents and finish
        // the opening calls to reach unrestricted concurrency first.
        setup.compat.max_open_events[accident.name] = static_cast<std::int32_t>(scenes + 1);
        Simulation sim(data->map, setup);
        for (int i = 0; scenes && i < 3; ++i) {
            sim.tick();
            REQUIRE(sim.freeplay_events().size() == 1);
            sim.execute(cmd::FinishFreeplayEvent{sim.freeplay_events().front().id, false, 0});
        }
        const auto initial_size = sim.world().size();
        for (int round = 0; round < 3; ++round) {
            CAPTURE(round);
            for (std::size_t i = 0; i < scenes + 2; ++i) sim.tick();
            CHECK(sim.freeplay_events().size() == scenes);
            std::size_t found = 0;
            for (const Mover& m : sim.world().movers()) {
                if (m.enclosed_person) {
                    ++found;
                    CHECK((sim.world().flags(m.slot) & kHidden) == 0);
                    CHECK((sim.world().flags(sim.world().slot(m.enclosed_person)) & kHidden) != 0);
                    CHECK(sim.persons().find(m.enclosed_person)->injured);
                }
                if (sim.world().name(m.slot).starts_with("FCM_")) {
                    CHECK((sim.world().flags(m.slot) & kHidden) == 0);
                }
            }
            CHECK(found == trapped);
            CHECK(sim.world().size() == initial_size);
            // Exercise the same finish command as a script. No old id or casualty
            // may leak into the next round, regardless of map object order.
            while (!sim.freeplay_events().empty()) {
                const auto call = sim.freeplay_events().front();
                sim.execute(cmd::FinishFreeplayEvent{call.id, false, 0});
                REQUIRE_FALSE(sim.world().exists(call.target));
            }
        }
    };
    check(game_data(), 12, 20);
    check(mods_dir() / "BFERF v1.0.2", 28, 50);
    check(mods_dir() / "Kralovske Hradiste mod", 0, 0);
}

TEST_CASE("sim traffic: vehicle paths keep their own lanes without a street graph" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    // Isolate each traffic stream from queues, signals and parked vehicles. The
    // path must give a car a continuous lane even when there are no streets.
    for (const auto& dir : {game_data(),
                            mods_dir() / "Kralovske Hradiste Next Gen", mods_dir() / "BFERF v1.0.2"}) {
        if (!std::filesystem::exists(dir)) {
            MESSAGE("skipped, not found: ", dir);
            continue;
        }
        CAPTURE(dir);
        auto mounted = mount(dir);
        REQUIRE(mounted);
        auto data = load(*mounted, "Maps/freeplay.e4m");
        REQUIRE(data);
        std::size_t driven = 0;
        for (const auto& source : data->map.entities) {
            if (source.kind != model::MapEntityKind::SpawnPoint || source.spawn.kind != 1) continue;
            const auto& entities = data->map.entities;
            const auto path = std::find_if(entities.begin(), entities.end(), [&](const auto& e) {
                return e.kind == model::MapEntityKind::Path &&
                       vfs::fold_case(e.name) == vfs::fold_case(source.reference);
            });
            if (path == entities.end() || path->path_mode != 0 || path->points.size() < 2) continue;
            CAPTURE(path->name);
            REQUIRE(path->widths.size() + 1 == path->points.size());
            model::Map map;
            map.entities = {*path, source};
            auto& sp = map.entities.back();
            sp.spawn.active = 1;
            sp.spawn.limit = 1;
            sp.spawn.interval = 1;
            sp.spawns = {{"car", 1}};
            for (const float length : {240.f, 600.f}) {
                CAPTURE(length);
                SimSetup setup;
                setup.traffic = true;
                setup.vehicle_sizes["car"] = {length, 110};
                Simulation sim(map, setup);
                const auto& lane = sim.paths().front();
                REQUIRE(lane.lane.size() == path->points.size());
                float worst = 0;
                for (int tick = 0; tick < 20 * 300; ++tick) {
                    sim.tick();
                    if (sim.stats().traffic_arrived || sim.stats().traffic_stuck) break;
                    for (const Mover& m : sim.world().movers()) {
                        const auto pos = sim.world().position(m.slot);
                        float best = 1e9f;
                        for (std::size_t i = 1; i < lane.points.size(); ++i) {
                            const Vec3 a = lane.vehicle_point(i - 1, true), b = lane.vehicle_point(i, true);
                            const Vec3 d = b - a, rel = pos - a;
                            const float t = (d.x * rel.x + d.y * rel.y) / std::max(distance_sq_xy(a, b), 1.f);
                            best = std::min(best, distance_xy(pos, lerp(a, b, std::clamp(t, 0.f, 1.f))));
                        }
                        worst = std::max(worst, best);
                    }
                }
                CHECK(sim.stats().traffic_arrived == 1);
                CHECK(worst < (length > 300 ? 100 : 55));
            }
            ++driven;
        }
        CHECK(driven > 0);
    }
}

TEST_CASE("sim: campaign debris covers flagged casualties in missions 4 and 17" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto v = mount(game_data());
    REQUIRE(v);
    const auto check = [&](const char* path, const char* name, int expected) {
        auto level = load(*v, path);
        REQUIRE(level);
        Simulation sim(level->map, SimSetup{});
        int count = 0;
        for (const auto& object : level->map.objects) {
            if (object.name != name) continue;
            const ObjectId id{object.id};
            CHECK(sim.has_blocked_person(id));
            sim.execute(cmd::SetHidden{id, true});
            CHECK_FALSE(sim.has_blocked_person(id));
            ++count;
        }
        CHECK(count == expected);
    };
    check("Maps/m04.e4m", "tire1", 1);
    check("Maps/m17.e4m", "bi", 3);
}

TEST_CASE("sim: Montana mutual aid drives from spawn05 onto CR70" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr || montana_dir().empty())) {
    auto montana = vfs::DirectoryMount::open(montana_dir());
    REQUIRE(montana.ok());
    auto v = mount(game_data());
    REQUIRE(v);
    v->add_mount("mod", std::move(*montana));
    auto data = load(*v, "Maps/00_missionscript_freeplay.e4m");
    REQUIRE(data);
    SimSetup setup;
    setup.terrain_types = data->types ? &*data->types : nullptr;
    setup.vehicle_sizes["engine"] = {420, 120};
    Simulation sim(data->map, setup);
    std::size_t i = 0;
    while (i < sim.num_virtual_objects() && sim.virtual_object_name(i) != "spawn05") ++i;
    REQUIRE(i < sim.num_virtual_objects());
    const auto marker = sim.virtual_object_position(i);
    const auto target = sim.roads().nearest({-8500, 13300, 0}, false, 300);
    REQUIRE(target);
    std::vector<ObjectId> units;
    for (int n = 0; n < 3; ++n) {
        const auto id = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Vehicle, "engine", "", marker, 0, kNoPlayer});
        units.push_back(id);
        // The units wait hidden at the same marker. On reveal the script
        // retries along the diagonal if the preceding truck still occupies it.
        if (n == 0) {
            const auto initial = sim.nearest_free_place(id, marker, 0, 600);
            REQUIRE(initial);
            REQUIRE(distance_xy(*initial, marker) < 1);
        }
        Vec3 at = marker;
        auto place = sim.nearest_free_place(id, at, 0, 100);
        for (int step = 0; !place && step < 20; ++step) {
            at = at + Vec3{100, 100, 0};
            place = sim.nearest_free_place(id, at, 0, 100);
        }
        REQUIRE(place);
        sim.execute(cmd::SetPosition{id, *place});
        sim.execute(cmd::TurnTo{id, marker + Vec3{-50, -800, 0}});
        sim.execute(cmd::MoveTo{id, target->point, ActionInsert::Append});
        for (int tick = 0; tick < static_cast<int>(1.5f / sim.dt()); ++tick) sim.tick();
    }
    for (int tick = 0; tick < static_cast<int>(30 / sim.dt()); ++tick) sim.tick();
    bool at_scene = false;
    for (const auto id : units) {
        const auto pos = sim.world().position(sim.world().slot(id));
        INFO(id.value << " at " << pos.x << ", " << pos.y);
        CHECK(distance_xy(pos, target->point) < 1200);
        if (distance_xy(pos, target->point) < 200) at_scene = true;
    }
    CHECK(at_scene);
}

TEST_CASE("sim freeplay: base shoplifting sends the thief out on an escape path" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto v = mount(game_data());
    REQUIRE(v);
    auto data = load(*v, "Maps/freeplay.e4m");
    REQUIRE(data);
    const auto read = [&](const std::string& path) -> std::optional<Bytes> {
        auto bytes = v->read(path);
        return bytes.ok() ? std::optional<Bytes>(std::move(*bytes)) : std::nullopt;
    };
    SimSetup setup;
    setup.freeplay = true;
    setup.units = codec::legacy::unit_prototypes(read, data->map);
    auto& fp = setup.freeplay_params.emplace();
    fp.initial_event_wait_duration = 0;
    fp.rating.upper_limit_hard = 100000;
    auto& event = fp.events.emplace_back();
    event.name = "EFPEventShopLifting";
    event.enabled = true;
    event.average_frequency = 100000;
    Simulation sim(data->map, setup);
    sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    const auto id = sim.freeplay_events().front().target;
    const auto shop = sim.world().mover(id)->house;
    REQUIRE(shop);
    CHECK(sim.world().name(sim.world().slot(shop)) == "shop");
    CHECK(sim.persons().find(id)->escape_path.starts_with("escapepath"));
    for (int i = 0; i < 120 && sim.world().mover(id)->house; ++i) sim.tick();
    CHECK_FALSE(sim.world().mover(id)->house);
    CHECK(sim.persons().find(id)->fleeing);
}

TEST_CASE("sim freeplay: base railway rescue uses a placed pedestrian and a track approach" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto v = mount(game_data());
    REQUIRE(v);
    auto data = load(*v, "Maps/freeplay.e4m");
    REQUIRE(data);
    SimSetup setup;
    setup.freeplay = true;
    setup.person_traits = codec::legacy::person_traits;
    auto& fp = setup.freeplay_params.emplace();
    fp.initial_event_wait_duration = 0;
    fp.rating.upper_limit_hard = 100000;
    auto& event = fp.events.emplace_back();
    event.name = "EFPEventSuicideTrack";
    event.enabled = true;
    event.average_frequency = 100000;
    Simulation sim(data->map, setup);
    sim.tick();
    REQUIRE(sim.freeplay_events().empty());
    ObjectId person;
    Vec3 destination;
    for (const auto& m : sim.world().movers()) {
        if (m.actions.empty() || m.actions.front().type != Action::Type::FollowPath) continue;
        const auto& path = sim.paths()[m.actions.front().path];
        if (!path.name.starts_with("path_suicide_track")) continue;
        REQUIRE_FALSE(person);
        person = m.id;
        destination = path.points.back();
    }
    REQUIRE(person);
    sim.execute(cmd::SetEventFrequency{0});
    for (int i = 0; i < 1600 && sim.freeplay_events().empty(); ++i) sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    CHECK(sim.freeplay_events().front().target == person);
    CHECK(distance_xy(sim.freeplay_events().front().position, destination) < 80);
}

TEST_CASE("sim freeplay: base train runs on its named track with both carriages" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto v = mount(game_data());
    REQUIRE(v);
    auto data = load(*v, "Maps/freeplay.e4m");
    REQUIRE(data);
    SimSetup setup;
    setup.freeplay = true;
    setup.freeplay_params.emplace().train_cycle = 0;
    Simulation sim(data->map, setup);
    sim.tick();
    sim.tick();
    int moving = 0;
    for (const auto& m : sim.world().movers()) {
        if (sim.world().name(m.slot) != "train1" || m.actions.empty()) continue;
        ++moving;
        REQUIRE(m.actions.front().assigned_track);
        const auto& path = sim.paths()[m.actions.front().path];
        CHECK(path.name == "train1");
        CHECK(distance_xy(sim.world().position(m.slot), path.points.front()) == doctest::Approx(75));
        REQUIRE(m.waggons.size() == 2);
        for (const auto id : m.waggons) CHECK(sim.world().name(sim.world().slot(id)) == path.name);
    }
    CHECK(moving == 1);
}

TEST_CASE("sim: Montana barricaded suspect enters a populated ground floor and stays under the roof" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr || montana_dir().empty())) {
    auto v = mount(game_data());
    REQUIRE(v);
    auto mod = vfs::DirectoryMount::open(montana_dir());
    REQUIRE(mod.ok());
    v->add_mount("mod", std::move(*mod));
    auto data = load(*v, "Maps/00_missionscript_freeplay.e4m");
    REQUIRE(data);
    const auto read = [&](const std::string& path) -> std::optional<Bytes> {
        auto bytes = v->read(path);
        return bytes.ok() ? std::optional<Bytes>(std::move(*bytes)) : std::nullopt;
    };
    SimSetup setup;
    setup.units = codec::legacy::unit_prototypes(read, data->map);
    Simulation sim(data->map, setup);
    const auto& world = sim.world();
    ObjectId victim, house, suspect;
    Vec3 front;
    for (const auto& m : world.movers()) {
        const auto* p = sim.persons().find(m.id);
        if (!p || p->role != PersonRole::Civilian || p->dead || p->injured) continue;
        if (!m.house) {
            suspect = m.id;
            continue;
        }
        const auto* u = sim.unit(m.house);
        if (!u || !u->has_ground_entrance() || !u->entrance_door() || (sim.object_flags(m.house) & 2)) continue;
        if (auto door = sim.house_door_point(m.house, u->entrance_door()->id, 60)) {
            house = m.house;
            front = *door;
            victim = m.id;
        }
    }
    REQUIRE(house);
    REQUIRE(suspect);
    sim.execute(cmd::SetPersonValue{suspect, PersonValue::Role, static_cast<float>(PersonRole::Gangster)});
    sim.execute(cmd::SetPersonBehaviour{suspect, cmd::BehaviourSetting::Behaviour,
                                        static_cast<float>(GangsterBehaviour::GuardHostage), false, {}});
    sim.execute(cmd::SetPersonBehaviour{suspect, cmd::BehaviourSetting::Fleeing, 0, true, {}});
    sim.execute(cmd::SetPosition{suspect, front});
    sim.execute(cmd::EnterHouse{suspect, house, ActionInsert::NewList});
    sim.execute(cmd::MoveTo{suspect, world.position(world.slot(victim)), ActionInsert::Append});
    for (int i = 0; i < 180 && !world.mover(suspect)->house; ++i) sim.tick();
    REQUIRE(world.mover(suspect)->house == house);
    Snapshot view;
    sim.write_snapshot(view);
    for (const auto id : {suspect, victim}) {
        REQUIRE(view.find(id));
        CHECK((view.find(id)->flags & kHidden) != 0);
        CHECK((world.flags(world.slot(id)) & kHidden) == 0);
    }
}

TEST_CASE("sim freeplay: base railway crossing selects a numbered pair and leaves its neighbours working" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto v = mount(game_data());
    REQUIRE(v);
    auto data = load(*v, "Maps/freeplay.e4m");
    REQUIRE(data);
    REQUIRE(data->types);
    SimSetup setup;
    setup.terrain_types = &*data->types;
    setup.freeplay = true;
    auto& fp = setup.freeplay_params.emplace();
    fp.initial_event_wait_duration = 0;
    fp.train_cycle = .25f;
    fp.rating.upper_limit_hard = 100000;
    auto& def = fp.events.emplace_back();
    def.name = "EFPEventRailwayCrossingFailure";
    def.average_frequency = 100000;
    def.enabled = true;
    Simulation sim(data->map, setup);
    sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    sim.execute(cmd::SetEventFrequency{0});
    for (int i = 1; i < 10; ++i) sim.tick();
    int failures = 0;
    for (int i = 1; i <= 4; ++i) {
        const auto suffix = std::to_string(i) + "_1";
        const bool failed = sim.world().find_by_name("railgate_a" + suffix) == sim.freeplay_events().front().target;
        if (failed) ++failures;
        for (const auto side : {"a", "b"}) {
            const auto arm = sim.world().find_by_name("railgate_" + std::string(side) + suffix);
            const auto lamp = sim.world().find_by_name("railgatelight_" + std::string(side) + suffix);
            REQUIRE(arm);
            REQUIRE(lamp);
            CHECK(bool(sim.object_flags(arm) & 4) == failed);
            CHECK(sim.world().lights(lamp).traffic == (failed ? 2 : 3));
            CHECK(sim.world().anim_state(arm).animation == (failed ? "Opened" : "Close"));
        }
    }
    CHECK(failures == 1);
}

TEST_CASE("sim freeplay: base hostage sites use placed residents and an actual door crossing" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto v = mount(game_data());
    REQUIRE(v);
    auto data = load(*v, "Maps/freeplay.e4m");
    REQUIRE(data);
    const auto read = [&](const std::string& path) -> std::optional<Bytes> {
        auto bytes = v->read(path);
        return bytes.ok() ? std::optional<Bytes>(std::move(*bytes)) : std::nullopt;
    };
    bool bank = false;
    SUBCASE("hostage taking") {}
    SUBCASE("bank robbery") { bank = true; }
    const auto* site = bank ? "bank" : "hostages";
    const std::string car = "mod:Prototypes/Vehicles/Police/getawaycar.e4p";
    SimSetup setup;
    setup.compat = codec::native::built_in_compat();
    setup.units = codec::legacy::unit_prototypes(read, data->map, {}, {car});
    setup.freeplay = true;
    setup.person_traits = codec::legacy::person_traits;
    auto& fp = setup.freeplay_params.emplace();
    fp.initial_event_wait_duration = 0;
    fp.rating.upper_limit_hard = 100000;
    auto& event = fp.events.emplace_back();
    event.name = bank ? "EFPBankRobbery" : "EFPHostageTaking";
    event.enabled = true;
    event.average_frequency = 100000;
    Simulation sim(data->map, setup);
    const auto& w = sim.world();
    sim.tick();
    REQUIRE(sim.freeplay_tasks().empty());
    bool approaching = false;
    for (const auto& m : w.movers()) {
        if (m.actions.empty() || m.actions.back().type != Action::Type::EnterHouse) continue;
        CHECK(w.name(w.slot(m.actions.back().other)) == site);
        approaching = true;
    }
    REQUIRE(approaching);
    for (int i = 0; i < 1200 && sim.freeplay_events().empty(); ++i) sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    const auto guard = sim.freeplay_events().front().target;
    const auto home = w.mover(guard)->house;
    REQUIRE(home);
    CHECK(w.name(w.slot(home)) == site);
    CHECK(std::ranges::any_of(w.movers(), [&](const Mover& m) {
        return m.house == home && w.name(m.slot) == "house_person" &&
               sim.persons().find(m.id)->behaviour == kBehaviourCivilianHostage;
    }));
    if (bank) return;
    const auto front = sim.house_door_point(home, sim.unit(home)->entrance_door()->id, 300);
    REQUIRE(front);
    const auto delivery = w.next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, car, "", *front, 0, kHostPlayer});
    REQUIRE(sim.vehicle_type(delivery) == model::vehicle_type::kPoliceGetaway);
    for (int i = 0; i < 400 && w.mover(delivery) && w.mover(delivery)->object_path < 0; ++i) sim.tick();
    REQUIRE(w.mover(delivery));
    CHECK(w.mover(delivery)->object_path >= 0);
    CHECK(sim.vehicle_type(delivery) == model::vehicle_type::kGangsterGetaway);
    CHECK(w.combat(delivery).has_rifle);
    CHECK(w.combat(delivery).auto_shoot);
    REQUIRE(w.mover(guard));
    CHECK(w.mover(guard)->vehicle == delivery);
    CHECK(sim.freeplay_events().size() == 1);
}

TEST_CASE("sim freeplay: base car theft uses a marked parking spot and a civilian prototype label" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto v = mount(game_data());
    REQUIRE(v);
    auto data = load(*v, "Maps/freeplay.e4m");
    REQUIRE(data);
    const auto read = [&](const std::string& path) -> std::optional<Bytes> {
        auto bytes = v->read(path);
        return bytes.ok() ? std::optional<Bytes>(std::move(*bytes)) : std::nullopt;
    };
    SimSetup setup;
    setup.compat = codec::native::built_in_compat();
    const std::string prototype = "mod:Prototypes/Persons/Civil/gangster02.e4p";
    setup.units = codec::legacy::unit_prototypes(read, data->map, {}, {prototype});
    setup.freeplay = true;
    auto& fp = setup.freeplay_params.emplace();
    fp.initial_event_wait_duration = 0;
    fp.rating.upper_limit_hard = 100000;
    auto& event = fp.events.emplace_back();
    event.name = "EFPEventCarTheft";
    event.params["MaxRadius"] = "75";
    event.enabled = true;
    event.average_frequency = 100000;
    Simulation sim(data->map, setup);
    const auto& w = sim.world();
    const auto spot = w.find_by_name("stolencar");
    REQUIRE(spot);
    REQUIRE(w.mover(spot));
    CHECK(w.mover(spot)->initially_parked);
    const auto at = w.position(w.slot(spot)) + Vec3{0, 100, 0};
    sim.execute(cmd::Spawn{ObjectKind::Person, prototype, "", at, 0, kNoPlayer});
    sim.tick();
    CHECK(sim.freeplay_events().empty());
    for (int i = 0; i < 160 && sim.freeplay_events().empty(); ++i) sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    const auto car = sim.freeplay_events().front().target;
    REQUIRE(w.mover(car));
    CHECK(w.name(w.slot(car)) == "stolencar");
    REQUIRE(w.mover(car)->passengers.size() == 1);
    CHECK(sim.persons().find(w.mover(car)->passengers.front())->role == PersonRole::Gangster);
    CHECK(w.mover(car)->object_path >= 0);
}

TEST_CASE("sim freeplay: base water approaches and upper windows use the authored locations" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto v = mount(game_data());
    REQUIRE(v);
    auto data = load(*v, "Maps/freeplay.e4m");
    REQUIRE(data);
    const auto read = [&](const std::string& path) -> std::optional<Bytes> {
        auto bytes = v->read(path);
        return bytes.ok() ? std::optional<Bytes>(std::move(*bytes)) : std::nullopt;
    };
    SimSetup setup;
    setup.freeplay = true;
    setup.compat = codec::native::built_in_compat();
    setup.units = codec::legacy::unit_prototypes(read, data->map);
    setup.person_traits = codec::legacy::person_traits;
    auto& fp = setup.freeplay_params.emplace();
    fp.initial_event_wait_duration = 0;
    fp.rating.upper_limit_hard = 100000;
    auto& event = fp.events.emplace_back();
    event.enabled = true;
    event.average_frequency = 100000;
    SUBCASE("both markers stay hidden and a visible civilian is staged at one of them") {
        event.name = "EFPEventSuicideWindow";
        Simulation sim(data->map, setup);
        const auto& w = sim.world();
        sim.tick();
        REQUIRE(sim.freeplay_events().size() == 1);
        const auto person = sim.freeplay_events().front().target;
        REQUIRE(w.mover(person));
        const auto house = w.mover(person)->house;
        REQUIRE(house);
        CHECK(sim.jumppad_target(house).has_value());
        CHECK(w.name(w.slot(person)) == "person_comitts_suicide");
        CHECK(sim.unit(person));
        unsigned markers = 0, matched = 0;
        for (const auto& m : w.movers()) {
            if (w.name(m.slot) != "person_suicide_window") continue;
            CHECK((w.flags(m.slot) & kHidden) != 0);
            ++markers;
            if (w.position(m.slot) == w.position(w.slot(person))) ++matched;
        }
        CHECK(markers == 2);
        CHECK(matched == 1);
        Snapshot snap;
        sim.write_snapshot(snap);
        REQUIRE(snap.find(person));
        CHECK((snap.find(person)->flags & kHidden) == 0);
    }
    SUBCASE("the director dispatches with normal map traffic and the original residents") {
        event.name = "EFPEventSuicideDrowning";
        // Add an eligible pedestrian by the river. Keep the residents, placed
        // routes and traffic running while the director makes its own draw.
        Simulation sim(data->map, setup);
        const auto& paths = sim.paths();
        const auto path = std::ranges::find(paths, "drowning01", &Simulation::MapPath::name);
        REQUIRE(path != paths.end());
        REQUIRE(path->points.size() > 1);
        const auto start = path->points[path->points.size() - 2];
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "", start, 0, kNoPlayer});
        for (int i = 0; i < 1800 && sim.freeplay_events().empty(); ++i) sim.tick();
        REQUIRE(sim.freeplay_events().size() == 1);
        const auto id = sim.freeplay_events().front().target;
        sim.execute(cmd::SetEventFrequency{0});
        for (int i = 0; i < 40; ++i) sim.tick();
        REQUIRE(sim.persons().find(id));
        CHECK(sim.persons().find(id)->drowning());
        CHECK(sim.inside_water(id));
    }
    SUBCASE("a civilian walks the last stretch of a riverside path before jumping") {
        event.name = "EFPEventSuicideDrowning";
        // Isolate the approach from the random draw among pedestrians across the map.
        std::erase_if(data->map.objects, [](const auto& o) {
            return o.kind == model::MapObjectKind::Person;
        });
        for (const auto* name : {"drowning01", "drowning02", "drowning03", "drowning04", "drowning05"}) {
            INFO("Rescue path " << name);
            Simulation sim(data->map, setup);
            const auto& w = sim.world();
            const auto& paths = sim.paths();
            const auto path = std::ranges::find(paths, name, &Simulation::MapPath::name);
            REQUIRE(path != paths.end());
            REQUIRE(path->points.size() > 1);
            const auto person = w.next_id();
            const auto start = path->points[path->points.size() - 2];
            sim.execute(cmd::Spawn{ObjectKind::Person, "", "", start, 0, kNoPlayer});
            sim.tick();
            REQUIRE(sim.freeplay_tasks().empty());
            REQUIRE(w.mover(person));
            REQUIRE_FALSE(w.mover(person)->actions.empty());
            sim.execute(cmd::SetEventFrequency{0});
            const double timeout = sim.time() + 30;
            while (sim.time() < timeout && !sim.persons().find(person)->drowning()) sim.tick();
            REQUIRE(sim.freeplay_events().size() == 1);
            CHECK(sim.freeplay_events().front().target == person);
            CHECK(sim.persons().find(person)->drowning());
            CHECK(sim.inside_water(person));
            CHECK(sim.persons().find(person)->injured);
        }
    }
}

TEST_CASE("Fuchsburg water: current and boat elevations at all three trailer ramps" *
          doctest::skip(!std::getenv("OE_GAME_DIR") || !std::getenv("OE_FUBMP_DIR"))) {
    const auto mod = mount(std::filesystem::path(std::getenv("OE_FUBMP_DIR")));
    REQUIRE(mod);
    auto data = load(*mod, "Maps/freeplay.e4m");
    REQUIRE(data);
    REQUIRE(data->types);
    const auto read = [&](const std::string& path) -> std::optional<Bytes> {
        auto bytes = mod->read(path);
        return bytes.ok() ? std::optional<Bytes>(std::move(*bytes)) : std::nullopt;
    };
    const std::string fire = "mod:Prototypes/Vehicles/__ Feuerwehr/MZB_01_1.e4p";
    const std::string dlrg = "mod:Prototypes/Vehicles/__RD_LANDKREIS/MZB_DLRG.e4p";
    SimSetup setup;
    setup.terrain_types = &*data->types;
    setup.units = codec::legacy::unit_prototypes(read, {}, {}, {fire, dlrg});
    Simulation sim(data->map, setup);
    const auto& entities = data->map.entities;
    const auto river = std::ranges::find(entities, "Fluss", &model::MapEntity::name);
    const auto stream = std::ranges::find(entities, "BACHC", &model::MapEntity::name);
    REQUIRE(river != entities.end());
    REQUIRE(stream != entities.end());
    CHECK(river->widths.empty());
    REQUIRE(stream->widths.size() == 2);
    CHECK(stream->widths[0] == 150);
    CHECK(stream->widths[1] == 50);
    REQUIRE(stream->area);
    REQUIRE(stream->area->points.size() == 23);
    // Sample both sides of the sloping creek, not just its centreline.
    const auto& stream_points = stream->area->points;
    const auto centre = (stream_points[15] + stream_points[16]) * 0.5f;
    for (float dy : {-75.f, 75.f}) {
        const auto level = sim.water_height(centre.x, centre.y + dy);
        REQUIRE(level);
        CHECK(*level <= stream_points[15].z);
        CHECK(*level >= stream_points[16].z);
    }
    CHECK(sim.water_speed_factor({1, 0, 0}) == doctest::Approx(1));
    CHECK(sim.water_speed_factor({0, 1, 0}) == doctest::Approx(1));
    CHECK(sim.water_speed_factor({-1, 0, 0}) == doctest::Approx(0.4));
    std::vector<Vec3> ramps;
    for (const auto& stage : sim.landing_stages()) {
        if (!stage.trailer) continue;
        CAPTURE(stage.name);
        const auto p = stage.point(0.7f);
        const auto height = sim.water_height(p.x, p.y);
        REQUIRE(height);
        CHECK(std::abs(*height + 1010.327f) < 0.01f);
        CHECK(sim.water_at({p.x, p.y, *height}));
        CHECK(sim.terrain_height(p.x, p.y) < *height);
        ramps.push_back({p.x, p.y, *height});
    }
    REQUIRE(ramps.size() == 3);
    // Both launched prototypes must be able to cross the actual river in
    // either direction, including the bridge between the northern ramps.
    for (const auto& proto : {fire, dlrg}) {
        CAPTURE(proto);
        const auto boat = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Vehicle, proto, "", ramps.front(), 0, kNoPlayer});
        REQUIRE(sim.world().mover(boat));
        REQUIRE(sim.world().mover(boat)->params.mover_class == MoverClass::Boat);
        for (const Vec3 from : ramps) {
            sim.execute(cmd::SetPosition{boat, from});
            for (const Vec3 to : ramps) {
                if (to == from) continue;
                CAPTURE(from.x);
                CAPTURE(to.x);
                const auto route = sim.find_vehicle_route(boat, to);
                REQUIRE(route.size() >= 2);
                CHECK(distance_xy(route.back(), to) < 1);
                for (std::size_t n = 1; n < route.size(); ++n) {
                    CHECK(sim.grid().line_passable(MoverClass::Boat, route[n - 1], route[n]));
                    CHECK(std::abs(route[n].z + 1010.327f) < 0.01f);
                }
            }
        }
    }
}

TEST_CASE("Fuchsburg water: both drowning approaches announce an injured swimmer at river height" *
          doctest::skip(!std::getenv("OE_GAME_DIR") || !std::getenv("OE_FUBMP_DIR"))) {
    auto mod = mount(std::filesystem::path(std::getenv("OE_FUBMP_DIR")));
    REQUIRE(mod);
    auto data = load(*mod, "Maps/freeplay.e4m");
    REQUIRE(data);
    REQUIRE(data->types);
    SimSetup setup;
    setup.freeplay = true;
    setup.terrain_types = &*data->types;
    setup.compat = codec::native::built_in_compat();
    // Exercise the native event in isolation, independent of the mod's scripted calls.
    // Keep the map geometry and other actors, but control which civilian the director finds.
    std::erase_if(data->map.objects, [](const auto& o) { return o.kind == model::MapObjectKind::Person; });
    auto& fp = setup.freeplay_params.emplace();
    fp.initial_event_wait_duration = 0;
    fp.rating.upper_limit_hard = 100000;
    auto& event = fp.events.emplace_back();
    event.enabled = true;
    event.average_frequency = 100000;
    event.name = "EFPEventSuicideDrowning";
    for (const auto* name : {"drowning01", "drowning02"}) {
        CAPTURE(name);
        Simulation sim(data->map, setup);
        const auto& paths = sim.paths();
        const auto path = std::ranges::find(paths, name, &Simulation::MapPath::name);
        REQUIRE(path != paths.end());
        REQUIRE(path->points.size() > 1);
        const auto person = sim.world().next_id();
        const auto start = path->points[path->points.size() - 2];
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "", start, 0, kNoPlayer});
        sim.tick();
        REQUIRE(sim.freeplay_events().empty());
        REQUIRE_FALSE(sim.world().mover(person)->actions.empty());
        sim.execute(cmd::SetEventFrequency{0});
        while (sim.time() < 60 && sim.freeplay_events().empty()) sim.tick();
        REQUIRE(sim.freeplay_events().size() == 1);
        CHECK(sim.freeplay_events().front().target == person);
        REQUIRE(sim.persons().find(person));
        CHECK(sim.persons().find(person)->drowning());
        CHECK(sim.persons().find(person)->injured);
        CHECK(sim.inside_water(person));
        const auto at = sim.world().position(sim.world().slot(person));
        CHECK(at.z == doctest::Approx(-1010.327).epsilon(0.00001));
        CHECK(at.z > sim.terrain_height(at.x, at.y) + 100);
    }
}
