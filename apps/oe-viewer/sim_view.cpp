#include "flat_map.hpp"
#include "sim_view.hpp"

#include "oe/codec/legacy/e4m.hpp"
#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/legacy/fire.hpp"
#include "oe/codec/legacy/ui.hpp"
#include "oe/codec/legacy/terrain_types.hpp"
#include "oe/codec/legacy/units.hpp"
#include "oe/codec/legacy/vehicle_sizes.hpp"
#include "oe/render/animation.hpp"
#include "oe/render/math.hpp"
#include "oe/render/person_pose.hpp"
#include "oe/vfs/path.hpp"
#include "oe/script/legacy_dispatch.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <numbers>
#include <cstdlib>
#include <memory>
#include <random>
#include <span>
#include <unordered_map>

namespace oe::viewer {
namespace {

using namespace oe::render; // vector operators

constexpr std::size_t kRouteSegments = 512; // route line capacity
constexpr std::size_t kRings = 64;          // selection markers
constexpr std::size_t kRingSegments = 20;
constexpr float kLift = 15;                 // overlay lines above the ground

std::uint32_t rgba(std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    return static_cast<std::uint32_t>(r) | (static_cast<std::uint32_t>(g) << 8) |
           (static_cast<std::uint32_t>(b) << 16) | 0xff000000u;
}

// A flat strip from a to b, `width` wide, as four vertices (a quad) written at `out`.
void strip(render::Vertex* out, Vec3 a, Vec3 b, float width, std::uint32_t color) {
    Vec3 side{b.y - a.y, a.x - b.x, 0};
    const float len = std::sqrt(side.x * side.x + side.y * side.y);
    side = len > 0 ? side * (width * 0.5f / len) : Vec3{width * 0.5f, 0, 0};
    const Vec3 p[4] = {a - side, a + side, b + side, b - side};
    for (int i = 0; i < 4; ++i) {
        out[i] = {};
        out[i].position = p[i];
        out[i].normal = {0, 0, 1};
        out[i].color = color;
    }
}

void quad_indices(std::vector<std::uint32_t>& indices, std::size_t quads) {
    indices.clear();
    for (std::uint32_t q = 0; q < quads; ++q) {
        const std::uint32_t v = q * 4;
        // Both windings, so that the strips show from above and below.
        indices.insert(indices.end(), {v, v + 1, v + 2, v, v + 2, v + 3, v, v + 2, v + 1, v, v + 3, v + 2});
    }
}

const Mat4 kHidden = render::translation({0, 0, -1e7f}); // far below the map: culled

// --squad (base game prototypes).
constexpr const char* kSquadTlf = "mod:Prototypes/Vehicles/Fire Department/tlf.e4p";
constexpr const char* kSquadRtw = "mod:Prototypes/Vehicles/Ambulance/rtw.e4p";
constexpr const char* kSquadRhc = "mod:Prototypes/Vehicles/Ambulance/rhc.e4p";
constexpr const char* kSquadFirefighter = "mod:Prototypes/Persons/Fire Department/firefighternorm.e4p";
constexpr const char* kSquadParamedic = "mod:Prototypes/Persons/Ambulance/paramedic_single.e4p";

std::string lower_ascii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
    return s;
}

// The world rectangle the minimap picture shows: the bounding box of the map's
// outer boundary polygon (likely, docs/formats/ui-xml.md "Minimap"); without one,
// the whole terrain.
std::array<float, 4> minimap_bounds_of(const model::Map& map) {
    const auto& t = map.terrain;
    std::array<float, 4> bounds{t.origin.x, t.origin.y,
                                t.origin.x + static_cast<float>(std::max<std::uint32_t>(t.width, 2) - 1) * t.spacing,
                                t.origin.y + static_cast<float>(std::max<std::uint32_t>(t.height, 2) - 1) * t.spacing};
    if (!map.boundaries.empty() && map.boundaries.front().points.size() >= 3) {
        bounds = {1e30f, 1e30f, -1e30f, -1e30f};
        for (const auto& p : map.boundaries.front().points) {
            bounds[0] = std::min(bounds[0], p.x);
            bounds[1] = std::min(bounds[1], p.y);
            bounds[2] = std::max(bounds[2], p.x);
            bounds[3] = std::max(bounds[3], p.y);
        }
    }
    if (!(bounds[2] > bounds[0]) || !(bounds[3] > bounds[1])) {
        bounds = {-16384, -16384, 16384, 16384};
    }
    return bounds;
}

} // namespace

void SimView::choose_entry(const model::Map& map, sim::SimSetup& setup) {
    // Called units arrive at an entry point and leave at an exit (docs/formats/e4m.md,
    // "Entry points"). Which entry the original picks is unknown: the one farthest from
    // the map's centre (a road at the edge, so units drive in), and the exit nearest
    // to it as the base units return to.
    const auto points = codec::legacy::map_entry_points(map);
    const Vec3 centre{(minimap_bounds_[0] + minimap_bounds_[2]) * 0.5f, (minimap_bounds_[1] + minimap_bounds_[3]) * 0.5f,
                      0};
    const model::MapEntryPoint* best = nullptr;
    for (const auto& p : points) {
        if (p.distance > 0 && length(p.direction) > 0.5f &&
            (!best || length(p.position - centre) > length(best->position - centre))) {
            best = &p;
        }
    }
    if (!best) {
        return;
    }
    entry_ = best->position;
    entry_direction_ = normalize(Vec3{best->direction.x, best->direction.y, 0});
    entry_distance_ = best->distance;
    const model::MapEntryPoint* exit = nullptr;
    for (const auto& p : points) {
        if (p.distance <= 0 && (!exit || length(p.position - best->position) < length(exit->position - best->position))) {
            exit = &p;
        }
    }
    if (exit && !setup.base) {
        setup.base = exit->position;
    }
}

SimView::~SimView() {
    if (runner_) {
        runner_->stop();
    }
}

Result<void> SimView::start(AssetLoader& loader, drivers::Renderer& renderer, const std::string& map_path,
                            Scene& scene, bool traffic, MapStream& stream) {
    loader_ = &loader;
    hose_view_.start(loader, renderer, scene);
    auto map = read_map(loader, map_path);
    if (!map) {
        return map.error();
    }
    if (auto xml = loader.read("Specs/terrain.xml")) {
        if (auto types = codec::legacy::read_terrain_types(*xml)) {
            terrain_types_ = std::move(*types);
        } else {
            scene.notes.push_back("Specs/terrain.xml: " + types.error().message);
        }
    }
    sim::SimSetup setup;
    setup.terrain_types = terrain_types_ ? &*terrain_types_ : nullptr;
    setup.traffic = traffic;
    const auto slash = map_path.find_last_of("/\\:");
    const std::string map_file = lower_ascii(slash == std::string::npos ? map_path : map_path.substr(slash + 1));
    setup.freeplay = map_file.starts_with("freeplay") || map_file.starts_with("mp_freeplay");
    const codec::legacy::FileReader read = [&](const std::string& p) { return loader.read(p); };
    setup.vehicle_sizes = codec::legacy::vehicle_sizes(read, *map);
    // Unit data (doors, seats, flying): the prototypes, with seats from Specs/vehicles.xml.
    std::unordered_map<std::string, std::pair<int, int>> seats;
    if (auto xml = loader.read("Specs/vehicles.xml")) {
        if (auto parsed = codec::legacy::read_vehicle_seats(*xml)) {
            seats = std::move(*parsed);
        } else {
            scene.notes.push_back("Specs/vehicles.xml: " + parsed.error().message);
        }
    }
    if (callable_.empty()) { // no HUD: the catalogue only for --squad and the unit data
        const auto catalog = codec::legacy::load_unit_catalog(loader.vfs().list(), read, nullptr);
        for (const auto& u : catalog.units) {
            if (!u.prototype.empty()) {
                callable_.push_back({u.prototype, u.service, u.vehicle});
            }
        }
    }
    // BFERF and KH make their crews from the Squad<n> entries of Strings/Command_childs.xml
    // (docs/legacy/alarm.md): candidates for the --squad crew besides the catalogue.
    mod_crew_.clear();
    if (auto bytes = loader.read("mod:Strings/Command_childs.xml")) {
        model::StringTable table;
        if (codec::legacy::read_string_table(*bytes, table)) {
            for (int n = 1; n < 200; ++n) {
                if (const std::string* p = table.find("Squad" + std::to_string(n)); p && !p->empty()) {
                    mod_crew_.push_back(*p);
                }
            }
        }
    }
    std::vector<std::string> more;
    for (const auto& u : callable_) {
        more.push_back(u.prototype);
    }
    more.insert(more.end(), mod_crew_.begin(), mod_crew_.end());
    more.push_back(kSquadFirefighter);
    more.push_back(kSquadParamedic);
    setup.units = codec::legacy::unit_prototypes(read, *map, seats, more);
    choose_squad(loader, setup);
    setup.money = start_money_;
    minimap_bounds_ = minimap_bounds_of(*map);
    choose_entry(*map, setup);
    fire_debug_.prepare_setup(loader, *map, setup, scene);
    // Units that the map does not place but that can be spawned (every vehicle of the
    // catalogue, the --squad crew) need their fire data too: scripts read a vehicle's
    // energy (EnterCar refuses a wreck), which comes from it.
    std::vector<std::string> spawnable;
    for (const auto& [path, unit] : setup.units) {
        spawnable.push_back(path);
    }
    spawnable.push_back(lower_ascii(kSquadFirefighter));
    spawnable.push_back(lower_ascii(kSquadParamedic));
    for (const auto& path : spawnable) {
        if (setup.fire.prototypes.contains(path)) {
            continue;
        }
        if (auto bytes = loader.read(path)) {
            if (auto doc = codec::legacy::read_e4p(*bytes)) {
                setup.fire.prototypes.emplace(path, codec::legacy::fire_prototype(*doc));
            }
        }
    }
    for (const auto& o : map->objects) {
        std::string folded = o.name;
        std::transform(folded.begin(), folded.end(), folded.begin(),
                       [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
        if (!folded.empty() && folded != "unnamed") {
            named_ids_.push_back(o.id);
        }
    }
    std::sort(named_ids_.begin(), named_ids_.end());
    // Units that scripts make from prototypes named at run time (the mods' station
    // vehicles come from game strings).
    setup.load_prototype = [&loader, seats](const std::string& path) {
        return codec::legacy::prototype_data([&loader](const std::string& p) { return loader.read(p); }, path, seats);
    };
    auto simulation = std::make_unique<sim::Simulation>(*map, setup);
    for (const auto& m : simulation->world().movers()) {
        movers_at_start_.push_back({m.id, simulation->world().position(m.slot), m.vehicle_like(),
                                    std::binary_search(named_ids_.begin(), named_ids_.end(), m.id.value)});
        if (m.vehicle_like()) {
            vehicle_ids_.push_back(m.id.value);
        }
        units_[m.id.value] = {simulation->world().prototype(m.slot), simulation->world().name(m.slot),
                              m.vehicle_like()};
    }
    std::sort(vehicle_ids_.begin(), vehicle_ids_.end());
    const auto& roads = simulation->roads();
    scene.notes.push_back("simulation: " + std::to_string(movers_at_start_.size()) + " movers (" +
                          std::to_string(vehicle_ids_.size()) + " vehicles), roads " +
                          std::to_string(roads.streets()) + " streets, " + std::to_string(roads.edges().size()) +
                          " edges, " + std::to_string(roads.components()) + " connected parts");
    fire_debug_.init(simulation->world(), simulation->fire(), renderer, scene);
    stream.track(fire_.init(simulation->world(), simulation->fire()));
    load_command_scripts(loader.vfs(), scene);
    if (scripts_) {
        scripts_->set_simulation(simulation.get()); // only called on the simulation thread from now on
        if (map_file.starts_with("freeplay")) {
            start_free_play(loader.vfs(), scene); // before the simulation thread runs
        }
    }
    runner_ = std::make_unique<sim::SimRunner>(std::move(simulation));
    build_road_overlay(renderer, scene);
    // The clock, and when it is night: through commands, like everything else.
    runner_->submit(sim::cmd::SetTimeOfDay{static_cast<float>(scene.day_seconds)});
    if (scene.time_gradient) {
        runner_->submit(sim::cmd::SetDayCycle{scene.day_cycle.night_from, scene.day_cycle.night_to});
    }
    runner_->start();
    return {};
}

void SimView::load_command_scripts(const vfs::Vfs& vfs, Scene& scene) {
    script::LegacyScriptHost::Options options;
    // CINT reports some complaints about the API dictionary while it starts; those are
    // not about the command scripts, so only messages after the start are shown.
    auto started = std::make_shared<bool>(false);
    // Mods ship scripts the original had already preprocessed (BFERF: most of them): one
    // count in the summary, each only with OE_VIEWER_VERBOSE.
    auto preprocessed = std::make_shared<std::size_t>(0);
    const bool verbose = std::getenv("OE_VIEWER_VERBOSE") != nullptr;
    options.on_message = [started, preprocessed, verbose](const script::ScriptMessage& m) {
        if (!*started) {
            return;
        }
        if (m.text.starts_with("the file holds a script the original engine had already preprocessed")) {
            ++*preprocessed;
            if (!verbose) {
                return;
            }
        }
        static constexpr const char* kSeverity[] = {"error", "warning", "log"};
        std::fprintf(stderr, "script %s: %s:%d: %s\n", kSeverity[static_cast<int>(m.severity)], m.file.c_str(),
                     m.line, m.text.c_str());
    };
    auto host = script::LegacyScriptHost::create(vfs, std::move(options));
    if (!host) {
        scene.notes.push_back("command scripts: " + host.error().message);
        return;
    }
    scripts_ = std::move(*host);
    scripts_->set_game_string(game_string_);
    *started = true;
    preprocessed_ = preprocessed;
    // Every command script of the game and the mod (Scripts/Game/Command/, a mod's file
    // replacing the game's of the same path), as the original loads them at the start.
    const auto t0 = std::chrono::steady_clock::now();
    std::size_t files = 0, failed = 0;
    for (const auto& path : vfs.list()) {
        const std::string folded = lower_ascii(path);
        if (!folded.starts_with("scripts/game/command/") || !folded.ends_with(".script")) {
            continue;
        }
        ++files;
        if (!scripts_->load(path)) {
            ++failed;
        }
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    char line[200];
    std::snprintf(line, sizeof line,
                  "command scripts: %zu files (%zu preprocessed by the original), %zu commands, %zu failed, "
                  "loaded in %.0f ms",
                  files, *preprocessed_, scripts_->commands().size(), failed, ms);
    scene.notes.push_back(line);
}

const SimView::UnitInfo* SimView::unit(sim::ObjectId id) const {
    const auto it = units_.find(id.value);
    return it == units_.end() ? nullptr : &it->second;
}

sim::ObjectId SimView::find_by_name(const std::string& name) const {
    auto fold = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(),
                       [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
        return s;
    };
    const std::string want = fold(name);
    if (const auto it = labels_.find(want); it != labels_.end() && units_.contains(it->second)) {
        return sim::ObjectId{it->second};
    }
    std::uint32_t best = 0;
    for (const auto& [id, info] : units_) {
        if (fold(info.name) == want && (best == 0 || id < best)) {
            best = id;
        }
    }
    return sim::ObjectId{best};
}

bool SimView::select_by_name(const std::string& name) {
    const sim::ObjectId id = find_by_name(name);
    if (!id) {
        return false;
    }
    selected_ = {id};
    if (runner_) {
        runner_->submit(sim::cmd::SetHidden{id, false});
    }
    return true;
}

bool SimView::is_vehicle(sim::ObjectId id) const {
    return std::binary_search(vehicle_ids_.begin(), vehicle_ids_.end(), id.value);
}

// What the original does when a free play game starts (docs/legacy/scripts.md, "Missions"):
// it runs the mod's fp_freeplay.script and calls OnLoad. The base game ships none. KH's
// hides its callout assets and starts the script that spawns every station's vehicles.
void SimView::start_free_play(const vfs::Vfs& vfs, Scene& scene) {
    static constexpr const char* kScript = "Scripts/Game/Mission/fp_freeplay.script";
    if (!vfs.read(kScript)) {
        return;
    }
    const auto t0 = std::chrono::steady_clock::now();
    if (const auto started = scripts_->start_mission(kScript); !started) {
        scene.notes.push_back("free play script: " + started.error().message);
        return;
    }
    free_play_started_ = true;
    char line[80];
    std::snprintf(line, sizeof line, "free play script: OnLoad ran in %.0f ms",
                  std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    scene.notes.push_back(line);
}

// STOPGAP: see docs/sim.md, "Temporary stopgaps". Remove with the script host.
void SimView::hide_named(Scene& scene) {
    if (!runner_ || free_play_started_) { // the mod's own script decides what is hidden
        return;
    }
    hide_named_ = true;
    for (const auto& m : movers_at_start_) {
        if (m.named) {
            runner_->submit(sim::cmd::SetHidden{m.id, true});
        }
    }
    scene.notes.push_back("simulation: " + std::to_string(named_ids_.size()) +
                          " named objects hidden (callout assets; the freeplay scripts hide them)");
}

// The squad's units: the first of the catalogue (in list order) that the mod itself
// provides and that fit, else the base game's TLF, RTW, RHC, firefighter and paramedic.
void SimView::choose_squad(const AssetLoader& loader, const sim::SimSetup& setup) {
    squad_ = {kSquadTlf, kSquadRtw, kSquadRhc, kSquadFirefighter, kSquadParamedic};
    auto own = [&](const std::string& prototype) {
        vfs::ReadInfo info;
        return loader.vfs().read_raw(prototype, &info) && info.mount_name != "base";
    };
    auto unit = [&](const std::string& prototype) -> const model::UnitPrototype* {
        const auto it = setup.units.find(lower_ascii(prototype));
        return it != setup.units.end() ? &it->second : nullptr;
    };
    auto pick = [&](std::string& out, model::Service service, bool vehicle, auto&& fits) {
        if (!vehicle) { // the mod's own crew list first: its alarm scripts make these
            for (const auto& p : mod_crew_) {
                const model::UnitPrototype* u = unit(p);
                if (u && fits(*u) && own(p)) {
                    out = p;
                    return;
                }
            }
        }
        for (const auto& c : callable_) {
            if (c.service != service || c.vehicle != vehicle) {
                continue;
            }
            const model::UnitPrototype* u = unit(c.prototype);
            if (u && fits(*u) && own(c.prototype)) {
                out = c.prototype;
                return;
            }
        }
    };
    constexpr std::int32_t kRtw = 24, kRhc = 22; // VT_AMBULANCE_RTW, VT_AMBULANCE_RHC
    pick(squad_.engine, model::Service::Fire, true, [](const model::UnitPrototype& u) {
        return !u.flying() && (u.carries & model::kEquipFireHose) && u.passengers > 0;
    });
    pick(squad_.ambulance, model::Service::Ambulance, true,
         [](const model::UnitPrototype& u) { return !u.flying() && u.type == kRtw; });
    pick(squad_.helicopter, model::Service::Ambulance, true,
         [](const model::UnitPrototype& u) { return u.flying() && u.type == kRhc; });
    if (squad_.helicopter == kSquadRhc) { // mods' rescue helicopters are often typed otherwise
        pick(squad_.helicopter, model::Service::Ambulance, true, [](const model::UnitPrototype& u) {
            return u.flying() && u.passengers > 0;
        });
    }
    pick(squad_.firefighter, model::Service::Fire, false, [](const model::UnitPrototype& u) {
        return u.person && u.person->squad_type == 1 && !u.person->paramedic_team;
    });
    // The paramedic: an ambulance squad member (squad type 3) that treats. The base
    // paramedic_single treats with "Heal"; BFERF's and KH's medics treat with the
    // emergency case they fetch (GetEmcase), so that counts too.
    pick(squad_.paramedic, model::Service::Ambulance, false, [](const model::UnitPrototype& u) {
        const bool treats = std::any_of(u.commands.begin(), u.commands.end(), [](const std::string& c) {
            const std::string l = lower_ascii(c);
            return l.find("heal") != std::string::npos || l.find("treat") != std::string::npos ||
                   l == "getemcase";
        });
        return u.person && u.person->squad_type == 3 && !u.person->paramedic_team && !u.person->rescue_dog &&
               treats;
    });
}

void SimView::spawn_squad(Scene& scene) {
    squad_pending_ = true; // at the first frame, where the camera is
    scene.notes.push_back("squad near the camera: " + squad_.engine + ", " + squad_.ambulance + ", " + squad_.helicopter +
                          ", 2 x " + squad_.firefighter + ", 2 x " + squad_.paramedic);
}

void SimView::place_squad(const Scene& scene) {
    // Road nodes nearest to the camera's target, at least a vehicle length apart.
    const Vec3 centre = scene.camera.target;
    std::vector<Vec3> nodes = runner_->roads().nodes();
    std::sort(nodes.begin(), nodes.end(), [&](Vec3 a, Vec3 b) { return length(a - centre) < length(b - centre); });
    std::vector<Vec3> spots;
    for (const Vec3 n : nodes) {
        if (spots.size() == 3) {
            break;
        }
        if (std::all_of(spots.begin(), spots.end(), [&](Vec3 s) { return length(s - n) > 900; })) {
            spots.push_back(n);
        }
    }
    while (spots.size() < 3) { // no roads: in a row at the camera's target
        spots.push_back(centre + Vec3{1000.0f * static_cast<float>(spots.size()), 0, 0});
    }
    // The crew carry their vehicle's name, as mods' crews do (BFERF and KH find "their"
    // vehicle by it); --select and input scripts find them by their label.
    struct Unit {
        sim::ObjectKind kind;
        std::string prototype;
        const char* name;
        const char* label;
        Vec3 position;
    };
    const Unit units[] = {
        {sim::ObjectKind::Vehicle, squad_.engine, "squad_tlf", "squad_tlf", spots[0]},
        {sim::ObjectKind::Vehicle, squad_.ambulance, "squad_rtw", "squad_rtw", spots[1]},
        {sim::ObjectKind::Vehicle, squad_.helicopter, "squad_rhc", "squad_rhc", spots[2]},
        {sim::ObjectKind::Person, squad_.firefighter, "squad_tlf", "squad_ff1", spots[0] + Vec3{0, 350, 0}},
        {sim::ObjectKind::Person, squad_.firefighter, "squad_tlf", "squad_ff2", spots[0] + Vec3{120, 350, 0}},
        {sim::ObjectKind::Person, squad_.paramedic, "squad_rtw", "squad_pm1", spots[1] + Vec3{0, 350, 0}},
        {sim::ObjectKind::Person, squad_.paramedic, "squad_rtw", "squad_pm2", spots[1] + Vec3{120, 350, 0}},
    };
    std::vector<Unit> list(std::begin(units), std::end(units));
    if (!chase_getaway_.empty()) {
        list.clear(); // --chase-demo brings its own cars
    }
    const bool search = (lights_.forced_groups & kForcedSearch) != 0;
    const bool hose = hose_demo_;
    const std::string getaway = chase_getaway_, police = chase_police_;
    const Vec3 chase_at = spots[0];
    chase_camera_ = !getaway.empty();
    runner_->post([this, list, search, hose, getaway, police, chase_at](sim::Simulation& sim) {
        std::vector<Spawned> made;
        if (!getaway.empty()) {
            // In a line along the longest street near the camera, all facing the same way.
            const auto& nodes = sim.roads().nodes();
            Vec3 head = chase_at, along{1, 0, 0};
            float longest = 0;
            for (const sim::RoadEdge& e : sim.roads().edges()) {
                const Vec3 a = nodes[e.a], b = nodes[e.b];
                if (!e.water && e.length > longest && length((a + b) * 0.5f - chase_at) < 6000) {
                    longest = e.length;
                    // Facing the end with more ways on from it, not a dead end.
                    const bool back = sim.roads().edges_at(e.a).size() > sim.roads().edges_at(e.b).size();
                    const Vec3 from = back ? b : a, to = back ? a : b;
                    along = (to - from) * (1.0f / std::max(1.0f, e.length));
                    head = from + (to - from) * 0.6f;
                }
            }
            const float heading = std::atan2(along.y, along.x);
            const auto add = [&](sim::ObjectKind kind, const std::string& prototype, const char* name,
                                 const char* label, Vec3 at, sim::PlayerId owner) {
                const sim::ObjectId id = sim.world().next_id();
                at.z = sim.ground_height(at.x, at.y);
                sim.execute(sim::cmd::Spawn{kind, prototype, name, at, heading, owner});
                if (sim.world().exists(id)) {
                    made.push_back({id.value, prototype, name, kind == sim::ObjectKind::Vehicle, label});
                    return id;
                }
                return sim::ObjectId{};
            };
            const sim::ObjectId quarry =
                add(sim::ObjectKind::Vehicle, getaway, "getaway", "chase_getaway", head, sim::kNoPlayer);
            const sim::ObjectId gangster =
                add(sim::ObjectKind::Person, "mod:Prototypes/Persons/Civil/arabman01.e4p", "getaway",
                    "chase_gangster", head + Vec3{-along.y, along.x, 0} * 200.0f, sim::kNoPlayer);
            sim.execute(sim::cmd::AddPassenger{quarry, gangster});
            sim.execute(sim::cmd::SetVehicleRole{quarry, 28}); // VT_GANGSTER_GETAWAY
            const char* labels[] = {"chase_police1", "chase_police2", "chase_police3"};
            for (int i = 0; i < 3; ++i) {
                const sim::ObjectId car = add(sim::ObjectKind::Vehicle, police, labels[i], labels[i],
                                              head - along * (550.0f * static_cast<float>(i + 1)),
                                              sim::PlayerId{1});
                sim.execute(sim::cmd::Pursue{car, quarry});
            }
        }
        for (const Unit& u : list) {
            const sim::ObjectId id = sim.world().next_id();
            Vec3 at = u.position;
            at.z = sim.ground_height(at.x, at.y);
            sim.execute(sim::cmd::Spawn{u.kind, u.prototype, u.name, at, 0, sim::PlayerId{1}});
            if (sim.world().exists(id)) {
                made.push_back({id.value, u.prototype, u.name, u.kind == sim::ObjectKind::Vehicle, u.label});
            }
        }
        if (search) { // --lights search: the helicopter lights up its firefighters
            sim::ObjectId heli{}, crew{};
            for (const auto& m : made) {
                if (m.label == "squad_rhc") {
                    heli.value = m.id;
                } else if (m.label == "squad_ff1") {
                    crew.value = m.id;
                }
            }
            sim.execute(sim::cmd::SetLight{heli, sim::LightKind::Searchlight, 1});
            sim.execute(sim::cmd::WaterAirAction{heli, sim::WaterAirKind::HeliFollow, crew, 0,
                                                 sim::ActionInsert::NewList});
        }
        if (hose) { // --hose-demo: a firefighter lays a hose from the engine, round a corner and back
            sim::ObjectId engine{}, crew{};
            for (const auto& m : made) {
                if (m.label == "squad_tlf") {
                    engine.value = m.id;
                } else if (m.label == "squad_ff1") {
                    crew.value = m.id;
                }
            }
            sim.execute(sim::cmd::SetEquipment{crew, model::kEquipFireHose});
            sim.execute(sim::cmd::ConnectHose{crew, engine, -1});
            const Vec3 from = list.front().position;
            const Vec3 way[] = {{150, 700, 0}, {-550, 800, 0}, {-750, 1350, 0}, {200, 1550, 0}};
            auto insert = sim::ActionInsert::NewList;
            for (const Vec3& step : way) {
                const Vec3 to{from.x + step.x, from.y + step.y, from.z};
                sim.execute(sim::cmd::MoveTo{crew, to, insert});
                insert = sim::ActionInsert::Append;
            }
        }
        std::lock_guard lock(spawned_mutex_);
        spawned_.insert(spawned_.end(), made.begin(), made.end());
    });
}

SimView::Ray SimView::ray_at(const Scene& scene, float x, float y, std::uint32_t width,
                             std::uint32_t height) const {
    const auto& cam = scene.camera;
    const Vec3 eye = cam.eye();
    const Vec3 forward = normalize(cam.target - eye);
    Vec3 right = cross(forward, Vec3{0, 0, 1});
    right = length(right) > 1e-6f ? normalize(right) : Vec3{1, 0, 0};
    const Vec3 up = cross(right, forward);
    const float aspect = static_cast<float>(width) / static_cast<float>(std::max(height, 1u));
    const float tan_half = std::tan(cam.vertical_fov * 0.5f);
    const float nx = 2 * x / static_cast<float>(std::max(width, 1u)) - 1;
    const float ny = 1 - 2 * y / static_cast<float>(std::max(height, 1u));
    return {eye, normalize(forward + right * (nx * tan_half * aspect) + up * (ny * tan_half))};
}

std::optional<Vec3> SimView::ground_hit(const Ray& ray) const {
    constexpr float kStep = 25, kFar = 150000;
    Vec3 prev = ray.origin;
    for (float t = kStep; t < kFar; t += kStep) {
        const Vec3 p = ray.origin + ray.direction * t;
        if (p.z <= runner_->ground_height(p.x, p.y)) {
            Vec3 lo = prev, hi = p; // lo above the ground, hi below
            for (int i = 0; i < 20; ++i) {
                const Vec3 mid = (lo + hi) * 0.5f;
                (mid.z <= runner_->ground_height(mid.x, mid.y) ? hi : lo) = mid;
            }
            return Vec3{hi.x, hi.y, runner_->ground_height(hi.x, hi.y)};
        }
        prev = p;
    }
    return std::nullopt;
}

sim::ObjectId SimView::object_at(const Ray& ray, const sim::Snapshot& snapshot) const {
    // The object nearest to the ray, measured against its size.
    sim::ObjectId best;
    float best_score = 1;
    for (const auto& o : snapshot.objects) {
        if (o.flags & (sim::kHidden | sim::kInVehicle)) {
            continue;
        }
        const bool vehicle = is_vehicle(o.id);
        const Vec3 centre = o.position + Vec3{0, 0, vehicle ? 90.0f : 80.0f};
        const Vec3 rel = centre - ray.origin;
        const float along = dot(rel, ray.direction);
        if (along <= 0) {
            continue;
        }
        const float off = length(rel - ray.direction * along);
        const float score = off / (vehicle ? 170.0f : 70.0f);
        if (score < best_score) {
            best_score = score;
            best = o.id;
        }
    }
    return best;
}

SimView::Aim SimView::aim_at(const Ray& ray, const sim::Snapshot& snapshot, const MapStream& stream) const {
    Aim aim;
    const std::optional<Vec3> ground = ground_hit(ray);
    aim.floor = ground.value_or(Vec3{});
    aim.point = aim.floor;
    if (const sim::ObjectId unit = object_at(ray, snapshot)) {
        const sim::ObjectState* state = snapshot.find(unit);
        aim.id = unit;
        aim.point = state ? state->position : aim.point;
        return aim;
    }
    float distance = 1e9f;
    const sim::ObjectId hit{stream.pick_scenery(ray.origin, ray.direction, distance)};
    // Flames stand higher than what burns: aiming at them aims at it.
    float best = 1;
    for (const sim::FireEmitter& e : snapshot.fire_emitters) {
        if (!e.object || e.inside) {
            continue;
        }
        const float radius = std::max(e.size, 60.0f);
        const Vec3 centre = e.position + Vec3{0, 0, radius};
        const Vec3 rel = centre - ray.origin;
        const float along = dot(rel, ray.direction);
        const float score = length(rel - ray.direction * along) / radius;
        if (along > 0 && along < distance + 2 * radius && score < best) {
            best = score;
            aim = {e.object, true, e.position, aim.floor};
        }
    }
    if (!aim.id && hit) {
        aim.id = hit;
        aim.scenery = true;
        aim.point = ray.origin + ray.direction * distance;
    }
    return aim;
}

void SimView::pick(const Ray& ray, const sim::Snapshot& snapshot, bool add) {
    const sim::ObjectId best = object_at(ray, snapshot);
    const auto it = std::find(selected_.begin(), selected_.end(), best);
    if (!best) {
        if (!add) {
            selected_.clear(); // a click on empty ground
        }
    } else if (it != selected_.end()) {
        selected_.erase(it); // a click on a selected unit
    } else {
        if (!add) {
            selected_.clear();
        }
        selected_.push_back(best);
    }
    runner_->watch(selected_.empty() ? sim::kNoObject : selected_.front());
}

namespace {

// Spots around `centre` for `n` units, so that a group spreads out instead of queueing
// for one point: the first at the centre, the others on rings around it.
std::vector<Vec3> spread(Vec3 centre, std::size_t n) {
    std::vector<Vec3> out;
    out.reserve(n);
    if (n > 0) {
        out.push_back(centre);
    }
    constexpr float kSpacing = 250;
    for (int ring = 1; out.size() < n; ++ring) {
        const float radius = kSpacing * static_cast<float>(ring);
        const int count = 6 * ring;
        for (int k = 0; k < count && out.size() < n; ++k) {
            const float a = 2 * std::numbers::pi_v<float> * static_cast<float>(k) / static_cast<float>(count);
            out.push_back(centre + Vec3{radius * std::cos(a), radius * std::sin(a), 0});
        }
    }
    return out;
}

} // namespace

void SimView::sync_camera(const sim::Snapshot& latest, Scene& scene) {
    auto& camera = scene.camera;
    const float cp = std::cos(camera.pitch);
    const Vec3 forward{std::sin(camera.yaw) * cp, std::cos(camera.yaw) * cp, -std::sin(camera.pitch)};
    if (latest.camera_jump != camera_jumps_) {
        camera_jumps_ = latest.camera_jump;
        const Vec3 eye = latest.camera_jump_eye;
        // The same eye and direction: the target is where the view line meets the ground.
        float distance = camera.distance;
        if (forward.z < -0.05f) {
            float ground = runner_->ground_height(eye.x, eye.y);
            for (int i = 0; i < 2; ++i) {
                distance = std::max((eye.z - ground) / -forward.z, 1.0f);
                ground = runner_->ground_height(eye.x + forward.x * distance, eye.y + forward.y * distance);
            }
        }
        camera.distance = distance;
        camera.target = eye + forward * distance;
    }
    const Vec3 eye = camera.eye();
    if (eye.x != told_eye_.x || eye.y != told_eye_.y || eye.z != told_eye_.z || forward.x != told_forward_.x ||
        forward.y != told_forward_.y || forward.z != told_forward_.z) {
        told_eye_ = eye;
        told_forward_ = forward;
        runner_->submit(sim::cmd::ReportCamera{eye, forward});
    }
}

void SimView::sync_selection(const sim::Snapshot& latest) {
    const auto in = [](const std::vector<sim::ObjectId>& v, sim::ObjectId id) {
        return std::find(v.begin(), v.end(), id) != v.end();
    };
    std::vector<sim::ObjectId> flagged;
    for (const sim::ObjectState& o : latest.objects) {
        if ((o.flags & sim::kSelected) != 0) {
            flagged.push_back(o.id);
        }
    }
    for (const sim::ObjectId id : flagged) {
        if (!in(script_selected_, id) && !in(selected_, id)) {
            selected_.push_back(id);
            runner_->watch(selected_.front());
        }
    }
    for (const sim::ObjectId id : script_selected_) {
        if (!in(flagged, id)) {
            std::erase(selected_, id);
        }
    }
    script_selected_ = std::move(flagged);
    for (const sim::ObjectId id : selected_) {
        if (!in(told_selected_, id)) {
            runner_->submit(sim::cmd::SetSelected{id, true});
        }
    }
    for (const sim::ObjectId id : told_selected_) {
        if (!in(selected_, id)) {
            runner_->submit(sim::cmd::SetSelected{id, false});
        }
    }
    told_selected_ = selected_;
}

void SimView::order(std::vector<sim::ObjectId> units, const std::string& command, sim::ObjectId target,
                    Vec3 position, bool on_self, const Vec3* floor) {
    if (!scripts_ || units.empty()) {
        return;
    }
    runner_->post([this, host = scripts_.get(), log = order_log_, units = std::move(units), command, target,
                   position, on_self, scenery = floor != nullptr,
                   below = floor ? *floor : position](sim::Simulation& sim) {
        // On the ground several units spread out; each command script gets its own point.
        const std::vector<Vec3> spots =
            !target && !on_self ? spread(position, units.size()) : std::vector<Vec3>(units.size(), position);
        std::vector<sim::ObjectId> deselect;
        bool drop = false, ran_any = false;
        for (std::size_t i = 0; i < units.size(); ++i) {
            const sim::ObjectId unit = units[i];
            if (!sim.world().exists(unit)) {
                continue;
            }
            Vec3 at = spots[i];
            at.z = sim.ground_height(at.x, at.y);
            sim::ObjectId on = on_self ? unit : target;
            std::string name = command.empty() ? script::default_command(*host, sim, unit, on, at) : command;
            // A house or thing no command takes (or a hidden one) is just ground.
            if (scenery && on &&
                (name.empty() || !sim.world().exists(on) || (sim.world().flags(sim.world().slot(on)) & sim::kHidden) ||
                 !script::check_target(*host, sim, name, unit, on, at).valid)) {
                on = {};
                at = below;
                at.z = sim.ground_height(at.x, at.y);
                name = command.empty() ? script::default_command(*host, sim, unit, on, at) : command;
            }
            if (name.empty()) {
                if (log) {
                    log->order(sim, name, false, unit, on, at, {});
                }
                continue;
            }
            const script::CommandRun r = script::run_command(*host, sim, name, unit, on, at);
            if (log) {
                log->order(sim, name, !command.empty(), unit, on, at, r.ran ? std::string_view{} : r.refused);
            }
            if (!r.ran) {
                const sim::Mover* m = sim.world().mover(unit);
                const std::uint32_t ts = on ? sim.world().slot(on) : sim::World::kNoSlot;
                std::fprintf(stderr, "%s: refused for unit %u (%s, holds equipment %u): %.*s; target %u%s%s%s\n",
                             name.c_str(), unit.value, sim.world().prototype(sim.world().slot(unit)).c_str(),
                             m ? m->equipment : 0u, static_cast<int>(r.refused.size()), r.refused.data(), on.value,
                             ts == sim::World::kNoSlot ? " (the ground)" : " ",
                             ts == sim::World::kNoSlot ? "" : sim.world().prototype(ts).c_str(),
                             on && sim.fire().is_burning(on) ? ", burning" : on ? ", not burning" : "");
                continue;
            }
            ran_any = true;
            if (std::getenv("OE_VIEWER_VERBOSE")) {
                std::fprintf(stderr, "order: %s ran for unit %u, target %u at %.0f %.0f\n", name.c_str(),
                             unit.value, on.value, at.x, at.y);
            }
            // A button that acts on the unit itself keeps it selected (likely): the mods'
            // dispatch desks mark one vehicle after another and then send them.
            if (r.deselect && !on_self) {
                deselect.push_back(unit);
            }
            if (!command.empty() && !r.keep_current) {
                drop = true;
            }
        }
        std::lock_guard lock(ui_mutex_);
        to_deselect_.insert(to_deselect_.end(), deselect.begin(), deselect.end());
        drop_current_ = drop_current_ || (drop && ran_any);
        // The order may change the bar (equipment taken, lights on). Never back to an
        // earlier number: the HUD would take the next new bar for the one it has.
        ++bar_.serial;
    });
}

void SimView::request_bar(double now) {
    if (!scripts_ || bar_pending_) {
        return;
    }
    const bool changed = selected_ != bar_selection_;
    if (!changed && now - bar_requested_ < 0.3) {
        return;
    }
    bar_selection_ = selected_;
    bar_requested_ = now;
    bar_pending_ = true;
    runner_->post([this, host = scripts_.get(), log = order_log_, units = selected_](sim::Simulation& sim) {
        CommandBar bar;
        bar.buttons = script::command_bar(*host, sim, units);
        if (log) {
            log->state(sim, units, bar.buttons);
        }
        bar.units = units;
        std::lock_guard lock(ui_mutex_);
        bar.serial = bar_.serial + 1;
        if (bar.buttons != bar_.buttons || bar.units != bar_.units) {
            bar_ = std::move(bar);
        }
        bar_pending_ = false;
    });
}

SimView::CommandBar SimView::command_bar() const {
    std::lock_guard lock(ui_mutex_);
    return bar_;
}

void SimView::press_command(const script::CommandButton& button) {
    if (!button.enabled || selected_.empty()) {
        return;
    }
    if (button.self_execute) { // runs on the units at once (EmptyCar, LightOn, GoHome)
        order(selected_, button.name, sim::kNoObject, {}, true);
        return;
    }
    if (script::same_command_name(current_, button.name)) {
        drop_current_command();
        return;
    }
    current_ = button.name;
    current_left_click_ = button.left_click;
    runner_->post([host = scripts_.get(), name = button.name](sim::Simulation&) { host->set_current_command(name); });
}

void SimView::drop_current_command() {
    if (current_.empty()) {
        return;
    }
    current_.clear();
    current_left_click_ = false;
    runner_->post([host = scripts_.get()](sim::Simulation&) { host->set_current_command(""); });
}

void SimView::request_pointer(sim::ObjectId target, Vec3 position, double now, const Vec3* floor) {
    if (!scripts_ || pointer_pending_ || selected_.empty()) {
        if (selected_.empty()) {
            std::lock_guard lock(ui_mutex_);
            pointer_ = {};
        }
        return;
    }
    if (target == pointer_target_ && current_ == pointer_command_ && now - pointer_requested_ < 0.15) {
        return;
    }
    pointer_target_ = target;
    pointer_command_ = current_;
    pointer_requested_ = now;
    pointer_pending_ = true;
    runner_->post([this, host = scripts_.get(), unit = selected_.front(), command = current_, target,
                   position, scenery = floor != nullptr,
                   below = floor ? *floor : position](sim::Simulation& sim) {
        Pointer p;
        if (sim.world().exists(unit)) {
            Vec3 at = position;
            at.z = sim.ground_height(at.x, at.y);
            const auto check = [&](sim::ObjectId on, Vec3 where) {
                const std::string name =
                    command.empty() ? script::default_command(*host, sim, unit, on, where) : command;
                if (!name.empty()) {
                    const script::TargetCheck t = script::check_target(*host, sim, name, unit, on, where);
                    p.valid = t.valid;
                    p.cursor = t.cursor;
                }
            };
            check(target, at);
            if (scenery && !p.valid) { // as the order does: then it is the ground
                Vec3 ground = below;
                ground.z = sim.ground_height(ground.x, ground.y);
                p = {};
                check({}, ground);
            }
        }
        std::lock_guard lock(ui_mutex_);
        pointer_ = std::move(p);
        pointer_pending_ = false;
    });
}

std::uint64_t SimView::command_bar_serial() const {
    std::lock_guard lock(ui_mutex_);
    return bar_.serial;
}

SimView::Pointer SimView::pointer() const {
    std::lock_guard lock(ui_mutex_);
    return pointer_;
}

void SimView::request_object_directory(bool force) {
    if (!runner_ || directory_pending_) {
        return;
    }
    if (!force && directory_loaded_) {
        return;
    }
    directory_loaded_ = true;
    directory_pending_ = true;
    runner_->post([this](sim::Simulation& sim) {
        const sim::World& w = sim.world();
        std::vector<ObjectSummary> out;
        out.reserve(w.size());
        for (std::uint32_t s = 0; s < w.size(); ++s) {
            out.push_back({w.id(s), w.kind(s), w.name(s), w.prototype(s), w.flags(s)});
        }
        std::lock_guard lock(ui_mutex_);
        directory_ = std::move(out);
        directory_pending_ = false;
    });
}

std::vector<SimView::ObjectSummary> SimView::object_directory() const {
    std::lock_guard lock(ui_mutex_);
    return directory_;
}

void SimView::request_selection_details(double now) {
    if (!runner_ || details_pending_) {
        return;
    }
    if (selected_.empty()) {
        if (!details_selection_.empty()) {
            details_selection_.clear();
            std::lock_guard lock(ui_mutex_);
            details_.clear();
        }
        return;
    }
    const bool changed = selected_ != details_selection_;
    if (!changed && now - details_requested_ < 0.2) {
        return;
    }
    details_selection_ = selected_;
    details_requested_ = now;
    details_pending_ = true;
    runner_->post([this, ids = selected_](sim::Simulation& sim) {
        const sim::World& w = sim.world();
        std::vector<ObjectDetails> out;
        out.reserve(ids.size());
        for (sim::ObjectId id : ids) {
            ObjectDetails d;
            d.id = id;
            const std::uint32_t s = w.slot(id);
            if (s != sim::World::kNoSlot) {
                d.exists = true;
                d.kind = w.kind(s);
                d.name = w.name(s);
                d.prototype = w.prototype(s);
                d.position = w.position(s);
                d.rotation = w.rotation(s);
                d.flags = w.flags(s);
                d.owner = w.owner(s);
                d.user_data = w.user_data(s);
                d.raw_commands = w.commands(s);

                if (const sim::Mover* m = w.mover(id)) {
                    d.has_mover = true;
                    d.heading = m->heading;
                    d.speed = m->speed;
                    d.max_speed = m->params.max_speed;
                    d.response = m->response;
                    d.actions = m->actions;
                    d.route_next = m->next;
                    d.route_size = static_cast<std::uint32_t>(m->route.size());
                    d.equipment = m->equipment;
                    d.vehicle = m->vehicle;
                    d.house = m->house;
                    d.linked = m->linked;
                    d.pulling = m->pulling;
                    d.loaded_on = m->loaded_on;
                    d.enclosed_person = m->enclosed_person;
                    d.passengers = m->passengers;
                    d.max_passengers = m->max_passengers;
                    d.transports = m->transports;
                    d.max_transports = m->max_transports;
                    d.carried_objects = m->carried_objects;
                    d.waggons = m->waggons;
                }
                if (const sim::PersonState* p = sim.persons().find(id)) {
                    d.has_person = true;
                    d.person = *p;
                }
                d.energy = sim.fire().energy(id);
                d.max_energy = sim.fire().max_energy(id);
                if (const model::UnitPrototype* u = sim.unit(id)) {
                    d.has_unit_proto = true;
                    d.unit_type = u->type;
                    d.proto_passengers = u->passengers;
                    d.proto_transports = u->transports;
                    d.door_count = static_cast<std::uint32_t>(u->doors.size());
                    for (const auto& door : u->doors) {
                        if (door.use == model::DoorUse::Equipment) {
                            ++d.equip_doors;
                        } else if (door.use == model::DoorUse::Person) {
                            ++d.person_doors;
                        } else if (door.use == model::DoorUse::Special) {
                            ++d.special_doors;
                        }
                    }
                    d.connector_count = static_cast<std::uint32_t>(u->connectors.size());
                    d.carries = u->carries;
                    d.hydrant = u->hydrant;
                }
            }
            out.push_back(std::move(d));
        }
        std::lock_guard lock(ui_mutex_);
        details_ = std::move(out);
        details_pending_ = false;
    });
}

std::vector<SimView::ObjectDetails> SimView::selection_details() const {
    std::lock_guard lock(ui_mutex_);
    return details_;
}

bool SimView::call_unit(const std::string& prototype, const std::string& name, std::int32_t price, bool vehicle,
                        std::vector<std::string> crew) {
    if (!runner_ || prototype.empty()) {
        return false;
    }
    if (const auto view = runner_->view(); view.latest && view.latest->money < price) {
        return false; // the button refuses at once; the simulation checks again below
    }
    const Vec3 centre{(minimap_bounds_[0] + minimap_bounds_[2]) * 0.5f, (minimap_bounds_[1] + minimap_bounds_[3]) * 0.5f, 0};
    const Vec3 at = entry_.value_or(centre);
    const Vec3 dir = entry_direction_;
    const float distance = entry_ ? entry_distance_ : 0;
    last_called_ = name;
    runner_->post([this, prototype, name, price, vehicle, at, dir, distance, crew = std::move(crew)](sim::Simulation& sim) {
        if (sim.money() < price) {
            return;
        }
        const sim::ObjectId id = sim.world().next_id();
        Vec3 start = at;
        start.z = sim.ground_height(start.x, start.y);
        sim.execute(sim::cmd::AddMoney{-price});
        sim.execute(sim::cmd::Spawn{vehicle ? sim::ObjectKind::Vehicle : sim::ObjectKind::Person, prototype, name,
                                    start, std::atan2(dir.y, dir.x), sim::PlayerId{1}});
        if (!sim.world().exists(id)) {
            sim.execute(sim::cmd::AddMoney{price}); // could not be made: the money back
            return;
        }
        std::vector<Spawned> made{{id.value, prototype, name, vehicle, {}}};
        for (const std::string& person : crew) { // the crew, seated inside (unnamed: likely)
            const sim::ObjectId p = sim.world().next_id();
            sim.execute(sim::cmd::Spawn{sim::ObjectKind::Person, person, "", start, 0, sim::PlayerId{1}});
            if (sim.world().exists(p)) {
                sim.execute(sim::cmd::AddPassenger{id, p});
                made.push_back({p.value, person, "", false, {}});
            }
        }
        if (distance > 0) { // drive (walk) in from the entry
            Vec3 goal = start + dir * distance;
            goal.z = sim.ground_height(goal.x, goal.y);
            sim.execute(sim::cmd::MoveTo{id, goal});
        }
        std::lock_guard lock(spawned_mutex_);
        spawned_.insert(spawned_.end(), made.begin(), made.end());
    });
    return true;
}

// Units made and removed since the last frame: traffic, and what scripts and players create.
void SimView::sync_spawned(const sim::Snapshot& latest, MapStream& stream, Scene& scene) {
    spawned_now_.clear();
    for (const auto& t : latest.spawned) {
        spawned_now_.push_back(t.id.value);
        const auto [it, fresh] = shown_spawned_.try_emplace(t.id.value, t.prototype);
        if (!fresh && it->second == t.prototype) {
            continue;
        }
        if (!fresh) { // a script changed the prototype: the new one's model
            stream.despawn(t.id.value, scene);
            it->second = t.prototype;
        }
        stream.spawn(t.id.value, t.prototype, scene);
        auto& info = units_[t.id.value];
        info.prototype = t.prototype;
        info.vehicle = t.vehicle;
        if (!t.name.empty()) {
            info.name = t.name;
        }
        if (t.vehicle) {
            const auto at = std::lower_bound(vehicle_ids_.begin(), vehicle_ids_.end(), t.id.value);
            if (at == vehicle_ids_.end() || *at != t.id.value) {
                vehicle_ids_.insert(at, t.id.value);
            }
        }
    }
    std::sort(spawned_now_.begin(), spawned_now_.end());
    for (auto it = shown_spawned_.begin(); it != shown_spawned_.end();) {
        if (std::binary_search(spawned_now_.begin(), spawned_now_.end(), it->first)) {
            ++it;
        } else {
            stream.despawn(it->first, scene);
            it = shown_spawned_.erase(it);
        }
    }
}

void SimView::frame(const drivers::InputFrame& in, MapStream& stream, Scene& scene,
                    drivers::Renderer& renderer, std::uint32_t width, std::uint32_t height) {
    if (!runner_) {
        return;
    }
    const auto view = runner_->view();
    if (!view.latest) {
        return;
    }
    const sim::Snapshot& latest = *view.latest;
    const sim::Snapshot& previous = view.previous ? *view.previous : latest;
    script::set_left_shift(in.is_held(drivers::Key::LShift));
    script::set_right_shift(in.is_held(drivers::Key::RShift));
    script::set_left_ctrl(in.is_held(drivers::Key::LCtrl));
    script::set_right_ctrl(in.is_held(drivers::Key::RCtrl));

    // What scripts wrote, also on stderr (the HUD shows it too).
    for (const sim::TextMessage& m : latest.messages) {
        if (m.seq > messages_shown_) {
            messages_shown_ = m.seq;
            std::fprintf(stderr, "%s: %s\n", m.kind == sim::MessageKind::HintWindow ? "hint" : "ticker",
                         m.text.c_str());
        }
    }

    if (squad_pending_) {
        squad_pending_ = false;
        place_squad(scene);
    }
    {
        std::lock_guard lock(spawned_mutex_);
        for (const Spawned& sp : spawned_) {
            stream.spawn(sp.id, sp.prototype, scene);
            if (sp.vehicle) {
                vehicle_ids_.insert(std::upper_bound(vehicle_ids_.begin(), vehicle_ids_.end(), sp.id), sp.id);
            }
            units_[sp.id] = {sp.prototype, sp.name, sp.vehicle};
            if (!sp.label.empty()) {
                labels_[lower_ascii(sp.label)] = sp.id;
            }
        }
        spawned_.clear();
    }
    // What the simulation thread's orders did to the selection and the picked command.
    bool drop = false;
    {
        std::lock_guard lock(ui_mutex_);
        for (const sim::ObjectId id : to_deselect_) {
            std::erase(selected_, id);
        }
        to_deselect_.clear();
        drop = drop_current_;
        drop_current_ = false;
    }
    sync_selection(latest);
    if (chase_camera_) {
        auto& target = scene.camera.target;
        if (chase_aim_ && (chase_aim_->first != target.x || chase_aim_->second != target.y)) {
            chase_camera_ = false; // the player took the camera
        } else if (const sim::ObjectId id = find_by_name("chase_getaway")) {
            for (const sim::ObjectState& o : latest.objects) {
                if (o.id == id) {
                    target.x = o.position.x;
                    target.y = o.position.y;
                    chase_aim_ = {target.x, target.y};
                }
            }
        }
    }
    if (drop || selected_.empty()) {
        drop_current_command();
    }
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const Ray ray = ray_at(scene, in.mouse_x, in.mouse_y, width, height);
    const Aim aim = aim_at(ray, latest, stream);
    const sim::ObjectId hovered = aim.id;
    const sim::ObjectId unit_hovered = aim.scenery ? sim::ObjectId{} : hovered;
    const Vec3* floor = aim.scenery ? &aim.floor : nullptr;
    hovered_ = pointer_over_world_ ? hovered : sim::ObjectId{};
    const std::optional<Vec3> ground = ground_hit(ray);
    const Vec3 point = aim.point;
    if (in.left_double_clicked && unit_hovered) {
        // Like a left click and then a right click on the unit: its default action on itself.
        selected_ = {hovered};
        order(selected_, "", hovered, point, true);
    } else if (in.left_clicked) {
        if (!current_.empty() && current_left_click_ && (hovered || ground)) {
            order(selected_, current_, hovered, point, false, floor);
        } else {
            pick(ray, latest, in.is_held(drivers::Key::Shift));
        }
    }
    if (in.right_clicked && !selected_.empty() && (hovered || ground)) {
        const bool on_selected = std::find(selected_.begin(), selected_.end(), hovered) != selected_.end();
        if (current_.empty() && on_selected) {
            order({hovered}, "", hovered, point, true); // a unit's default action on itself
        } else {
            order(selected_, current_, hovered, point, false, floor);
        }
    }
    if (in.was_pressed(drivers::Key::Escape)) {
        drop_current_command();
    }
    request_bar(now);
    if (pointer_over_world_ && (hovered || ground)) {
        request_pointer(hovered, point, now, floor);
    }
    if (in.was_pressed(drivers::Key::G)) {
        show_roads(scene, !overlay_);
    }
    toggle_lights(in, latest);
    const auto cursor_ray = ray_at(scene, in.mouse_x, in.mouse_y, width, height);
    fire_debug_.handle_input(in, cursor_ray.origin, cursor_ray.direction, ground_hit(cursor_ray), latest, *runner_);
    fire_debug_.update(renderer, scene, latest);
    sync_spawned(latest, stream, scene);
    sync_camera(latest, scene);
    // The camera height a script allows (the eye's height over the point it looks at).
    if (const float rise = std::sin(scene.camera.pitch); rise > 0.05f) {
        if (latest.camera_max_z) {
            scene.camera.distance = std::min(scene.camera.distance, *latest.camera_max_z / rise);
        }
        if (latest.camera_min_z) {
            scene.camera.distance = std::max(scene.camera.distance, *latest.camera_min_z / rise);
        }
    }
    stream.pump(scene, 2); // places spawned objects whose prototype has loaded

    // Move the placed vehicles and persons to their interpolated states.
    const double now_s = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const double anim_dt_ms =
        last_frame_s_ < 0 ? 0 : std::min(0.25, now_s - last_frame_s_) * 1000.0 * latest.game_speed;
    last_frame_s_ = now_s;
    const auto& placed = stream.placed_objects();
    for (; hide_named_ && hidden_upto_ < placed.size(); ++hidden_upto_) {
        const auto& o = placed[hidden_upto_];
        if (!o.mover && std::binary_search(named_ids_.begin(), named_ids_.end(), o.map_id)) {
            for (const auto& part : o.parts) {
                scene.instances.set_transform(part.id, kHidden);
            }
        }
    }
    // The lights of what is drawn: the simulation's switches, on its clock.
    lights_.begin(*loader_, scene.camera, static_cast<float>(width) / static_cast<float>(std::max(height, 1u)),
                  height, previous.time + (latest.time - previous.time) * view.alpha, anim_dt_ms / 1000.0,
                  latest.night);
    if (latest.tick > 0) {
        scene.day_seconds = latest.time_of_day; // the scene's light follows the simulation's clock
    }
    const auto add_lights = [&](const MapStream::PlacedObject& o, const Mat4& world) {
        if (!o.prototype) {
            return;
        }
        render::LightSwitches switches;
        const sim::ObjectId id{o.map_id};
        const auto it = std::lower_bound(latest.lights.begin(), latest.lights.end(), id,
                                         [](const sim::ObjectLights& l, sim::ObjectId v) { return l.id.value < v.value; });
        if (it != latest.lights.end() && it->id == id) {
            switches = {it->groups, it->since, it->disabled};
        }
        lights_.add(*o.prototype, world, switches, !o.mover);
    };
    hidden_lamps_.clear();
    for (const auto& object : placed) {
        if (!object.mover && object.map_id != 0) {
            const sim::ObjectState* state = latest.find(sim::ObjectId{object.map_id});
            if (state && (state->flags & sim::kHidden)) {
                hidden_lamps_.push_back(object.map_id);
            }
        }
    }
    std::sort(hidden_lamps_.begin(), hidden_lamps_.end());
    searchlights_.clear();
    for (std::size_t i = 0; i < placed.size(); ++i) {
        const sim::ObjectId id{placed[i].map_id};
        if (!placed[i].mover) {
            // A named object (a traffic light, a lamp): its lights where the map put it.
            const sim::ObjectState* state = latest.find(id);
            if (placed[i].map_id != 0 && (!state || !(state->flags & sim::kHidden)) &&
                !(hide_named_ && std::binary_search(named_ids_.begin(), named_ids_.end(), placed[i].map_id))) {
                add_lights(placed[i], placed[i].world);
            }
            continue;
        }
        const sim::ObjectState* b = latest.find(id);
        if (!b || (b->flags & (sim::kHidden | sim::kInVehicle))) { // removed or not to be seen
            for (const auto& part : placed[i].parts) {
                scene.instances.set_transform(part.id, kHidden);
            }
            continue;
        }
        const sim::ObjectState* a = previous.find(id);
        Vec3 position = b->position;
        Mat3 rotation = b->rotation;
        if (a && !(a->flags & sim::kHidden)) {
            sim::interpolate(*a, *b, view.alpha, position, rotation);
        }
        const Mat4 world = render::affine(rotation, position);
        add_lights(placed[i], world);
        const auto on = std::lower_bound(
            latest.searchlights.begin(), latest.searchlights.end(), id,
            [](const sim::SearchlightState& s, sim::ObjectId v) { return s.id.value < v.value; });
        if (on != latest.searchlights.end() && on->id == id) {
            // The lamp under the nose (vehicle prototypes have none of their own), on what the
            // unit follows, else down and ahead.
            render::Searchlight light;
            light.id = id.value;
            light.position = render::transform_point(world, {110, 0, -12});
            const sim::ObjectState* target = latest.find(on->target);
            if (target && !(target->flags & sim::kHidden)) {
                light.target = target->position + Vec3{0, 0, 50};
            } else {
                light.target = light.position + Vec3{world.m[0][0] * 450, world.m[1][0] * 450, -1000};
            }
            searchlights_.push_back(light);
        }
        for (const auto& part : placed[i].parts) {
            scene.instances.set_transform(part.id, world * part.offset);
            if (part.model && part.model->skinned) {
                const std::optional<Mat4> hand = animate_part(renderer, scene, part, *b, latest, anim_dt_ms);
                // A model a script put in the hand wins over the equipment's own.
                const auto& names = latest.animation_names;
                if (hand && b->equipment != 0) {
                    hose_hands_[id.value] = render::transform_point(world * part.offset * *hand, {0, 0, 0});
                }
                if (hand && b->hand_model && names && b->hand_model < names->size()) {
                    hold(stream, scene, id, (*names)[b->hand_model], world * part.offset * *hand);
                } else if (hand && b->equipment != 0) {
                    bool connected = false;
                    for (const auto& h : latest.hoses) {
                        connected = connected || h.holder == id;
                    }
                    hold(stream, scene, id, render::equipment_prototype(b->equipment, connected),
                         world * part.offset * *hand);
                }
            }
        }
    }
    // Hands that no longer hold anything (or are gone): their equipment hidden for reuse.
    for (auto it = held_.begin(); it != held_.end();) {
        if (!it->second.seen) {
            if (!it->second.prototype.empty()) {
                stream.give_back_attachment(it->second.prototype, it->second.part, scene);
            }
            it = held_.erase(it);
        } else {
            it->second.seen = false;
            ++it;
        }
    }
    for (const auto& object : stream.lit_objects()) { // unnamed lamps and windows
        lights_.add(*object.prototype, object.world, {}, true);
    }
    lights_.end();
    if (hose_view_.stressed()) {
        hose_view_.ground([this](float x, float y) { return runner_->ground_height(x, y); });
    }
    hose_view_.draw(renderer, scene, stream, latest.hoses, hose_hands_, scene.camera.eye());
    update_route_overlay(renderer, scene, latest);
    fire_.update(latest, stream, scene, hose_hands_);
    hose_hands_.clear();
}

// F1, F2, F3: the lights of the selected vehicles, through the simulation's own command.
void SimView::toggle_lights(const drivers::InputFrame& in, const sim::Snapshot& snapshot) {
    const bool blue = in.was_pressed(drivers::Key::F1), head = in.was_pressed(drivers::Key::F2),
               blinker = in.was_pressed(drivers::Key::F3);
    if (!blue && !head && !blinker) {
        return;
    }
    for (const sim::ObjectId id : selected_) {
        if (!is_vehicle(id)) {
            continue;
        }
        std::uint16_t on = 0;
        for (const sim::ObjectLights& l : snapshot.lights) {
            if (l.id == id) {
                on = l.groups;
                break;
            }
        }
        const auto lit = [&](model::LightGroup g) { return (on & sim::light_bit(g)) != 0; };
        if (blue) {
            runner_->submit(sim::cmd::SetLight{id, sim::LightKind::Blue, lit(model::LightGroup::Blue) ? 0u : 1u});
        }
        if (head) {
            runner_->submit(sim::cmd::SetLight{id, sim::LightKind::Head, lit(model::LightGroup::Head) ? 0u : 1u});
        }
        if (blinker) { // off, left, right, both
            const std::uint32_t now = (lit(model::LightGroup::BlinkerLeft) ? 1u : 0u) |
                                      (lit(model::LightGroup::BlinkerRight) ? 2u : 0u);
            runner_->submit(sim::cmd::SetLight{id, sim::LightKind::Blinker, (now + 1) % 4});
        }
    }
}

void SimView::ignite_near(Vec3 centre, std::uint32_t n) {
    if (runner_) {
        fire_.ignite_near(*runner_, centre, n);
    }
}

void SimView::hold(MapStream& stream, Scene& scene, sim::ObjectId person, std::string_view prototype,
                   const Mat4& hand) {
    Held& h = held_[person.value];
    h.seen = true;
    if (h.prototype != prototype) {
        if (!h.prototype.empty()) {
            stream.give_back_attachment(h.prototype, h.part, scene);
            h.prototype.clear();
        }
        if (prototype.empty()) {
            return;
        }
        auto part = stream.take_attachment(std::string(prototype), scene);
        if (!part) {
            return; // no model: tried again next frame from the loader's cache
        }
        h.part = *part;
        h.prototype = prototype;
    }
    scene.instances.set_transform(h.part.id, hand * h.part.offset);
}

std::optional<Mat4> SimView::animate_part(drivers::Renderer& renderer, Scene& scene, const Scene::Part& part,
                                          const sim::ObjectState& state, const sim::Snapshot& snapshot,
                                          double dt_ms) {
    const CpuModel& model = *part.model;
    const std::size_t bones = model.mesh.bones.size();
    if (bones == 0 || model.animation_sets.empty() || model.bone_order.size() != bones) {
        return std::nullopt;
    }
    // The clips that fit the skeleton, once per model.
    auto [mc_it, new_model] = model_clips_.try_emplace(&model);
    ModelClips& mc = mc_it->second;
    if (new_model) {
        for (std::size_t b = 0; b < bones; ++b) {
            if (vfs::fold_case(model.mesh.bones[b].name) == "hand_r") {
                mc.hand_r = static_cast<int>(b);
            }
        }
        for (const auto* set : model.animation_sets) {
            for (const auto& c : set->clips) {
                auto tracks = render::match_tracks(model.mesh.bones, c);
                if (std::count(tracks.begin(), tracks.end(), -1) != 0) {
                    continue;
                }
                if (mc.bind_local.empty()) { // the first clip of the most specific set is the bind pose
                    mc.bind_local.assign(bones, Mat4{});
                    render::sample_clip(c, tracks, 0, mc.bind_local);
                }
                mc.by_name.try_emplace(vfs::fold_case(c.name), ClipRef{&c, std::move(tracks), render::clip_duration_ms(c)});
            }
        }
    }
    if (mc.by_name.empty()) {
        return std::nullopt;
    }
    auto [pa_it, new_part] = part_anims_.try_emplace(part.id);
    PartAnim& pa = pa_it->second;
    if (new_part) {
        auto palette = renderer.allocate_bones(static_cast<std::uint32_t>(bones));
        if (!palette) {
            part_anims_.erase(pa_it);
            return std::nullopt;
        }
        pa.palette = *palette;
        scene.instances.set_bone_base(part.id, pa.palette);
    }
    // What the person does.
    render::PersonPoseInput in;
    in.speed = state.speed;
    in.equipment = state.equipment;
    in.injured = (state.flags & sim::kInjured) != 0;
    in.dead = (state.flags & sim::kDead) != 0;
    in.carried = (state.flags & sim::kCarried) != 0;
    if (state.patient) {
        const sim::ObjectState* p = snapshot.find(state.patient);
        in.carrying = p && (p->flags & sim::kCarried) != 0;
    }
    using T = sim::Action::Type;
    const int action = static_cast<int>(state.action) - 1;
    const auto is = [&](T t) { return action == static_cast<int>(t); };
    in.activity = is(T::Extinguish)                         ? render::PersonActivity::Extinguish
                  : is(T::Cool)                             ? render::PersonActivity::Cool
                  : is(T::UseEquipment)                     ? render::PersonActivity::UseEquipment
                  : is(T::Heal)                             ? render::PersonActivity::Heal
                  : is(T::Lift)                             ? render::PersonActivity::Lift
                  : is(T::EnterVehicle) || is(T::PutInVehicle) ? render::PersonActivity::EnterVehicle
                                                            : render::PersonActivity::None;
    if (state.animation && snapshot.animation_names && state.animation < snapshot.animation_names->size()) {
        in.scripted = (*snapshot.animation_names)[state.animation];
    }
    std::array<std::string_view, 4> names;
    const ClipRef* clip = nullptr;
    std::string folded;
    for (const std::string_view n : render::person_clips(in, names)) {
        folded = vfs::fold_case(n);
        if (const auto it = mc.by_name.find(folded); it != mc.by_name.end()) {
            clip = &it->second;
            break;
        }
    }
    if (!clip) {
        return std::nullopt;
    }
    if (clip != pa.clip) {
        pa.clip = clip;
        pa.time_ms = 0;
    } else {
        pa.time_ms += dt_ms * render::person_clip_rate(folded, state.speed);
        if (clip->duration_ms > 0) {
            pa.time_ms = std::fmod(pa.time_ms, clip->duration_ms);
        }
    }
    anim_local_ = mc.bind_local;
    anim_world_.resize(bones);
    render::sample_clip(*clip->clip, clip->tracks, pa.time_ms, anim_local_);
    render::pose_bones(model.mesh.bones, model.bone_order, anim_local_, anim_world_, anim_scratch_);
    renderer.update_bones(pa.palette, anim_world_);
    if (mc.hand_r < 0) {
        return std::nullopt;
    }
    return anim_world_[static_cast<std::size_t>(mc.hand_r)];
}

void SimView::build_road_overlay(drivers::Renderer& renderer, Scene& scene) {
    const auto& roads = runner_->roads();
    if (roads.edges().empty()) {
        return;
    }
    render::RenderMesh mesh;
    const std::uint32_t centre = rgba(255, 210, 40), side = rgba(40, 220, 255), water = rgba(60, 120, 255);
    for (const auto& e : roads.edges()) {
        Vec3 a = roads.nodes()[e.a], b = roads.nodes()[e.b];
        a.z += kLift;
        b.z += kLift;
        render::Vertex v[4];
        strip(v, a, b, 14, e.water ? water : centre);
        mesh.vertices.insert(mesh.vertices.end(), v, v + 4);
        if (e.half_width > 0) { // the street's edges, from the stored width
            Vec3 n{b.y - a.y, a.x - b.x, 0};
            const float len = std::sqrt(n.x * n.x + n.y * n.y);
            if (len > 0) {
                n = n * (e.half_width / len);
                strip(v, a + n, b + n, 8, side);
                mesh.vertices.insert(mesh.vertices.end(), v, v + 4);
                strip(v, a - n, b - n, 8, side);
                mesh.vertices.insert(mesh.vertices.end(), v, v + 4);
            }
        }
    }
    quad_indices(mesh.indices, mesh.vertices.size() / 4);
    render::Material m;
    m.unlit = true;
    mesh.materials.push_back(m);
    mesh.submeshes.push_back({0, static_cast<std::uint32_t>(mesh.indices.size()), 0});
    mesh.bounds = render::compute_bounds(mesh.vertices);
    if (auto handle = renderer.create_mesh(mesh)) {
        roads_instance_ = scene.instances.add(*handle, kHidden, mesh.bounds, 0, render::Mobility::Dynamic, false);
    } else {
        scene.notes.push_back("road overlay: " + handle.error().message);
    }

    // Route and selection markers: one dynamic mesh, rewritten every frame.
    render::RenderMesh dyn;
    const std::size_t quads = kRouteSegments + kRings * kRingSegments;
    dyn.vertices.assign(quads * 4, render::Vertex{});
    quad_indices(dyn.indices, quads);
    dyn.materials.push_back(m);
    dyn.submeshes.push_back({0, static_cast<std::uint32_t>(dyn.indices.size()), 0});
    dyn.bounds = scene.world_bounds;
    dyn.bounds.min.z -= 1000;
    dyn.bounds.max.z += 5000;
    if (auto handle = renderer.create_mesh(dyn, true)) {
        route_mesh_ = *handle;
        route_instance_ = scene.instances.add(*handle, Mat4{}, dyn.bounds, 0, render::Mobility::Dynamic, false);
        route_vertices_ = std::move(dyn.vertices);
    }
}

void SimView::update_route_overlay(drivers::Renderer& renderer, Scene& scene, const sim::Snapshot& snapshot) {
    (void)scene;
    if (!route_instance_) {
        return;
    }
    std::fill(route_vertices_.begin(), route_vertices_.end(), render::Vertex{});
    render::Vertex* v = route_vertices_.data();
    if (route_overlay_) {
        const auto& r = snapshot.watched_route;
        for (std::size_t i = 1; i < r.size() && i <= kRouteSegments; ++i) {
            strip(v, r[i - 1] + Vec3{0, 0, kLift + 5}, r[i] + Vec3{0, 0, kLift + 5}, 18, rgba(255, 40, 40));
            v += 4;
        }
    }
    v = route_vertices_.data() + kRouteSegments * 4;
    for (std::size_t s = 0; s < selected_.size() && s < kRings; ++s) {
        const sim::ObjectState* o = snapshot.find(selected_[s]);
        if (!o || (o->flags & sim::kHidden)) {
            continue;
        }
        const float radius = is_vehicle(selected_[s]) ? 190.0f : 60.0f;
        for (std::size_t k = 0; k < kRingSegments; ++k) {
            const float a0 = 2 * std::numbers::pi_v<float> * static_cast<float>(k) / kRingSegments;
            const float a1 = 2 * std::numbers::pi_v<float> * static_cast<float>(k + 1) / kRingSegments;
            const Vec3 c = o->position + Vec3{0, 0, 8};
            strip(v + k * 4, c + Vec3{std::cos(a0), std::sin(a0), 0} * radius,
                  c + Vec3{std::cos(a1), std::sin(a1), 0} * radius, 10, rgba(60, 255, 90));
        }
        v += kRingSegments * 4;
    }
    renderer.update_vertices(route_mesh_, route_vertices_);
}

void SimView::show_roads(Scene& scene, bool show) {
    overlay_ = show;
    if (roads_instance_) {
        scene.instances.set_transform(*roads_instance_, overlay_ ? Mat4{} : kHidden);
    }
}

std::string SimView::status() const {
    if (!runner_) {
        return {};
    }
    const auto stats = runner_->last_stats();
    const auto view = runner_->view();
    char text[256];
    std::snprintf(text, sizeof text, "sim tick %llu %.2f ms, %u moving, %zu selected%s%s",
                  static_cast<unsigned long long>(view.latest ? view.latest->tick : 0), stats.total_ms,
                  stats.moving, selected_.size(), overlay_ ? ", roads shown" : "",
                  view.latest ? fire_debug_.status(*view.latest).c_str() : "");
    return std::string(text) + fire_.status();
}

} // namespace oe::viewer
