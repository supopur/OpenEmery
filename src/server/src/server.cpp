#include "oe/server/server.hpp"

#include "order_log.hpp"
#include "session.hpp"

#include "oe/core/text.hpp"
#include "oe/crash/crash.hpp"
#include "oe/model/vehicle_type.hpp"
#include "oe/net/protocol.hpp"
#include "oe/script/legacy_command_dispatch.hpp"
#include "oe/script/legacy_dispatch.hpp"
#include "oe/script/script_report.hpp"
#include "oe/sim/boat_launch.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <numbers>
#include <thread>
#include <unordered_set>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <process.h>
#include <windows.h>
#else
#include <pthread.h>
#endif

namespace oe::server {
namespace {

using Clock = std::chrono::steady_clock;

// The server thread runs the mods' scripts, and CINT recurses deeply: a KH dispatch
// overflowed the 512 KB macOS gives a secondary thread. std::thread cannot choose the size.
constexpr std::size_t kStackBytes = 16 * 1024 * 1024;
// Messages taken from one client between two ticks; the rest wait.
constexpr std::size_t kMessagesPerTick = 1024;
// Unit calls of one player that may wait for a busy entry at a time.
constexpr std::size_t kMaxPendingCalls = 64;

struct Client {
    std::unique_ptr<net::Connection> connection;
    bool host = false;
    bool joined = false;
    bool needs_full = true;
    int browser_service = -1;
    sim::PlayerId player = sim::kNoPlayer;
    std::string name;
    std::string identity;
    Clock::time_point deadline = Clock::now() + std::chrono::seconds(10);
    std::string current_command;
    sim::ObjectId watched;
    struct PendingCall {
        Vec3 entry;
        net::CallUnit request;
    };
    std::vector<PendingCall> pending_calls; // discarded on disconnect
    bool wants_fire_params = false;
    // The player's parts of the last state sent and of the next one (the rest empty).
    sim::Snapshot sent, next;
    sim::NavigatorState navigator;
    std::vector<sim::CommandButton> bar_shown; // the last command bar sent (settled_command_bar)
    std::uint64_t script_log_seq = 0;          // the last ScriptLog sent (Session::script_log)
};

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
            out.push_back({centre.x + radius * std::cos(a), centre.y + radius * std::sin(a), centre.z});
        }
    }
    return out;
}

// What can burn, for views that mark it and aim at it.
std::vector<net::Burnable> burnables(const sim::Simulation& sim) {
    const sim::World& world = sim.world();
    const sim::FireSystem& fire = sim.fire();
    std::vector<net::Burnable> out;
    for (std::uint32_t s = 0; s < world.size(); ++s) {
        const sim::ObjectId id = world.id(s);
        if (!fire.has_fire(id)) {
            continue;
        }
        net::Burnable b;
        b.object = id;
        b.kind = world.kind(s);
        b.moves = world.mover_index(s) != sim::World::kNoSlot || b.kind == sim::ObjectKind::Vehicle ||
                  b.kind == sim::ObjectKind::Person;
        b.position = world.position(s);
        b.radius_xy = world.radius_xy(s);
        if (const sim::FireId own = fire.own_fire(id)) {
            if (const auto info = fire.fire(own)) {
                b.radius = std::max(b.radius, info->inner_radius);
            }
        }
        const std::size_t children = fire.num_fire_children(id);
        for (std::size_t k = 0; k < children; ++k) {
            const sim::FireId child = fire.fire_child(id, k);
            if (const auto info = fire.fire(child)) {
                b.radius = std::max(b.radius, info->inner_radius);
                if (!b.moves) {
                    b.fires.push_back({child, info->position, info->inner_radius});
                }
            }
        }
        out.push_back(std::move(b));
    }
    for (const sim::FireId id : fire.map_fires()) {
        if (const auto info = fire.fire(id)) {
            net::Burnable b;
            b.position = info->position;
            b.radius = info->inner_radius;
            b.fires.push_back({id, info->position, info->inner_radius});
            out.push_back(std::move(b));
        }
    }
    return out;
}

net::ObjectDetails details_of(const sim::Simulation& sim, sim::ObjectId id) {
    const sim::World& w = sim.world();
    net::ObjectDetails d;
    d.id = id;
    const std::uint32_t s = w.slot(id);
    if (s == sim::World::kNoSlot) {
        return d;
    }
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
            d.equip_doors += door.use == model::DoorUse::Equipment ? 1 : 0;
            d.person_doors += door.use == model::DoorUse::Person ? 1 : 0;
            d.special_doors += door.use == model::DoorUse::Special ? 1 : 0;
        }
        d.connector_count = static_cast<std::uint32_t>(u->connectors.size());
        d.carries = u->carries;
        d.hydrant = u->hydrant;
    }
    return d;
}

void set_keys(std::uint8_t keys) {
    script::set_priority_key((keys & (net::kLeftCtrl | net::kRightCtrl)) != 0);
    script::set_left_shift((keys & net::kLeftShift) != 0);
    script::set_right_shift((keys & net::kRightShift) != 0);
    script::set_left_ctrl((keys & net::kLeftCtrl) != 0);
    script::set_right_ctrl((keys & net::kRightCtrl) != 0);
}


} // namespace

namespace {

// A client's unit list: each unit once, in its order, and no more than a selection can hold, so
// that no message makes the scripts run without bound.
constexpr std::size_t kMaxOrderUnits = 512;
constexpr std::size_t kMaxPointerAlone = 8; // units asked one by one for a hover
std::vector<sim::ObjectId> unit_list(const std::vector<sim::ObjectId>& units) {
    std::vector<sim::ObjectId> out;
    std::unordered_set<std::uint32_t> seen;
    for (const sim::ObjectId unit : units) {
        if (out.size() == kMaxOrderUnits) {
            break;
        }
        if (seen.insert(unit.value).second) {
            out.push_back(unit);
        }
    }
    return out;
}

std::vector<sim::ObjectId> click_candidates(const net::Click& click) {
    std::vector<sim::ObjectId> candidates{click.target};
    const auto count = std::min(click.behind.size(), net::kMaxClickBehind);
    candidates.insert(candidates.end(), click.behind.begin(),
                      click.behind.begin() + static_cast<std::ptrdiff_t>(count));
    return candidates;
}

} // namespace

struct GameServer::Impl {
    const vfs::Vfs* files = nullptr;
    std::atomic<bool> map_pending{false};
    ServerOptions options;
    std::unique_ptr<Session> session;
    std::unique_ptr<OrderLog> order_log;
    std::vector<std::uint32_t> dispatch_sirens;

    std::vector<std::unique_ptr<Client>> clients;
    // A remote seat belongs to the TLS identity, never to the supplied display name.
    std::map<std::uint32_t, Clock::time_point> reserved;
    std::map<std::uint32_t, std::string> seats;
    std::mutex arriving_mutex;
    std::vector<std::unique_ptr<Client>> arriving;

    net::ObjectTable objects;
    net::SharedState sent, scratch; // the last state sent and the one being made

    bool waiting_for_players = false;
    bool paused = false;
    double time_scale = 1;
    std::uint32_t steps = 0;
    bool control_changed = false;

    std::atomic<bool> running{false};
    mutable std::mutex stats_mutex;
    LoopStats published; // the last finished window
    double last_tick_ms = 0, last_send_ms = 0; // of the tick that just ran
#if defined(_WIN32)
    HANDLE thread = nullptr;
#else
    pthread_t thread{};
#endif

    sim::Simulation& sim() { return *session->simulation; }

    void log(const std::string& text) const { options.log(text); }

    // --- Clients -------------------------------------------------------------------

    bool receive() {
        {
            std::lock_guard lock(arriving_mutex);
            for (auto& c : arriving) {
                clients.push_back(std::move(c));
            }
            arriving.clear();
        }
        for (auto& c : clients) {
            const bool remote = !c->identity.empty();
            if (remote && (!c->connection->open() || (!c->joined && Clock::now() > c->deadline))) {
                c->connection->close();
                continue;
            }
            const auto budget = remote ? 32u : kMessagesPerTick;
            for (std::size_t n = 0; n < budget; ++n) {
                auto delivery = c->connection->receive();
                if (!delivery) {
                    break;
                }
                auto message = net::decode_client(delivery->data);
                if (!message) {
                    log("server: dropping " + (c->name.empty() ? std::string("a client") : c->name) + ": " +
                        message.error().message);
                    c->connection->close();
                    break;
                }
                handle(*c, *message);
                if (!c->connection->open()) {
                    break;
                }
            }
        }
        bool left = false;
        std::erase_if(clients, [this, &left](const std::unique_ptr<Client>& c) {
            if (c->connection->open()) {
                return false;
            }
            if (waiting_for_players && (c->joined || std::find(options.lobby->begin(), options.lobby->end(),
                                                               c->identity) != options.lobby->end())) {
                left = true;
            }
            if (c->joined) {
                sim().script_presentation().player(c->player).mouse_buttons = {};
                sim().execute(sim::cmd::LeavePlayer{c->player});
                sim().remove_player(c->player, options.lobby.has_value());
                if (!c->identity.empty()) {
                    reserved[c->player.value] = Clock::now() + std::chrono::seconds(60);
                }
            }
            return true;
        });
        if (waiting_for_players) {
            if (left) {
                for (auto& c : clients) {
                    refuse(*c, "a lobby player left during loading");
                }
                return false;
            }
            const auto loaded =
                std::count_if(clients.begin(), clients.end(), [](const auto& c) { return c->joined; });
            if (static_cast<std::size_t>(loaded) != options.lobby->size() + 1) {
                return false;
            }
            waiting_for_players = false;
        }
        return true;
    }

    void refuse(Client& c, std::string reason) {
        c.connection->send(net::encode(net::Refused{std::move(reason)}));
        c.connection->close();
    }

    bool taken(sim::PlayerId player) const {
        return std::any_of(clients.begin(), clients.end(),
                           [player](const auto& c) { return c->joined && c->player == player; });
    }

    // The number of a joining guest: its reserved seat or one with its script data, else the
    // lowest free one that keeps nobody else's data, else (all are kept) the lowest free one,
    // whose data goes. 0: none is free.
    sim::PlayerId guest_number(const std::string& name) {
        const sim::DataStore& data = sim().world().data();
        const auto now = Clock::now();
        const auto kept = [&](sim::PlayerId id) {
            const auto it = reserved.find(id.value);
            return (it != reserved.end() && it->second > now) || data.size(sim::DataOwner::player(id)) > 0;
        };
        const auto name_of = [&](sim::PlayerId id) {
            const auto it = seats.find(id.value);
            return it == seats.end() ? std::string_view{} : std::string_view{it->second};
        };
        constexpr std::uint32_t kFirst = sim::kHostPlayer.value + 1;
        for (std::uint32_t n = kFirst; n <= sim::kMaxPlayerId; ++n) {
            const sim::PlayerId id{n};
            if (!taken(id) && kept(id) && name_of(id) == name) {
                return id;
            }
        }
        for (std::uint32_t n = kFirst; n <= sim::kMaxPlayerId; ++n) {
            const sim::PlayerId id{n};
            // Data nobody has left (written before anyone held the number) is for the newcomer.
            if (!taken(id) && (!kept(id) || name_of(id).empty())) {
                return id;
            }
        }
        for (std::uint32_t n = kFirst; n <= sim::kMaxPlayerId; ++n) {
            const sim::PlayerId id{n};
            if (!taken(id)) {
                sim().clear_player_data(id);
                return id;
            }
        }
        return sim::kNoPlayer;
    }

    void join(Client& c, const net::Hello& hello) {
        if (c.joined) {
            return;
        }
        if (hello.protocol != net::kProtocolVersion) {
            refuse(c, "this server speaks protocol " + std::to_string(net::kProtocolVersion));
            return;
        }
        const auto players = static_cast<std::uint32_t>(
            std::count_if(clients.begin(), clients.end(), [](const auto& other) { return other->joined; }));
        if (players >= options.max_players) {
            refuse(c, "the game is full");
            return;
        }
        const std::string name = hello.name.substr(0, 64);
        if (!c.identity.empty()) {
            if (hello.name.size() > 64 || name.empty() || !text::is_valid_utf8(name) ||
                std::any_of(name.begin(), name.end(),
                            [](unsigned char ch) { return ch < 32 || ch == 127; })) {
                refuse(c, "invalid player name");
                return;
            }
            if (std::any_of(clients.begin(), clients.end(), [&](const auto& other) {
                    return other->joined && other->identity == c.identity;
                })) {
                refuse(c, "this player is already connected");
                return;
            }
        }
        const auto owner = c.identity.empty() ? "local:" + name : "tls:" + c.identity;
        sim::PlayerId id = sim::kHostPlayer;
        if (!c.host && options.lobby) {
            const auto& roster = *options.lobby;
            const auto seat = std::find(roster.begin(), roster.end(), c.identity);
            if (c.identity.empty() || seat == roster.end()) {
                refuse(c, "the game has already started");
                return;
            }
            id = sim::PlayerId{2 + static_cast<std::uint32_t>(seat - roster.begin())};
        } else if (!c.host) {
            id = guest_number(owner);
        }
        if (id == sim::kNoPlayer || taken(id)) {
            refuse(c, "the game is full");
            return;
        }
        if (hello.lobby) {
            // A restarted viewer still has to load the map. A live client's
            // automatic reconnect can go straight to the game Hello instead.
            if (!options.lobby || waiting_for_players || c.host) {
                refuse(c, "the game is starting");
                return;
            }
            c.deadline = Clock::now() + std::chrono::seconds(180);
            net::LobbyRoster resume;
            resume.start = true;
            c.connection->send(net::encode(resume));
            return;
        }
        c.joined = true;
        c.needs_full = true;
        c.player = id;
        c.name = name;
        reserved.erase(id.value);
        if (auto old = seats.find(id.value); old != seats.end() && old->second != owner) {
            sim().script_presentation().player(id) = {};
        }
        seats[id.value] = owner;
        sim().execute(sim::cmd::JoinPlayer{id, name});
        net::Welcome welcome;
        welcome.player = id;
        welcome.host = c.host;
        welcome.original_fire = options.original_fire;
        welcome.teams = options.teams;
        welcome.tick_rate = static_cast<std::uint32_t>(std::lround(1.0f / sim().dt()));
        welcome.map = options.map;
        if (c.identity.empty()) {
            welcome.notes = session->notes; // local diagnostics can include paths
        }
        welcome.callouts = session->callouts;
        welcome.burnables = burnables(sim());
        c.connection->send(net::encode(welcome));
        log("server: " + c.name + " joined as player " + std::to_string(id.value) +
            (c.host ? " (host)" : ""));
    }

    // --- Messages ------------------------------------------------------------------

    void handle(Client& c, net::ClientMessage& message) {
        if (const auto* hello = std::get_if<net::Hello>(&message)) {
            join(c, *hello);
            return;
        }
        if (!c.joined || waiting_for_players) {
            return;
        }
        if (auto* m = std::get_if<net::SendCommand>(&message)) {
            command(c, *m);
        } else if (auto* order_message = std::get_if<net::Order>(&message)) {
            order(c, *order_message);
        } else if (const auto* leave = std::get_if<net::Disembark>(&message)) {
            const auto* vehicle = sim().world().mover(leave->vehicle);
            if (vehicle && sim().crew_exit(leave->vehicle, leave->person) != sim::Simulation::CrewExit::Blocked &&
                sim().selectable_by(c.player, leave->vehicle) && sim().may_command(c.player, leave->vehicle) &&
                sim().is_player_unit(leave->person) && sim().may_command(c.player, leave->person) &&
                std::find(vehicle->passengers.begin(), vehicle->passengers.end(), leave->person) !=
                    vehicle->passengers.end()) {
                // Hidden crew need not accept raw player commands. Authorize the
                // vehicle order above, then queue the same exit as a script.
                if (sim().allow_order("Disembark", leave->person, leave->vehicle,
                                      sim().world().position(vehicle->slot), c.player)) {
                    sim().execute(sim::cmd::LeaveVehicle{leave->person});
                }
            }
        } else if (const auto* bar = std::get_if<net::RequestCommandBar>(&message)) {
            command_bar(c, *bar);
        } else if (const auto* pointer = std::get_if<net::RequestPointer>(&message)) {
            pointer_at(c, *pointer);
        } else if (const auto* request = std::get_if<net::RequestTargets>(&message)) {
            targets(c, *request);
        } else if (const auto* pick = std::get_if<net::PickCommand>(&message)) {
            c.current_command = pick->name;
            if (session->scripts) {
                session->scripts->set_current_command(c.current_command);
            }
        } else if (const auto* call = std::get_if<net::CallUnit>(&message)) {
            // The limit is on calls waiting for an entry: one that can go now always does.
            if (auto entry = call_unit(c, *call, false)) {
                if (c.pending_calls.size() < kMaxPendingCalls) {
                    c.pending_calls.push_back({*entry, *call});
                } else {
                    tell(c, call->unit + " was not sent: too many units are waiting");
                }
            }
        } else if (const auto* watch = std::get_if<net::Watch>(&message)) {
            c.watched = watch->object;
        } else if (std::holds_alternative<net::RequestFireParams>(message)) {
            c.wants_fire_params = true;
        } else if (const auto* buttons = std::get_if<sim::MouseButtons>(&message)) {
            sim().script_presentation().player(c.player).mouse_buttons = *buttons;
        } else if (const auto* report = std::get_if<net::NavigatorReport>(&message)) {
            auto& ui = sim().script_presentation().player(c.player);
            ui.report_mouse(report->mouse_x, report->mouse_y);
            auto& state = ui.navigator;
            const int service = report->fire_window_open ? 0 : report->police_window_open ? 1
                              : report->ambulance_window_open ? 2 : report->technical_window_open ? 3 : -1;
            sim::cmd::MissionInput input;
            input.player = c.player;
            input.jump = report->jump_to_entry;
            if (service != c.browser_service) input.service = service;
            c.browser_service = service;
            if (service >= 0 && !report->selected_vehicle.empty() &&
                (input.service >= 0 || state.selected_vehicle != report->selected_vehicle)) {
                const auto* unit = session->catalog.find(report->selected_vehicle);
                if (unit && unit->vehicle && static_cast<int>(unit->service) == service) {
                    const auto role = session->unit_roles.find(lower_ascii(unit->prototype));
                    if (role != session->unit_roles.end()) input.vehicle_type = role->second.type;
                }
            }
            if (input.jump || input.service >= 0 || input.vehicle_type >= 0) sim().execute(input);
            state.window_open = report->window_open;
            state.fire_window_open = report->fire_window_open;
            state.objectives_open = report->objectives_open;
            state.equipment_open = report->equipment_open;
            state.targeting = report->targeting;
            state.ticker_open = report->ticker_open;
            state.crew_count = report->crew_count;
            state.ambulance_window_open = report->ambulance_window_open;
            state.finish_screen(report->finished_screen);
            if (!state.notice.empty() && state.notice_id == report->answered_notice) {
                ui.briefing_notice = 0;
                state.notice_ok = report->accepted;
                state.notice.clear();
            }
            state.selected_vehicle = report->selected_vehicle;
        } else if (c.host) {
            host_message(c, message);
        }
    }

    // What only the host may ask: the server's clock, tests and debug tools.
    void host_message(Client& c, net::ClientMessage& message) {
        if (const auto* control = std::get_if<net::Control>(&message)) {
            switch (control->kind) {
            case net::ControlKind::Pause:
                paused = true;
                break;
            case net::ControlKind::Resume:
                paused = false;
                break;
            case net::ControlKind::Step:
                ++steps;
                break;
            case net::ControlKind::TimeScale:
                time_scale = std::clamp(control->value, 0.01, 100.0);
                break;
            }
            control_changed = true;
        } else if (const auto* squad = std::get_if<net::SpawnSquad>(&message)) {
            spawn_squad(c, *squad);
        } else if (const auto* callout = std::get_if<net::StartCallout>(&message)) {
            start_callout(callout->id);
        } else if (const auto* request = std::get_if<net::RequestDetails>(&message)) {
            net::Details details;
            for (const sim::ObjectId id : request->objects) {
                if (details.objects.size() == 256) {
                    break;
                }
                details.objects.push_back(details_of(sim(), id));
            }
            c.connection->send(net::encode(details));
        } else if (const auto* path = std::get_if<net::RequestPathDebug>(&message)) {
            sim().trace_path(path->object);
            net::PathDebug reply;
            reply.object = path->object;
            reply.live = sim().path_live(path->polygons);
            for (const sim::PathPlan& plan : sim().traced_plans()) {
                if (plan.serial > path->have) {
                    reply.plans.push_back(plan);
                }
            }
            c.connection->send(net::encode(reply));
        }
    }

    void command(const Client& c, net::SendCommand& m) {
        sim::CommandMessage& message = m.message;
        using Guest =
            sim::CommandSet<sim::cmd::SetSelected, sim::cmd::SetGroup, sim::cmd::ReportCamera,
                            sim::cmd::UiInput, sim::cmd::UiAction, sim::cmd::KeyPress, sim::cmd::BuyUnit,
                            sim::cmd::SellUnit, sim::cmd::SetLight>;
        if (!c.identity.empty() && !Guest::holds(message.command)) {
            return;
        }
        if (m.as_game) {
            if (!c.host) {
                log("server: " + c.name + " may not send game commands");
                return;
            }
            message.issuer = sim::kSystemPlayer;
        } else {
            message.issuer = c.player; // whatever the client wrote
            // The game's speed and running a script command by name are not for players:
            // the latter runs as the game, so it goes through an Order, which checks.
            if (message.command.holds<sim::cmd::ExecuteCommand>() ||
                (!c.host && message.command.holds<sim::cmd::SetGameSpeed>())) {
                log("server: " + c.name + ": " + sim::describe(message.command) + " refused");
                return;
            }
            // A plain move sent as a command is a player's order too (orders through command
            // scripts are asked in script::run_command).
            if (const auto* move = message.command.get_if<sim::cmd::MoveTo>();
                move && !sim().allow_order("MoveTo", move->object, sim::kNoObject, move->target, c.player)) {
                return;
            }
        }
        sim().submit(std::move(message));
    }

    // Scripts answer for this player until done_answering().
    void answer_for(const Client& c, std::uint8_t keys) {
        sim().set_script_player(c.player);
        set_keys(keys);
        session->scripts->set_current_command(c.current_command);
    }
    void done_answering() {
        script::set_priority_key(false);
        sim().set_script_player(sim::kNoPlayer);
    }

    // Hover and execution resolve one command and one ray hit for the selection.
    int clicked_door(const net::Click& click, sim::ObjectId target) {
        if (!click.scenery || !target || target != click.target || click.door <= 0) return 0;
        const auto& w = sim().world();
        if (!w.exists(target) || w.kind(w.slot(target)) != sim::ObjectKind::OpenHouse) return 0;
        const auto* u = sim().unit(target);
        return u && u->house_door(click.door) ? click.door : 0;
    }

    // Both hover and execution need the visible surface at a ground click. Projecting
    // through a river to its bed can put a ramp or a bridge site outside 3D reach.
    float click_height(Vec3 at) {
        const auto& s = sim();
        const float ground = s.ground_height_near(at);
        const auto surface = s.water_height(at.x, at.y);
        return surface ? std::max(*surface, ground) : ground;
    }

    script::CommandChoice resolve_click(std::span<const sim::ObjectId> units, const net::Click& click,
                                        const std::string& command, bool double_click = false) {
        if (units.empty()) {
            return {};
        }
        auto& host = *session->scripts;
        auto& s = sim();
        Vec3 at = click.position;
        if (!click.scenery || !s.aerial(units.front()) || !std::isfinite(at.z)) {
            at.z = click_height(at);
        }
        auto target = click.target;
        if (click.scenery && target) {
            const auto candidates = click_candidates(click);
            auto hit = script::scenery_click(host, s, command, units, candidates, at, clicked_door(click, target));
            if (hit.target) {
                return hit;
            }
            target = sim::kNoObject;
            at = click.floor;
            at.z = click_height(at);
        }
        return script::choose_command(host, s, units, target, at, double_click, command);
    }

    // A unit's own default, for a selection with no command in common (a vehicle that drives
    // and one that flies). A right click on a selected unit offers each unit itself.
    script::CommandChoice resolve_alone(sim::ObjectId unit, std::span<const sim::ObjectId> units,
                                        net::Click click) {
        if (std::find(units.begin(), units.end(), click.target) != units.end()) {
            click.target = unit;
            click.scenery = false;
        }
        return resolve_click(std::span{&unit, 1}, click, {});
    }

    void order(Client& c, const net::Order& m) {
        net::OrderDone done;
        if (!session->scripts) {
            return;
        }
        script::LegacyScriptHost& host = *session->scripts;
        sim::Simulation& s = sim();
        answer_for(c, m.keys);
        const bool on_self = m.on_self, scenery = m.click.scenery;
        const Vec3 position = m.click.position;
        const Vec3 below = scenery ? m.click.floor : position;
        const std::string& command = m.command;
        // A button pressed: each unit is offered itself first; a command that does not take it is
        // picked and waits for the player's target (script::press_command).
        const bool press = on_self && !command.empty();
        std::vector<sim::ObjectId> units;
        for (const sim::ObjectId unit : unit_list(m.units)) {
            std::string reason;
            if (s.may_command(c.player, unit, &reason)) {
                units.push_back(unit);
            } else if (s.world().exists(unit)) {
                log("order refused for unit " + std::to_string(unit.value) + ": " + reason);
            }
        }
        script::CommandChoice choice;
        const bool picked_move = sim::same_command_name(command, "MoveTo") || sim::same_command_name(command, "FlyTo");
        if (press || (!command.empty() && !scenery && !picked_move)) {
            choice.command = command;
            choice.target = m.click.target;
        } else {
            choice = resolve_click(units, m.click, command, on_self);
        }
        if (choice.activate) {
            done.activate = choice.command;
            done.left_click = choice.left_click;
            done.selection = units;
            done_answering();
            c.connection->send(net::encode(done));
            return;
        }
        const bool separately = command.empty() && !on_self && choice.command.empty() && units.size() > 1;
        const auto spots = spread(below, units.size());
        bool drop = false, ran_any = false;
        for (std::size_t i = 0; i < units.size(); ++i) {
            const sim::ObjectId unit = units[i];
            if (!s.world().exists(unit)) {
                continue;
            }
            script::CommandChoice mine = choice;
            if (separately) {
                mine = resolve_alone(unit, units, m.click);
                if (mine.activate) {
                    mine = {}; // picking a command for the next click takes the whole selection
                }
            }
            const auto& name = mine.command;
            const auto target = mine.target;
            const bool own = on_self || (target && (separately ? target == unit
                                                              : std::find(units.begin(), units.end(), target) !=
                                                                    units.end()));
            // Preserve the shared click through movement and dispatch scripts. Ground
            // vehicles reserve their own places when the queued drive actually starts.
            const auto* moving = s.world().mover(unit);
            const Vec3 ground = moving && moving->ground_vehicle() ? below : spots[i];
            Vec3 at = !own && !target ? ground : position;
            if (!scenery || !target || !s.aerial(unit) || !std::isfinite(at.z)) {
                at.z = click_height(at);
            }
            const auto on = own ? unit : target;
            if (name.empty()) {
                if (order_log) {
                    order_log->order(s, name, false, unit, on, at, {});
                }
                continue;
            }
            if (press) {
                at = s.world().position(s.world().slot(unit));
            }
            const script::CommandRun r = press ? script::press_command(host, s, name, unit)
                                               : script::run_command(host, s, name, unit, on, at,
                                                                     clicked_door(m.click, on));
            if (order_log) {
                order_log->order(s, name, !command.empty(), unit, on, at,
                                 r.ran ? std::string_view{} : r.refused);
            }
            if (!r.ran && r.waits) {
                continue; // picked: the player's next click is its target
            }
            if (!r.ran) {
                const sim::Mover* mover = s.world().mover(unit);
                const std::uint32_t ts = on ? s.world().slot(on) : sim::World::kNoSlot;
                log(name + ": refused for unit " + std::to_string(unit.value) + " (" +
                    s.world().prototype(s.world().slot(unit)) + ", holds equipment " +
                    std::to_string(mover ? mover->equipment : 0u) + "): " + std::string(r.refused) +
                    "; target " + std::to_string(on.value) +
                    (ts == sim::World::kNoSlot ? std::string(" (the ground)")
                                               : " " + s.world().prototype(ts)) +
                    (on && s.fire().is_burning(on) ? ", burning"
                     : on                          ? ", not burning"
                                                   : ""));
                continue;
            }
            if (!ran_any && !session->replies.empty()) session->acknowledge(unit, name);
            ran_any = true;
            if (std::getenv("OE_VIEWER_VERBOSE")) {
                log("order: " + name + " ran for unit " + std::to_string(unit.value) + ", target " +
                    std::to_string(on.value) + " at " + std::to_string(std::lround(at.x)) + " " +
                    std::to_string(std::lround(at.y)));
            }
            // A button that acts on the unit itself keeps it selected (likely): the mods'
            // dispatch desks mark one vehicle after another and then send them.
            if (r.deselect && !own) {
                done.deselect.push_back(unit);
            }
            drop = drop || (!command.empty() && !r.keep_current);
        }
        done_answering();
        done.drop_current = drop && ran_any;
        c.connection->send(net::encode(done));
    }

    void command_bar(Client& c, const net::RequestCommandBar& m) {
        net::CommandBar bar;
        bar.units = m.units;
        std::vector<sim::ObjectId> units;
        const std::vector<sim::ObjectId> listed = unit_list(m.units);
        for (const sim::ObjectId unit : listed) {
            if (sim().may_command(c.player, unit)) {
                units.push_back(unit);
            }
        }
        if (!units.empty() && units.front() == listed.front()) {
            const auto* vehicle = sim().world().mover(listed.front());
            if (vehicle && sim().world().kind(vehicle->slot) == sim::ObjectKind::Vehicle) {
                const auto seat_list = [](const std::vector<sim::ObjectId>& people, std::size_t capacity) {
                    const auto n = std::min<std::size_t>(12, people.size());
                    std::vector<sim::ObjectId> result(people.begin(), people.begin() + n);
                    result.resize(std::clamp<std::size_t>(capacity, n, 12));
                    return result;
                };
                bar.passengers = seat_list(vehicle->passengers, vehicle->max_passengers);
                bar.transports = seat_list(vehicle->transports, vehicle->max_transports);
            }
        }
        if (session->scripts && !units.empty()) {
            answer_for(c, m.keys); // scripts show some commands only while Ctrl or Shift is held
            bar.buttons = script::settled_command_bar(*session->scripts, sim(), units, c.bar_shown);
            done_answering();
        }
        // Both the stock trailer and scripted carriers advertise this command icon.
        // Never let an unavailable stage or a dry target turn into an order to drive.
        if (std::any_of(bar.buttons.begin(), bar.buttons.end(), [](const auto& b) {
                return b.enabled && b.possible && sim::same_command_name(b.icon, "ShipDropWater");
            })) {
            for (const auto& stage : sim().landing_stages()) {
                if (!stage.active || !stage.trailer || !(stage.click_radius > 0)) continue;
                if (auto point = sim::launch_target(sim(), stage))
                    bar.launch_areas.push_back({stage.centre, *point, stage.click_radius});
            }
        }
        c.bar_shown = bar.buttons;
        if (order_log) {
            order_log->state(sim(), listed, bar.buttons);
        }
        c.connection->send(net::encode(bar));
    }

    void pointer_at(const Client& c, const net::RequestPointer& m) {
        net::Pointer out;
        sim::Simulation& s = sim();
        if (session->scripts) {
            answer_for(c, m.keys);
            std::vector<sim::ObjectId> units;
            for (const auto unit : unit_list(m.units)) {
                if (s.may_command(c.player, unit)) {
                    units.push_back(unit);
                }
            }
            auto choice = resolve_click(units, m.click, m.command);
            if (m.command.empty() && choice.command.empty() && units.size() > 1) {
                // As order(): each unit its own. The first few are enough for a cursor.
                for (std::size_t i = 0; i < std::min(units.size(), kMaxPointerAlone); ++i) {
                    auto mine = resolve_alone(units[i], units, m.click);
                    if (mine.check.valid && !mine.activate) {
                        choice = std::move(mine);
                        break;
                    }
                }
            }
            out = {choice.check.valid ? choice.target : sim::kNoObject, choice.check.cursor,
                   choice.check.valid, choice.check.label};
            done_answering();
        }
        c.connection->send(net::encode(out));
    }

    // The target highlight (D-131): what the client's picked command could be used on near where
    // it looks. Always answered, with an empty list when there is nothing to check.
    void targets(const Client& c, const net::RequestTargets& m) {
        net::Targets out;
        out.serial = m.serial;
        out.command = m.command;
        sim::Simulation& s = sim();
        if (session->scripts && !m.command.empty()) {
            std::vector<sim::ObjectId> units;
            for (const sim::ObjectId unit : unit_list(m.units)) {
                if (units.size() == net::kMaxTargetUnits) {
                    break;
                }
                if (s.may_command(c.player, unit)) {
                    units.push_back(unit);
                }
            }
            if (!units.empty()) {
                answer_for(c, m.keys);
                out.objects = script::valid_targets(*session->scripts, s, m.command, units, m.centre,
                                                    std::clamp(m.radius, 0.0f, net::kMaxTargetRadius),
                                                    net::kMaxTargetCandidates);
                done_answering();
            }
        }
        c.connection->send(net::encode(out));
    }

    // The unit a call names, or nullptr.
    const model::UnitEntry* called_unit(const net::CallUnit& m) const {
        const std::vector<model::UnitEntry>& units = session->catalog.units;
        const auto it = std::find_if(units.begin(), units.end(), [&m](const model::UnitEntry& u) {
            return static_cast<std::uint8_t>(u.service) == m.service && !u.prototype.empty() &&
                   u.id == m.unit;
        });
        return it == units.end() ? nullptr : &*it;
    }

    std::int32_t vehicle_type_of(const std::string& prototype) const {
        const auto role = session->unit_roles.find(lower_ascii(prototype));
        return role == session->unit_roles.end() ? model::vehicle_type::kNone : role->second.type;
    }

    // What the calls waiting for a free entry will take.
    struct Held {
        std::int64_t money = 0;
        std::int32_t vehicles = 0; // of the unit asked for
    };
    Held held_by_waiting_calls(const std::string& unit) const {
        const model::UnitCatalog& catalog = session->catalog;
        Held held;
        for (const auto& client : clients) {
            for (const Client::PendingCall& pending : client->pending_calls) {
                const model::UnitEntry* entry = called_unit(pending.request);
                if (!entry || (pending.request.free && client->host)) continue;
                const net::CallUnit& m = pending.request;
                held.money += catalog.deployment_cost(*entry,
                                                      m.crew_chosen ? m.crew : catalog.default_crew(*entry));
                if (entry->id == unit) ++held.vehicles;
            }
        }
        return held;
    }

    // A line in this player's ticker. A message is addressed through one of the player's objects:
    // if the player has none yet, everybody reads it.
    void tell(const Client& c, std::string text) {
        sim::Simulation& s = sim();
        sim::ObjectId own = sim::kNoObject;
        for (const sim::Mover& m : s.world().movers()) {
            if (s.world().owner(m.slot) == c.player) {
                own = m.id;
                break;
            }
        }
        s.execute(sim::cmd::ShowMessage{sim::MessageKind::Ticker, own, std::move(text), -1, {1, 0.4f, 0.3f}});
    }

    // Sends a unit of the catalogue in: spends its deployment costs (its price and its crew's) and
    // brings it in at the map's entry point, driving in (or to the player's target), with the crew
    // the player chose (else its default crew, unit.xml <personnel>) in its seats. In free play with
    // a fleet a vehicle must be owned and not on the map yet (docs/sim.md "Purchase").
    // Only a busy entry returns a position. A retry rechecks funds and fleet availability, and a
    // player whose waiting call fails is told why.
    std::optional<Vec3> call_unit(const Client& c, const net::CallUnit& m, bool retry) {
        namespace vt = model::vehicle_type;
        sim::Simulation& s = sim();
        const model::UnitCatalog& catalog = session->catalog;
        const model::UnitEntry* const it = called_unit(m);
        if (!it) {
            return std::nullopt;
        }
        // A refused new call shows on the client's panel; one that was waiting does not.
        const auto refuse = [&](const char* why, bool always = false) -> std::optional<Vec3> {
            if (retry || always) tell(c, it->id + " was not sent: " + why);
            return std::nullopt;
        };
        const auto role = session->unit_roles.find(lower_ascii(it->prototype));
        const int type = role == session->unit_roles.end() ? 0 : role->second.type;
        const bool bomber = type == vt::kLf && role->second.movement == model::MoverClass::Airplane;
        if ((bomber || it->target_only) && !m.to_target) return std::nullopt;
        const bool free = m.free && c.host;
        if (it->hidden && type == vt::kRescueBoat && !free) return std::nullopt;
        std::vector<std::string> crew_units = catalog.default_crew(*it);
        if (m.crew_chosen) {
            if (m.crew.size() > net::kMaxCallCrew || !catalog.crew_fits(*it, m.crew)) {
                return std::nullopt;
            }
            crew_units = m.crew;
        }
        // A script took it, or one of its crew, out of service (OEEconomy::SetUnitAvailable).
        if (!free && (!s.fleet().available(it->id) ||
                      std::ranges::any_of(crew_units, [&](const std::string& member) {
                          return !s.fleet().available(member);
                      }))) {
            return refuse("it is not available", true);
        }
        const std::int64_t cost = free ? 0 : catalog.deployment_cost(*it, crew_units);
        // Calls still waiting at an entry hold their money and fleet vehicles, so that a later
        // call cannot take them away. A retry is one of those calls.
        const Held held = retry || free ? Held{} : held_by_waiting_calls(it->id);
        if (s.money() - held.money < cost) {
            return refuse("not enough money", s.money() >= cost);
        }
        // A vehicle of the fleet: one that is owned and at the base.
        const sim::Fleet& fleet = s.fleet();
        const bool from_fleet = fleet.active && it->vehicle && !free;
        if (from_fleet) {
            const sim::FleetUnit* owned = fleet.find(it->id);
            const std::int32_t away = owned ? s.fleet_deployed(it->id) : 0;
            if (!owned || away + held.vehicles >= owned->owned) {
                return refuse("none left at the base", owned && away < owned->owned);
            }
        }
        Vec3 destination = m.target;
        if (m.to_target) {
            if (!std::isfinite(destination.x) || !std::isfinite(destination.y)) return std::nullopt;
            destination.z = s.ground_height(destination.x, destination.y);
        }
        const std::optional<Entry> chosen = session->entry_for(it->prototype);
        // A dispatcher must be ready for script actions immediately. A drive
        // queued ahead of the confirmation timer can keep it alive indefinitely.
        const bool panel = options.multiplayer && !m.to_target && !free && it->vehicle && crew_units.empty() &&
                           chosen && chosen->medium == 0 && role != session->unit_roles.end() &&
                           role->second.stationary_panel;
        Vec3 start = chosen ? chosen->position : session->centre;
        if (panel) start = chosen->destination;
        if (!chosen || chosen->medium != 1) start.z = s.ground_height(start.x, start.y);
        if (bomber) start.z += sim::Simulation::kFlyHeight;
        const float heading = chosen ? std::atan2(chosen->direction.y, chosen->direction.x) : 0;
        if (!panel && it->vehicle && chosen && chosen->medium == 0) {
            const bool waiting = !retry && std::any_of(c.pending_calls.begin(), c.pending_calls.end(),
                [&](const auto& pending) { return sim::distance_sq_xy(start, pending.entry) < 1; });
            if (waiting || !s.entry_clear(it->prototype, start, heading)) return start;
        }
        if (m.to_target && session->scripts && !script::check_send_to_target(destination)) {
            return refuse("it cannot be sent there");
        }
        const auto price = static_cast<std::int32_t>(cost);
        std::vector<std::string> crew;
        for (const std::string& member : crew_units) {
            const model::UnitEntry* person = catalog.find(member);
            if (person && !person->prototype.empty()) {
                crew.push_back(person->prototype);
            }
        }
        const sim::ObjectId id = s.world().next_id();
        s.execute(sim::cmd::AddMoney{-price});
        s.execute(sim::cmd::Spawn{it->vehicle ? sim::ObjectKind::Vehicle : sim::ObjectKind::Person,
                                  it->prototype, it->id, start, heading, c.player});
        if (!s.world().exists(id)) {
            s.execute(sim::cmd::AddMoney{price}); // could not be made: the money back
            return refuse("it could not be made", true);
        }
        // The rescue boat belongs to the trailer purchase, including in fleet mode: the
        // catalogue's hidden vehicle of the rescue boat type.
        const model::UnitEntry* boat = nullptr;
        if (type == vt::kBoatTrailer) {
            const auto found = std::ranges::find_if(catalog.units, [&](const model::UnitEntry& u) {
                return u.vehicle && u.hidden && !u.prototype.empty() &&
                       vehicle_type_of(u.prototype) == vt::kRescueBoat;
            });
            if (found != catalog.units.end()) {
                boat = &*found;
            } else {
                tell(c, it->id + " comes without a boat: there is none to carry");
            }
        }
        if (boat) {
            const auto cargo = s.world().next_id();
            s.execute(sim::cmd::Spawn{sim::ObjectKind::Vehicle, boat->prototype, boat->id, start, heading, c.player});
            s.execute(sim::cmd::PushOrder::initial_load(id, cargo));
            const auto* hull = s.world().mover(cargo);
            if (!hull || hull->loaded_on != id) {
                if (s.world().exists(cargo)) s.execute(sim::cmd::Remove{cargo});
                s.execute(sim::cmd::Remove{id});
                s.execute(sim::cmd::AddMoney{price});
                return refuse("its boat could not be loaded", true);
            }
        }
        if (it->vehicle) {
            s.script_presentation().player(c.player).report_order(it->id, m.to_target);
            if (const sim::Mover* mv = s.world().mover(id);
                mv && mv->params.mover_class != sim::MoverClass::Airplane &&
                mv->params.mover_class != sim::MoverClass::Boat &&
                mv->params.mover_class != sim::MoverClass::Ship &&
                mv->params.mover_class != sim::MoverClass::HeliLanding) {
                s.execute(sim::cmd::SetLight{id, sim::LightKind::Blue, 1});
            }
        }
        if (from_fleet) {
            s.execute(sim::cmd::DeployUnit{it->id, id});
        }
        std::vector<sim::ObjectId> arrived{id};
        for (const std::string& person : crew) { // seated inside (unnamed: likely)
            const sim::ObjectId p = s.world().next_id();
            s.execute(sim::cmd::Spawn{sim::ObjectKind::Person, person, "", start, 0, c.player});
            if (s.world().exists(p)) {
                s.execute(sim::cmd::AddPassenger{id, p});
                arrived.push_back(p);
            }
        }
        // A mission script hears of the vehicle and its crew (OnSquad..Arrived).
        for (const sim::ObjectId unit : arrived) {
            s.execute(sim::cmd::AnnounceSquadArrival{unit});
        }
        // A queued call arrives later: it must not take over what the player is doing now.
        if (options.multiplayer && !retry && !m.to_target && !free && s.selectable_by(c.player, id)) {
            // A dispatched vehicle can itself be the player's command panel.
            // Show its buttons without having to find it at the map entry.
            std::vector<sim::ObjectId> previous;
            s.world().for_each_selected(c.player, [&](auto unit) { previous.push_back(unit); });
            for (auto unit : previous)
                s.execute({c.player, sim::cmd::SetSelected{unit, false}});
            s.execute({c.player, sim::cmd::SetSelected{id, true}});
        }
        if (bomber) {
            sim::cmd::ExtinguishAction drop;
            drop.object = id;
            drop.point = destination;
            drop.mode = sim::ExtinguishMode::Air;
            const float agent = s.fire().params().air_agent;
            drop.agent = agent >= 0 && agent < sim::kAgentCount - 0.5f
                             ? static_cast<sim::Agent>(std::lround(agent))
                             : sim::Agent::WaterSpray;
            s.execute(drop);
            s.execute(sim::cmd::ReturnToBase{id, sim::ActionInsert::Append});
            return std::nullopt;
        }
        if (panel) return std::nullopt;
        // Clear the entry lane before routing to the player's target.
        if (chosen) {
            Vec3 goal = chosen->destination;
            goal.z = s.ground_height(goal.x, goal.y);
            s.execute(sim::cmd::MoveTo{id, goal});
        }
        if (m.to_target) {
            s.execute(sim::cmd::MoveTo{id, destination, sim::ActionInsert::Append});
        }
        if (session->mission && it->vehicle && (chosen || m.to_target)) {
            const auto path = session->dispatch_siren(id);
            if (!path.empty()) {
                const auto sound = s.next_sound_id();
                s.execute(sim::cmd::PlaySound{path, start, true, true, 0, id});
                if (s.find_sound(sound)) dispatch_sirens.push_back(sound);
            }
        }
        return std::nullopt;
    }

    void retry_calls(Client& c) {
        // Preserve order within each lane without holding up other entrances.
        std::vector<Vec3> blocked;
        std::erase_if(c.pending_calls, [&](const Client::PendingCall& pending) {
            if (std::any_of(blocked.begin(), blocked.end(), [&](Vec3 at) {
                    return sim::distance_sq_xy(at, pending.entry) < 1;
                })) return false;
            if (!call_unit(c, pending.request, true)) return true;
            blocked.push_back(pending.entry);
            return false;
        });
    }

    // --squad: a fire engine (TLF), an ambulance (RTW), a rescue helicopter (RHC), two
    // firefighters and two paramedics on the road nodes nearest to `centre`.
    void spawn_squad(const Client& c, const net::SpawnSquad& m) {
        sim::Simulation& s = sim();
        std::vector<Vec3> nodes = s.roads().nodes();
        const auto to_centre = [&m](Vec3 a) { return std::hypot(a.x - m.centre.x, a.y - m.centre.y); };
        std::sort(nodes.begin(), nodes.end(), [&](Vec3 a, Vec3 b) { return to_centre(a) < to_centre(b); });
        std::vector<Vec3> spots; // at least a vehicle length apart
        for (const Vec3 n : nodes) {
            if (spots.size() == 3) {
                break;
            }
            if (std::all_of(spots.begin(), spots.end(),
                            [&](Vec3 o) { return std::hypot(o.x - n.x, o.y - n.y) > 900; })) {
                spots.push_back(n);
            }
        }
        while (spots.size() < 3) { // no roads: in a row at the centre
            spots.push_back(
                {m.centre.x + 1000.0f * static_cast<float>(spots.size()), m.centre.y, m.centre.z});
        }
        // The crew carry their vehicle's name, as mods' crews do (BFERF and KH find "their"
        // vehicle by it); --select and input scripts find them by their label.
        struct Unit {
            sim::ObjectKind kind;
            const std::string& prototype;
            const char* name;
            const char* label;
            Vec3 position;
        };
        const Squad& squad = session->squad;
        const auto beside = [&spots](std::size_t i, float x, float y) {
            return Vec3{spots[i].x + x, spots[i].y + y, spots[i].z};
        };
        const Unit units[] = {
            {sim::ObjectKind::Vehicle, squad.engine, "squad_tlf", "squad_tlf", spots[0]},
            {sim::ObjectKind::Vehicle, squad.ambulance, "squad_rtw", "squad_rtw", spots[1]},
            {sim::ObjectKind::Vehicle, squad.helicopter, "squad_rhc", "squad_rhc", spots[2]},
            {sim::ObjectKind::Person, squad.firefighter, "squad_tlf", "squad_ff1", beside(0, 0, 350)},
            {sim::ObjectKind::Person, squad.firefighter, "squad_tlf", "squad_ff2", beside(0, 120, 350)},
            {sim::ObjectKind::Person, squad.paramedic, "squad_rtw", "squad_pm1", beside(1, 0, 350)},
            {sim::ObjectKind::Person, squad.paramedic, "squad_rtw", "squad_pm2", beside(1, 120, 350)},
        };
        net::SquadSpawned made;
        const auto labelled = [&made](std::string_view label) {
            for (const auto& [name, id] : made.labels) {
                if (name == label) {
                    return id;
                }
            }
            return sim::ObjectId{};
        };
        for (const Unit& u : units) {
            const sim::ObjectId id = s.world().next_id();
            Vec3 at = u.position;
            at.z = s.ground_height(at.x, at.y);
            s.execute(sim::cmd::Spawn{u.kind, u.prototype, u.name, at, 0, c.player});
            if (s.world().exists(id)) {
                made.labels.emplace_back(u.label, id);
            }
        }
        if (m.searchlight) { // --lights search: the helicopter lights up its firefighters
            const sim::ObjectId heli = labelled("squad_rhc");
            s.execute(sim::cmd::SetLight{heli, sim::LightKind::Searchlight, 1});
            s.execute(sim::cmd::WaterAirAction{heli, sim::WaterAirKind::HeliFollow, labelled("squad_ff1"), 0,
                                               sim::ActionInsert::NewList});
        }
        if (m.hose_demo) { // --hose-demo: a firefighter lays a hose from the engine, round a corner and back
            const sim::ObjectId crew = labelled("squad_ff1");
            s.execute(sim::cmd::SetEquipment{crew, model::kEquipFireHose});
            s.execute(sim::cmd::ConnectHose{crew, labelled("squad_tlf"), -1});
            const Vec3 from = units[0].position;
            const Vec3 way[] = {{150, 700, 0}, {-550, 800, 0}, {-750, 1350, 0}, {200, 1550, 0}};
            auto insert = sim::ActionInsert::NewList;
            for (const Vec3& step : way) {
                s.execute(sim::cmd::MoveTo{crew, {from.x + step.x, from.y + step.y, from.z}, insert});
                insert = sim::ActionInsert::Append;
            }
        }
        if (m.fight_demo) {
            fight_demo(units[0].position, c.player, m.fight_cop, made);
        }
        c.connection->send(net::encode(made));
    }

    // --fight-demo: beside the engine, two officers (one with a rifle) against a gunman who opens
    // fire, an officer in a fist fight with a rowdy, and an officer arresting a gangster. The
    // base game's police and civilians, so every mod has them.
    void fight_demo(Vec3 at, sim::PlayerId player, const std::string& cop, net::SquadSpawned& made) {
        sim::Simulation& s = sim();
        const auto spawn = [&](const char* prototype, const char* label, float x, float y, sim::PlayerId owner) {
            const sim::ObjectId id = s.world().next_id();
            Vec3 p{at.x + x, at.y + y, 0};
            p.z = s.ground_height(p.x, p.y);
            s.execute(sim::cmd::Spawn{sim::ObjectKind::Person, prototype, label, p, 0, owner});
            if (s.world().exists(id)) {
                made.labels.emplace_back(label, id);
                return id;
            }
            return sim::ObjectId{};
        };
        const char* kCop = cop.empty() ? "mod:Prototypes/Persons/Police/policeman_m.e4p" : cop.c_str();
        // With a mod's officer, the rifleman is one too (a long gun in hand: its Shoot must allow it).
        const char* kSek = cop.empty() ? "mod:Prototypes/Persons/Police/shooter.e4p" : kCop;
        constexpr const char* kCivil = "mod:Prototypes/Persons/Civil/civilman01.e4p";
        constexpr const char* kCivilRed = "mod:Prototypes/Persons/Civil/civilman01_red.e4p";
        const float gangster = 3; // PersonRole::Gangster
        const sim::ObjectId cop1 = spawn(kCop, "demo_cop1", -400, 900, player);
        const sim::ObjectId sek = spawn(kSek, "demo_sek", -250, 1000, player);
        const sim::ObjectId gunman = spawn(kCivil, "demo_gunman", 900, 1700, sim::kNoPlayer);
        const sim::ObjectId cop2 = spawn(kCop, "demo_cop2", -400, 300, player);
        const sim::ObjectId rowdy = spawn(kCivilRed, "demo_rowdy", -250, 300, sim::kNoPlayer);
        const sim::ObjectId cop3 = spawn(kCop, "demo_cop3", -400, -300, player);
        const sim::ObjectId suspect = spawn(kCivil, "demo_suspect", -200, -300, sim::kNoPlayer);
        for (const sim::ObjectId id : {gunman, rowdy, suspect}) {
            s.execute(sim::cmd::SetPersonValue{id, sim::PersonValue::Role, gangster});
        }
        s.execute(sim::cmd::SetEquipment{sek, model::kEquipRifle});
        s.execute(sim::cmd::SetEquipment{gunman, model::kEquipPistol});
        s.execute(sim::cmd::Shoot{gunman, cop1, sim::ActionInsert::NewList});
        s.execute(sim::cmd::FistFight{cop2, rowdy, false, sim::ActionInsert::NewList});
        s.execute(sim::cmd::Arrest{cop3, suspect, false, sim::ActionInsert::NewList});
    }

    void start_callout(std::int32_t id) {
        if (id >= 1 && static_cast<std::size_t>(id) <= session->callouts.size()) {
            const std::string& name = session->callouts[static_cast<std::size_t>(id - 1)].name;
            if (sim().callouts().type(name)) {
                sim().execute(sim::cmd::StartCallout{name});
                return;
            }
        }
        if (!session->scripts || !session->scripts->find_command("FOXCMInsertCall")) {
            return;
        }
        // The command takes the call and a number that picks its place: id + 1000 * number. It
        // is queued as the mod's scripts queue it (PushActionExecuteCommand) on any idle vehicle.
        const std::int32_t child = id + 1000 * (1 + std::rand() % 100000);
        for (const sim::Mover& m : sim().world().movers()) {
            if (m.vehicle_like() && m.actions.empty() && sim().world().exists(m.id)) {
                sim::cmd::ExecuteCommand run;
                run.object = run.target = m.id;
                run.command = "FOXCMInsertCall";
                run.child_id = child;
                run.check_target = false;
                sim().execute(run);
                return;
            }
        }
    }

    // --- State ---------------------------------------------------------------------

    void send_state(bool ticked) {
        control_changed = false;
        if (std::none_of(clients.begin(), clients.end(), [](const auto& c) { return c->joined; })) {
            return;
        }
        sim::Simulation& s = sim();
        if (std::any_of(clients.begin(), clients.end(), [](const auto& c) { return c->wants_fire_params; })) {
            s.request_fire_params();
        }
        s.write_snapshot(scratch.snapshot);
        if (!ticked) {
            scratch.snapshot.events.clear(); // the last tick's were sent with it
        }
        scratch.objects.reset(); // the older table can now be reused for this tick
        scratch.objects = objects.update(s.world());

        Bytes delta, full;
        for (auto& c : clients) {
            if (!c->joined) {
                continue;
            }
            // Once behind, drain the queue before adding a potentially large full baseline.
            if (c->connection->backlogged() ||
                (c->needs_full && !c->identity.empty() && c->connection->unread() > 2)) {
                c->needs_full = true;
                continue;
            }
            Bytes& shared = c->needs_full ? full : delta;
            if (shared.empty()) {
                net::write_shared(c->needs_full ? nullptr : &sent, scratch, shared);
            }
            s.write_player(c->player, c->watched, c->next);
            c->next.fire_params =
                c->wants_fire_params ? scratch.snapshot.fire_params : std::optional<sim::FireParams>{};
            c->wants_fire_params = false;
            net::State state;
            for (const auto& peer : clients) {
                if (!peer->joined || peer == c) continue;
                Vec3 eye, forward, up;
                if (s.reported_camera(peer->player, eye, forward, up)) {
                    state.cameras.push_back({peer->player, peer->name, eye, forward, up});
                }
            }
            state.full = c->needs_full;
            state.paused = paused;
            state.time_scale = time_scale;
            state.stats = s.stats();
            state.payload = shared;
            auto navigator = s.script_presentation().player(c->player).view(s.time());
            net::write_player(c->needs_full ? nullptr : &c->sent, c->needs_full ? nullptr : &c->navigator,
                              c->next, navigator, state.payload);
            c->connection->send(net::encode(net::ServerMessage{std::move(state)}));
            std::swap(c->sent, c->next);
            c->navigator = std::move(navigator);
            c->needs_full = false;
            // The scripts' newest log line, when it changed (the debug overlay).
            if (const ScriptLogLine& line = *session->script_log;
                c->identity.empty() && line.seq != c->script_log_seq) {
                c->script_log_seq = line.seq;
                c->connection->send(net::encode(net::ServerMessage{net::ScriptLog{line.text}}));
            }
        }
        std::swap(sent, scratch);
    }

    bool someone_waits() const {
        return std::any_of(clients.begin(), clients.end(),
                           [](const auto& c) { return c->joined && c->needs_full; });
    }

    // A menu a script made may stop the game, but only when one player is connected: never in
    // multiplayer.
    void update_menu_pause() {
        int joined = 0;
        sim::PlayerId player = sim::kNoPlayer;
        for (const auto& c : clients) {
            if (c->joined) {
                ++joined;
                player = c->player;
            }
        }
        const bool wanted = joined == 1 && sim().world().script_ui().wants_pause(player);
        if (wanted != sim().menu_paused()) {
            sim().execute(sim::cmd::SetMenuPause{wanted});
        }
    }

    static double ms_between(Clock::time_point from, Clock::time_point to) {
        return std::chrono::duration<double, std::milli>(to - from).count();
    }

    void tick() {
        const auto t0 = Clock::now();
        update_menu_pause();
        if (sim().tick_count() % 5 == 0) {
            for (auto& c : clients)
                if (!c->pending_calls.empty()) retry_calls(*c);
        }
        sim().tick();
        session->profile.update(sim(), options.log);
        std::erase_if(dispatch_sirens, [&](std::uint32_t id) {
            const auto* sound = sim().find_sound(id);
            if (!sound) return true;
            const auto* vehicle = sim().world().mover(sound->object);
            if (vehicle && !vehicle->actions.empty() &&
                vehicle->actions.front().type == sim::Action::Type::Move) return false;
            sim().execute(sim::cmd::StopSound{id});
            return true;
        });
        const auto t1 = Clock::now();
        send_state(true);
        if (session->scripts && !session->scripts->pending_map().empty()) map_pending = true;
        const auto t2 = Clock::now();
        last_tick_ms = ms_between(t0, t1);
        last_send_ms = ms_between(t1, t2);
    }

    // What the loop measures over a window, published as LoopStats. Only the server thread writes it.
    struct LoopWindow {
        Clock::time_point start;
        std::uint32_t ticks = 0, overruns = 0, bursts = 0;
        double tick_sum = 0, tick_max = 0, send_sum = 0, send_max = 0, receive_sum = 0, receive_max = 0;
        double interval_sum = 0, interval_max = 0, late_sum = 0, late_max = 0, burst_sum = 0, burst_max = 0;
    };

    void note_burst(LoopWindow& w, std::uint32_t burst) const {
        if (burst > 0) {
            ++w.bursts;
            w.burst_sum += burst;
            w.burst_max = std::max(w.burst_max, static_cast<double>(burst));
        }
    }

    void publish(LoopWindow& w, Clock::time_point now, double period_ms, std::uint32_t& burst) {
        note_burst(w, burst); // a loop that never sleeps reports its whole window as one wake-up
        burst = 0;
        LoopStats out;
        const double n = std::max<std::uint32_t>(1, w.ticks);
        out.window_s = std::chrono::duration<double>(now - w.start).count();
        out.period_ms = period_ms;
        out.ticks = w.ticks;
        out.overruns = w.overruns;
        out.tick_avg_ms = w.tick_sum / n;
        out.tick_max_ms = w.tick_max;
        out.send_avg_ms = w.send_sum / n;
        out.send_max_ms = w.send_max;
        out.receive_avg_ms = w.receive_sum / n;
        out.receive_max_ms = w.receive_max;
        out.interval_avg_ms = w.ticks > 1 ? w.interval_sum / (w.ticks - 1) : 0.0;
        out.interval_max_ms = w.interval_max;
        out.late_avg_ms = w.late_sum / n;
        out.late_max_ms = w.late_max;
        out.burst_avg = w.bursts ? w.burst_sum / w.bursts : 0.0;
        out.burst_max = w.burst_max;
        {
            std::lock_guard lock(stats_mutex);
            out.total_ticks = published.total_ticks + w.ticks;
            published = out;
        }
        w = {};
        w.start = now;
    }

    // The tick loop. It keeps a steady pace: a tick starts when its time comes, and one that ran
    // late is not followed by a burst to catch up (the clients play the ticks out at an even
    // pace, so a burst would only bunch their arrivals); game time is lost instead.
    void run() {
        crash::prepare_thread();
        crash::set_script_stack(script::running_functions);
        // MSVC keeps rand()'s state per thread; scripts run on this one from here on.
        std::srand(session->random_seed ^ 0x5EEDu);
        auto next = Clock::now();
        LoopWindow window;
        window.start = next;
        std::uint32_t burst = 0; // ticks since the last sleep
        Clock::time_point last_start{};
        bool have_last = false;
        while (running.load() && !map_pending.load()) {
            bool stepping = false;
            if (paused) {
                const bool ready = receive();
                if (ready && (control_changed || someone_waits())) {
                    send_state(false);
                }
                if (paused) {
                    if (steps == 0) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(5));
                        next = Clock::now();
                        have_last = false;
                        continue;
                    }
                    --steps;
                    stepping = true;
                }
            }
            // Game speed 0 (paused in game) still ticks at the normal rate so commands apply.
            const float speed = sim().game_speed();
            const auto period = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(
                static_cast<double>(sim().dt()) / (time_scale * (speed > 0 ? speed : 1.0f))));
            if (!stepping) {
                // In short sleeps, so that stopping does not wait for a slow clock.
                bool slept = false;
                while (running.load() && Clock::now() < next) {
                    slept = true;
                    std::this_thread::sleep_until(
                        std::min(next, Clock::now() + std::chrono::milliseconds(20)));
                }
                if (!running.load()) {
                    break;
                }
                if (slept) {
                    note_burst(window, burst);
                    burst = 0;
                }
            }
            const auto start = Clock::now();
            if (!receive()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                next = Clock::now();
                continue;
            }
            const auto received = Clock::now();
            tick();
            const auto now = Clock::now();
            ++burst;
            ++window.ticks;
            const double receive_ms = ms_between(start, received);
            window.tick_sum += last_tick_ms;
            window.tick_max = std::max(window.tick_max, last_tick_ms);
            window.send_sum += last_send_ms;
            window.send_max = std::max(window.send_max, last_send_ms);
            window.receive_sum += receive_ms;
            window.receive_max = std::max(window.receive_max, receive_ms);
            const double period_ms = std::chrono::duration<double, std::milli>(period).count();
            if (!stepping) {
                const double late = std::max(0.0, ms_between(next, start));
                window.late_sum += late;
                window.late_max = std::max(window.late_max, late);
                if (ms_between(start, now) > period_ms) {
                    ++window.overruns;
                }
            }
            if (have_last && !stepping) {
                const double interval = ms_between(last_start, start);
                window.interval_sum += interval;
                window.interval_max = std::max(window.interval_max, interval);
            }
            last_start = start;
            have_last = !stepping;
            if (stepping) {
                next = now;
            } else {
                next += period;
                // Late by more than a quarter of a tick: the rest is lost, not made up for.
                next = std::max(next, now - period / 4);
            }
            if (std::chrono::duration<double>(now - window.start).count() >= 1.0) {
                publish(window, now, period_ms, burst);
            }
        }
    }
};

GameServer::GameServer(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

GameServer::~GameServer() {
    stop();
    impl_->session->profile.flush(impl_->sim(), impl_->options.log);
}

Result<std::unique_ptr<GameServer>> GameServer::create(const vfs::Vfs& vfs, ServerOptions options) {
    if (!options.log) {
        options.log = [](const std::string& text) { std::fprintf(stderr, "%s\n", text.c_str()); };
    }
    if (!options.teams.empty()) {
        // Only a closed roster binds these player numbers to stable identities.
        if (!options.lobby || options.teams.size() != options.lobby->size() + 1 ||
            options.teams.size() > options.max_players || options.teams.size() > net::kMaxLobbySeats ||
            options.policy != sim::ControlPolicy::Owner || options.control ||
            std::any_of(options.teams.begin(), options.teams.end(),
                        [](auto team) { return team > net::kMaxLobbySeats; }))
            return make_error("control teams require one valid entry per frozen seat and the owner policy");
        const auto& roster = *options.lobby;
        for (auto seat = roster.begin(); seat != roster.end(); ++seat) {
            if (seat->empty() || std::find(roster.begin(), seat, *seat) != seat)
                return make_error("control teams require distinct guest identities");
        }
        // Keep the built-in policy for an all-solo roster.
        if (std::any_of(options.teams.begin(), options.teams.end(), [](auto team) { return team != 0; })) {
            options.control = [teams = options.teams](sim::PlayerId player, const sim::World& world,
                                                      std::uint32_t slot) -> std::string {
                const auto owner = world.owner(slot);
                if (player.value && player.value <= teams.size() &&
                    (player == owner || net::shares_control(teams, player, owner)))
                    return {};
                return "outside your control team";
            };
        }
    }
    auto session = Session::create(vfs, options);
    if (!session) {
        return session.error();
    }
    auto impl = std::make_unique<Impl>();
    impl->files = &vfs;
    impl->waiting_for_players = options.lobby.has_value();
    impl->options = std::move(options);
    impl->session = std::move(*session);
    if (impl->options.log_orders) {
        impl->order_log = std::make_unique<OrderLog>();
    }
    return std::unique_ptr<GameServer>(new GameServer(std::move(impl)));
}

void GameServer::connect(std::unique_ptr<net::Connection> connection, bool host) {
    auto client = std::make_unique<Client>();
    client->connection = std::move(connection);
    client->identity = client->connection->peer_id();
    if (impl_->options.lobby && !impl_->running.load()) {
        client->deadline = Clock::now() + std::chrono::seconds(180);
    }
    client->host = host && client->identity.empty();
    std::lock_guard lock(impl_->arriving_mutex);
    impl_->arriving.push_back(std::move(client));
}

void GameServer::start() {
    if (impl_->running.exchange(true)) {
        return;
    }
#if defined(_WIN32)
    const auto entry = [](void* self) -> unsigned {
        static_cast<Impl*>(self)->run();
        return 0;
    };
    impl_->thread =
        reinterpret_cast<HANDLE>(::_beginthreadex(nullptr, static_cast<unsigned>(kStackBytes), entry,
                                                  impl_.get(), STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr));
    const bool started = impl_->thread != nullptr;
#else
    const auto entry = [](void* self) -> void* {
        static_cast<Impl*>(self)->run();
        return nullptr;
    };
    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, kStackBytes);
    const bool started = pthread_create(&impl_->thread, &attributes, entry, impl_.get()) == 0;
    pthread_attr_destroy(&attributes);
#endif
    if (!started) {
        impl_->running = false;
        impl_->log("server: could not start its thread");
    }
}

void GameServer::stop() {
    if (!impl_->running.exchange(false)) {
        return;
    }
#if defined(_WIN32)
    ::WaitForSingleObject(impl_->thread, INFINITE);
    ::CloseHandle(impl_->thread);
#else
    pthread_join(impl_->thread, nullptr);
#endif
}

LoopStats GameServer::loop_stats() const {
    std::lock_guard lock(impl_->stats_mutex);
    return impl_->published;
}

bool GameServer::running() const {
    return impl_->running.load();
}

void GameServer::poll() {
    if (impl_->receive())
        impl_->send_state(false);
}

void GameServer::step() {
    if (!map_change_pending() && impl_->receive())
        impl_->tick();
}

bool GameServer::map_change_pending() const {
    return impl_->map_pending.load();
}

Result<std::string> GameServer::advance_map() {
    if (!map_change_pending()) return make_error("no mission map change pending");
    stop();

    // Load into a separate session before detaching anything. CINT is process-wide:
    // keep the current host and never start the next map's campaign script.
    auto& previous = *impl_->session;
    // The new session reads the profile files: what changed goes there first.
    previous.profile.flush(*previous.simulation, impl_->options.log);
    auto options = impl_->options;
    options.map = previous.scripts->pending_map();
    options.scripts = false;
    // The next map's random stream follows from this one's, so that a campaign repeats from its
    // first seed. 0 would mean a fresh one.
    const std::uint32_t seed = previous.random_seed * 0x9E3779B1u + 1u;
    options.random_seed = seed != 0 ? seed : 1u;
    auto loaded = create(*impl_->files, std::move(options));
    if (!loaded) return loaded.error();

    auto& next = *(*loaded)->impl_->session;
    next.simulation->continue_mission_from(*previous.simulation);
    next.scripts = std::move(previous.scripts);
    next.scripts->continue_mission(*next.simulation);
    next.mission = true;
    // The mission's units and prices: `create` read the generic list, without scripts.
    next.catalog = std::move(previous.catalog);
    // Its units keep their roles too (what the new map's prototypes say comes first).
    next.unit_roles.merge(previous.unit_roles);
    next.script_log = std::move(previous.script_log);
    // The new map has no subscriptions: the startup scripts, still loaded, register them again.
    next.startup_scripts = std::move(previous.startup_scripts);
    next.run_startup_scripts();
    next.replies = std::move(previous.replies);
    next.sirens = std::move(previous.sirens);
    // The local client reconnects with a new object table, snapshot and command bar.
    impl_.swap((*loaded)->impl_);
    impl_->options.scripts = true;
    return impl_->options.map;
}

const std::vector<std::string>& GameServer::notes() const {
    return impl_->session->notes;
}

sim::Simulation& GameServer::simulation() {
    return impl_->sim();
}

const net::SharedState& GameServer::replicated() const {
    return impl_->sent;
}

} // namespace oe::server
