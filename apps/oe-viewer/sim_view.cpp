#include "sim_view.hpp"
#include "loading_host.hpp"
#include "pick_shapes.hpp"
#include "flat_map.hpp"
#include "session.hpp"

#include "oe/model/key_binding.hpp"
#include "oe/model/vehicle_type.hpp"
#include "oe/codec/legacy/controls.hpp"
#include "oe/codec/legacy/e4m.hpp"
#include "oe/codec/legacy/fire.hpp"
#include "oe/codec/legacy/terrain_types.hpp"
#include "oe/codec/legacy/ui.hpp"
#include "oe/codec/legacy/units.hpp"
#include "oe/core/text.hpp"
#include "oe/render/animation.hpp"
#include "oe/render/math.hpp"
#include "oe/render/person_pose.hpp"
#include "oe/sim/vec.hpp"
#include "oe/vfs/path.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <numbers>
#include <span>
#include <utility>
#include <thread>

namespace oe::viewer {
namespace {

using namespace oe::render; // vector operators

constexpr std::size_t kRouteSegments = 512; // route line capacity
constexpr std::size_t kDispatchSides = 32;
constexpr std::size_t kOverlayQuads = kRouteSegments + 2 * kDispatchSides;
constexpr std::size_t kRings = 64;          // selection markers
constexpr std::size_t kSelectorVariants = 2; // normal and busy
constexpr float kLift = 15; // overlay lines above the ground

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

double clock_seconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string lower_ascii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
    return s;
}

// What is animated (render::ViewCut): rough sizes of a vehicle and a person, how far outside the picture
// something may stand and still throw a shadow into it, and how small a vehicle's wheels stop turning.
constexpr float kVehicleRadius = 400, kPersonRadius = 100, kShadowReach = 800, kWheelPixels = 40;

// A wheel turned about its hub: steered round the vehicle's up axis, then rolled round its
// axle (the vehicle's Y axis), in the vehicle's space.
Mat4 wheel_turn(const Scene::Part& part, float steer, double rolled) {
    const double turn = part.radius > 1 ? std::fmod(rolled / part.radius, 2 * std::numbers::pi) : 0.0;
    const float a = static_cast<float>(turn), sa = std::sin(a), ca = std::cos(a);
    const float ss = std::sin(steer), cs = std::cos(steer);
    Mat3 r; // Rz(steer) * Ry(roll)
    r.m = {{{cs * ca, -ss, cs * sa}, {ss * ca, cs, ss * sa}, {-sa, 0, ca}}};
    const Vec3 h = part.hub;
    const Vec3 rh{r.m[0][0] * h.x + r.m[0][1] * h.y + r.m[0][2] * h.z,
                  r.m[1][0] * h.x + r.m[1][1] * h.y + r.m[1][2] * h.z,
                  r.m[2][0] * h.x + r.m[2][1] * h.y + r.m[2][2] * h.z};
    return render::affine(r, h - rh);
}

// A front wheel's angle for the turn the vehicle makes (Ackermann: the wheel on the inside of
// the turn, nearer the turn's centre, turns more). The turn's centre is 1 / bend to the left of
// the rear axle; the wheel sits `hub.y` to the left of the middle.
float steer_angle(const Scene::Part& part, float base, float bend) {
    if (!part.steers || std::abs(bend) < 1e-6f) {
        return 0.0f;
    }
    return std::clamp(std::atan2(base * bend, 1 - part.hub.y * bend), -0.8f, 0.8f);
}

} // namespace

std::filesystem::path mod_settings_folder() {
    const auto folder = drivers::preferences_folder("mods");
    if (!folder) {
        return {};
    }
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(folder->data()), folder->size()));
}

SimView::~SimView() {
    link_.reset(); // leave before the server stops
    if (server_) {
        server_->stop(); // stop producing outbound frames before stopping I/O
    }
    lan_.reset(); // finish accept callbacks while the server is alive
}

std::unique_ptr<server::GameServer> SimView::take_map_change() {
    if (!server_ || !server_->map_change_pending()) return {};
    server_->stop();
    return std::move(server_);
}

Result<void> SimView::start(AssetLoader& loader, drivers::Renderer& renderer, const std::string& map_path,
                            Scene& scene, bool traffic, MapStream& stream, const LanOptions& lan,
                            std::unique_ptr<server::GameServer> continuing) {
    loader_ = &loader;
    bindings_ = codec::legacy::default_controls();
    if (auto xml = loader.read("Specs/keys.xml")) {
        if (auto map = codec::legacy::read_controls(*xml)) {
            bindings_ = *map;
        } else {
            std::fprintf(stderr, "controls: invalid bindings, using built-in defaults\n");
        }
    }
    hose_view_.start(loader, renderer, scene);
    // Use the same mounted playback settings as the server.
    if (auto xml = loader.read("Specs/animationinfo.xml")) {
        if (auto info = codec::legacy::read_clip_playback(*xml)) {
            clip_playback_ = std::move(*info);
        }
    }
    // The view's own copy of the map: the ground for picking, roads for the overlay.
    Result<model::Map> map = make_error("not read");
    run_loading(loading_, {"Building the city", {}, 0.45f}, [&] { map = read_map(loader, map_path); });
    if (!map) {
        return map.error();
    }
    entry_ = scene.camera.pivot;
    start_pitch_ = scene.camera.pitch();
    bool found_entry = false;
    for (const auto& point : codec::legacy::map_entry_points(*map)) {
        if (point.exit || point.medium != 0) continue;
        // The entry of all squad vehicles, else the first one.
        const bool for_all = point.vehicle_type == std::uint32_t{model::vehicle_type::kAllSquadVehicles};
        if (!found_entry || for_all) entry_ = point.position;
        found_entry = true;
        if (for_all) break;
    }
    std::optional<model::TerrainTypes> terrain_types;
    if (auto xml = loader.read("Specs/terrain.xml")) {
        if (auto types = codec::legacy::read_terrain_types(*xml)) {
            terrain_types = std::move(*types);
        }
    }
    const codec::legacy::FileReader read = [&loader](const std::string& p) { return loader.read(p); };
    callable_.clear();
    model::UnitCatalog catalog;
    run_loading(loading_, {"Getting the units ready", {}, 0.55f}, [&] {
        catalog = codec::legacy::load_unit_catalog(loader.vfs().list(), read, nullptr, catalog_mission_);
    });
    for (const auto& u : catalog.units) {
        if (!u.prototype.empty()) {
            callable_.push_back({u.id, u.prototype, u.service, u.vehicle, u.price});
        }
    }
    for (const auto& o : map->objects) {
        if (o.kind != model::MapObjectKind::Vehicle && o.kind != model::MapObjectKind::Person) {
            static_ids_.insert(o.id);
        }
    }
    minimap_bounds_ = server::playable_bounds(*map);
    sim::MapGeometry geometry;
    run_loading(loading_, {"Getting the units ready", {}, 0.65f}, [&] {
        geometry = sim::MapGeometry::build(*map, terrain_types ? &*terrain_types : nullptr);
    });

    if (!lan.endpoint.empty()) {
        link_ = std::make_unique<GameLink>(lobby_->take_host(), std::move(geometry), lan.player);
    } else {
        // The integrated server: the same one a dedicated server would run, with this process's
        // player as its host.
        server::ServerOptions options;
        options.map = map_path;
        if (lan.host) {
            options.max_players = lobby_->capacity();
            options.teams = lobby_->room().teams;
            options.multiplayer = true;
            options.policy = sim::ControlPolicy::Owner;
            options.lobby = lobby_->identities();
        }
        options.original_fire = lan.original_fire;
        options.unstuck_vehicles = lan.unstuck_vehicles;
        options.squad_always_run = lan.squad_always_run;
        options.blue_lights_full_response = lan.blue_lights_full_response;
        options.traffic = traffic;
        options.log_orders = log_orders_;
        options.script_events = script_events_;
        options.script_report = script_report_;
        options.script_calls = script_calls_;
        options.script_calls_all = script_calls_all_;
        options.challenge = challenge_;
        options.time_of_day = static_cast<float>(scene.day_seconds);
        if (scene.time_gradient) {
            options.day_cycle = scene.day_cycle;
        }
        options.config_dir = mod_settings_folder();
        if (continuing) {
            server_ = std::move(continuing);
        } else {
            Result<std::unique_ptr<server::GameServer>> server = make_error("not started");
            run_loading(loading_, {"Starting the game", {}, 0.75f},
                        [&] { server = server::GameServer::create(loader.vfs(), std::move(options)); });
            if (!server) return server.error();
            server_ = std::move(*server);
        }
        auto [client_end, server_end] = net::make_local_connection();
        server_->connect(std::move(server_end), true);
        link_ = std::make_unique<GameLink>(std::move(client_end), std::move(geometry), lan.player);
        if (lobby_) {
            lobby_->handoff([this](auto guest) { server_->connect(std::move(guest)); });
        }
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(lobby_ ? 180 : 20);
    Result<void> waiting;
    const auto wait_for_state = [&](SetupProgress& progress) {
        if (link_->client().joined()) return false;
        progress.status = "Loading the game...";
        progress.detail = map_path;
        if (server_)
            server_->poll();
        if (auto joined = link_->client().update(); !joined) {
            waiting = joined.error();
            return false;
        }
        if (link_->client().joined()) return false;
        if (std::chrono::steady_clock::now() >= deadline) {
            waiting = make_error("timed out waiting for the first game state");
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        return true;
    };
    // Multiplayer can take minutes: the window stays alive and the player may leave.
    if (lobby_ && load_window_) {
        const auto stayed = wait_loading(renderer, loader.vfs(), wait_for_state);
        if (!stayed) return stayed.error();
        if (!*stayed) {
            load_cancelled_ = true;
            return make_error("loading cancelled");
        }
    } else {
        SetupProgress unused;
        while (wait_for_state(unused)) {
            if (loading_) {
                loading_->draw({"Starting the game", {}, 0.95f});
            }
        }
    }
    if (!waiting) return waiting.error();
    if (lan_) {
        std::fprintf(stderr, "%s: joined as player %u\n", lan.online ? "Online" : "LAN",
                     link_->client().player().value);
    }
    for (const std::string& note : link_->client().welcome().notes) {
        scene.notes.push_back(note);
    }
    fire_.original = link_->client().welcome().original_fire;
    if (fire_.original) {
        fire_.map_fires = codec::legacy::map_fire_objects(*map);
    }
    scene.notes.push_back(fire_.original ? "Fire simulation: Original" : "Fire simulation: Realistic");
    fire_debug_.init(link_->client().welcome().burnables, renderer, scene);
    stream.track(fire_.init(link_->client().welcome().burnables));
    take_in();
    build_road_overlay(renderer, scene);
    if (server_) {
        server_->start();
    }
    return {};
}

const std::vector<SimView::Callout>& SimView::callouts() const {
    static const std::vector<Callout> kNone;
    return link_ ? link_->client().welcome().callouts : kNone;
}

void SimView::start_callout(int id) {
    if (link_) {
        link_->client().send(net::StartCallout{id});
    }
}

const std::vector<std::pair<std::string, std::int32_t>>& SimView::child_ids(const std::string& prototype) {
    const auto [it, fresh] = child_ids_.try_emplace(prototype);
    if (fresh) {
        const codec::legacy::FileReader read = [this](const std::string& p) { return loader_->read(p); };
        if (const auto data = codec::legacy::prototype_data(read, prototype, {}); data.unit) {
            for (const auto& child : data.unit->children) {
                it->second.emplace_back(vfs::fold_case(child.name), child.id);
            }
        }
    }
    return it->second;
}

void SimView::update_object(sim::ObjectId id) {
    const net::WorldObject* object = link_->client().object(id);
    const bool vehicle = object && object->moves && object->kind == sim::ObjectKind::Vehicle;
    const auto at = std::lower_bound(vehicle_ids_.begin(), vehicle_ids_.end(), id.value);
    const bool listed = at != vehicle_ids_.end() && *at == id.value;
    if (vehicle && !listed) {
        vehicle_ids_.insert(at, id.value);
    } else if (!vehicle && listed) {
        vehicle_ids_.erase(at);
    }
    if (object && object->moves && !units_.contains(id.value) && clock_seconds() < dispatch_wait_until_ &&
        object->owner == link_->client().player() &&
        model::unit_prototype_key(object->prototype) == dispatch_prototype_) {
        dispatch_marker_until_ = clock_seconds() + 0.8;
        dispatch_wait_until_ = 0;
    }
    if (object && object->moves) {
        units_[id.value] = {object->prototype, object->name, vehicle};
    } else {
        units_.erase(id.value);
    }
    // A departed traffic unit has no static scenery or lamps to hide.
    if (!static_ids_.contains(id.value)) return;
    if (object && object->moves) {
        animated_scenery_.insert(id.value);
        return; // the snapshot now carries its visibility and transform
    }
    animated_scenery_.erase(id.value);
    scenery_visibility(id.value, !object || (object->flags & sim::kHidden),
                       object && (object->flags & sim::kRoofOff));
}

void SimView::scenery_visibility(std::uint32_t id, bool hidden, bool roof_off) {
    if (hidden ? hidden_objects_.insert(id).second : hidden_objects_.erase(id) != 0) {
        hidden_changed_.push_back(id);
        lamps_dirty_ = true;
    }
    if (roof_off ? roofless_.insert(id).second : roofless_.erase(id) != 0) {
        hidden_changed_.push_back(id);
    }
}

void SimView::take_in() {
    net::GameClient& client = link_->client();
    if (const auto updated = client.update(); !updated) {
        const auto now = std::chrono::steady_clock::now();
        if (!std::exchange(lost_, true)) {
            std::fprintf(stderr, "connection: %s\n", updated.error().message.c_str());
            retry_at_ = now + std::chrono::seconds(1);
            retry_until_ = now + std::chrono::seconds(60);
        }
        if (!lan_player_.empty() && now >= retry_at_ && now < retry_until_) {
            auto result = lan_->poll_reconnect();
            if (!result) {
                retry_at_ = now + std::chrono::seconds(3);
            } else if (*result) {
                client.reconnect(std::move(*result), lan_player_);
                retry_at_ = now + std::chrono::seconds(3);
            }
        }
        return;
    }
    if (lost_) {
        if (!client.joined()) {
            return;
        }
        lost_ = false;
        bar_pending_ = pointer_pending_ = false;
        bar_requested_ = -1;
        pending_call_.reset();
        drop_current_command();
        std::fprintf(stderr, "Reconnected as player %u\n", client.player().value);
    }
    for (const sim::ObjectId id : client.take_changed_objects()) {
        update_object(id);
    }
    for (const auto& [label, id] : client.squad().labels) {
        labels_[lower_ascii(label)] = id.value;
    }
    if (client.command_bar_serial() != bar_answered_) {
        bar_answered_ = client.command_bar_serial();
        bar_pending_ = false;
        const net::CommandBar& bar = client.command_bar();
        if (bar.buttons != bar_.buttons || bar.units != bar_.units ||
            bar.passengers != bar_.passengers || bar.transports != bar_.transports) {
            bar_ = {bar.buttons, bar.units, bar.passengers, bar.transports, bar_.serial + 1};
        }
    }
    if (client.pointer_serial() != pointer_answered_) {
        pointer_answered_ = client.pointer_serial();
        pointer_pending_ = false;
        pointer_target_ = client.pointer().target;
        pointer_ = {client.pointer().cursor, client.pointer().valid, client.pointer().label};
    }
    if (client.targets_serial() != targets_answered_) {
        targets_answered_ = client.targets_serial();
        const net::Targets& t = client.targets();
        // Only the answer to the latest request, and only while its command is still picked.
        if (target_pacer_.answered(t.serial) && !current_.empty() && sim::same_command_name(t.command, current_)) {
            targets_ = t.objects;
            std::sort(targets_.begin(), targets_.end());
        }
    }
    log_net_stats();
}

void SimView::log_net_stats() {
    static const bool verbose = std::getenv("OE_VIEWER_VERBOSE") != nullptr;
    if (!verbose || !server_ || !link_) {
        return;
    }
    const double now =
        std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (now - net_log_s_ < 1.0) {
        return;
    }
    net_log_s_ = now;
    const server::LoopStats s = server_->loop_stats();
    const net::GameClient::TimelineStats& t = link_->client().timeline();
    std::fprintf(stderr,
                 "net: server tick %.1f/%.1f ms (avg/max), send %.1f/%.1f, receive %.1f/%.1f, period %.1f, "
                 "interval %.1f/%.1f, late max %.1f, ticks per wake-up %.1f/%.0f, overruns %u/%u | "
                 "client states %.1f/%.1f ms apart, %.1f/%.0f per frame, delay %.1f ticks (%.0f ms), "
                 "behind %.2f ticks, jitter %.1f, ran out %llu frames in %llu runs, jumps %llu\n",
                 s.tick_avg_ms, s.tick_max_ms, s.send_avg_ms, s.send_max_ms, s.receive_avg_ms, s.receive_max_ms,
                 s.period_ms, s.interval_avg_ms, s.interval_max_ms, s.late_max_ms, s.burst_avg, s.burst_max,
                 s.overruns, s.ticks, t.interval_avg_ms, t.interval_max_ms, t.per_update_avg, t.per_update_max,
                 t.delay_ticks, t.delay_ms, t.lag_ticks, t.jitter_ticks,
                 static_cast<unsigned long long>(t.starved_frames), static_cast<unsigned long long>(t.starved_runs),
                 static_cast<unsigned long long>(t.resets));
}

void SimView::apply_hidden(MapStream& stream, Scene& scene) {
    const auto& placed = stream.placed_objects();
    const auto draw = [&](const MapStream::PlacedObject& o) {
        const bool hidden = hidden_objects_.contains(o.map_id);
        const bool roof_off = roofless_.contains(o.map_id);
        const bool hidden_changed =
            hidden ? hidden_drawn_.insert(o.map_id).second : hidden_drawn_.erase(o.map_id) != 0;
        const bool roof_changed =
            roof_off ? roofless_drawn_.insert(o.map_id).second : roofless_drawn_.erase(o.map_id) != 0;
        if (hidden_changed) {
            stream.set_hidden(o.map_id, hidden);
        }
        if (roof_changed) {
            stream.set_roof_off(o.map_id, roof_off);
        }
        if (hidden_changed || roof_changed) {
            for (std::size_t i = 0; i < o.parts.size(); ++i) {
                const bool ceiling =
                    o.prototype && i < o.prototype->parts.size() && o.prototype->parts[i].ceiling;
                const auto& part = o.parts[i];
                scene.instances.set_transform(part.id, hidden || (roof_off && ceiling)
                                                           ? kHidden
                                                           : o.world * part.door_pose(part.offset));
            }
        }
    };
    for (; standing_upto_ < placed.size(); ++standing_upto_) {
        const auto& o = placed[standing_upto_];
        if (!o.mover && o.map_id != 0) {
            draw(o);
        }
    }
    for (const std::uint32_t id : hidden_changed_) {
        stream.set_hidden(id, hidden_objects_.contains(id));
        if (const auto* o = stream.placed_object(id); o && !o->mover) {
            draw(*o);
        }
    }
    hidden_changed_.clear();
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
    if (link_) {
        link_->submit(sim::cmd::SetHidden{id, false});
    }
    return true;
}

bool SimView::board_by_name(const std::string& person, const std::string& vehicle) {
    const sim::ObjectId rider = find_by_name(person), car = find_by_name(vehicle);
    if (!rider || !car || !link_) {
        return false;
    }
    link_->submit(sim::cmd::AddPassenger{car, rider});
    return true;
}

bool SimView::is_vehicle(sim::ObjectId id) const {
    return std::binary_search(vehicle_ids_.begin(), vehicle_ids_.end(), id.value);
}

SimView::Ray SimView::ray_at(const Scene& scene, float x, float y, std::uint32_t width,
                             std::uint32_t height) const {
    const auto& cam = scene.camera;
    const Vec3 eye = cam.eye();
    const Vec3 forward = cam.forward(), right = cam.right(), up = cam.up();
    const float aspect = static_cast<float>(width) / static_cast<float>(std::max(height, 1u));
    const float tan_half = std::tan(cam.lens_fov() * 0.5f);
    const float nx = 2 * x / static_cast<float>(std::max(width, 1u)) - 1;
    const float ny = 1 - 2 * y / static_cast<float>(std::max(height, 1u));
    const Vec2 centre{static_cast<float>(width) * 0.5f, static_cast<float>(height) * 0.5f};
    return {eye, normalize(forward + right * (nx * tan_half * aspect) + up * (ny * tan_half)),
            forward, right, up, {x, y}, centre, centre.y / tan_half};
}

std::optional<Vec2> SimView::Ray::project(Vec3 point) const {
    const Vec3 v = point - origin;
    const float z = dot(v, forward);
    if (!(z > 1)) return {};
    const float x = centre.x + focal * dot(v, right) / z;
    const float y = centre.y - focal * dot(v, up) / z;
    if (!std::isfinite(x) || !std::isfinite(y)) return {};
    return Vec2{x, y};
}

std::optional<SimView::Ray::ProjectedBox> SimView::Ray::project_box(const PickBox& box) const {
    const auto world = render::affine(box.rotation, box.position);
    const Vec3 h = box.shape.half;
    ProjectedBox result;
    for (unsigned i = 0; i < 8; ++i) {
        const Vec3 corner{(i & 1) ? h.x : -h.x, (i & 2) ? h.y : -h.y, (i & 4) ? h.z : -h.z};
        const auto p = project(render::transform_point(world, box.shape.centre + corner));
        if (!p) return {};
        result.corners[i] = *p;
        if (i == 0) result.bounds = {*p, *p};
        auto& b = result.bounds;
        b.min = {std::min(b.min.x, p->x), std::min(b.min.y, p->y)};
        b.max = {std::max(b.max.x, p->x), std::max(b.max.y, p->y)};
    }
    return result;
}

std::optional<Vec3> SimView::ground_hit(const Ray& ray) const {
    constexpr float kStep = 25, kFar = 150000;
    Vec3 prev = ray.origin;
    for (float t = kStep; t < kFar; t += kStep) {
        const Vec3 p = ray.origin + ray.direction * t;
        if (p.z <= link_->ground_height(p.x, p.y)) {
            Vec3 lo = prev, hi = p; // lo above the ground, hi below
            for (int i = 0; i < 20; ++i) {
                const Vec3 mid = (lo + hi) * 0.5f;
                (mid.z <= link_->ground_height(mid.x, mid.y) ? hi : lo) = mid;
            }
            return Vec3{hi.x, hi.y, link_->ground_height(hi.x, hi.y)};
        }
        prev = p;
    }
    return std::nullopt;
}

namespace {

constexpr Aabb kEmptyPickBounds{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};

void include_pick_point(Aabb& bounds, Vec3 point) {
    bounds.min = {std::min(bounds.min.x, point.x), std::min(bounds.min.y, point.y),
                  std::min(bounds.min.z, point.z)};
    bounds.max = {std::max(bounds.max.x, point.x), std::max(bounds.max.y, point.y),
                  std::max(bounds.max.z, point.z)};
}

void include_pick_box(Aabb& bounds, const Aabb& part, const Mat4& local) {
    for (int i = 0; i < 8; ++i) {
        const Vec3 corner{(i & 1) ? part.max.x : part.min.x, (i & 2) ? part.max.y : part.min.y,
                          (i & 4) ? part.max.z : part.min.z};
        include_pick_point(bounds, render::transform_point(local, corner));
    }
}

// Use the same positions and four weights as the GPU's skinned vertex shader.
void include_posed_vertices(Aabb& bounds, const render::RenderMesh& mesh, std::span<const Mat4> bones,
                            const Mat4& local) {
    for (const auto& vertex : mesh.skinned_vertices) {
        const auto& first = vertex.influence[0];
        Vec3 point{first.x, first.y, first.z};
        if (first.w > 0) {
            point = {};
            for (std::size_t i = 0; i < render::kMaxSkinInfluences; ++i) {
                const auto& weight = vertex.influence[i];
                if (weight.w > 0 && vertex.bones[i] < bones.size()) {
                    point = point + render::transform_point(bones[vertex.bones[i]], {weight.x, weight.y, weight.z}) *
                                        weight.w;
                }
            }
        }
        include_pick_point(bounds, render::transform_point(local, point));
    }
}

// A crash model can include debris far from the chassis. The enclosing box is only
// a broad phase. Test visible parts at the transforms used for the last drawn frame.
float vehicle_hit(const Scene& scene, const MapStream::PlacedObject* object, Vec3 origin, Vec3 direction,
                  float box_hit, float limit) {
    if (!object) return box_hit;
    bool has_mesh = false;
    float nearest = limit;
    for (const auto& part : object->parts) {
        if (!part.model || part.model->render.indices.empty()) continue;
        has_mesh = true;
        const auto instance = scene.instances.drawable(part.id);
        if (!instance) continue;
        Mat4 world;
        for (std::size_t row = 0; row < 3; ++row) {
            std::copy_n(instance->gpu.rows[row], 4, world.m[row].begin());
        }
        nearest = render::ray_mesh(origin, direction, part.model->render, world, nearest);
    }
    return has_mesh ? nearest : box_hit; // placeholders have no triangles
}

} // namespace

const SimView::PickBox* SimView::pick_box(sim::ObjectId id) const {
    const auto it = pick_boxes_.find(id.value);
    return it != pick_boxes_.end() ? &it->second : nullptr;
}

sim::ObjectId SimView::unit_hits(const Ray& ray, const sim::Snapshot& snapshot, const Scene& scene,
                                 const MapStream& stream, PickHits& hits) const {
    float nearest = 1e9f;
    sim::ObjectId unit;
    net::PersonHit people;
    for (const auto& o : snapshot.objects) {
        const bool can_select = selectable(&o);
        if ((o.flags & (sim::kHidden | sim::kInVehicle)) || (o.pose.bits & sim::kPoseStretcher) ||
            (selected_.empty() && !can_select)) {
            continue;
        }
        const PickBox* box = pick_box(o.id);
        if (!box) {
            continue;
        }
        // Selection gets a generous screen-space hit for one person. Orders still use
        // actual ray intersections, including objects behind the selection candidate.
        if (can_select && !people.multiple && !is_vehicle(o.id)) {
            const auto projected = ray.project_box(*box);
            if (projected && projected->bounds.contains(ray.cursor)) people.add(o.id);
        }
        constexpr float limit = 1e9f;
        float t = ray_shapes(ray.origin, ray.direction, std::span{&box->shape, 1},
                             box->position, box->rotation, limit);
        if (vehicle_mesh_picking_ && t < limit && is_vehicle(o.id)) {
            t = vehicle_hit(scene, stream.placed_object(o.id.value), ray.origin, ray.direction, t, limit);
        }
        if (t < nearest && can_select) { // snapshot order breaks ties by id
            nearest = t;
            unit = o.id;
        }
        if (t < limit && !selected_.empty()) {
            hits.emplace_back(t, o.id.value);
        }
    }
    return people.resolve(unit);
}

SimView::Aim SimView::aim_at(const Ray& ray, const sim::Snapshot& snapshot, const Scene& scene,
                             const MapStream& stream) const {
    Aim aim;
    PickHits hits;
    aim.unit = unit_hits(ray, snapshot, scene, stream, hits);
    const auto ground = ground_hit(ray);
    aim.has_ground = ground.has_value();
    aim.floor = ground.value_or(Vec3{});
    aim.point = aim.floor;
    if (selected_.empty()) {
        return aim;
    }
    stream.pick_scenery(ray.origin, ray.direction, hits);
    for (const sim::FireEmitter& e : snapshot.fire_emitters) {
        const sim::ObjectState* burning = e.object ? snapshot.find(e.object) : nullptr;
        if (!e.object || e.inside || hidden_objects_.contains(e.object.value) ||
            (burning && (burning->flags & (sim::kHidden | sim::kInVehicle)))) {
            continue;
        }
        const float radius = std::max(e.size, 60.0f);
        const Vec3 centre = e.position + Vec3{0, 0, radius};
        const Vec3 rel = centre - ray.origin;
        const float along = dot(rel, ray.direction);
        const Vec3 across = rel - ray.direction * along;
        const float depth = radius * radius - dot(across, across);
        if (along > 0 && depth > 0) {
            hits.emplace_back(std::max(0.0f, along - std::sqrt(depth)), e.object.value);
        }
    }
    std::sort(hits.begin(), hits.end());
    for (const auto& [distance, raw_id, door] : hits) {
        const sim::ObjectId id{raw_id};
        if (!aim.id) {
            aim.id = id;
            aim.door = door;
            aim.scenery = true; // resolve a contextual target, with ground as a fallback
            const auto* state = snapshot.find(id);
            aim.point = state ? state->position : ray.origin + ray.direction * distance;
        } else if (id != aim.id && std::find(aim.behind.begin(), aim.behind.end(), id) == aim.behind.end()) {
            aim.behind.push_back(id);
            if (aim.behind.size() == net::kMaxClickBehind) {
                break;
            }
        }
    }
    return aim;
}

bool SimView::pointer_matches(const Aim& aim) const {
    return pointer_request_.click.target == aim.id && pointer_request_.click.door == aim.door &&
           pointer_request_.click.behind == aim.behind &&
           pointer_request_.units == selected_ && pointer_request_.command == current_ &&
           pointer_request_.keys == keys_;
}

SimView::Hovered SimView::effective_hover(const Aim& aim, const sim::Snapshot& snapshot) const {
    const net::PointerHits hits{aim.unit, pointer_matches(aim) ? pointer_target_ : sim::kNoObject};
    const auto id = hits.highlight(!current_.empty() && current_left_click_);
    return {id, id && !snapshot.find(id), hits};
}

SimView::Hovered SimView::hovered(const Scene& scene, const MapStream& stream, float x, float y,
                                  std::uint32_t width, std::uint32_t height) const {
    const GameLink::View view = link_->view();
    if (!view.latest) {
        return {};
    }
    const Ray ray = ray_at(scene, x, y, width, height);
    const Aim aim = aim_at(ray, *view.latest, scene, stream);
    return effective_hover(aim, *view.latest);
}

bool SimView::selectable(const sim::ObjectState* o) const {
    if (!o || (o->flags & (sim::kHidden | sim::kNotSelectable | sim::kInVehicle | sim::kCarried)) != 0 ||
        (o->pose.bits & sim::kPoseStretcher)) {
        return false; // pick the carrier when the two people overlap
    }
    if (o->flags & (sim::kInjured | sim::kDead | sim::kPublicSelection))
        return true;
    if (!(o->flags & sim::kPlayerUnit))
        return false;
    if (!lan_)
        return true;
    const auto* unit = link_->client().object(o->id);
    return unit && link_->client().welcome().can_select_owner(unit->owner);
}

void SimView::pick(sim::ObjectId hit, const sim::Snapshot& snapshot, net::SelectClick mode, const Ray& ray,
                   const MapStream& stream, const net::SelectionRect* drag) {
    const net::SelectionRect screen{{0, 0}, {2 * ray.centre.x, 2 * ray.centre.y}};
    std::vector<net::SelectableUnit> units;
    for (const auto& o : snapshot.objects) {
        if (!drag && mode != net::SelectClick::SameType && o.id != hit) continue;
        if (!selectable(&o)) continue;
        const PickBox* box = pick_box(o.id);
        if (!box) continue;
        bool inside = false;
        if (drag || mode == net::SelectClick::SameType) {
            const auto origin = ray.project(box->position);
            inside = origin && (drag ? *drag : screen).contains(*origin);
            if (!inside && drag) {
                // Use the prototype's physics bounds for edge crossings. Models without
                // collision shapes fall back to their visible bounds.
                PickBox bounds = *box;
                const auto* placed = stream.placed_object(o.id.value);
                if (placed && placed->prototype && !placed->prototype->collision.empty()) {
                    Aabb local = kEmptyPickBounds;
                    for (const auto& shape : placed->prototype->collision) {
                        include_pick_box(local, {shape.half * -1, shape.half},
                                         render::affine(shape.rotation, shape.centre));
                    }
                    bounds.shape.centre = (local.min + local.max) * 0.5f;
                    bounds.shape.half = (local.max - local.min) * 0.5f;
                }
                const auto projected = ray.project_box(bounds);
                inside = projected && drag->touches_box(projected->corners);
            } else if (!inside) {
                const auto projected = ray.project_box(*box);
                inside = projected && screen.overlaps(projected->bounds);
            }
        }
        const UnitInfo* info = unit(o.id);
        units.push_back({o.id, info ? std::string_view{info->prototype} : std::string_view{}, inside,
                         is_vehicle(o.id), o.vehicle_type, o.equipment,
                         (o.flags & (sim::kInjured | sim::kDead)) != 0});
    }
    selected_ = drag ? net::drag_selection(selected_, mode == net::SelectClick::Toggle, units)
                     : net::click_selection(selected_, hit, mode, units);
    link_->watch(selected_.empty() ? sim::kNoObject : selected_.front());
}

void SimView::sync_camera(const sim::Snapshot& latest, double time,
                         const std::function<std::optional<Vec3>(std::uint32_t)>& where, Scene& scene) {
    auto& camera = scene.camera;
    // What a script asked for, over what the player did this frame.
    render::ScriptCameraScene shot;
    shot.time = time;
    shot.cutscene = latest.script_camera.cutscene; // this player's: the mission's can name another
    shot.object_position = where;
    shot.ground_height = [this](float x, float y) { return link_->ground_height(x, y); };
    camera_driver_.apply(camera, latest.script_camera, shot);
    inverted_wheel_ = latest.script_camera.inverted_wheel;
    const Vec3 forward = camera.forward();
    if (latest.camera_jump != camera_jumps_) {
        camera_jumps_ = latest.camera_jump;
        const Vec3 eye = latest.camera_jump_eye;
        // The same eye and direction: the target is where the view line meets the ground.
        float distance = camera.distance;
        if (forward.z < -0.05f) {
            float ground = link_->ground_height(eye.x, eye.y);
            for (int i = 0; i < 2; ++i) {
                distance = std::max((eye.z - ground) / -forward.z, 1.0f);
                ground = link_->ground_height(eye.x + forward.x * distance, eye.y + forward.y * distance);
            }
        }
        camera.distance = distance;
        camera.pivot = eye + forward * distance;
        camera_driver_.place(camera);
    }
    const Vec3 eye = camera.eye();
    const Vec3 up = camera.up();
    if (eye != told_eye_ || forward != told_forward_ || up != told_up_) {
        told_eye_ = eye;
        told_forward_ = forward;
        told_up_ = up;
        link_->command(sim::cmd::ReportCamera{eye, forward, up});
    }
}

void SimView::sync_selection(const sim::Snapshot& latest) {
    const auto in = [](const std::vector<sim::ObjectId>& v, sim::ObjectId id) {
        return std::find(v.begin(), v.end(), id) != v.end();
    };
    const std::vector<sim::ObjectId>& flagged = latest.selected; // the game's idea of my selection
    for (const sim::ObjectId id : flagged) {
        if (!in(script_selected_, id) && !in(selected_, id)) {
            selected_.push_back(id);
            link_->watch(selected_.front());
        }
    }
    for (const sim::ObjectId id : script_selected_) {
        if (!in(flagged, id)) {
            std::erase(selected_, id);
        }
    }
    script_selected_ = flagged;
    for (const sim::ObjectId id : selected_) {
        if (!in(told_selected_, id)) {
            link_->command(sim::cmd::SetSelected{id, true});
        }
    }
    for (const sim::ObjectId id : told_selected_) {
        if (!in(selected_, id)) {
            link_->command(sim::cmd::SetSelected{id, false});
        }
    }
    told_selected_ = selected_;
}

void SimView::order(const std::vector<sim::ObjectId>& units, const std::string& command, sim::ObjectId target,
                    Vec3 position, bool on_self, const Vec3* floor, const std::vector<sim::ObjectId>& behind,
                    std::int32_t door) {
    if (units.empty()) {
        return;
    }
    net::Order order;
    order.units = units;
    order.command = command;
    order.click = {target, position, floor != nullptr, floor ? *floor : position,
                   floor ? behind : std::vector<sim::ObjectId>{}, door};
    order.on_self = on_self;
    order.keys = keys_;
    link_->client().send(order);
}

void SimView::request_bar(double now) {
    if (bar_pending_) {
        return;
    }
    // Ctrl and Shift change what some scripts show (KH's debug commands, its alarm buttons).
    const bool changed = selected_ != bar_selection_ || keys_ != bar_keys_;
    if (!changed && bar_requested_ >= 0 && now - bar_requested_ < 0.3) {
        return;
    }
    bar_selection_ = selected_;
    bar_keys_ = keys_;
    bar_requested_ = now;
    bar_pending_ = true;
    link_->client().send(net::RequestCommandBar{selected_, keys_});
}

void SimView::press_command(const sim::CommandButton& button) {
    if (!link_ || !button.enabled || selected_.empty()) {
        return;
    }
    if (button.self_execute) { // runs on the units at once (EmptyCar, LightOn, GoHome)
        order(selected_, button.name, sim::kNoObject, {}, true);
        return;
    }
    if (sim::same_command_name(current_, button.name)) {
        drop_current_command();
        return;
    }
    current_ = button.name;
    current_left_click_ = button.left_click;
    clear_targets(); // those of another command
    target_since_ = clock_seconds();
    link_->client().send(net::PickCommand{button.name});
    // The units themselves are offered first (docs/legacy/scripts.md "Pressing a button"): a
    // command whose CheckTarget takes its own unit runs now, and the server's OrderDone drops it
    // again (BFERF's VCmdAlarm, KH's GetFirehose); any other stays picked for a target click.
    order(selected_, button.name, sim::kNoObject, {}, true);
}

void SimView::drop_current_command() {
    if (current_.empty()) {
        return;
    }
    current_.clear();
    current_left_click_ = false;
    clear_targets();
    link_->client().send(net::PickCommand{});
}

void SimView::clear_targets() {
    targets_.clear();
    target_parts_.clear();
    target_pacer_.reset();
}

void SimView::request_targets(const Scene& scene, std::uint32_t width, std::uint32_t height, double now) {
    if (!highlight_on_ || current_.empty() || selected_.empty()) {
        if (!targets_.empty() || target_pacer_.pending()) {
            clear_targets();
        }
        return;
    }
    // Where the view looks: around the camera's pivot, as far as the corners of the screen reach on
    // the pivot's level (a corner above the horizon: as far as a request may reach).
    const Vec3 centre = scene.camera.pivot;
    float radius = 0;
    const float corners[4][2] = {{0, 0},
                                 {static_cast<float>(width), 0},
                                 {0, static_cast<float>(height)},
                                 {static_cast<float>(width), static_cast<float>(height)}};
    for (const auto& corner : corners) {
        const Ray r = ray_at(scene, corner[0], corner[1], width, height);
        if (r.direction.z > -1e-3f) {
            radius = net::kMaxTargetRadius;
            break;
        }
        const float t = (centre.z - r.origin.z) / r.direction.z;
        const float dx = r.origin.x + r.direction.x * t - centre.x;
        const float dy = r.origin.y + r.direction.y * t - centre.y;
        radius = std::max(radius, std::sqrt(dx * dx + dy * dy));
    }
    radius = std::clamp(radius, 1000.0f, net::kMaxTargetRadius);
    if (const auto serial = target_pacer_.due(now, current_, selected_, centre, radius)) {
        link_->client().send(net::RequestTargets{*serial, selected_, current_, centre, radius, keys_});
    }
}

void SimView::gather_target_parts(const MapStream& stream) {
    target_parts_.clear();
    if (!highlight_on_ || targets_.empty()) {
        return;
    }
    // A few hundred targets at most against the placed objects: one pass, no allocation once grown.
    for (const auto& o : stream.placed_objects()) {
        if (o.map_id != 0 && std::binary_search(targets_.begin(), targets_.end(), sim::ObjectId{o.map_id})) {
            for (const auto& part : o.parts) {
                target_parts_.push_back(part.id);
            }
        }
    }
}

const render::TargetHighlightFrame* SimView::target_frame(const Scene& scene, float aspect, float strength) {
    if (!highlight_on_ || current_.empty() || target_parts_.empty()) {
        return nullptr;
    }
    const Mat4 view_projection = scene.camera.projection(aspect) * scene.camera.view();
    return target_highlight_.build(scene.instances, target_parts_, render::frustum_from(view_projection),
                                   clock_seconds() - target_since_, strength);
}

void SimView::request_pointer(sim::ObjectId target, Vec3 position, double now, const Vec3* floor,
                              const std::vector<sim::ObjectId>& behind, std::int32_t door) {
    if (selected_.empty()) {
        pointer_ = {};
        pointer_target_ = {};
        pointer_requested_ = -1;
        return;
    }
    if (pointer_pending_) {
        return;
    }
    Aim aim{target, floor != nullptr, position, floor ? *floor : position, behind};
    aim.door = door;
    if (pointer_matches(aim)) {
        if (now - pointer_requested_ < 0.15) return;
    } else {
        pointer_target_ = {};
    }
    pointer_requested_ = now;
    pointer_pending_ = true;
    auto& request = pointer_request_;
    request.units = selected_;
    request.command = current_;
    request.click = {target, position, floor != nullptr, floor ? *floor : position,
                     floor ? behind : std::vector<sim::ObjectId>{}, door};
    request.keys = keys_;
    link_->client().send(request);
}

const sim::NavigatorState& SimView::navigator() const {
    static const sim::NavigatorState kDefault;
    return link_ ? link_->client().navigator() : kDefault;
}

void SimView::finish_screen(std::uint32_t request) {
    if (!link_ || request == 0) return;
    reported_.finished_screen = request;
    link_->client().send(reported_);
}

void SimView::report_navigator(net::NavigatorReport report) {
    report.finished_screen = reported_.finished_screen;
    if (!link_ || (reported_any_ && reported_ == report)) return;
    reported_any_ = true;
    reported_ = report;
    link_->client().send(report);
}

void SimView::request_object_directory(bool force) {
    if (!link_ || (!force && directory_loaded_)) {
        return;
    }
    directory_loaded_ = true;
    const auto view = link_->view();
    directory_.clear();
    directory_.reserve(link_->client().objects().size());
    for (const net::WorldObject& o : link_->client().objects()) {
        std::uint32_t flags = o.flags;
        if (const sim::ObjectState* state = o.moves && view.latest ? view.latest->find(o.id) : nullptr) {
            flags = state->flags;
        }
        directory_.push_back({o.id, o.kind, o.name, o.prototype, flags});
    }
}

void SimView::request_selection_details(double now) {
    if (!link_ || !link_->client().host()) {
        return;
    }
    if (selected_ == details_selection_ && (selected_.empty() || now - details_requested_ < 0.2)) {
        return;
    }
    details_selection_ = selected_;
    details_requested_ = now;
    link_->client().send(net::RequestDetails{selected_});
}

const std::vector<SimView::ObjectDetails>& SimView::selection_details() const {
    static const std::vector<ObjectDetails> kNone;
    // Nothing selected: the last answer is of an earlier selection.
    return link_ && !selected_.empty() ? link_->client().details() : kNone;
}

bool SimView::call_unit(const std::string& id, model::Service service, std::int32_t price, bool free,
                        const std::vector<std::string>* crew) {
    if (!link_ || id.empty()) {
        return false;
    }
    if (const auto view = link_->view(); view.latest && view.latest->money < price) {
        return false; // the button refuses at once; the server checks again
    }
    last_called_ = id;
    net::CallUnit call;
    call.unit = id;
    call.service = static_cast<std::uint8_t>(service);
    call.free = free;
    if (crew) {
        call.crew_chosen = true;
        call.crew = *crew;
    }
    link_->client().send(call);
    return true;
}

void SimView::dispatch_at(Vec3 target) {
    if (!pending_call_ || !link_) return;
    dispatch_point_ = target;
    dispatch_marker_until_ = 0;
    dispatch_prototype_.clear();
    for (const auto& u : callable_) {
        if (u.id == pending_call_->id) dispatch_prototype_ = model::unit_prototype_key(u.prototype);
    }
    dispatch_wait_until_ = clock_seconds() + 2;
    last_called_ = pending_call_->id;
    for (int n = 0; n < pending_call_->count; ++n) { // the server checks the money of each
        net::CallUnit call;
        call.unit = pending_call_->id;
        call.service = static_cast<std::uint8_t>(pending_call_->service);
        call.to_target = true;
        call.target = target;
        if (pending_call_->crew) {
            call.crew_chosen = true;
            call.crew = *pending_call_->crew;
        }
        link_->client().send(call);
    }
    pending_call_.reset();
}

bool SimView::call_unit_to_target(const std::string& id, model::Service service, std::int32_t price, int count,
                                  const std::vector<std::string>* crew) {
    if (!link_ || id.empty()) {
        return false;
    }
    if (const auto view = link_->view(); view.latest && view.latest->money < price) {
        return false;
    }
    drop_current_command(); // the next click is the target, not an order
    pending_call_ = PendingCall{id, service, price, std::max(1, count), {}};
    if (crew) {
        pending_call_->crew = *crew;
    }
    return true;
}

void SimView::trade_unit(const std::string& id, bool sell) {
    if (!link_ || id.empty()) {
        return;
    }
    if (sell) {
        link_->client().command(sim::cmd::SellUnit{id});
    } else {
        link_->client().command(sim::cmd::BuyUnit{id});
    }
}

// Units made and removed since the last frame: traffic, and what scripts and players create.
void SimView::sync_spawned(const sim::Snapshot& latest, MapStream& stream, Scene& scene) {
    if (&shown_spawned_.read() == &latest.spawned.read()) {
        return;
    }
    // Both snapshots are sorted by ID. Retire old slots before creating replacements.
    auto next = latest.spawned.begin();
    for (const auto& old : shown_spawned_) {
        while (next != latest.spawned.end() && next->id < old.id) {
            ++next;
        }
        if (next == latest.spawned.end() || next->id != old.id || next->prototype != old.prototype) {
            stream.despawn(old.id.value, scene);
        }
    }
    auto old = shown_spawned_.begin();
    for (const auto& t : latest.spawned) {
        while (old != shown_spawned_.end() && old->id < t.id) {
            ++old;
        }
        if (old != shown_spawned_.end() && old->id == t.id && old->prototype == t.prototype) {
            continue;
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
    shown_spawned_ = latest.spawned;
}

void SimView::script_keys(drivers::InputFrame& input) {
    if (!link_) {
        return;
    }
    const auto view = link_->view();
    if (!view.latest || !view.latest->script_ui || view.latest->script_ui->keys.empty()) {
        return;
    }
    using K = drivers::Key;
    const std::uint8_t held = static_cast<std::uint8_t>(
        (input.is_held(K::Ctrl) || input.is_held(K::Cmd) ? model::kChordCtrl : 0) |
        (input.is_held(K::LAlt) || input.is_held(K::RAlt) ? model::kChordAlt : 0) |
        (input.is_held(K::Shift) ? model::kChordShift : 0));
    for (const model::KeyBinding& binding : view.latest->script_ui->keys) {
        const auto chord = model::parse_key_chord(binding.key);
        if (!chord || chord->modifiers != held) {
            continue;
        }
        // Without Ctrl or Alt the player's own key map comes first.
        if (!(held & (model::kChordCtrl | model::kChordAlt)) &&
            !model::control_does_nothing(bindings_[chord->key])) {
            continue;
        }
        const auto k = static_cast<std::size_t>(chord->key);
        if (input.pressed[k]) {
            link_->command(sim::cmd::KeyPress{binding.action});
            script_actions_.push_back(binding.action);
        }
        input.pressed[k] = input.held[k] = false;
    }
}

void SimView::shortcuts(const drivers::InputFrame& input, const sim::Snapshot& latest, Scene& scene) {
    using C = model::Control;
    const auto pressed = [&](C c) { return input.controls.was_pressed(c); };
    if (latest.game_speed > 0) resume_speed_ = latest.game_speed;
    if (pressed(C::SwitchPause)) {
        link_->command(sim::cmd::SetGameSpeed{latest.game_speed > 0 ? 0.f : resume_speed_});
    }
    if (pressed(C::SpeedOne)) link_->command(sim::cmd::SetGameSpeed{1});
    if (pressed(C::SpeedTwo)) link_->command(sim::cmd::SetGameSpeed{2});
    if (pressed(C::SpeedThree)) link_->command(sim::cmd::SetGameSpeed{4});
    for (int i = 0; i < 6; ++i) {
        if (!pressed(static_cast<C>(static_cast<int>(C::GroupOne) + i))) continue;
        if (input.is_held(drivers::Key::Ctrl) || input.is_held(drivers::Key::Cmd)) {
            link_->command(sim::cmd::SetGroup{i + 1, selected_});
        } else {
            set_selection(latest.groups[static_cast<std::size_t>(i)]);
            link_->watch(selected_.empty() ? sim::kNoObject : selected_.front());
        }
    }
    if (pressed(C::Entry)) {
        scene.focus_ground(entry_.x, entry_.y);
        auto report = reported_;
        report.jump_to_entry = true;
        link_->client().send(report);
    }
    if (pressed(C::CenterCamZ)) scene.camera.look_along(scene.camera.yaw(), start_pitch_);
    const bool idle = pressed(C::JumpToIdleSquad);
    if (idle || pressed(C::JumpToSquad)) {
        const auto current = selected_.empty() ? sim::kNoObject : selected_.front();
        const sim::ObjectState* first = nullptr;
        const sim::ObjectState* next = nullptr;
        for (const auto& unit : latest.objects) {
            if (!(unit.flags & sim::kPlayerUnit) || (unit.flags & (sim::kInjured | sim::kDead)) ||
                (idle && (unit.flags & sim::kBusy)) || !selectable(&unit)) continue;
            if (!first || unit.id.value < first->id.value) first = &unit;
            if (unit.id.value > current.value && (!next || unit.id.value < next->id.value)) next = &unit;
        }
        if (!next) next = first;
        if (next) {
            set_selection({next->id});
            link_->watch(next->id);
            scene.focus_ground(next->position.x, next->position.y);
        }
    }
    if (pressed(C::SendHome)) order(selected_, "GoHome", sim::kNoObject, {}, true);
    if (pressed(C::OnVoice) || pressed(C::Chat) || pressed(C::SaveGame) || pressed(C::LoadGame) ||
        pressed(C::Kill) || pressed(C::OnKey7) || pressed(C::OnKey8) || pressed(C::OnKey9) ||
        pressed(C::OnKey0)) {
        std::fprintf(stderr, "controls: this action is not implemented yet\n");
    }
}

void SimView::frame(const drivers::InputFrame& in, MapStream& stream, Scene& scene,
                    drivers::Renderer& renderer, std::uint32_t width, std::uint32_t height) {
    if (!link_) {
        return;
    }
    take_in();
    const auto view = link_->view();
    if (!view.latest) {
        return;
    }
    const sim::Snapshot& latest = *view.latest;
    const sim::Snapshot& previous = view.previous ? *view.previous : latest;
    // The keys command scripts read, sent with orders and pointer questions.
    keys_ = static_cast<std::uint8_t>((in.is_held(drivers::Key::LShift) ? net::kLeftShift : 0) |
                                      (in.is_held(drivers::Key::RShift) ? net::kRightShift : 0) |
                                      (in.is_held(drivers::Key::LCtrl) ? net::kLeftCtrl : 0) |
                                      (in.is_held(drivers::Key::RCtrl) ? net::kRightCtrl : 0));

    // What scripts wrote, also on stderr (the HUD shows it too).
    for (const sim::TextMessage& m : latest.messages) {
        if (m.seq > messages_shown_) {
            messages_shown_ = m.seq;
            std::fprintf(stderr, "%s: %s\n",
                         m.kind == sim::MessageKind::HintWindow   ? "hint"
                         : m.kind == sim::MessageKind::Supervisor ? "supervisor"
                                                                  : "ticker",
                         m.text.c_str());
        }
    }

    if (squad_pending_) {
        squad_pending_ = false;
        link_->client().send(
            net::SpawnSquad{scene.camera.pivot, (lights_.forced_groups & kForcedSearch) != 0, hose_demo_, fight_demo_,
                            fight_cop_});
    }
    // What orders did to the selection and the picked command.
    bool drop = false;
    for (const net::OrderDone& done : link_->client().take_order_results()) {
        for (const sim::ObjectId id : done.deselect) {
            std::erase(selected_, id);
        }
        if (!done.activate.empty() && done.selection == selected_ &&
            (current_.empty() || sim::same_command_name(current_, "MoveTo") ||
             sim::same_command_name(current_, "FlyTo"))) {
            current_ = done.activate;
            current_left_click_ = done.left_click;
            clear_targets();
            target_since_ = clock_seconds();
            link_->client().send(net::PickCommand{current_});
            drop = false;
        }
        drop = drop || done.drop_current;
        // The order may change the bar (equipment taken, lights on): ask again. Never back
        // to an earlier number: the HUD would take the next new bar for the one it has.
        ++bar_.serial;
        bar_requested_ = -1;
    }
    shortcuts(in, view.newest ? *view.newest : latest, scene);
    sync_selection(view.newest ? *view.newest : latest); // the player's own choice waits for nothing
    if (drop || selected_.empty()) {
        drop_current_command();
    }
    const double now =
        std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const Ray ray = ray_at(scene, in.mouse_x, in.mouse_y, width, height);
    const Aim aim = aim_at(ray, latest, scene, stream);
    const sim::ObjectId hovered = aim.id;
    const sim::ObjectId unit_hovered = aim.unit;
    const Vec3* floor = aim.scenery ? &aim.floor : nullptr;
    hovered_ = pointer_over_world_ && !pending_call_ ? effective_hover(aim, latest).id : sim::ObjectId{};
    const std::optional<Vec3> ground = aim.has_ground ? std::optional{aim.floor} : std::nullopt;
    const Vec3 point = aim.point;
    const bool targeting = pending_call_.has_value();
    const net::SelectClick mode =
        in.is_held(drivers::Key::Ctrl) || in.is_held(drivers::Key::Cmd) ? net::SelectClick::Toggle
        : in.is_held(drivers::Key::Shift)                                ? net::SelectClick::SameType
                                                                         : net::SelectClick::Plain;
    // The HUD filters button presses. Losing the pointer to a panel cancels the gesture
    // instead of treating the filtered button state as a release over the map.
    selection_rect_.reset();
    if (targeting || !pointer_over_world_ || in.debug_ui_mouse || in.was_pressed(drivers::Key::Escape)) {
        selection_start_.reset();
    } else if (in.left_pressed) {
        selection_start_ = Vec2{in.left_down_x, in.left_down_y};
    }
    if (selection_start_) {
        const auto rect = net::SelectionRect::between(*selection_start_, ray.cursor);
        if (rect.is_drag(in.click_slop)) selection_rect_ = rect;
        if (!in.left_button) selection_start_.reset();
    }
    if (selection_rect_) {
        if (!in.left_button) {
            pick({}, latest, mode, ray, stream, &*selection_rect_);
            selection_rect_.reset();
        }
    } else if (targeting) {
        if (in.was_pressed(drivers::Key::Escape)) {
            pending_call_.reset();
        } else if (pointer_over_world_ && !in.debug_ui_mouse && in.right_clicked && ground) {
            dispatch_at(*ground);
        }
    } else if (in.left_double_clicked && unit_hovered && selectable(latest.find(unit_hovered))) {
        // A double-click uses the first eligible double-clickable command.
        selected_ = {unit_hovered};
        order(selected_, "", unit_hovered, latest.find(unit_hovered)->position, true);
    } else if (in.left_clicked) {
        if (!current_.empty() && current_left_click_ && (hovered || ground)) {
            order(selected_, current_, hovered, point, false, floor, aim.behind, aim.door);
        } else {
            pick(unit_hovered, latest, mode, ray, stream);
        }
    }
    if (!targeting && in.right_clicked && !selected_.empty() && (hovered || ground)) {
        order(selected_, current_, hovered, point, false, floor, aim.behind, aim.door);
    }
    if (in.was_pressed(drivers::Key::Escape)) {
        drop_current_command();
    }
    request_bar(now);
    request_targets(scene, width, height, now);
    if (!targeting && pointer_over_world_ && (hovered || ground)) {
        request_pointer(hovered, point, now, floor, aim.behind, aim.door);
    }
    if (in.was_pressed(drivers::Key::G)) {
        show_roads(scene, !overlay_);
    }
    toggle_lights(in, latest);
    fire_debug_.handle_input(in, ray.origin, ray.direction, ground, latest, *link_);
    fire_debug_.update(renderer, scene, latest);
    sync_spawned(latest, stream, scene);
    sync_camera(
        latest, previous.time + (latest.time - previous.time) * view.alpha,
        [&](std::uint32_t id) -> std::optional<Vec3> {
            const sim::ObjectState* b = latest.find(sim::ObjectId{id});
            if (!b) {
                return std::nullopt;
            }
            const sim::ObjectState* a = previous.find(sim::ObjectId{id});
            if (!a) {
                return b->position;
            }
            const float t = static_cast<float>(view.alpha);
            return Vec3{a->position.x + (b->position.x - a->position.x) * t,
                        a->position.y + (b->position.y - a->position.y) * t,
                        a->position.z + (b->position.z - a->position.z) * t};
        },
        scene);
    // The camera height a script allows (the eye's height over the point it looks at).
    if (const float rise = std::sin(scene.camera.pitch()); rise > 0.05f) {
        if (latest.camera_max_z) {
            scene.camera.distance = std::min(scene.camera.distance, *latest.camera_max_z / rise);
        }
        if (latest.camera_min_z) {
            scene.camera.distance = std::max(scene.camera.distance, *latest.camera_min_z / rise);
        }
    }
    stream.pump(scene, 2); // places spawned objects whose prototype has loaded

    // Move the placed vehicles and persons to their interpolated states.
    // Legs and action clocks advance with the positions, including time scaling, pause and stalls.
    light_time_ = previous.time + (latest.time - previous.time) * view.alpha;
    const double now_ms = light_time_ * 1000.0;
    const double anim_dt_ms = anim_clock_ms_ < 0 ? 0 : std::max(0.0, now_ms - anim_clock_ms_);
    anim_clock_ms_ = now_ms;
    cut_.frustum = render::frustum_from(render::operator*(
        scene.camera.projection(static_cast<float>(width) / static_cast<float>(std::max(height, 1u))),
        scene.camera.view()));
    cut_.eye = scene.camera.eye();
    cut_.focal = 0.5f * static_cast<float>(height) / std::tan(scene.camera.lens_fov() / 2);
    const std::uint64_t pick_interval = latest.tick / 4;
    std::erase_if(pick_boxes_, [&](const auto& entry) {
        return !latest.find(sim::ObjectId{entry.first});
    });
    const auto& placed = stream.placed_objects();
    for (const auto raw : animated_scenery_) {
        const sim::ObjectId id{raw};
        const auto* b = latest.find(id);
        if (!b) continue; // the delayed picture has yet to reach the change
        scenery_visibility(raw, (b->flags & sim::kHidden) != 0, (b->flags & sim::kRoofOff) != 0);
        Vec3 position = b->position;
        Mat3 rotation = b->rotation;
        if (const auto* a = previous.find(id)) {
            sim::interpolate(*a, *b, view.alpha, position, rotation);
        }
        stream.move_scenery(scene, raw, render::affine(rotation, position));
    }
    fire_.apply_damage(latest, stream, scene);
    apply_hidden(stream, scene);
    for (const auto& states : latest.child_states) {
        // Out of view, nothing is animated: these poses follow from the clock alone, so whatever comes
        // into view is right at once.
        const auto sphere = stream.object_sphere(scene, states.id.value);
        const bool seen =
            !sphere || cut_.pixels({sphere->x, sphere->y, sphere->z}, sphere->w, kShadowReach) > 0;
        if (states.started >= 0 && seen) {
            double elapsed = states.offset;
            if (states.playing) elapsed += std::max(0.0, light_time_ - states.started);
            stream.pose_object(renderer, scene, states.id.value, states.animation, elapsed);
        }
        // Stationary racks and pallets have no mover to apply SetChildEnabled below.
        if (!states.on.empty() || !states.off.empty()) {
            stream.switch_scenery_children(scene, states.id.value, states.on, states.off);
        }
        for (const auto& door : states.doors) {
            if (!seen)
                break;
            if (!door.attachment.starts_with("house:")) continue;
            stream.pose_door(scene, states.id.value, door.attachment, door.pose(light_time_));
        }
    }
    // Slush follows the weather grids' rectangle; made again when the map (and so the grid) changes.
    const sim::WeatherGrids* grids = latest.weather_grids.get();
    // A dry snapshot still carries a full array of zeroes. Check once per grid update.
    if (slush_on_ && snow_override_ < 0 && grids != track_grid_.get()) {
        track_grid_ = latest.weather_grids;
        grid_has_snow_ = grids && std::ranges::any_of(grids->snow, [](auto amount) { return amount > 0; });
    }
    const bool snow_lies = slush_on_ && grids && !grids->empty() &&
                           (snow_override_ > 0 || (snow_override_ < 0 && grid_has_snow_));
    if (snow_lies) {
        const float sx = grids->cell * static_cast<float>(grids->width);
        const float sy = grids->cell * static_cast<float>(grids->height);
        if (!slush_.matches(grids->origin_x, grids->origin_y, sx, sy)) {
            slush_.init(grids->origin_x, grids->origin_y, sx, sy);
        }
    }
    const float frame_dt = static_cast<float>(anim_dt_ms / 1000.0);
    // The lights of what is drawn: the simulation's switches, on its clock.
    lights_.begin(*loader_, scene.camera,
                  static_cast<float>(width) / static_cast<float>(std::max(height, 1u)), height, light_time_,
                  anim_dt_ms / 1000.0, latest.night);
    selected_setups_.clear();
    if (latest.tick > 0) {
        scene.day_seconds = latest.time_of_day; // the scene's light follows the simulation's clock
    }
    const auto add_lights = [&](const MapStream::PlacedObject& o, const Mat4& world) {
        if (!o.prototype) {
            return;
        }
        render::LightSwitches switches;
        const sim::ObjectId id{o.map_id};
        const auto it = std::lower_bound(
            latest.lights.begin(), latest.lights.end(), id,
            [](const sim::ObjectLights& l, sim::ObjectId v) { return l.id.value < v.value; });
        if (it != latest.lights.end() && it->id == id) {
            switches = {it->groups, it->since, it->disabled};
            switches.on_groups = it->on_groups;
            switches.beacon_controls = it->beacons;
            switches.sync = it->sync;
        }
        std::vector<std::string> enabled_atts, disabled_atts;
        const auto cit = std::lower_bound(
            latest.child_states.begin(), latest.child_states.end(), id,
            [](const sim::ChildStates& c, sim::ObjectId v) { return c.id.value < v.value; });
        if (cit != latest.child_states.end() && cit->id == id && (!cit->on.empty() || !cit->off.empty())) {
            const auto toggled = [&](std::int32_t child, const std::string& attachment) {
                if (std::find(cit->on.begin(), cit->on.end(), child) != cit->on.end()) {
                    enabled_atts.push_back(attachment);
                }
                if (std::find(cit->off.begin(), cit->off.end(), child) != cit->off.end()) {
                    disabled_atts.push_back(attachment);
                }
            };
            for (const auto& part : o.prototype->parts) {
                if (part.child >= 0 && !part.attachment.empty()) {
                    toggled(static_cast<std::int32_t>(part.child), part.attachment);
                }
            }
            // A child with lamps and no model has no part to carry its ID: found by name.
            for (const auto& lamps : o.prototype->lights) {
                const bool drawn = std::any_of(o.prototype->parts.begin(), o.prototype->parts.end(),
                                               [&](const auto& part) { return part.attachment == lamps.attachment; });
                if (lamps.attachment.empty() || drawn) {
                    continue;
                }
                for (const auto& [name, child] : child_ids(o.prototype->path)) {
                    if (name == lamps.attachment) {
                        toggled(child, lamps.attachment);
                        break;
                    }
                }
            }
        }
        // Lamps on a part taken off the vehicle are out.
        if (!latest.vehicle_parts.empty()) {
            const auto gone = std::ranges::lower_bound(latest.vehicle_parts, id, {}, &sim::VehicleParts::id);
            if (gone != latest.vehicle_parts.end() && gone->id == id) {
                const std::size_t count = std::min(o.parts.size(), o.prototype->parts.size());
                for (const sim::RemovedPart& removed : gone->parts) {
                    for (std::size_t p = 0; p < count; ++p) {
                        const auto& part = o.prototype->parts[p];
                        if (!part.attachment.empty() && is_removed(removed, o.parts[p], part)) {
                            disabled_atts.push_back(part.attachment);
                        }
                    }
                }
            }
        }
        switches.enabled_attachments = enabled_atts;
        switches.disabled_attachments = disabled_atts;
        switches.object = id.value;
        switches.burn_state = static_cast<std::uint8_t>(1u << o.burnt);
        if (o.prototype->light_setup && std::find(selected_.begin(), selected_.end(), id) != selected_.end()) {
            selected_setups_.emplace_back(id, o.prototype->light_setup.get());
        }
        lights_.add(*o.prototype, world, switches, !o.mover);
    };
    if (lamps_dirty_) {
        hidden_lamps_.assign(hidden_objects_.begin(), hidden_objects_.end());
        std::sort(hidden_lamps_.begin(), hidden_lamps_.end());
        lamps_dirty_ = false;
    }
    searchlights_.clear();
    for (std::size_t i = 0; i < placed.size(); ++i) {
        const sim::ObjectId id{placed[i].map_id};
        if (!placed[i].mover) {
            // A named object (a traffic light, a lamp): its lights where the map put it.
            if (placed[i].map_id != 0 && !hidden_objects_.contains(placed[i].map_id)) {
                add_lights(placed[i], placed[i].world);
            }
            continue;
        }
        const sim::ObjectState* b = latest.find(id);
        // A casualty on a paramedic team's stretcher is not drawn: the team's <name>injured model
        // has a patient of its own on the stretcher (docs/legacy/animations.md "Paramedic team").
        if (!b || (b->flags & (sim::kHidden | sim::kInVehicle)) || (b->pose.bits & sim::kPoseStretcher)) {
            for (const auto& part : placed[i].parts) {
                scene.instances.set_transform(part.id, kHidden);
            }
            wheels_.erase(id.value);
            pick_boxes_.erase(id.value);
            continue;
        }
        const sim::ObjectState* a = previous.find(id);
        Vec3 position = b->position;
        Mat3 rotation = b->rotation;
        if (a && !(a->flags & sim::kHidden)) {
            sim::interpolate(*a, *b, view.alpha, position, rotation);
        }
        Mat4 world = render::affine(rotation, position);
        PersonContext person;
        person.speed = b->speed;
        if (!is_vehicle(id)) {
            world = place_held(id, *b, latest, previous, view.alpha, world, frame_dt, person.speed);
            // Aiming: the upper body turns toward the target (the sim turns the whole body when it stands).
            if ((b->pose.bits & sim::kPoseAimAt) && b->pose.other) {
                if (const sim::ObjectState* t = latest.find(b->pose.other)) {
                    const float dx = t->position.x - world.m[0][3], dy = t->position.y - world.m[1][3];
                    if (dx * dx + dy * dy > 1) {
                        const float facing = std::atan2(world.m[1][0], world.m[0][0]);
                        float yaw = std::atan2(dy, dx) - facing;
                        yaw = std::remainder(yaw, 2 * std::numbers::pi_v<float>);
                        person.aim_yaw = std::clamp(yaw, -1.6f, 1.6f); // the hips do the rest
                    }
                }
            }
        }
        if (!is_vehicle(id) && !latest.scene_actors.empty()) {
            person.acting = scene_actor(latest, previous, id, light_time_);
            person.time = light_time_;
        }
        const float seen_px = cut_.pixels({world.m[0][3], world.m[1][3], world.m[2][3]},
                                          is_vehicle(id) ? kVehicleRadius : kPersonRadius, kShadowReach);
        // Wheels roll by the distance driven and steer by how sharply the vehicle turns, where it shows.
        const WheelState* wheel_state = nullptr;
        std::optional<Mat4> track_from;
        if (is_vehicle(id) && seen_px < kWheelPixels) {
            wheels_.erase(id.value);
        } else if (is_vehicle(id)) {
            float steer_x = 0, fixed_x = 0;
            int steer_n = 0, fixed_n = 0;
            for (const auto& part : placed[i].parts) {
                if (part.wheel) {
                    (part.steers ? steer_x : fixed_x) += part.hub.x;
                    ++(part.steers ? steer_n : fixed_n);
                }
            }
            if (steer_n + fixed_n > 0) {
                WheelState& w = wheels_[id.value];
                const Vec3 fwd{world.m[0][0], world.m[1][0], world.m[2][0]};
                const float yaw = std::atan2(fwd.y, fwd.x);
                if (w.seen) {
                    const Vec3 d = position - w.position;
                    const float ds = d.x * fwd.x + d.y * fwd.y + d.z * fwd.z;
                    if (std::abs(ds) < 1000) { // else placed somewhere else: no roll
                        w.rolled += ds;
                        const float base = steer_n > 0 && fixed_n > 0
                                               ? std::abs(steer_x / static_cast<float>(steer_n) -
                                                          fixed_x / static_cast<float>(fixed_n))
                                               : 0.0f;
                        if (std::abs(ds) > 0.05f && base > 1) {
                            const float bend = std::remainder(yaw - w.yaw, 2 * std::numbers::pi_v<float>) / ds;
                            const float want = std::clamp(bend, -1.0f / base, 1.0f / base); // ~45 degrees
                            w.bend += (want - w.bend) * std::min(1.0f, 8 * frame_dt);
                        }
                        w.base = base;
                    }
                }
                const bool on_snow = snow_lies && !(b->flags & sim::kAirborne) &&
                                     (snow_override_ > 0 || grids->snow_at(position.x, position.y) > 0);
                if (on_snow && w.on_snow && frame_dt > 0 &&
                    (position.x != w.position.x || position.y != w.position.y)) {
                    track_from = w.last_world;
                }
                w.on_snow = on_snow;
                if (on_snow) w.last_world = world;
                w.position = position;
                w.yaw = yaw;
                w.seen = true;
                wheel_state = &w;
            }
        }
        float roof_snow = 0;
        if (is_vehicle(id)) {
            // Snow on the roof (the simulation's value, replicated); tracks where it drives in snow.
            float roof = 0.0f;
            if (vehicle_snow_on_) {
                const auto at = std::lower_bound(
                    latest.vehicle_snow.begin(), latest.vehicle_snow.end(), id,
                    [](const sim::VehicleSnow& v, sim::ObjectId k) { return v.id.value < k.value; });
                if (at != latest.vehicle_snow.end() && at->id == id) {
                    roof = static_cast<float>(at->amount) / 255.0f;
                }
            }
            roof_snow = roof;
            for (const auto& part : placed[i].parts) {
                scene.instances.set_snow(part.id, roof);
            }
        }
        // Children a script switched on or off (BFERF's signs on an ambulance).
        const auto switched = std::lower_bound(
            latest.child_states.begin(), latest.child_states.end(), id,
            [](const sim::ChildStates& c, sim::ObjectId v) { return c.id.value < v.value; });
        const sim::ChildStates* children =
            switched != latest.child_states.end() && switched->id == id ? &*switched : nullptr;
        // Interpolate the accepted actuator phases on the vehicle timeline.
        // On a fresh snapshot there may be no earlier rig to blend from.
        const sim::ChildStates* earlier = nullptr;
        if (children && !children->joints.empty()) {
            const auto prior = std::ranges::lower_bound(previous.child_states, id, {}, &sim::ChildStates::id);
            if (prior != previous.child_states.end() && prior->id == id && !prior->joints.empty())
                earlier = &*prior;
            world.m[2][3] += earlier ? std::lerp(earlier->lift, children->lift, view.alpha) : children->lift;
        }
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
        auto [pick, new_box] = pick_boxes_.try_emplace(id.value);
        PickBox& box = pick->second;
        const bool update_box = new_box || box.interval != pick_interval;
        Aabb bounds = kEmptyPickBounds;
        box.position = {world.m[0][3], world.m[1][3], world.m[2][3]};
        for (std::size_t row = 0; row < 3; ++row) {
            for (std::size_t col = 0; col < 3; ++col) {
                box.rotation.m[row][col] = world.m[row][col];
            }
        }
        // Bent bodywork; at the blow itself, the dent waits until the cars are drawn touching.
        dents_.clear();
        if (is_vehicle(id)) {
            const auto& bent = view.alpha < 0.5f ? previous.vehicle_dents : latest.vehicle_dents;
            const auto of = std::ranges::lower_bound(bent, id, {}, &sim::VehicleDents::id);
            if (of != bent.end() && of->id == id) {
                for (const sim::Dent& d : of->dents) {
                    dents_.push_back({d.point, d.direction, d.depth});
                }
            }
            if (!dents_.empty() || !scene.dented_meshes.empty()) {
                stream.dent_object(scene, id.value, dents_);
            }
        }
        if (is_vehicle(id)) {
            loose_wheels_.next_vehicle(id.value, placed[i], dents_, world, *link_,
                                       static_cast<float>(anim_dt_ms / 1000));
        }
        removals_.clear();
        roofs_.next_vehicle();
        if (!latest.vehicle_parts.empty() && is_vehicle(id)) {
            const auto gone = std::ranges::lower_bound(latest.vehicle_parts, id, {}, &sim::VehicleParts::id);
            if (gone != latest.vehicle_parts.end() && gone->id == id) {
                const auto was =
                    std::ranges::lower_bound(previous.vehicle_parts, id, {}, &sim::VehicleParts::id);
                const bool known = was != previous.vehicle_parts.end() && was->id == id;
                removals_.pose(*gone, known ? &*was : nullptr, placed[i], light_time_);
                if (stream.gpu()) {
                    roofs_.prepare(renderer, *stream.gpu(), scene, stream, placed[i], *gone,
                                   known ? &*was : nullptr, dents_, light_time_);
                }
            }
        }
        std::optional<Mat4> held_hand;
        for (const auto& part : placed[i].parts) {
            bool shown = part.burn_visible && (part.child < 0 || part.child_on);
            if (part.child >= 0) {
                if (children) {
                    const auto has = [&](const std::vector<std::int32_t>& v) {
                        return std::find(v.begin(), v.end(), part.child) != v.end();
                    };
                    shown = has(children->on) || (shown && !has(children->off));
                }
                shown = shown && part.burn_visible;
                scene.instances.set_visible(part.id, shown);
            }
            // Taken off: drawn where it was put, shut, and no longer part of the car's pick box.
            const auto part_index = static_cast<std::size_t>(&part - placed[i].parts.data());
            const Mat4* off = removals_.world(part_index);
            if (!off) {
                off = roofs_.world(part_index);
            }
            if (const Mat4* wheel = is_vehicle(id) ? loose_wheels_.world(part) : nullptr) { // rolling away
                scene.instances.set_transform(part.id, *wheel * render::translation(part.hub * -1.0f) * part.offset);
                continue;
            }
            if (off) {
                if (part.morph_assets && stream.gpu() && scene.animated_meshes.contains(part.id)) {
                    scene.instances.set_mesh(part.id, stream.gpu()->model(*part.model).mesh);
                    scene.release_pose(renderer, part.id);
                }
                scene.instances.set_transform(part.id, *off * part.offset);
                continue;
            }
            if (track_from && shown && part.wheel) {
                const Vec3 from = render::transform_point(*track_from, part.hub);
                const Vec3 to = render::transform_point(world, part.hub);
                slush_.track(from.x, from.y, to.x, to.y, part.radius);
            }
            if (children && part.morph_assets && seen_px > 0 && !roofs_.cut(part_index)) {
                for (const auto& motion : children->doors) {
                    if (part.attachment != motion.attachment &&
                        !(part.door && motion.attachment == "door:" + std::to_string(part.door)))
                        continue;
                    scene.door_pose(renderer, part, motion.pose(light_time_), motion.opening(light_time_));
                    break;
                }
            }
            Mat4 local = part.wheel && wheel_state
                                   ? wheel_turn(part, steer_angle(part, wheel_state->base, wheel_state->bend),
                                                wheel_state->rolled) * part.offset
                                   : part.offset;
            if (part.wheel && !dents_.empty()) { // a wheel is pushed in and knocked askew, not bent
                local = render::dented_wheel(dents_, part.hub) * local;
            }
            if (children && part.tracks) {
                for (const auto& track : *part.tracks) {
                    const auto joint = std::ranges::find(children->joints, track.channel, &sim::JointPose::channel);
                    if (joint != children->joints.end()) {
                        float phase = joint->phase;
                        const auto index = static_cast<std::size_t>(joint - children->joints.begin());
                        if (earlier && index < earlier->joints.size()) {
                            const auto& from = earlier->joints[index];
                            // Crossing the seam of a split rotation swaps the two tracks.
                            // Blending their normalized phases would unwind through zero.
                            if (from.channel == track.channel && std::abs(from.phase - phase) < .5f)
                                phase = std::lerp(from.phase, phase, view.alpha);
                        }
                        local = track.sample(phase) * local;
                        continue;
                    }
                    for (const auto& motion : children->doors) {
                        if (track.channel != motion.attachment)
                            continue;
                        const float phase = motion.pose(light_time_);
                        local = track.sample(phase) * local;
                        break;
                    }
                }
            }
            if (shown && part.model && part.attachment == "cannon" && is_vehicle(id) &&
                !(children && !children->joints.empty() && part.tracks)) {
                local = fire_.pose_monitor(latest, id, world, local, part.model->render, frame_dt);
            }
            scene.instances.set_transform(part.id, world * local);
            Aabb* part_bounds = update_box && shown && part.model ? &bounds : nullptr;
            if (part.model && part.model->skinned) {
                const std::optional<Mat4> hand = animate_part(renderer, scene, part, *b, latest, anim_dt_ms,
                                                              person, local, seen_px, part_bounds);
                // The main mesh comes first. A second animated person attached for
                // ladder carrying must never replace the lead firefighter's hand.
                if (shown && hand && !held_hand && (b->equipment || b->hand_model))
                    held_hand = world * local * *hand;
            } else if (part_bounds) {
                include_pick_box(*part_bounds, part.model->render.bounds, local);
            }
        }
        // Something heavy is carried with both hands: the tool is not drawn meanwhile.
        if (held_hand && person.acting && latest.animation_names &&
            person.acting->clip < latest.animation_names->size()) {
            const std::string_view clip = (*latest.animation_names)[person.acting->clip];
            // They lift or carry with both hands (`dragheavyobj`, `walkinjured`).
            const auto has = [&](std::string_view part) {
                return !std::ranges::search(clip, part, [](char ch, char expected) {
                            return (ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch) == expected;
                        }).empty();
            };
            if (has("heavyobj") || has("injured")) {
                held_hand.reset();
            }
        }
        if (held_hand) {
            if (b->equipment)
                hose_hands_[id.value] = render::transform_point(*held_hand, {0, 0, 0});
            // A model a script put in the hand wins over the equipment's own.
            const auto& names = latest.animation_names;
            if (b->hand_model && names && b->hand_model < names->size()) {
                hold(stream, scene, id, (*names)[b->hand_model], *held_hand);
            } else if (b->equipment) {
                const bool connected = std::ranges::any_of(latest.hoses, [&](const auto& h) {
                    return h.holder == id;
                });
                const auto held = render::equipment_prototype(b->equipment, connected, &loader_->compat());
                hold(stream, scene, id, held, *held_hand);
            }
        }
        roofs_.place(scene, roof_snow);
        if (update_box) {
            if (bounds.min.x > bounds.max.x) {
                // A placeholder for a unit whose model could not be loaded.
                const Vec3 half = is_vehicle(id) ? Vec3{150, 70, 95} : Vec3{35, 35, 95};
                const Vec3 centre{0, 0, 95};
                bounds = {centre - half, centre + half};
            }
            box.shape.centre = (bounds.min + bounds.max) * 0.5f;
            box.shape.half = (bounds.max - bounds.min) * 0.5f;
            box.interval = pick_interval;
        }
    }
    if (slush_.any()) {
        slush_.fade(snow_lies ? frame_dt : frame_dt * 20.0f); // gone quickly with no snow
    }
    for (auto it = lead_.begin(); it != lead_.end();) { // persons no longer drawn
        if (!it->second.seen) {
            it = lead_.erase(it);
        } else {
            it->second.seen = false;
            ++it;
        }
    }
    loose_wheels_.end_frame();
    if (!roofs_.empty() && stream.gpu()) {
        roofs_.end_frame(renderer, *stream.gpu(), scene, stream);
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
        hose_view_.ground([this](float x, float y) { return link_->ground_height(x, y); });
    }
    hose_view_.draw(renderer, scene, stream, latest.hoses.read(), hose_hands_, scene.camera.eye());
    if (in.is_held(drivers::Key::Ctrl) && in.was_pressed(drivers::Key::End))
        show_players_ = !show_players_;
    update_cameras(renderer, scene, view);
    update_route_overlay(renderer, scene, latest);
    fire_.update(latest, stream, scene, hose_hands_);
    fire_.add_placed(previous, latest, view.alpha, *link_);
    combat_.update(latest, *link_, hose_hands_, scene, width, height);
    debris_view_.update(previous, latest, view.alpha < 0.5f ? previous : latest, *link_, stream, scene, renderer,
                        static_cast<float>(anim_dt_ms / 1000));
    hose_hands_.clear();
    gather_target_parts(stream);
}

// The lights of the selected vehicles, through the simulation's own command.
void SimView::toggle_lights(const drivers::InputFrame& in, const sim::Snapshot& snapshot) {
    const bool blue = in.controls.was_pressed(model::Control::ToggleBL);
    const bool head = in.was_pressed(drivers::Key::F7), blinker = in.was_pressed(drivers::Key::F8);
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
            link_->command(
                sim::cmd::SetLight{id, sim::LightKind::Blue, lit(model::LightGroup::Blue) ? 0u : 1u});
        }
        if (head) {
            link_->submit(
                sim::cmd::SetLight{id, sim::LightKind::Head, lit(model::LightGroup::Head) ? 0u : 1u});
        }
        if (blinker) { // off, left, right, both
            const std::uint32_t now = (lit(model::LightGroup::BlinkerLeft) ? 1u : 0u) |
                                      (lit(model::LightGroup::BlinkerRight) ? 2u : 0u);
            link_->submit(sim::cmd::SetLight{id, sim::LightKind::Blinker, (now + 1) % 4});
        }
    }
}

void SimView::ignite_near(Vec3 centre, std::uint32_t n) {
    if (link_) {
        fire_.ignite_near(*link_, centre, n);
    }
}

void SimView::hold(MapStream& stream, Scene& scene, sim::ObjectId person, std::string_view prototype,
                   const Mat4& hand) {
    if (prototype.empty()) return;
    Held& h = held_[person.value];
    h.seen = true;
    if (h.prototype != prototype) {
        if (!h.prototype.empty()) {
            stream.give_back_attachment(h.prototype, h.part, scene);
            h.prototype.clear();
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

// The clips of a model by name for render::PersonAnimator; folds the name into a kept buffer, so a
// lookup allocates nothing once the buffer has grown.
struct SimView::ClipLookup final : render::ClipSource {
    ClipLookup(const ModelClips& clips, const std::unordered_map<std::string, model::ClipPlayback>& playback)
        : clips_(clips), playback_(playback) {}
    const ClipRef* find(std::string_view name) const {
        if (name.empty()) {
            return nullptr;
        }
        fold(name);
        const auto it = clips_.by_name.find(key_);
        return it != clips_.by_name.end() ? &it->second : nullptr;
    }
    double clip_length(std::string_view name) const override {
        const ClipRef* c = find(name);
        return c ? c->duration_ms : -1.0;
    }
    bool clip_loops(std::string_view name) const override { return settings(name).loop; }
    float clip_speed(std::string_view name) const override { return settings(name).speed; }

private:
    model::ClipPlayback settings(std::string_view name) const {
        fold(name);
        const auto it = playback_.find(key_);
        return it == playback_.end() ? model::ClipPlayback{} : it->second;
    }
    void fold(std::string_view name) const {
        key_.assign(name);
        for (char& c : key_) {
            if (c >= 'A' && c <= 'Z') {
                c = static_cast<char>(c - 'A' + 'a');
            }
        }
    }
    const ModelClips& clips_;
    const std::unordered_map<std::string, model::ClipPlayback>& playback_;
    inline static thread_local std::string key_; // kept between frames: no allocation once grown
};

namespace {

// What the front action makes a person do, for its clip.
render::PersonActivity person_activity(const sim::ObjectState& state) {
    using T = sim::Action::Type;
    using A = render::PersonActivity;
    if (state.action == 0) {
        return A::None;
    }
    switch (static_cast<T>(state.action - 1)) {
    case T::Extinguish: return A::Extinguish;
    case T::Cool: return A::Cool;
    case T::UseEquipment: return A::UseEquipment;
    case T::Heal: return A::Heal;
    case T::Lift: return A::Lift;
    case T::UnloadPerson: return A::Unload;
    case T::EnterVehicle:
    case T::PutInVehicle: return A::EnterVehicle;
    case T::Shoot: return A::Shoot;
    case T::FistFight: return A::FistFight;
    case T::Arrest: return A::Arrest;
    case T::Throw: return A::Throw;
    case T::Order:
        switch (static_cast<sim::OrderKind>(state.pose.mode)) {
        case sim::OrderKind::Halt: // agent: the HaltType; 1 is HALT_VEHICLES
            return state.pose.agent == 1 ? A::HaltVehicles : A::HaltPersons;
        case sim::OrderKind::Redirect: return A::SendVehicle;
        case sim::OrderKind::SendPeople: return A::SendPeople;
        case sim::OrderKind::Negotiate: return A::Negotiate;
        case sim::OrderKind::AskPerson: return A::Talk;
        default: return A::None;
        }
    default: return A::None;
    }
}

} // namespace

std::optional<Mat4> SimView::animate_part(drivers::Renderer& renderer, Scene& scene, const Scene::Part& part,
                                          const sim::ObjectState& state, const sim::Snapshot& snapshot,
                                          double dt_ms, const PersonContext& context, const Mat4& local,
                                          float seen_px, Aabb* pick_bounds) {
    const CpuModel& model = *part.model;
    const std::size_t bones = model.mesh.bones.size();
    const auto unposed = [&]() -> std::optional<Mat4> {
        if (pick_bounds) {
            include_pick_box(*pick_bounds, model.render.bounds, local);
        }
        return std::nullopt;
    };
    if (bones == 0 || model.animation_sets.empty() || model.bone_order.size() != bones) {
        return unposed();
    }
    // The clips that fit the skeleton, once per model.
    auto [mc_it, new_model] = model_clips_.try_emplace(&model);
    ModelClips& mc = mc_it->second;
    if (new_model) {
        mc.hand_r = render::find_bone(model.mesh.bones, "hand_r");
        mc.upper_mask = render::upper_body_mask(model.mesh.bones);
        if (std::find(mc.upper_mask.begin(), mc.upper_mask.end(), 1) == mc.upper_mask.end()) {
            mc.upper_mask.clear(); // no spine_2: no layering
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
                mc.by_name.try_emplace(vfs::fold_case(c.name),
                                       ClipRef{&c, std::move(tracks), render::clip_duration_ms(c)});
            }
        }
    }
    if (mc.by_name.empty()) {
        return unposed();
    }
    auto [pa_it, new_part] = part_anims_.try_emplace(part.id);
    PartAnim& pa = pa_it->second;
    if (new_part) {
        auto palette = renderer.allocate_bones(static_cast<std::uint32_t>(bones));
        if (!palette) {
            part_anims_.erase(pa_it);
            return unposed();
        }
        pa.palette = *palette;
        scene.instances.set_bone_base(part.id, pa.palette);
    }
    if (pa.owner != state.id) {
        pa.owner = state.id;
        pa.animator = {};
        pa.posed_ms = -1;
        pa.hand.reset();
    }
    // What the person does.
    render::PersonPoseInput in;
    in.speed = context.speed;
    in.running = (state.pose.bits & sim::kPoseRunning) != 0;
    in.equipment = state.equipment;
    in.injured = (state.flags & sim::kInjured) != 0;
    in.dead = (state.flags & sim::kDead) != 0;
    in.carried = (state.flags & sim::kCarried) != 0;
    in.stretcher = (state.pose.bits & sim::kPoseStretcher) != 0;
    if (state.patient) {
        const sim::ObjectState* p = snapshot.find(state.patient);
        in.carrying = p && (p->flags & sim::kCarried) != 0;
    }
    const sim::PoseState& pose = state.pose;
    in.led = (pose.bits & sim::kPoseLed) != 0;
    in.leading = (pose.bits & sim::kPoseLeading) != 0;
    in.aim = (pose.bits & sim::kPoseAimAt) != 0;
    in.kneel = (pose.bits & sim::kPoseKneel) != 0;
    in.light_gun = (pose.bits & sim::kPoseLightGun) != 0;
    in.hostage = (pose.bits & sim::kPoseHostage) != 0;
    in.panic = (pose.bits & sim::kPosePanic) != 0;
    in.police = (pose.bits & sim::kPosePolice) != 0;
    in.variant = state.id.value;
    in.activity = person_activity(state);
    if (context.acting) { // stands to it: the clip below, or the idle that fits what it holds
        in.speed = 0;
        in.activity = render::PersonActivity::None;
    } else if (state.animation && snapshot.animation_names && state.animation < snapshot.animation_names->size()) {
        const auto& name = (*snapshot.animation_names)[state.animation];
        if (pose.bits & sim::kPoseActionClip) {
            in.action_clip = name;
            in.loop_action = state.action == static_cast<int>(sim::Action::Type::Custom) + 1;
        } else {
            in.scripted = name;
        }
    }
    in.anim_serial = pose.anim_serial;
    const ClipLookup lookup(mc, clip_playback_);
    render::PersonFrame f = pa.animator.update(
        in, render::PoseCounters{pose.shots, pose.blows, pose.hits, pose.throws}, dt_ms, lookup);
    bool in_scene = false;
    if (const sim::SceneActor* acting = context.acting) {
        f.upper = {};
        f.aim_upper = false;
        const auto* names = snapshot.animation_names.get();
        const std::string_view name = acting->clip && names && acting->clip < names->size()
                                          ? std::string_view{(*names)[acting->clip]}
                                          : std::string_view{};
        if (const ClipRef* clip = lookup.find(name)) {
            // Every client samples by the simulation's clock, so a crew stays in step.
            const double elapsed = std::max(0.0, (context.time - acting->start) * 1000.0);
            const double played = elapsed * lookup.clip_speed(name);
            const double time_ms = lookup.clip_loops(name) && clip->duration_ms > 0
                                       ? std::fmod(played, clip->duration_ms)
                                       : std::min(played, clip->duration_ms);
            if (pa.scene_start != acting->start || pa.scene_clip != name) {
                const bool was = pa.scene_start >= 0;
                pa.scene_from = was ? std::string_view{pa.scene_clip} : f.body.name;
                pa.scene_from_ms = was ? pa.scene_ms : f.body.time_ms;
                pa.scene_clip = name;
                pa.scene_start = acting->start;
            }
            pa.scene_ms = time_ms;
            f.body = {name, time_ms};
            f.fade_from = {pa.scene_from, pa.scene_from_ms};
            f.fade = static_cast<float>(std::min(1.0, elapsed / render::PersonAnimator::kFadeMs));
            in_scene = true;
        }
    }
    if (!in_scene) {
        pa.scene_start = -1;
    }
    const ClipRef* body = lookup.find(f.body.name);
    if (!body) {
        return unposed();
    }
    // The clips' clocks run on above; the skeleton itself is only posed as often as anyone can tell.
    const float keep_ms = render::pose_interval_ms(seen_px);
    const bool rough_pick = seen_px < 20; // the box of the resting model picks a figure this small
    if (pa.posed_ms >= 0 && anim_clock_ms_ >= pa.posed_ms && anim_clock_ms_ - pa.posed_ms < keep_ms &&
        (!pick_bounds || rough_pick)) {
        if (pick_bounds) {
            include_pick_box(*pick_bounds, model.render.bounds, local);
        }
        return pa.hand;
    }
    pa.posed_ms = anim_clock_ms_;
    pa.hand.reset();
    // The body clip, faded in over the last one; the upper body layered over it, turned to the target.
    anim_local_ = mc.bind_local;
    anim_world_.resize(bones);
    render::sample_clip(*body->clip, body->tracks, f.body.time_ms, anim_local_);
    if (const ClipRef* from = f.fade < 1 ? lookup.find(f.fade_from.name) : nullptr) {
        anim_fade_ = mc.bind_local;
        render::sample_clip(*from->clip, from->tracks, f.fade_from.time_ms, anim_fade_);
        render::blend_poses(anim_fade_, f.fade, anim_local_);
    }
    const float yaw = f.aim_upper ? context.aim_yaw : 0.0f;
    if (const ClipRef* upper = lookup.find(f.upper.name); upper && !mc.upper_mask.empty()) {
        anim_upper_ = mc.bind_local;
        render::sample_clip(*upper->clip, upper->tracks, f.upper.time_ms, anim_upper_);
        render::layer_upper_body(model.mesh.bones, mc.upper_mask, anim_upper_, yaw, anim_local_);
    } else if (yaw != 0 && !mc.upper_mask.empty()) {
        render::layer_upper_body(model.mesh.bones, mc.upper_mask, anim_local_, yaw, anim_local_);
    }
    render::pose_bones(model.mesh.bones, model.bone_order, anim_local_, anim_world_, anim_scratch_);
    renderer.update_bones(pa.palette, anim_world_);
    if (pick_bounds && rough_pick) {
        include_pick_box(*pick_bounds, model.render.bounds, local);
    } else if (pick_bounds) {
        include_posed_vertices(*pick_bounds, model.render, anim_world_, local);
    }
    if (mc.hand_r < 0) {
        return std::nullopt;
    }
    const std::string_view hand_clip =
        (!f.upper.name.empty() && !mc.upper_mask.empty()) ? f.upper.name : f.body.name;
    const auto equipment = state.hand_model ? 0u : state.equipment;
    pa.hand = anim_world_[static_cast<std::size_t>(mc.hand_r)] *
              render::hand_attachment_offset(hand_clip, equipment);
    return pa.hand;
}

Mat4 SimView::place_held(sim::ObjectId id, const sim::ObjectState& state, const sim::Snapshot& latest,
                         const sim::Snapshot& previous, float alpha, const Mat4& own, float dt,
                         float& speed) {
    auto [it, fresh] = lead_.try_emplace(id.value);
    LeadState& l = it->second;
    l.seen = true;
    if (fresh) {
        l.drawn = own;
    }
    Mat4 out = own;
    const sim::ObjectState* officer =
        (state.pose.bits & sim::kPoseLed) && state.pose.other ? latest.find(state.pose.other) : nullptr;
    if (officer && !(officer->flags & sim::kHidden)) {
        Vec3 p = officer->position;
        Mat3 r = officer->rotation;
        const sim::ObjectState* was = previous.find(state.pose.other);
        if (was && !(was->flags & sim::kHidden)) {
            sim::interpolate(*was, *officer, alpha, p, r);
        }
        Mat4 target = render::affine(r, p) * render::translation({render::kLeadForward, 0, 0});
        target.m[2][3] = own.m[2][3]; // the ground under the held person, as the simulation has it
        speed = officer->speed;
        l.held_for = l.held_for < 0 ? 0 : l.held_for + dt;
        const float t = std::clamp(l.held_for / render::kLeadBlendSeconds, 0.0f, 1.0f);
        out = t < 1 ? render::interpolate_rigid(l.drawn, target, t) : target;
    } else {
        l.held_for = -1;
    }
    l.drawn = out;
    return out;
}

namespace {

// Camera-local coordinates: +Y up, -Z through the lens. Narrow square beams keep
// the wireframe visible edge-on and use the same depth test as the rest of the map.
render::RenderMesh camera_mesh(std::uint32_t colour) {
    render::RenderMesh mesh;
    const auto beam = [&](Vec3 a, Vec3 b) {
        const Vec3 axis = normalize(b - a);
        const Vec3 side = normalize(cross(axis, std::abs(axis.z) < 0.9f ? Vec3{0, 0, 1} : Vec3{0, 1, 0}));
        const Vec3 up = cross(axis, side);
        const Vec3 ring[] = {side + up, up - side, (side + up) * -1, side - up};
        for (int i = 0; i < 4; ++i) {
            const Vec3 u = ring[i] * 5, v = ring[(i + 1) % 4] * 5;
            for (const Vec3 p : {a + u, a + v, b + v, b + u})
                mesh.vertices.push_back({p, normalize(u + v), {}, colour});
        }
    };
    const auto corner = [](int i) {
        return Vec3{i & 1 ? 80.f : -80.f, i & 2 ? 80.f : -80.f, i & 4 ? 80.f : -80.f};
    };
    for (int i = 0; i < 8; ++i)
        for (int bit : {1, 2, 4})
            if (!(i & bit)) beam(corner(i), corner(i | bit));
    const Vec3 tip{0, 0, -340};
    beam({}, tip);
    for (Vec3 tail : {Vec3{60, 0, -240}, {-60, 0, -240}, {0, 60, -240}, {0, -60, -240}})
        beam(tip, tail);
    quad_indices(mesh.indices, mesh.vertices.size() / 4);
    mesh.materials.emplace_back().unlit = true;
    mesh.submeshes.push_back({0, static_cast<std::uint32_t>(mesh.indices.size()), 0});
    mesh.bounds = render::compute_bounds(mesh.vertices);
    return mesh;
}

std::optional<Mat4> marker_pose(const net::CameraMarker& pose) {
    if (!(length(pose.eye) < 1000000) || !(length(pose.forward) < 2) || !(length(pose.up) < 2) ||
        !(length(cross(pose.forward, pose.up)) > 0.001f)) return {};
    return render::inverse_rigid(render::look_at(pose.eye, pose.eye + pose.forward, pose.up));
}

} // namespace

void SimView::update_cameras(drivers::Renderer& renderer, Scene& scene, const GameLink::View& view) {
    camera_labels_.clear();
    const auto& client = link_->client();
    const auto& latest = client.cameras(*view.latest);
    const auto& previous = view.previous ? client.cameras(*view.previous) : latest;
    for (const auto& [id, instance] : camera_instances_) {
        if (!show_players_ || std::none_of(latest.begin(), latest.end(), [&](const auto& p) {
                return p.player.value == id && marker_pose(p).has_value();
            }))
            scene.instances.set_visible(instance, false);
    }
    if (!show_players_) return;
    constexpr std::uint32_t colours[] = {0xffffcf55, 0xff56ddff, 0xff84ed68, 0xffbb78ff, 0xffed8bca, 0xff7185ff};
    for (const auto& peer : latest) {
        const auto id = peer.player.value;
        auto pose = marker_pose(peer);
        if (!pose || !id || id > sim::kMaxPlayerId || peer.player == client.player()) continue;
        const auto colour = colours[(id - 1) % std::size(colours)];
        const auto from = std::find_if(previous.begin(), previous.end(),
                                       [&](const auto& p) { return p.player == peer.player; });
        if (from != previous.end() && length(from->eye - peer.eye) < 2500) {
            if (const auto start = marker_pose(*from))
                *pose = render::interpolate_rigid(*start, *pose, std::clamp(view.alpha, 0.f, 1.f));
        }
        auto it = camera_instances_.find(id);
        if (it == camera_instances_.end()) {
            const auto mesh = camera_mesh(colour);
            const auto handle = renderer.create_mesh(mesh);
            if (!handle) continue;
            const auto instance = scene.instances.add(*handle, *pose, mesh.bounds, 0, render::Mobility::Dynamic, false);
            camera_instances_.emplace(id, instance);
        } else {
            scene.instances.set_transform(it->second, *pose);
            scene.instances.set_visible(it->second, true);
        }
        camera_labels_.push_back({peer.name, render::transform_point(*pose, {}), colour});
    }
}

void SimView::build_road_overlay(drivers::Renderer& renderer, Scene& scene) {
    render::Material m;
    m.unlit = true;
    // Route and selection markers: one dynamic mesh, rewritten every frame.
    render::RenderMesh dyn;
    const std::size_t quads = kOverlayQuads + kSelectorVariants * kRings;
    dyn.vertices.assign(quads * 4, render::Vertex{});
    quad_indices(dyn.indices, kOverlayQuads);
    dyn.materials.push_back(m);
    dyn.submeshes.push_back({0, static_cast<std::uint32_t>(dyn.indices.size()), 0});

    // Resolve through the mounted assets. A transparent mod override intentionally
    // removes the marker, and a missing texture must never draw an opaque square.
    const auto texture = [&](const std::string& name) {
        const auto image = loader_->texture("mod:Textures/" + name + ".dds");
        if (image && image->ok()) {
            const auto all = image->texture();
            const auto handle = all ? renderer.create_texture(*all)
                                               : renderer.create_texture(image->picture());
            if (handle) return *handle;
        }
        return render::kNoTexture;
    };
    const auto player = link_->client().player().value;
    const auto normal = lan_ && player ? texture("selector_m" + std::to_string(1 + (player - 1) % 4))
                                       : texture("selector");
    const auto busy = texture("selector_busy");
    for (const auto handle : {normal, busy == render::kNoTexture ? normal : busy}) {
        render::Material marker;
        marker.unlit = true;
        marker.alpha = render::AlphaMode::Blend;
        marker.texture = handle;
        const auto material = static_cast<std::uint32_t>(dyn.materials.size());
        dyn.materials.push_back(marker);
        if (handle == render::kNoTexture) continue;
        const auto start = static_cast<std::uint32_t>(dyn.indices.size());
        for (std::uint32_t i = 0; i < kRings; ++i) {
            const auto v = static_cast<std::uint32_t>((kOverlayQuads + (material - 1) * kRings + i) * 4);
            dyn.indices.insert(dyn.indices.end(), {v, v + 1, v + 2, v, v + 2, v + 3});
        }
        dyn.submeshes.push_back({start, static_cast<std::uint32_t>(kRings * 6), material});
    }
    dyn.bounds = scene.world_bounds;
    dyn.bounds.min.z -= 1000;
    dyn.bounds.max.z += 5000;
    if (auto handle = renderer.create_mesh(dyn, true)) {
        route_mesh_ = *handle;
        route_instance_ =
            scene.instances.add(*handle, Mat4{}, dyn.bounds, 0, render::Mobility::Dynamic, false);
        route_vertices_ = std::move(dyn.vertices);
    }

    const auto& roads = link_->roads();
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
    mesh.materials.push_back(m);
    mesh.submeshes.push_back({0, static_cast<std::uint32_t>(mesh.indices.size()), 0});
    mesh.bounds = render::compute_bounds(mesh.vertices);
    if (auto handle = renderer.create_mesh(mesh)) {
        roads_instance_ =
            scene.instances.add(*handle, kHidden, mesh.bounds, 0, render::Mobility::Dynamic, false);
    } else {
        scene.notes.push_back("road overlay: " + handle.error().message);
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
    // Click feedback for a dispatch the server accepted, independent of the debug route.
    // Approximate the red ring and centre dot in reference frame 092305.
    if (dispatch_marker_until_ > clock_seconds()) {
        v = route_vertices_.data() + kRouteSegments * 4;
        const Vec3 centre = dispatch_point_ + Vec3{0, 0, kLift};
        Vec3 prev{1, 0, 0};
        for (std::size_t i = 1; i <= kDispatchSides; ++i) {
            const float a = 2 * std::numbers::pi_v<float> * static_cast<float>(i) / kDispatchSides;
            const Vec3 next{std::cos(a), std::sin(a), 0};
            const auto vertex = [&](Vec3 offset) {
                *v++ = {centre + offset, {0, 0, 1}, {}, rgba(255, 55, 55)};
            };
            vertex(prev * 42);
            vertex(prev * 57);
            vertex(next * 57);
            vertex(next * 42);
            vertex({});
            vertex(prev * 18);
            vertex(next * 18);
            vertex({});
            prev = next;
        }
    }
    // Rotate around the centre as in the selector material. Rotate the quad so that
    // the texture never wraps at the margins, including on custom square selectors.
    const float angle = static_cast<float>(std::fmod(snapshot.time, 72.0)) * (std::numbers::pi_v<float> / 36);
    const Vec3 right{std::cos(angle), std::sin(angle), 0};
    const Vec3 up{-right.y, right.x, 0};
    std::array<std::size_t, kSelectorVariants> used{};
    for (const auto id : selected_) {
        const auto* o = snapshot.find(id);
        const auto* box = pick_box(id);
        if (!o || !box || (o->flags & (sim::kHidden | sim::kInVehicle))) continue;
        const std::size_t variant = (o->flags & sim::kBusy) ? 1 : 0;
        if (used[variant] >= kRings) continue;
        const auto quad = kOverlayQuads + variant * kRings + used[variant]++;
        v = route_vertices_.data() + quad * 4;
        // The visible part of the stock 128-pixel selector spans about 104 pixels.
        const float h = (is_vehicle(id) ? 190.0f : 60.0f) * (128.0f / 104.0f);
        const Vec3 c = box->position + Vec3{0, 0, 8};
        const Vec3 x = right * h, y = up * h;
        v[0] = {c - x - y, {0, 0, 1}, {0, 1}};
        v[1] = {c + x - y, {0, 0, 1}, {1, 1}};
        v[2] = {c + x + y, {0, 0, 1}, {1, 0}};
        v[3] = {c - x + y, {0, 0, 1}, {0, 0}};
    }
    // Mission markers also work on scenery and script-created points without a pick box.
    const auto guidance = [&](const auto& o) {
        if (!(o.flags & sim::kHighlighted) || (o.flags & (sim::kHidden | sim::kInVehicle))) return;
        if (used[0] >= kRings) return;
        v = route_vertices_.data() + (kOverlayQuads + used[0]++) * 4;
        const Vec3 c = o.position + Vec3{0, 0, 12};
        const float radius = 65.f + 10.f * std::sin(static_cast<float>(snapshot.time) * 5.f);
        const Vec3 x = right * radius, y = up * radius;
        v[0] = {c - x - y, {0, 0, 1}, {0, 1}};
        v[1] = {c + x - y, {0, 0, 1}, {1, 1}};
        v[2] = {c + x + y, {0, 0, 1}, {1, 0}};
        v[3] = {c - x + y, {0, 0, 1}, {0, 0}};
    };
    if (snapshot.mission.active && snapshot.mission.result == sim::MissionResult::Running) {
        for (const auto& o : snapshot.objects) guidance(o);
        for (const auto& o : link_->client().objects()) {
            if (!o.moves && (o.flags & sim::kHighlighted) && !snapshot.find(o.id)) guidance(o);
        }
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
    if (!link_) {
        return {};
    }
    const sim::TickStats& stats = link_->last_stats();
    const auto view = link_->view();
    char text[256];
    std::snprintf(text, sizeof text, "sim tick %llu %.2f ms, %u moving, %zu selected%s%s",
                  static_cast<unsigned long long>(view.latest ? view.latest->tick : 0), stats.total_ms,
                  stats.moving, selected_.size(), overlay_ ? ", roads shown" : "",
                  view.latest ? fire_debug_.status(*view.latest).c_str() : "");
    const std::string combat = combat_.status();
    return std::string(text) + fire_.status() + (combat.empty() ? "" : " | " + combat);
}

} // namespace oe::viewer
