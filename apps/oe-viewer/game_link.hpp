#pragma once
// The viewer's end of the game: a net::GameClient and the fixed ground of the map (its own
// copy, for picking and overlays). Nothing here reaches into the server: what the viewer
// shows comes from the replicated state, what it changes goes as messages.

#include "oe/net/client.hpp"
#include "oe/sim/simulation.hpp"

#include <memory>
#include <utility>

namespace oe::viewer {

class GameLink {
  public:
    using View = net::GameClient::View;

    GameLink(std::unique_ptr<net::Connection> connection, sim::MapGeometry geometry, std::string name)
        : client_(std::move(connection), std::move(name)), geometry_(std::move(geometry)) {}

    net::GameClient& client() { return client_; }
    const net::GameClient& client() const { return client_; }
    View view() const { return client_.view(); }

    // A player's own command (selection, groups, the camera).
    void command(sim::Command command) { client_.command(std::move(command)); }
    // A debug tool or cheat: as the game itself, which only the host may; others' are
    // sent as their own and checked like any order.
    void submit(sim::Command command) {
        if (client_.host()) {
            client_.game_command(std::move(command));
        } else {
            client_.command(std::move(command));
        }
    }
    // The object whose route and fires the state carries.
    void watch(sim::ObjectId id) {
        if (id != watched_) {
            watched_ = id;
            client_.send(net::Watch{id});
        }
    }
    void request_fire_params() { client_.send(net::RequestFireParams{}); }

    // The server's clock (the host's).
    bool paused() const { return client_.paused(); }
    void set_paused(bool paused) {
        client_.control(paused ? net::ControlKind::Pause : net::ControlKind::Resume);
    }
    void step() { client_.control(net::ControlKind::Step); }
    double time_scale() const { return client_.time_scale(); }
    void set_time_scale(double scale) { client_.control(net::ControlKind::TimeScale, scale); }
    const sim::TickStats& last_stats() const { return client_.stats(); }
    float dt() const { return 1.0f / static_cast<float>(client_.welcome().tick_rate); }

    const sim::RoadGraph& roads() const { return geometry_.roads; }
    const sim::NavGrid& grid() const { return geometry_.grid; }
    float ground_height(float x, float y) const { return geometry_.ground_height(x, y); }
    std::optional<Vec3> ground_hit(Vec3 origin, Vec3 direction) const {
        return geometry_.ground_hit(origin, direction);
    }

  private:
    net::GameClient client_;
    sim::MapGeometry geometry_;
    sim::ObjectId watched_;
};

} // namespace oe::viewer
