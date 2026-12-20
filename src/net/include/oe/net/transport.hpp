#pragma once
// A connection between a client and a server: whole messages, delivered in order and
// reliably, as bytes (docs/multiplayer.md "Transport"). The in-process one is a pair of
// queues. LAN uses binary WebSockets over TLS (lan.hpp). Only encoded messages cross either.

#include "oe/core/bytes.hpp"

#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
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
    // Remote queues also have byte and age limits. The next state after a gap must be full.
    virtual bool backlogged() const { return unread() > 600; }
    // TLS peer fingerprint. Empty on a local pipe, never taken from a Hello message.
    virtual std::string peer_id() const { return {}; }
    // False once either end has closed.
    virtual bool open() const = 0;
    // A guest may finish loading minutes before the host reads its game Hello.
    virtual void loading() {}
    virtual void close() = 0;
};

// Two ends of a connection inside one process. Destroying an end closes it.
std::pair<std::unique_ptr<Connection>, std::unique_ptr<Connection>> make_local_connection();

} // namespace oe::net
