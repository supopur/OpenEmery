#pragma once
// A client of a game: sends the player's commands and requests, and keeps a copy of the
// state the server replicates (docs/multiplayer.md "Client"). Used from one thread; call
// update() once a frame.

#include "oe/net/protocol.hpp"
#include "oe/net/replication.hpp"
#include "oe/net/transport.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace oe::net {

class GameClient {
  public:
    // Sends Hello; the state follows once the server has answered.
    GameClient(std::unique_ptr<Connection> connection, std::string name);
    ~GameClient() = default; // closing the connection is leaving the game
    GameClient(const GameClient&) = delete;
    GameClient& operator=(const GameClient&) = delete;

    // --- To the server ---
    void send(const ClientMessage& message);
    void command(sim::Command command) { send(SendCommand{false, {sim::kNoPlayer, std::move(command)}}); }
    // As the game itself (the host's cheats and debug tools).
    void game_command(sim::Command command) {
        send(SendCommand{true, {sim::kSystemPlayer, std::move(command)}});
    }
    void control(ControlKind kind, double value = 1) { send(Control{kind, value}); }

    // --- From the server ---
    // Takes in what has arrived. Fails once the server refused, left or sent nonsense.
    Result<void> update();
    // Welcome and the first state have arrived.
    bool joined() const { return joined_; }
    const Welcome& welcome() const { return welcome_; }
    sim::PlayerId player() const { return welcome_.player; }
    bool host() const { return welcome_.host; }

    // The two latest snapshots and how far real time has moved between them, to
    // interpolate what is drawn. Never null once joined().
    struct View {
        std::shared_ptr<const sim::Snapshot> previous, latest;
        float alpha = 1; // 0: show `previous`, 1: show `latest`
    };
    View view() const;
    const ObjectList& objects() const { return *state_.objects; }
    // The same list to keep: a new one replaces it, it never changes.
    std::shared_ptr<const ObjectList> object_list() const { return state_.objects; }
    const WorldObject* object(sim::ObjectId id) const;
    // Objects that are new, different or gone since the last call.
    std::vector<sim::ObjectId> take_changed_objects() { return std::exchange(changed_, {}); }
    const sim::NavigatorState& navigator() const { return navigator_; }
    bool paused() const { return paused_; }
    double time_scale() const { return time_scale_; }
    const sim::TickStats& stats() const { return stats_; } // of the server's last tick

    // Answers. The serials grow with every new one.
    const CommandBar& command_bar() const { return bar_; }
    std::uint64_t command_bar_serial() const { return bar_serial_; }
    const Pointer& pointer() const { return pointer_; }
    std::uint64_t pointer_serial() const { return pointer_serial_; }
    std::vector<OrderDone> take_order_results() { return std::exchange(orders_, {}); }
    const SquadSpawned& squad() const { return squad_; }
    const std::vector<ObjectDetails>& details() const { return details_.objects; }

    // Bytes of the messages received so far (for measurements).
    std::uint64_t bytes_received() const { return bytes_received_; }

  private:
    Result<void> handle(Delivery& delivery);
    std::shared_ptr<sim::Snapshot> free_snapshot();

    std::unique_ptr<Connection> connection_;
    Welcome welcome_;
    bool welcomed_ = false, joined_ = false;
    std::string failed_;

    SharedState state_; // its snapshot is unused: see latest_
    sim::NavigatorState navigator_;
    std::vector<std::shared_ptr<sim::Snapshot>> pool_;
    std::shared_ptr<sim::Snapshot> previous_, latest_;
    std::chrono::steady_clock::time_point latest_time_{};
    std::vector<sim::ObjectId> changed_;
    bool paused_ = false;
    double time_scale_ = 1;
    sim::TickStats stats_;

    CommandBar bar_;
    std::uint64_t bar_serial_ = 0;
    Pointer pointer_;
    std::uint64_t pointer_serial_ = 0;
    std::vector<OrderDone> orders_;
    SquadSpawned squad_;
    Details details_;
    std::uint64_t bytes_received_ = 0;
};

} // namespace oe::net
