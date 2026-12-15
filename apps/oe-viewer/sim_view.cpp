#include "sim_view.hpp"

#include "oe/codec/legacy/e4m.hpp"
#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/legacy/fire.hpp"
#include "oe/codec/legacy/terrain_types.hpp"
#include "oe/codec/legacy/units.hpp"
#include "oe/codec/legacy/vehicle_sizes.hpp"
#include "oe/render/math.hpp"
#include "oe/script/legacy_dispatch.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <numbers>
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

SimView::~SimView() {
    if (runner_) {
        runner_->stop();
    }
}

Result<void> SimView::start(AssetLoader& loader, drivers::Renderer& renderer, const std::string& map_path,
                            Scene& scene, bool traffic) {
    auto data = loader.read(map_path);
    if (!data) {
        return make_error("not found");
    }
    auto map = codec::legacy::read_e4m(*data);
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
    setup.units = codec::legacy::unit_prototypes(read, *map, seats);
    setup.money = start_money_;
    minimap_bounds_ = minimap_bounds_of(*map);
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
    load_command_scripts(loader.vfs(), scene);
    if (scripts_) {
        scripts_->set_simulation(simulation.get()); // only called on the simulation thread from now on
    }
    runner_ = std::make_unique<sim::SimRunner>(std::move(simulation));
    build_road_overlay(renderer, scene);
    runner_->start();
    return {};
}

void SimView::load_command_scripts(const vfs::Vfs& vfs, Scene& scene) {
    script::LegacyScriptHost::Options options;
    // CINT reports some complaints about the API dictionary while it starts; those are
    // not about the command scripts, so only messages after the start are shown.
    auto started = std::make_shared<bool>(false);
    options.on_message = [started](const script::ScriptMessage& m) {
        if (!*started) {
            return;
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
    *started = true;
    // The base game's unit commands; a mod's script of the same path replaces the game's.
    static constexpr std::pair<const char*, const char*> kCommands[] = {
        {"MoveTo", "Scripts/Game/Command/move.script"},
        {"EnterCar", "Scripts/Game/Command/entercar.script"},
        {"EmptyCar", "Scripts/Game/Command/emptycar.script"},
        {"GoHome", "Scripts/Game/Command/gohome.script"},
        {"FlyTo", "Scripts/Game/Command/FlyTo.script"},
        {"FlyToLanding", "Scripts/Game/Command/FlyToLanding.script"},
    };
    std::string missing;
    for (const auto& [object, path] : kCommands) {
        auto id = scripts_->load(path);
        if (id && scripts_->has_method(*id, object, "PushActions")) {
            commands_.emplace_back(object, *id);
        } else {
            missing += missing.empty() ? object : std::string(", ") + object;
        }
    }
    scene.notes.push_back("command scripts: " + std::to_string(commands_.size()) + " loaded" +
                          (missing.empty() ? std::string() : " (not found or failed: " + missing + ")"));
}

const SimView::UnitInfo* SimView::unit(sim::ObjectId id) const {
    const auto it = units_.find(id.value);
    return it == units_.end() ? nullptr : &it->second;
}

bool SimView::select_by_name(const std::string& name) {
    auto fold = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(),
                       [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
        return s;
    };
    const std::string want = fold(name);
    std::uint32_t best = 0;
    for (const auto& [id, info] : units_) {
        if (fold(info.name) == want && (best == 0 || id < best)) {
            best = id;
        }
    }
    if (best == 0) {
        return false;
    }
    selected_ = {sim::ObjectId{best}};
    if (runner_) {
        runner_->submit(sim::cmd::SetHidden{sim::ObjectId{best}, false});
    }
    return true;
}

bool SimView::is_vehicle(sim::ObjectId id) const {
    return std::binary_search(vehicle_ids_.begin(), vehicle_ids_.end(), id.value);
}

// STOPGAP: see docs/sim.md, "Temporary stopgaps". Remove with the script host.
void SimView::hide_named(Scene& scene) {
    if (!runner_) {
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

void SimView::spawn_squad(Scene& scene) {
    squad_pending_ = true; // at the first frame, where the camera is
    scene.notes.push_back("squad: a fire engine, an ambulance, a rescue helicopter and four crew near the camera");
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
    struct Unit {
        sim::ObjectKind kind;
        const char* prototype;
        const char* name;
        Vec3 position;
    };
    const Unit units[] = {
        {sim::ObjectKind::Vehicle, kSquadTlf, "squad_tlf", spots[0]},
        {sim::ObjectKind::Vehicle, kSquadRtw, "squad_rtw", spots[1]},
        {sim::ObjectKind::Vehicle, kSquadRhc, "squad_rhc", spots[2]},
        {sim::ObjectKind::Person, kSquadFirefighter, "squad_ff1",
         spots[0] + Vec3{0, 350, 0}},
        {sim::ObjectKind::Person, kSquadFirefighter, "squad_ff2",
         spots[0] + Vec3{120, 350, 0}},
        {sim::ObjectKind::Person, kSquadParamedic, "squad_pm1",
         spots[1] + Vec3{0, 350, 0}},
        {sim::ObjectKind::Person, kSquadParamedic, "squad_pm2",
         spots[1] + Vec3{120, 350, 0}},
    };
    std::vector<Unit> list(std::begin(units), std::end(units));
    runner_->post([this, list](sim::Simulation& sim) {
        std::vector<std::pair<std::uint32_t, std::string>> made;
        for (const Unit& u : list) {
            const sim::ObjectId id = sim.world().next_id();
            Vec3 at = u.position;
            at.z = sim.ground_height(at.x, at.y);
            sim.execute(sim::cmd::Spawn{u.kind, u.prototype, u.name, at, 0, sim::PlayerId{1}});
            if (sim.world().exists(id)) {
                made.emplace_back(id.value, u.prototype);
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

bool truthy(const Result<script::Value>& v) {
    if (!v) {
        return false;
    }
    if (const bool* b = std::get_if<bool>(&*v)) {
        return *b;
    }
    if (const std::int64_t* i = std::get_if<std::int64_t>(&*v)) {
        return *i != 0;
    }
    return true; // void or another type: no objection
}

// One command script for one unit, on the simulation thread: CheckPossible and
// CheckTarget, then PushActions. Refusals and errors go to stderr.
// `push_if_refused`: STOPGAP (docs/sim.md, "Temporary stopgaps"), see order_click.
void run_command(script::LegacyScriptHost& host, script::ScriptId script, const std::string& object,
                 sim::ObjectId unit, sim::ObjectId target, bool push_if_refused = false) {
    auto args = [&] { // fresh references for every call: the bridge lends them from a ring
        return std::vector<script::Value>{script::game_object_ref(unit), script::game_object_ref(target),
                                          std::int64_t{0}};
    };
    if (host.has_method(script, object, "CheckPossible") &&
        !truthy(host.call_method(script, object, "CheckPossible", std::span(args().data(), 1)))) {
        std::fprintf(stderr, "%s: not possible for unit %u\n", object.c_str(), unit.value);
        return;
    }
    if (host.has_method(script, object, "CheckTarget") &&
        !truthy(host.call_method(script, object, "CheckTarget", args()))) {
        std::fprintf(stderr, "%s: target refused for unit %u%s\n", object.c_str(), unit.value,
                     push_if_refused ? " (HasCommand is still a stub: ordered anyway)" : "");
        if (!push_if_refused) {
            return;
        }
    }
    if (auto done = host.call_method(script, object, "PushActions", args()); !done) {
        std::fprintf(stderr, "%s: %s\n", object.c_str(), done.error().message.c_str());
    }
}

} // namespace

std::optional<script::ScriptId> SimView::script_of(std::string_view object) const {
    for (const auto& [name, id] : commands_) {
        if (name == object) {
            return id;
        }
    }
    return std::nullopt;
}

void SimView::order(const std::string& object, sim::ObjectId target, Vec3 position, bool on_self,
                    bool push_if_refused) {
    const auto script = script_of(object);
    if (!script || selected_.empty()) {
        return;
    }
    runner_->post([host = scripts_.get(), script = *script, object, target, position, on_self, push_if_refused,
                   units = selected_](sim::Simulation& sim) {
        script::set_command_position(position);
        for (const auto unit : units) {
            if (sim.world().exists(unit)) {
                run_command(*host, script, object, unit, on_self ? unit : target, push_if_refused);
            }
        }
    });
}

void SimView::order_click(sim::ObjectId target, Vec3 position) {
    const sim::ObjectId unit = selected_.front();
    const auto move = script_of("MoveTo");
    if (!move) { // no scripts: the plain sim command
        runner_->submit(sim::cmd::MoveTo{unit, position});
        return;
    }
    if (!is_vehicle(unit) && target && target != unit && is_vehicle(target)) {
        // STOPGAP (docs/sim.md, "Temporary stopgaps"): EnterCar's CheckTarget lets a person
        // in only with the right commands (HasCommand "Extinguish", "Heal"...), a stub on
        // this branch, so it refuses everybody. Ordered anyway until HasCommand is real and
        // spawned units get their prototype's commands; then drop push_if_refused.
        order("EnterCar", target, position, false, true);
        return;
    }
    // A helicopter flies (FlyTo), everything else walks or drives (MoveTo). The unit
    // data is read on the simulation thread.
    runner_->post([host = scripts_.get(), move = *move, fly = script_of("FlyTo"), unit, target,
                   position](sim::Simulation& sim) {
        if (!sim.world().exists(unit)) {
            return;
        }
        script::set_command_position(position);
        const model::UnitPrototype* u = sim.unit(unit);
        if (u && u->flying() && fly) {
            run_command(*host, *fly, "FlyTo", unit, target);
        } else {
            run_command(*host, move, "MoveTo", unit, target);
        }
    });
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

    if (squad_pending_) {
        squad_pending_ = false;
        place_squad(scene);
    }
    {
        std::lock_guard lock(spawned_mutex_);
        for (const auto& [id, prototype] : spawned_) {
            stream.spawn(id, prototype, scene);
            if (prototype.find("/Vehicles/") != std::string::npos) {
                vehicle_ids_.insert(std::upper_bound(vehicle_ids_.begin(), vehicle_ids_.end(), id), id);
            }
        }
        spawned_.clear();
    }
    if (in.left_clicked) {
        pick(ray_at(scene, in.mouse_x, in.mouse_y, width, height), latest, in.is_held(drivers::Key::Shift));
    }
    if (in.right_clicked && !selected_.empty()) {
        const Ray ray = ray_at(scene, in.mouse_x, in.mouse_y, width, height);
        const sim::ObjectId on = object_at(ray, latest);
        if (auto target = ground_hit(ray)) {
            if (selected_.size() == 1) {
                order_click(on, *target);
            } else {
                runner_->submit(sim::cmd::MoveGroup{selected_, *target});
            }
        }
    }
    if (in.was_pressed(drivers::Key::F1)) {
        order("EmptyCar", sim::kNoObject, {}, true);
    }
    if (in.was_pressed(drivers::Key::F2)) {
        order("GoHome", sim::kNoObject, {}, true);
    }
    if (in.was_pressed(drivers::Key::F3)) {
        if (auto target = ground_hit(ray_at(scene, in.mouse_x, in.mouse_y, width, height))) {
            order("FlyToLanding", sim::kNoObject, *target);
        }
    }
    if (in.was_pressed(drivers::Key::G)) {
        show_roads(scene, !overlay_);
    }
    const auto cursor_ray = ray_at(scene, in.mouse_x, in.mouse_y, width, height);
    fire_debug_.handle_input(in, cursor_ray.origin, cursor_ray.direction, ground_hit(cursor_ray), latest, *runner_);
    fire_debug_.update(renderer, scene, latest);
    // Traffic spawned and removed since the last frame.
    traffic_now_.clear();
    for (const auto& t : latest.spawned) {
        traffic_now_.push_back(t.id.value);
    }
    std::sort(traffic_now_.begin(), traffic_now_.end());
    for (const auto& t : latest.spawned) {
        if (!std::binary_search(shown_traffic_.begin(), shown_traffic_.end(), t.id.value)) {
            stream.spawn(t.id.value, t.prototype, scene);
            units_[t.id.value] = {t.prototype, {}, false};
        }
    }
    for (const auto id : shown_traffic_) {
        if (!std::binary_search(traffic_now_.begin(), traffic_now_.end(), id)) {
            stream.despawn(id, scene);
        }
    }
    shown_traffic_.swap(traffic_now_);
    stream.pump(scene, 2); // places spawned objects whose prototype has loaded

    // Move the placed vehicles and persons to their interpolated states.
    const auto& placed = stream.placed_objects();
    for (; hide_named_ && hidden_upto_ < placed.size(); ++hidden_upto_) {
        const auto& o = placed[hidden_upto_];
        if (!o.mover && std::binary_search(named_ids_.begin(), named_ids_.end(), o.map_id)) {
            for (const auto& part : o.parts) {
                scene.instances.set_transform(part.id, kHidden);
            }
        }
    }
    for (std::size_t i = 0; i < placed.size(); ++i) {
        if (!placed[i].mover) {
            continue;
        }
        const sim::ObjectId id{placed[i].map_id};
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
        for (const auto& part : placed[i].parts) {
            scene.instances.set_transform(part.id, world * part.offset);
        }
    }
    update_route_overlay(renderer, scene, latest);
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
    const auto& r = snapshot.watched_route;
    for (std::size_t i = 1; i < r.size() && i <= kRouteSegments; ++i) {
        strip(v, r[i - 1] + Vec3{0, 0, kLift + 5}, r[i] + Vec3{0, 0, kLift + 5}, 18, rgba(255, 40, 40));
        v += 4;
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
    return text;
}

} // namespace oe::viewer
