#pragma once

#include "oe/core/result.hpp"
#include "oe/net/protocol.hpp"
#include "oe/net/transport.hpp"

#include <chrono>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace oe::net {

// All members have already proved their transport identities and matched the
// map and content. Only accept() runs on the socket worker.
class Lobby {
  public:
    using Link = std::unique_ptr<Connection>;
    explicit Lobby(std::string host, bool challenge = false, bool require_ready = false,
                   std::uint8_t capacity = 4);
    explicit Lobby(Link host, const std::string& name, std::uint8_t capacity = 4);
    void accept(Link guest);
    Result<void> poll();
    bool hosting() const { return !host_; }
    bool started() const { return started_; }
    const std::vector<std::string>& names() const { return room_.names; }
    const LobbyRoster& room() const { return room_; }
    void request(LobbyRequest request);
    std::uint8_t capacity() const { return capacity_; }
    // Only the local host may assign teams. A change requires fresh consent from guests.
    Result<void> set_team(sim::PlayerId seat, std::uint8_t team);
    // The host freezes the order. The server binds these identities to seats 2, 3, ...
    Result<void> start();
    std::vector<std::string> identities() const;
    // Keep the original encrypted sockets through loading. Later admissions
    // are verified against the frozen roster by GameServer.
    void handoff(std::function<void(Link)> connect);
    Link take_host();

  private:
    struct Pending {
        Link link;
        std::chrono::steady_clock::time_point deadline;
    };
    void broadcast();
    std::mutex mutex_;
    std::function<void(Link)> connect_;
    std::vector<Pending> waiting_;
    std::vector<Link> guests_;
    Link host_;
    bool apply(std::size_t index, const LobbyRequest& request);
    void remove(std::size_t index);
    LobbyRoster room_;
    std::vector<std::chrono::steady_clock::time_point> next_chat_;
    std::uint8_t capacity_;
    bool require_ready_ = false;
    bool started_ = false;
};
} // namespace oe::net
