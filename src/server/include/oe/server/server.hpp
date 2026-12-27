#pragma once
// The game server (docs/multiplayer.md): it owns the simulation, the scripts and all game
// state, runs the fixed tick on a thread of its own, takes commands and requests from its
// clients and sends each what changed. Single-player runs the same server inside the game
// process, with one client over a local connection.

#include "oe/core/result.hpp"
#include "oe/model/daylight.hpp"
#include "oe/net/replication.hpp"
#include "oe/net/transport.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace oe::server {

// An OEEvent a test raises from outside (ServerOptions::script_events).
struct ScriptEventRequest {
    std::string name;
    int user = 0;
    std::string text;
};

struct ServerOptions {
    std::string map;         // a map in the mounted files, or "flat"
    bool original_fire = true;
    bool unstuck_vehicles = true; // SimSetup::unstuck_player_vehicles
    bool squad_always_run = true; // SimSetup::behaviour.squad_always_run
    bool blue_lights_full_response = true; // SimSetup::blue_lights_full_response
    bool traffic = false;    // NPC traffic from the map's spawn points
    bool log_orders = false; // orders, buttons and hose water marks to `log`
    std::string script_report; // if set: a report of stubs and script errors, to this file
    std::string script_calls;  // if set: a log of script API calls, to this file
    bool script_calls_all = false; // every call, not only those that break the pattern
    bool scripts = true;     // load the command scripts and the free play script
    // Raised on the OEEvent bus one second after the start, as a script's OEEvent::Raise would
    // (oe-viewer --script-event). Needs `scripts`.
    std::vector<ScriptEventRequest> script_events;
    bool campaign = true;    // run the mission of Specs/campaign.xml on its map (needs scripts)
    // Free play as a challenge: its own parameter file, and too much chaos ends it.
    bool challenge = false;
    bool multiplayer = false; // explicit session mode for scripts
    // The seed of this game's random choices (free play director, spawners, the scripts'
    // rand()). 0: the OE_SEED environment variable, else the mod's <Seed>, else a new one.
    std::uint32_t random_seed = 0;
    std::uint32_t max_players = 32;
    // Present for a closed lobby. TLS identities in seat order, excluding the host.
    std::optional<std::vector<std::string>> lobby;
    // With a frozen lobby and Owner policy, seats sharing a nonzero team may command
    // one another's units. Seat 1 (the host) is the first entry. Empty keeps the default.
    std::vector<std::uint8_t> teams{};
    // What the players start with; unset: the mod's free play budget.
    std::optional<std::int32_t> money;
    // The clock and when it is night (the caller reads them from the map's time gradient).
    std::optional<float> time_of_day;
    std::optional<model::DayCycle> day_cycle;
    sim::ControlPolicy policy = sim::ControlPolicy::Shared;
    // Another rule of who may command what (SimSetup::control).
    std::function<std::string(sim::PlayerId, const sim::World&, std::uint32_t slot)> control;
    // Messages of scripts and of the server; default: stderr.
    std::function<void(const std::string&)> log;
    // Where the host's mod settings (oeconfig.toml) are saved, as <mod>.toml; empty: not saved.
    std::filesystem::path config_dir;
};

// How the tick loop kept its pace over the last window of about a second (docs/multiplayer.md
// "Smooth movement"). A steady loop has an interval of one period each time, no bursts and ticks
// well inside the period; scripts that run between ticks (orders, command bars) show as receive time.
struct LoopStats {
    double window_s = 0;       // what the numbers cover
    double period_ms = 0;      // the tick period now (game speed and time scale included)
    std::uint32_t ticks = 0;   // ticks in the window
    std::uint32_t overruns = 0; // ticks whose work (receive, tick, send) took more than the period
    double tick_avg_ms = 0, tick_max_ms = 0;       // Simulation::tick, scripts and timers included
    double send_avg_ms = 0, send_max_ms = 0;       // the snapshot and its encoding for every client
    double receive_avg_ms = 0, receive_max_ms = 0; // taking in the clients' messages (orders run scripts)
    double interval_avg_ms = 0, interval_max_ms = 0; // between the starts of two ticks
    double late_avg_ms = 0, late_max_ms = 0;        // a tick's start after its time
    double burst_avg = 0, burst_max = 0;            // ticks run between two sleeps (1: steady)
    std::uint64_t total_ticks = 0;
};

class GameServer {
  public:
    // Loads the game on the calling thread. `vfs` must outlive the server.
    static Result<std::unique_ptr<GameServer>> create(const vfs::Vfs& vfs, ServerOptions options);
    ~GameServer();
    GameServer(const GameServer&) = delete;
    GameServer& operator=(const GameServer&) = delete;

    // A new client; it joins when its Hello arrives. `host`: the player who runs the
    // server (the clock, debug tools, game commands). Any thread.
    void connect(std::unique_ptr<net::Connection> connection, bool host = false);

    // The tick loop on the server's own thread.
    void start();
    void stop();
    bool running() const;
    // Without the thread (loading, tests): take in what clients sent and send those who
    // joined the state.
    void poll();
    // The same and one tick in between.
    void step();

    // Integrated single-player campaign. A request pauses at a tick boundary.
    // advance_map joins the thread, rebuilds the world and returns its asset path.
    // Connect a fresh local client before restarting the thread.
    bool map_change_pending() const;
    Result<std::string> advance_map();

    // How the tick loop is doing. Any thread.
    LoopStats loop_stats() const;

    // What the setup found, for logs.
    const std::vector<std::string>& notes() const;
    // Only while not running.
    sim::Simulation& simulation();
    // What the last state sent to the clients holds (only while not running).
    const net::SharedState& replicated() const;

  private:
    struct Impl;
    explicit GameServer(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace oe::server
