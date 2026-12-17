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

struct ServerOptions {
    std::string map;         // a map in the mounted files, or "flat"
    bool traffic = false;    // NPC traffic from the map's spawn points
    bool hide_named = false; // STOPGAP (docs/sim.md): hide callout assets if no free play script runs
    bool log_orders = false; // orders, buttons and hose water marks to `log`
    bool scripts = true;     // load the command scripts and the free play script
    bool campaign = true;    // run the mission of Specs/campaign.xml on its map (needs scripts)
    // Free play as a challenge: its own parameter file, and too much chaos ends it.
    bool challenge = false;
    std::uint32_t max_players = 32;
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
