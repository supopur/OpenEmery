#pragma once
// A connection between a client and a server: whole messages, delivered in order and
// reliably, as bytes (docs/multiplayer.md "Transport"). The in-process one is a pair of
// queues; a socket one (ENet or GameNetworkingSockets, not decided) comes with remote
// play. Nothing but bytes crosses it, so nothing can get round the protocol.

#include "oe/core/bytes.hpp"

#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <utility>

namespace oe::net {

struct Delivery {
    Bytes data;
    std::chrono::steady_clock::time_point arrived;
};

class Connection {
  public:
    virtual ~Connection() = default;
    // Thread-safe. False once the connection is closed.
    virtual bool send(Bytes message) = 0;
    // The oldest message not yet received, or nothing. What was sent before a close is
    // still received.
    virtual std::optional<Delivery> receive() = 0;
    // Messages sent from this end that the other end has not received yet.
    virtual std::size_t unread() const = 0;
    // False once either end has closed.
    virtual bool open() const = 0;
    virtual void close() = 0;
};

// Two ends of a connection inside one process. Destroying an end closes it.
std::pair<std::unique_ptr<Connection>, std::unique_ptr<Connection>> make_local_connection();

} // namespace oe::net
