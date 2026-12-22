#include "oe/net/lan.hpp"
#include "lan_identity.hpp"
#include "oe/net/protocol.hpp"
#include "oe/net/wire.hpp"

#include <boost/asio.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/beast/websocket/ssl.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cstdio>
#include <deque>
#include <future>
#include <mutex>
#include <set>
#include <thread>

namespace oe::net {
namespace {
namespace asio = boost::asio;
namespace ws = boost::beast::websocket;
using tcp = asio::ip::tcp;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
using asio::use_awaitable;

constexpr std::size_t kMaxState = 16 << 20;
constexpr std::size_t kMaxRequest = 64 << 10;
constexpr std::size_t kMaxQueue = 32 << 20;
constexpr std::size_t kMaxMessages = 1024;
constexpr std::size_t kMaxHandshakes = 32;
constexpr std::size_t kMaxHandshakesPerAddress = 4;
constexpr std::size_t kMaxMismatchNotices = 16;
constexpr std::size_t kMaxConnections = kMaxLobbySeats; // 15 guests plus one reconnect
constexpr std::uint8_t kFlagAllowMismatch = 1;
constexpr std::string_view kContentMismatchPrefix =
    "Gameplay files differ between your PC and the host.";
// Must not start with the prefix above: the guest has nothing to accept here.
constexpr std::string_view kMismatchRefused =
    "The host does not admit different gameplay files. Use the host's game and mods, or ask the host "
    "to admit different files.";

std::string address_of(asio::ip::address ip) {
    if (ip.is_v6() && ip.to_v6().is_v4_mapped()) {
        return asio::ip::make_address_v4(asio::ip::v4_mapped, ip.to_v6()).to_string();
    }
    return ip.to_string();
}

struct Endpoint {
    std::string host;
    std::uint16_t port = kLanPort;
    std::string name() const {
        const auto address = host.find(':') == host.npos ? host : "[" + host + "]";
        return address + ":" + std::to_string(port);
    }
};

Result<Endpoint> parse_endpoint(std::string_view input) {
    Endpoint out;
    if (input.empty() || input.size() > 300 || input.find_first_of(" \t\r\n/") != input.npos) {
        return make_error("invalid LAN address");
    }
    if (input.front() == '[') {
        const auto close = input.find(']');
        if (close == input.npos) {
            return make_error("expected [IPv6]:port");
        }
        out.host = input.substr(1, close - 1);
        input.remove_prefix(close + 1);
    } else {
        const auto colon = input.find(':');
        out.host = input.substr(0, colon);
        input.remove_prefix(out.host.size());
    }
    if (out.host.empty()) {
        return make_error("missing host");
    }
    if (!input.empty()) {
        const char* end = input.data() + input.size();
        const auto r = std::from_chars(input.data() + 1, end, out.port);
        if (input.front() != ':' || r.ec != std::errc{} || r.ptr != end || !out.port) {
            return make_error("expected host:port or [IPv6]:port");
        }
    }
    return out;
}

// The I/O thread owns every socket. Only these bounded queues cross threads.
// An empty binary frame acknowledges one message consumed by the application.
struct Mailbox {
    struct Pending {
        std::size_t size;
        Clock::time_point sent;
    };
    std::mutex mutex;
    std::deque<Delivery> incoming;
    std::deque<Bytes> outgoing;
    std::deque<Pending> pending;
    std::size_t in_bytes = 0, out_bytes = 0, acks = 0;
    bool open = true;
    bool loading = false;
    std::function<void()> notify;
    std::string identity;
    std::string address;

    void close() {
        std::lock_guard lock(mutex);
        if (std::exchange(open, false) && notify) {
            notify();
        }
    }
};

class Remote final : public Connection {
  public:
    explicit Remote(std::shared_ptr<Mailbox> box) : box_(std::move(box)) {}
    ~Remote() override { close(); }
    void close() override { box_->close(); }
    void loading() override {
        std::lock_guard lock(box_->mutex);
        box_->loading = true;
    }
    bool open() const override {
        std::lock_guard lock(box_->mutex);
        return box_->open;
    }
    std::string peer_id() const override { return box_->identity; }
    std::size_t unread() const override {
        std::lock_guard lock(box_->mutex);
        return box_->pending.size();
    }
    bool backlogged() const override {
        std::lock_guard lock(box_->mutex);
        return box_->pending.size() >= 64 || box_->out_bytes >= (4 << 20) ||
               (!box_->pending.empty() && Clock::now() - box_->pending.front().sent > 1s);
    }
    bool send(Bytes message) override {
        std::lock_guard lock(box_->mutex);
        if (!box_->open) {
            return false;
        }
        if (message.empty() || message.size() > kMaxState || box_->pending.size() >= kMaxMessages ||
            message.size() > kMaxQueue - box_->out_bytes) {
            box_->open = false;
            box_->notify();
            return false;
        }
        box_->out_bytes += message.size();
        box_->pending.push_back({message.size(), Clock::now()});
        box_->outgoing.push_back(std::move(message));
        if (box_->outgoing.size() == 1) {
            box_->notify();
        }
        return true;
    }
    std::optional<Delivery> receive() override {
        std::lock_guard lock(box_->mutex);
        if (box_->incoming.empty()) {
            return {};
        }
        box_->loading = false;
        auto item = std::move(box_->incoming.front());
        box_->incoming.pop_front();
        box_->in_bytes -= item.data.size();
        if (++box_->acks == 1 && box_->open) {
            box_->notify();
        }
        return item;
    }

  private:
    std::shared_ptr<Mailbox> box_;
};

struct Peer : std::enable_shared_from_this<Peer> {
    ws::stream<asio::ssl::stream<tcp::socket>> socket;
    asio::steady_timer timer;
    std::shared_ptr<Mailbox> box = std::make_shared<Mailbox>();
    std::size_t unacked = 0; // messages handed to the socket, including any write in progress
    std::string source;      // host side: the TCP address the connection came from
    bool mismatched = false; // the two sides' gameplay files differ

    Peer(tcp::socket stream, asio::ssl::context& tls)
        : socket(std::move(stream), tls), timer(socket.get_executor()) {}
    ~Peer() { box->close(); }

    void stop() {
        box->close();
        boost::system::error_code ec;
        socket.next_layer().next_layer().close(ec);
        timer.cancel();
    }

    asio::awaitable<void> write() {
        for (;;) {
            Bytes data;
            bool wait = false;
            {
                std::lock_guard lock(box->mutex);
                if (!box->pending.empty() &&
                    Clock::now() - box->pending.front().sent > (box->loading ? 180s : 20s)) {
                    co_return;
                }
                if (box->acks) {
                    --box->acks;
                } else if (!box->outgoing.empty()) {
                    data = std::move(box->outgoing.front());
                    box->outgoing.pop_front();
                    ++unacked;
                } else if (!box->open) {
                    co_return;
                } else {
                    wait = true;
                }
            }
            if (wait) {
                timer.expires_after(1s);
                boost::system::error_code ec;
                co_await timer.async_wait(asio::redirect_error(use_awaitable, ec));
            } else {
                co_await socket.async_write(asio::buffer(data), use_awaitable);
            }
        }
    }

    asio::awaitable<void> read(bool server) {
        const auto limit = server ? kMaxRequest : kMaxState;
        socket.read_message_max(limit);
        for (;;) {
            Bytes data;
            auto buffer = asio::dynamic_buffer(data, limit);
            co_await socket.async_read(buffer, use_awaitable);
            std::lock_guard lock(box->mutex);
            if (!socket.got_binary()) {
                co_return;
            }
            if (data.empty()) {
                if (!unacked || box->pending.empty()) {
                    co_return;
                }
                --unacked;
                box->out_bytes -= box->pending.front().size;
                box->pending.pop_front();
            } else {
                if (box->incoming.size() >= kMaxMessages || data.size() > kMaxQueue - box->in_bytes) {
                    co_return;
                }
                box->in_bytes += data.size();
                box->incoming.push_back({std::move(data), Clock::now()});
            }
        }
    }

    std::unique_ptr<Connection> start(const std::shared_ptr<asio::io_context>& io, bool server) {
        box->notify = [context = std::weak_ptr(io), peer = weak_from_this()] {
            if (auto loop = context.lock()) {
                asio::post(*loop, [peer] {
                    if (auto p = peer.lock()) {
                        p->timer.cancel();
                    }
                });
            }
        };
        auto done = [self = shared_from_this()](std::exception_ptr) { self->stop(); };
        asio::co_spawn(*io, read(server), done);
        asio::co_spawn(*io, write(), done);
        return std::make_unique<Remote>(box);
    }

    asio::awaitable<Result<void>> handshake(const LanGame& game, std::string endpoint,
                                            const std::filesystem::path& profile, std::string pin,
                                            const OnlineBridge& bridge, bool admit_mismatch) {
        const bool server = endpoint.empty();
        auto& stream = socket.next_layer();
        stream.next_layer().set_option(tcp::no_delay(true));
        timer.expires_after(10s);
        timer.async_wait([weak = weak_from_this()](boost::system::error_code ec) {
            if (auto p = weak.lock(); p && !ec) {
                p->stop();
            }
        });
        if (!bridge.key.empty()) {
            // The preface never leaves loopback. The launcher obtains the remote
            // address from the directory, even if the data path uses a relay.
            if (server) {
                std::array<char, 93> header{};
                co_await asio::async_read(stream.next_layer(), asio::buffer(header), use_awaitable);
                if (bridge.key.size() != 48 || CRYPTO_memcmp(header.data(), bridge.key.data(), 48) != 0) {
                    co_return make_error("invalid local bridge");
                }
                std::string address(header.data() + 48, 45);
                address.resize(address.find_last_not_of(' ') + 1);
                boost::system::error_code ec;
                const auto ip = asio::ip::make_address(address, ec);
                if (ec) {
                    co_return make_error("invalid directory address");
                }
                box->address = address_of(ip);
            } else {
                if (bridge.key.size() != 48) {
                    co_return make_error("invalid local bridge");
                }
                co_await asio::async_write(stream.next_layer(), asio::buffer(bridge.key), use_awaitable);
            }
        }
        co_await stream.async_handshake(
            server ? asio::ssl::stream_base::server : asio::ssl::stream_base::client, use_awaitable);
        std::unique_ptr<X509, decltype(&X509_free)> cert(SSL_get_peer_certificate(stream.native_handle()),
                                                         X509_free);
        box->identity = lan::fingerprint(cert.get());
        if (box->identity.empty()) {
            co_return make_error("missing LAN identity");
        }
        socket.binary(true);
        socket.read_message_max(4096);
        socket.set_option(ws::stream_base::timeout{10s, 20s, true});
        if (server) {
            co_await socket.async_accept(use_awaitable);
        } else {
            // Local bridge ports are ephemeral. The directory supplies a required room pin.
            auto checked = lan::check_pin(bridge.key.empty() ? profile : std::filesystem::path{}, endpoint,
                                          box->identity, pin);
            if (!checked) {
                co_return checked.error();
            }
            co_await socket.async_handshake(endpoint, "/openemery/lan/1", use_awaitable);
        }

        // Catch mismatched gameplay installations before admission.
        Bytes hello, incoming;
        wire::Writer writer(hello);
        // A guest's flag says it accepts the risk, a host's that it admits such guests.
        const std::uint8_t flags = admit_mismatch ? kFlagAllowMismatch : 0;
        writer(std::string("OpenEmery/1"), kProtocolVersion, game.map, game.content, flags);
        co_await socket.async_write(asio::buffer(hello), use_awaitable);
        auto input = asio::dynamic_buffer(incoming, 4096);
        co_await socket.async_read(input, use_awaitable);
        if (!socket.got_binary())
            co_return make_error("Invalid multiplayer handshake");
        if (hello != incoming) {
            ByteReader bytes(incoming);
            wire::Reader reader(bytes);
            std::string marker, map, content;
            std::uint32_t version = 0;
            std::uint8_t peer_flags = 0;
            reader(marker, version, map, content, peer_flags);
            if (!reader.ok() || bytes.remaining() || marker != "OpenEmery/1")
                co_return make_error("Invalid multiplayer handshake");
            if (version != kProtocolVersion)
                co_return make_error("Different OpenEmery versions. Use the same build on both computers.");
            if (map != game.map)
                co_return make_error("Different maps. Select the host's map.");
            if (content != game.content) {
                mismatched = true;
                // Both must agree, and the host's choice never comes from the guest.
                if (!(peer_flags & kFlagAllowMismatch) && !server) {
                    co_return make_error(std::string(kMismatchRefused));
                }
                if (!admit_mismatch || !(peer_flags & kFlagAllowMismatch)) {
                    co_return make_error(std::string(kContentMismatchPrefix) +
                                         " Some objects, units or map geometry may not match.");
                }
            }
        }
        if (!bridge.key.empty()) {
            if (bridge.password.size() > 128) {
                co_return make_error("room password too long");
            }
            // Fixed-size credentials and a one-byte result, never echoed by the host.
            std::array<unsigned char, 129> credential{};
            credential[0] = static_cast<unsigned char>(bridge.password.size());
            std::copy(bridge.password.begin(), bridge.password.end(), credential.begin() + 1);
            unsigned char accepted = 0;
            incoming.clear();
            auto buffer = asio::dynamic_buffer(incoming, credential.size());
            if (server) {
                co_await socket.async_read(buffer, use_awaitable);
                accepted = socket.got_binary() && incoming.size() == credential.size() &&
                           CRYPTO_memcmp(incoming.data(), credential.data(), credential.size()) == 0;
                co_await socket.async_write(asio::buffer(&accepted, 1), use_awaitable);
            } else {
                co_await socket.async_write(asio::buffer(credential), use_awaitable);
                co_await socket.async_read(buffer, use_awaitable);
                accepted = socket.got_binary() && incoming.size() == 1 && incoming.front() == 1;
            }
            if (!accepted) {
                co_return make_error("incorrect room password");
            }
        }
        timer.cancel();
        co_return Result<void>{};
    }
};
} // namespace

struct Lan::Impl {
    std::filesystem::path profile;
    LanGame game;
    OnlineBridge bridge;
    std::string id;
    asio::ssl::context tls{asio::ssl::context::tls};
    std::shared_ptr<asio::io_context> io = std::make_shared<asio::io_context>();
    tcp::acceptor listener{*io};
    asio::executor_work_guard<asio::io_context::executor_type> work = asio::make_work_guard(*io);
    std::future<std::unique_ptr<Connection>> retry;
    Endpoint endpoint;
    std::string host_id;
    bool allow_mismatch = false;
    std::uint16_t port = 0;
    std::unique_ptr<lan::Advertisement> advert;
    std::jthread worker;
    std::mutex mutex;
    std::vector<std::weak_ptr<Mailbox>> guests;
    std::set<std::string> bans;
    std::atomic<bool> admit_mismatched = false;
    std::vector<LanMismatch> mismatches;
    std::vector<std::weak_ptr<Peer>> handshakes; // oldest first; only the I/O thread uses it

    ~Impl() {
        io->stop();
        if (worker.joinable()) {
            worker.join();
        }
    }

    // Idle connections must not lock players out: at a limit the oldest unfinished handshake is
    // dropped, first among those of the same address. Bridged connections all come from loopback
    // and are limited by the helper.
    void make_room(const std::string& ip) {
        std::erase_if(handshakes, [](const auto& entry) { return entry.expired(); });
        const auto drop = [&](auto it) {
            if (auto peer = it->lock()) {
                peer->stop();
            }
            handshakes.erase(it);
        };
        const auto same = [&](const std::weak_ptr<Peer>& entry) {
            const auto peer = entry.lock();
            return peer && peer->source == ip;
        };
        const auto from_ip =
            static_cast<std::size_t>(std::count_if(handshakes.begin(), handshakes.end(), same));
        if (bridge.key.empty() && from_ip >= kMaxHandshakesPerAddress) {
            drop(std::find_if(handshakes.begin(), handshakes.end(), same));
        }
        if (handshakes.size() >= kMaxHandshakes) {
            drop(handshakes.begin());
        }
    }

    void note_mismatch(const std::string& address, bool admitted) {
        std::fprintf(stderr, "LAN: %s a player with different gameplay files (%s)\n",
                     admitted ? "admitted" : "refused", address.c_str());
        std::lock_guard lock(mutex);
        std::erase_if(mismatches, [&](const auto& notice) { return notice.address == address; });
        if (mismatches.size() >= kMaxMismatchNotices) {
            mismatches.erase(mismatches.begin());
        }
        mismatches.push_back({address, admitted});
    }

    asio::awaitable<void> serve(Accept accept) {
        for (;;) {
            boost::system::error_code ec;
            auto socket = co_await listener.async_accept(asio::redirect_error(use_awaitable, ec));
            if (ec) {
                // A failed accept (e.g. resource exhaustion) must not kill the listener or spin.
                asio::steady_timer backoff(*io, 250ms);
                co_await backoff.async_wait(use_awaitable);
                continue;
            }
            const auto ip = address_of(socket.remote_endpoint(ec).address());
            if (ec) {
                continue;
            }
            {
                std::lock_guard lock(mutex);
                std::erase_if(guests, [](const auto& guest) { return guest.expired(); });
                if ((bridge.key.empty() && bans.contains(ip)) || guests.size() >= kMaxConnections) {
                    continue;
                }
            }
            make_room(ip);
            auto peer = std::make_shared<Peer>(std::move(socket), tls);
            peer->box->address = ip;
            peer->source = ip;
            handshakes.push_back(peer);
            asio::co_spawn(*io,
                           peer->handshake(game, {}, profile, {}, bridge, admit_mismatched.load()),
                           [this, accept, peer](std::exception_ptr error, Result<void> result) {
                               std::erase_if(handshakes, [&](const auto& entry) {
                                   const auto other = entry.lock();
                                   return !other || other == peer;
                               });
                               std::unique_ptr<Connection> connection;
                               if (!error && result) {
                                   connection = peer->start(io, true);
                                   std::lock_guard lock(mutex);
                                   if (bans.contains(peer->box->address) ||
                                       guests.size() >= kMaxConnections) {
                                       connection.reset();
                                   } else {
                                       guests.push_back(peer->box);
                                   }
                               }
                               if (peer->mismatched) {
                                   note_mismatch(peer->box->address, connection != nullptr);
                               }
                               if (connection) {
                                   accept(std::move(connection));
                               }
                           });
        }
    }

    asio::awaitable<std::unique_ptr<Connection>> dial(Endpoint target, std::string pin,
                                                      bool allow_mismatch_flag) {
        tcp::resolver resolver(*io);
        auto endpoints =
            co_await resolver.async_resolve(target.host, std::to_string(target.port), use_awaitable);
        auto peer = std::make_shared<Peer>(tcp::socket(*io), tls);
        auto& tcp_socket = peer->socket.next_layer().next_layer();
        co_await asio::async_connect(tcp_socket, endpoints, use_awaitable);
        auto checked = co_await peer->handshake(game, target.name(), profile, pin, bridge,
                                                allow_mismatch_flag);
        if (!checked) {
            throw std::runtime_error(checked.error().message);
        }
        co_return peer->start(io, false);
    }
};

bool is_content_mismatch(std::string_view error) {
    return error.starts_with(kContentMismatchPrefix);
}

Lan::Lan(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Lan::~Lan() = default;
const std::string& Lan::fingerprint() const {
    return impl_->id;
}

Result<std::unique_ptr<Lan>> Lan::create(std::filesystem::path profile, LanGame game, OnlineBridge bridge) {
    if ((!bridge.key.empty() && bridge.key.size() != 48) || bridge.password.size() > 128 ||
        (bridge.key.empty() && !bridge.password.empty())) {
        return make_error("invalid online bridge settings");
    }
    try {
        auto impl = std::make_unique<Impl>();
        impl->game = std::move(game);
        impl->bridge = std::move(bridge);
        impl->profile = std::move(profile);
        auto id = lan::identity(impl->tls.native_handle(), impl->profile);
        if (!id) {
            return id.error();
        }
        impl->id = *id;
        return std::unique_ptr<Lan>(new Lan(std::move(impl)));
    } catch (const std::exception& e) {
        return make_error(e.what());
    }
}

Result<std::uint16_t> Lan::listen(std::uint16_t port, Accept accept) {
    if (!accept || impl_->worker.joinable()) {
        return make_error("invalid or already running LAN listener");
    }
    try {
        auto& listener = impl_->listener;
        boost::system::error_code ec;
        if (!impl_->bridge.key.empty()) {
            listener.open(tcp::v4());
            listener.bind({asio::ip::address_v4::loopback(), 0});
        } else {
            listener.open(tcp::v6(), ec);
            if (!ec) {
                listener.set_option(asio::ip::v6_only(false), ec);
            }
            if (ec) {
                listener.close();
                listener.open(tcp::v4());
            }
            listener.bind({ec ? tcp::v4() : tcp::v6(), port});
        }
        listener.listen();
        impl_->port = listener.local_endpoint().port();
        asio::co_spawn(*impl_->io, impl_->serve(std::move(accept)), asio::detached);
        impl_->worker = std::jthread([this] { impl_->io->run(); });
        return impl_->port;
    } catch (const std::exception& e) {
        return make_error(e.what());
    }
}

void Lan::set_allow_mismatch(bool allow) {
    impl_->admit_mismatched = allow;
}

bool Lan::allow_mismatch() const {
    return impl_->admit_mismatched;
}

std::vector<LanMismatch> Lan::mismatches() const {
    std::lock_guard lock(impl_->mutex);
    return impl_->mismatches;
}

void Lan::stop_advertising() {
    impl_->advert.reset();
}

Result<void> Lan::advertise() {
    if (!impl_->port || impl_->advert || !impl_->bridge.key.empty()) {
        return make_error("no listener or already advertising");
    }
    auto advert = lan::advertise(impl_->port, impl_->game.map);
    if (!advert) {
        return advert.error();
    }
    impl_->advert = std::move(*advert);
    return {};
}

Result<std::unique_ptr<Connection>> Lan::join(std::string endpoint, std::string expected_fingerprint,
                                              std::stop_token stop, bool allow_mismatch) {
    if (stop.stop_requested())
        return make_error("Connection cancelled");
    auto parsed = parse_endpoint(endpoint);
    if (!impl_->bridge.key.empty() &&
        (!parsed || parsed->host != "127.0.0.1" || expected_fingerprint.size() != 64)) {
        return make_error("internet connections require a local launcher and a host fingerprint");
    }
    if (!parsed || impl_->worker.joinable()) {
        return make_error(parsed ? "LAN session already started" : parsed.error().message);
    }
    const auto reset_io = [&] {
        impl_->io->stop();
        if (impl_->worker.joinable()) {
            impl_->worker.join();
        }
        impl_->io->restart();
    };
    try {
        auto done = asio::co_spawn(
            *impl_->io, impl_->dial(*parsed, std::move(expected_fingerprint), allow_mismatch),
            asio::use_future);
        impl_->worker = std::jthread([this] { impl_->io->run(); });
        const auto deadline = Clock::now() + 15s;
        while (done.wait_for(50ms) != std::future_status::ready) {
            if (stop.stop_requested() || Clock::now() >= deadline) {
                reset_io();
                return make_error(stop.stop_requested() ? "Connection cancelled"
                                                        : "LAN connection timed out");
            }
        }
        auto connection = done.get();
        impl_->endpoint = *parsed;
        impl_->host_id = connection->peer_id();
        impl_->allow_mismatch = allow_mismatch;
        return connection;
    } catch (const std::exception& e) {
        reset_io();
        return make_error(e.what());
    }
}

Result<std::unique_ptr<Connection>> Lan::poll_reconnect() {
    if (impl_->host_id.empty()) {
        return make_error("no previous LAN game");
    }
    try {
        auto& pending = impl_->retry;
        if (!pending.valid()) {
            pending = asio::co_spawn(
                *impl_->io, impl_->dial(impl_->endpoint, impl_->host_id, impl_->allow_mismatch),
                asio::use_future);
        }
        if (pending.wait_for(0s) != std::future_status::ready) {
            return std::unique_ptr<Connection>{};
        }
        return pending.get();
    } catch (const std::exception& e) {
        return make_error(e.what());
    }
}

Result<void> Lan::ban(std::string address) {
    boost::system::error_code ec;
    const auto ip = asio::ip::make_address(address, ec);
    if (ec) {
        return make_error("expected a numeric IP address");
    }
    const auto key = address_of(ip);
    std::lock_guard lock(impl_->mutex);
    impl_->bans.insert(key);
    for (auto& weak : impl_->guests) {
        if (auto guest = weak.lock(); guest && guest->address == key) {
            guest->close();
        }
    }
    return {};
}

std::vector<std::string> Lan::guests() const {
    std::lock_guard lock(impl_->mutex);
    std::vector<std::string> result;
    for (auto& weak : impl_->guests) {
        if (auto guest = weak.lock()) {
            std::lock_guard guard(guest->mutex);
            if (guest->open) {
                result.push_back(guest->address);
            }
        }
    }
    return result;
}
} // namespace oe::net
