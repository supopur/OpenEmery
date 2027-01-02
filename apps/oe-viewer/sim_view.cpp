#include "sim_view.hpp"

#include "recording.hpp"
#include "sim_view_common.hpp"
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
#include "oe/server/map_source.hpp"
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

using detail::clock_seconds;
using detail::kHidden;
using detail::kEmptyPickBounds;
using detail::include_pick_box;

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
    bindings_ = model::with_key_choices(model::with_engine_keys(bindings_), key_choices_);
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
    padded_bounds_ = server::padded_picture_bounds(*map);
    sim::MapGeometry geometry;
    run_loading(loading_, {"Getting the units ready", {}, 0.65f}, [&] {
        geometry = sim::MapGeometry::build(*map, terrain_types ? &*terrain_types : nullptr);
    });

    const auto recorded = [&](std::unique_ptr<net::Connection> connection) {
        return recording_ ? recording_->wrap(std::move(connection)) : std::move(connection);
    };
    if (replay_data_) {
        auto connection = std::make_unique<net::ReplayConnection>(replay_data_);
        replay_ = connection.get();
        link_ = std::make_unique<GameLink>(std::move(connection), std::move(geometry), "Studio");
    } else if (!lan.endpoint.empty()) {
        link_ = std::make_unique<GameLink>(recorded(lobby_->take_host()), std::move(geometry), lan.player);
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
        // The HUD's regular Endless clock must not override the Deluxe mode's start time.
        if (scene.day_forced || !server::is_deluxe_freeplay(map_path))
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
        link_ = std::make_unique<GameLink>(recorded(std::move(client_end)), std::move(geometry), lan.player);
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
        if (auto joined = update_client(); !joined) {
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
    if (link_ && !held()) {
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

void SimView::hold(bool on) {
    if (!link_ || on == held()) {
        return;
    }
    link_->client().hold(on);
    if (!held()) {
        // What happened meanwhile is not played all at once.
        combat_.skip_events();
        fire_.skip_events();
        bar_requested_ = -1;
        return;
    }
    selection_start_.reset();
    selection_rect_.reset();
    hovered_ = {};
    pointer_ = {};
    pointer_target_ = {};
    dispatch_marker_until_ = 0;
}

void SimView::restart_effects(Scene& scene) {
    combat_.restart();
    fire_.restart();
    debris_view_.restart(scene);
    loose_wheels_.restart();
    hose_view_.restart();
    // Persons take their poses from the state, without fades or one-shots from before.
    for (auto& [part, anim] : part_anims_) {
        anim.owner = {};
        anim.scene_start = -1;
    }
    for (auto& [id, lead] : lead_) {
        lead.held_for = render::kLeadBlendSeconds; // whoever is held is in place at once
    }
    anim_clock_ms_ = -1;
    wheels_.clear();
    pick_boxes_.clear();
    scene.ripples = {};
    // Tyre tracks are not in the state.
    slush_ = {};
    track_grid_.reset();
    grid_has_snow_ = false;
}

void SimView::set_presentation_time(double seconds) {
    // An offset from the steady clock, so effects under way go on where they were at the first call.
    if (!presentation_offset_) {
        presentation_offset_ = clock_seconds() - seconds;
    }
    combat_.set_time(seconds + *presentation_offset_);
    fire_.set_time(seconds + *presentation_offset_);
    hose_view_.set_time(seconds + *presentation_offset_);
}

void SimView::play(std::shared_ptr<const net::Replay> replay) {
    replay_data_ = std::move(replay);
    if (!link_ || !replay_) {
        return;
    }
    auto connection = std::make_unique<net::ReplayConnection>(replay_data_);
    replay_ = connection.get();
    link_->client().reconnect(std::move(connection), "Studio");
}

Result<void> SimView::update_client() {
    net::GameClient& client = link_->client();
    auto updated = replay_ ? client.update(replay_->now()) : client.update();
    if (updated && recording_) {
        recording_->frame(client);
    }
    return updated;
}

void SimView::take_in() {
    net::GameClient& client = link_->client();
    if (const auto updated = update_client(); !updated) {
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
                client.reconnect(recording_ ? recording_->wrap(std::move(*result)) : std::move(*result),
                                 lan_player_);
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
        launch_areas_ = bar.launch_areas;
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

const studio::UnitLook* SimView::look_of(sim::ObjectId id) const {
    for (const studio::UnitLook& look : unit_looks_) {
        if (look.unit == id.value) {
            return &look;
        }
    }
    return nullptr;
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
    scene.camera_pan_locked = shot.cutscene || camera_driver_.moving() || latest.script_camera.follow ||
                              (latest.script_camera.locks & model::kCameraLockMove);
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
    if (units.empty() || held()) {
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

const sim::CommandButton* SimView::launch_command() const {
    if (pending_call_ || selected_.empty() || selected_ != bar_.units || launch_areas_.empty()) return nullptr;
    for (const auto& b : bar_.buttons) {
        if (b.enabled && b.possible && sim::same_command_name(b.icon, "ShipDropWater") &&
            (current_.empty() || sim::same_command_name(current_, b.name))) return &b;
    }
    return nullptr;
}

std::span<const net::LaunchArea> SimView::launch_areas() const {
    return launch_command() ? std::span<const net::LaunchArea>{launch_areas_} : std::span<const net::LaunchArea>{};
}

void SimView::launch_at(std::size_t index) {
    const auto* command = launch_command();
    if (command && index < launch_areas_.size())
        order(selected_, command->name, sim::kNoObject, launch_areas_[index].target, false);
}

void SimView::press_command(const sim::CommandButton& button) {
    if (held()) {
        return;
    }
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
    if (held() || !highlight_on_ || current_.empty() || target_parts_.empty()) {
        return nullptr;
    }
    const Mat4 view_projection = scene.camera.projection(aspect) * scene.camera.view();
    return target_highlight_.build(scene.instances, target_parts_, render::frustum_from(view_projection),
                                   clock_seconds() - target_since_, strength);
}

void SimView::request_pointer(sim::ObjectId target, Vec3 position, double now, const Vec3* floor,
                              const std::vector<sim::ObjectId>& behind, std::int32_t door,
                              const sim::CommandButton* launch) {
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
    const auto& command = launch ? launch->name : current_;
    if (pointer_request_.command == command && (launch ? pointer_request_.click.position == position
                                                       : pointer_matches(aim))) {
        if (now - pointer_requested_ < 0.15) return;
    } else {
        pointer_target_ = {};
    }
    pointer_requested_ = now;
    pointer_pending_ = true;
    auto& request = pointer_request_;
    request.units = selected_;
    request.command = command;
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
    if (!link_ || held() || (reported_any_ && reported_ == report)) return;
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
    if (!link_ || held() || !link_->client().host()) {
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
    if (!link_ || held() || id.empty()) {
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
    if (!link_ || held() || id.empty()) {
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
    if (!link_ || held() || id.empty()) {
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

void SimView::script_input(const drivers::InputFrame& input) {
    if (!link_) return;
    // HUD buttons can issue an order before the world sees this frame.
    keys_ = static_cast<std::uint8_t>((input.is_held(drivers::Key::LShift) ? net::kLeftShift : 0) |
                                      (input.is_held(drivers::Key::RShift) ? net::kRightShift : 0) |
                                      (input.is_held(drivers::Key::LCtrl) ? net::kLeftCtrl : 0) |
                                      (input.is_held(drivers::Key::RCtrl) ? net::kRightCtrl : 0));
    sim::MouseButtons buttons;
    if (input.pointer_active && !input.debug_ui_mouse && !held()) {
        buttons = {input.left_button, input.right_button, input.middle_button};
    }
    link_->client().report_buttons(buttons);
}

void SimView::script_keys(drivers::InputFrame& input) {
    if (!link_ || held()) {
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
    for (int i = 0; i < sim::kGroupCount; ++i) {
        // Key maps name 1..6 GroupOne..GroupSix and 7..9 OnKey7..OnKey9 (the original has six groups).
        const auto control = i < 6 ? static_cast<int>(C::GroupOne) + i : static_cast<int>(C::OnKey7) + i - 6;
        if (!pressed(static_cast<C>(control))) continue;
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
        pressed(C::Kill) || pressed(C::OnKey0)) {
        std::fprintf(stderr, "controls: this action is not implemented yet\n");
    }
}

void SimView::frame(const drivers::InputFrame& in, MapStream& stream, Scene& scene,
                    drivers::Renderer& renderer, std::uint32_t width, std::uint32_t height,
                    const std::function<void()>& before_draw) {
    if (!link_) {
        return;
    }
    take_in();
    const auto view = link_->view();
    if (!view.latest) {
        return;
    }
    const sim::Snapshot& latest = *view.latest;
    if (scene.inactive_liquids != latest.inactive_liquids) {
        scene.inactive_liquids = latest.inactive_liquids;
        for (const auto& [index, instance] : scene.liquid_instances) {
            scene.instances.set_visible(instance, !std::binary_search(scene.inactive_liquids.begin(),
                                                                      scene.inactive_liquids.end(), index));
        }
    }
    const sim::Snapshot& previous = view.previous ? *view.previous : latest;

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

    // Held (photo mode): the picture below is drawn as ever, but nothing is asked or ordered.
    const bool still = held();
    if (squad_pending_ && !still) {
        squad_pending_ = false;
        link_->client().send(
            net::SpawnSquad{scene.camera.pivot, (lights_.forced_groups & kForcedSearch) != 0, hose_demo_, fight_demo_,
                            fight_cop_});
    }
    if (!still) {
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
        const auto& newest = view.newest ? *view.newest : latest;
        shortcuts(in, newest, scene);
        sync_selection(newest); // the player's own choice waits for nothing
        // Keep the health display, but retire even a late bar or pointer answer
        // immediately when the last standing member of the selection falls.
        const bool casualties = !selected_.empty() && std::ranges::all_of(selected_, [&](sim::ObjectId id) {
            const auto* o = newest.find(id);
            return o && (o->flags & (sim::kInjured | sim::kDead));
        });
        if (casualties) {
            if (bar_.units == selected_ && !bar_.buttons.empty()) {
                bar_.buttons.clear();
                ++bar_.serial;
            }
            pointer_ = {};
            pointer_target_ = {};
        }
        if (drop || selected_.empty() || casualties) {
            drop_current_command();
        }
        const double now =
            std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        const Ray ray = ray_at(scene, in.mouse_x, in.mouse_y, width, height);
        Aim aim = aim_at(ray, latest, scene, stream);
        const auto areas = launch_areas();
        const auto ramp = std::find_if(areas.begin(), areas.end(), [&](const auto& a) {
            return a.hit(ray.origin, ray.direction);
        });
        const auto* launch = ramp == areas.end() ? nullptr : launch_command();
        if (launch) {
            // Keep ordinary left-click unit selection. The ring is a ground target even
            // over bank scenery, and hover and right click must ask the very same script.
            aim.id = {};
            aim.scenery = false;
            aim.door = 0;
            aim.behind.clear();
            aim.has_ground = true;
            aim.floor = aim.point = ramp->target;
        }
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
            order(selected_, launch ? launch->name : current_, hovered, point, false, floor, aim.behind, aim.door);
        }
        if (in.was_pressed(drivers::Key::Escape)) {
            drop_current_command();
        }
        request_bar(now);
        request_targets(scene, width, height, now);
        if (!targeting && pointer_over_world_ && (hovered || ground)) {
            request_pointer(hovered, point, now, floor, aim.behind, aim.door, launch);
        }
    }
    fire_debug_.update(renderer, scene, latest);
    sync_spawned(latest, stream, scene);
    if (!still && !replay_) { // the camera is photo mode's or Studio's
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
    }
    stream.pump(scene, 2); // places spawned objects whose prototype has loaded
    if (before_draw) {
        before_draw();
    }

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
            stream.pose_object(renderer, scene, states, elapsed);
        }
        for (const auto& door : states.doors) {
            if (!seen)
                break;
            if (!door.attachment.starts_with("house:")) continue;
            stream.pose_door(scene, states.id.value, door.attachment, door.pose(light_time_));
        }
        if (!states.on.empty() || !states.off.empty() || !states.transforms.empty()) {
            stream.switch_scenery_children(scene, states.id.value, states.on, states.off, states.transforms);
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
        const bool has_switches = it != latest.lights.end() && it->id == id;
        if (has_switches) {
            switches = {it->groups, it->since, it->disabled};
            switches.on_groups = it->on_groups;
            switches.beacon_controls = it->beacons;
            switches.sync = it->sync;
        }
        if (const studio::UnitLook* look = look_of(id); look && look->blue != studio::UnitBlue::Recorded) {
            constexpr auto kBlue = static_cast<std::uint16_t>(1u << static_cast<unsigned>(model::LightGroup::Blue));
            if (look->blue == studio::UnitBlue::On) {
                switches.groups |= kBlue;
            } else {
                switches.groups = static_cast<std::uint16_t>(switches.groups & ~kBlue);
                switches.on_groups = {}; // a light sidecar's stages are emergency lights too
            }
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
        lights_.add(*o.prototype, world, switches, !o.mover, has_switches,
                    ViewLights::MeshInstances{scene.instances, o.parts.empty() ? 0 : o.parts.front().id});
    };
    if (lamps_dirty_) {
        hidden_lamps_.assign(hidden_objects_.begin(), hidden_objects_.end());
        std::sort(hidden_lamps_.begin(), hidden_lamps_.end());
        lamps_dirty_ = false;
    }
    searchlights_.clear();
    const bool ripples = scene.water != render::WaterQuality::Off && !scene.liquid_instances.empty();
    scene.ripples.begin(light_time_, scene.water);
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
        const studio::UnitLook* look = look_of(id);
        if (!b || (look && look->hidden) || (b->flags & (sim::kHidden | sim::kInVehicle)) ||
            (b->pose.bits & sim::kPoseStretcher)) {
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
        std::optional<sim::LadderPose> ladder;
        std::optional<sim::CranePose> boom;
        if (children) {
            ladder = sim::LadderPose::from(children->joints);
            const auto before = ladder && earlier ? sim::LadderPose::from(earlier->joints) : std::nullopt;
            if (before) ladder = sim::lerp(*before, *ladder, view.alpha);
            boom = sim::CranePose::from(children->joints);
            const auto was = boom && earlier ? sim::CranePose::from(earlier->joints) : std::nullopt;
            if (was) boom = sim::lerp(*was, *boom, view.alpha);
            if (boom && stream.gpu()) crane_cables_.draw(scene, *stream.gpu(), id.value, world, *boom);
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
            }
            // Taken off: drawn where it was put, shut, and no longer part of the car's pick box.
            const auto part_index = static_cast<std::size_t>(&part - placed[i].parts.data());
            const auto* prototype = placed[i].prototype;
            const auto* source = prototype && part_index < prototype->parts.size()
                                     ? &prototype->parts[part_index]
                                     : nullptr;
            if (source && source->scriptable()) {
                shown = shown && (children ? mesh_children_visible(*source, children->on, children->off)
                                           : source->initially_visible());
            }
            if (part.child >= 0 || (source && source->scriptable()))
                scene.instances.set_visible(part.id, shown);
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
                        if (track.channel != motion.attachment &&
                            !(part.door && motion.attachment == "door:" + std::to_string(part.door)))
                            continue;
                        const float phase = motion.pose(light_time_);
                        local = track.sample(phase) * local;
                        break;
                    }
                }
            }
            if (boom && sim::crane_part(part.attachment)) {
                local = Scene::crane_transform(*boom, part) * local;
            }
            if (ladder && Scene::ladder_part(part.attachment)) {
                local = Scene::ladder_transform(*ladder, part.attachment) * local;
                // The basket folds down as the ladder is set up; the cannon unfolds with it.
                if (part.morph_assets && shown && seen_px > 0) {
                    const auto& clips = part.model->mesh.morph_animations;
                    const auto down = std::ranges::find_if(clips, [](const auto& clip) {
                        return vfs::fold_case(clip.name) == "dlk_basket_down" && !clip.keys.empty();
                    });
                    if (down != clips.end()) {
                        scene.morph_pose(renderer, *part.morph_assets, part.id, *part.model, *down, ladder->out);
                    }
                }
            }
            if (shown && part.model && part.attachment == "cannon" && is_vehicle(id) &&
                !(children && !children->joints.empty() && part.tracks)) {
                local = fire_.pose_monitor(latest, id, world, local, part.model->render, frame_dt);
            }
            if (source && children && !children->transforms.empty())
                local = mesh_child_pose(*source, children->transforms, local);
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
                hold(renderer, stream, scene, *b, (*names)[b->hand_model], *held_hand, world);
            } else if (b->equipment) {
                const bool connected = std::ranges::any_of(latest.hoses, [&](const auto& h) {
                    return h.holder == id;
                });
                const auto tool = render::equipment_prototype(b->equipment, connected, &loader_->compat());
                hold(renderer, stream, scene, *b, tool, *held_hand, world);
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
        // Reuse the interpolated transform, visibility test and local bounds. The
        // simulation already excludes submerged divers and carried people from swimming.
        if (ripples && seen_px > 0 && !(b->flags & (sim::kUnplaced | sim::kDead | sim::kDying))) {
            if (b->pose.bits & sim::kPoseSwimming) {
                scene.ripples.swimmer(id.value, position, (b->pose.bits & sim::kPoseDrowning) != 0);
            } else if (b->vehicle_type == model::vehicle_type::kRescueBoat ||
                       b->vehicle_type == model::vehicle_type::kFlb) {
                auto centre = box.shape.centre;
                centre.z = 0;
                scene.ripples.hull(id.value, render::transform_point(world, centre),
                                   {world.m[0][0], world.m[1][0]}, box.shape.half.x, box.shape.half.y, b->speed);
            }
        }
    }
    scene.lighting.ripples = ripples ? scene.ripples.finish() : nullptr;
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
    crane_cables_.end_frame(scene);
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
        lights_.add(*object.prototype, object.world, {}, !object.mover, false,
                    ViewLights::MeshInstances{scene.instances, object.first});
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
    fire_.add_particles(previous, latest, view.alpha, *link_, stream);
    combat_.update(latest, *link_, hose_hands_, scene, width, height);
    debris_view_.update(previous, latest, view.alpha < 0.5f ? previous : latest, *link_, stream, scene, renderer,
                        static_cast<float>(anim_dt_ms / 1000));
    hose_hands_.clear();
    gather_target_parts(stream);
}

void SimView::ignite_near(Vec3 centre, std::uint32_t n) {
    if (link_) {
        fire_.ignite_near(*link_, centre, n);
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
