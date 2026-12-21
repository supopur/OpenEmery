#include "oe/net/lan.hpp"
#include "oe/net/lobby.hpp"
#include "oe/net/protocol.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdlib>
#include <future>
#include <thread>

using namespace oe;
using namespace oe::net;
using namespace std::chrono_literals;

namespace {
template <class F> bool wait_until(F ready) {
    const auto deadline = std::chrono::steady_clock::now() + 4s;
    while (!ready()) {
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        std::this_thread::sleep_for(2ms);
    }
    return true;
}

std::unique_ptr<Lan> session(std::string map = "flat", std::string files = "game") {
    auto result = Lan::create({}, {std::move(map), std::move(files)});
    REQUIRE_MESSAGE(result, (result ? "" : result.error().message));
    return std::move(*result);
}
} // namespace

TEST_CASE("LAN: real TLS messages are ordered, bounded and acknowledged on consumption") {
    std::promise<std::unique_ptr<Connection>> accepted;
    auto incoming = accepted.get_future();
    auto host = session();
    auto port = host->listen(0, [&](auto connection) { accepted.set_value(std::move(connection)); });
    REQUIRE(port);
    const auto endpoint = "127.0.0.1:" + std::to_string(*port);
    auto guest = session();
    auto joined = guest->join(endpoint, host->fingerprint());
    REQUIRE_MESSAGE(joined, (joined ? "" : joined.error().message));
    REQUIRE(incoming.wait_for(2s) == std::future_status::ready);
    auto server = incoming.get();
    CHECK(server->peer_id() == guest->fingerprint());
    CHECK((*joined)->peer_id() == host->fingerprint());
    CHECK(host->guests() == std::vector<std::string>{"127.0.0.1"});

    Bytes full(2 << 20, 42);
    REQUIRE(server->send(full));
    for (std::uint8_t i = 0; i < 80; ++i) {
        REQUIRE(server->send({i}));
    }
    CHECK(server->backlogged());
    CHECK(server->unread() == 81);
    std::optional<Delivery> packet;
    REQUIRE(wait_until([&] { return (packet = (*joined)->receive()).has_value(); }));
    CHECK(packet->data == full);
    for (std::uint8_t i = 0; i < 80; ++i) {
        REQUIRE(wait_until([&] { return (packet = (*joined)->receive()).has_value(); }));
        REQUIRE(packet->data == Bytes{i});
    }
    REQUIRE(wait_until([&] { return server->unread() == 0; }));
    CHECK_FALSE(server->backlogged());
    CHECK_FALSE(host->ban("not an ip"));
    REQUIRE(host->ban("127.0.0.1"));
    CHECK_FALSE(server->open());
    REQUIRE(wait_until([&] { return !(*joined)->open(); }));
    CHECK_FALSE(session()->join(endpoint));
}

TEST_CASE("LAN: setup rejects a wrong host, map or content before admission") {
    std::atomic<int> accepted = 0;
    auto host = session();
    auto port = host->listen(0, [&](auto) { ++accepted; });
    REQUIRE(port);
    const auto endpoint = "localhost:" + std::to_string(*port);
    std::stop_source stop;
    stop.request_stop();
    auto cancelled = session()->join(endpoint, {}, stop.get_token());
    REQUIRE_FALSE(cancelled);
    CHECK(cancelled.error().message == "Connection cancelled");
    CHECK_FALSE(session()->join(endpoint, std::string(64, '0')));
    auto other_map = session("other")->join(endpoint);
    REQUIRE_FALSE(other_map);
    CHECK(other_map.error().message.starts_with("Different maps"));
    auto other_files = session("flat", "other")->join(endpoint);
    REQUIRE_FALSE(other_files);
    CHECK(is_content_mismatch(other_files.error().message));
    CHECK_FALSE(session()->join("[::1"));
    CHECK_FALSE(session()->join("host:65536"));
    CHECK_FALSE(session()->join("host:0"));
    CHECK(accepted.load() == 0);

    // Accepting the risk on the same guest session lets it connect and reconnect.
    auto risking = session("flat", "other");
    auto denied = risking->join(endpoint);
    REQUIRE_FALSE(denied);
    CHECK(is_content_mismatch(denied.error().message));
    auto allowed = risking->join(endpoint, {}, {}, /*allow_mismatch=*/true);
    REQUIRE_MESSAGE(allowed, (allowed ? "" : allowed.error().message));
    REQUIRE(wait_until([&] { return accepted.load() == 1; }));
}

TEST_CASE("LAN: a bounded mDNS scan finds the listener on a multicast network") {
    if (!std::getenv("OE_TEST_MDNS")) {
        return; // Multicast is not available in every build sandbox.
    }
    auto host = session();
    auto port = host->listen(0, [](auto) {});
    REQUIRE(port);
    REQUIRE(host->advertise());
    auto games = discover_lan(1200ms);
    REQUIRE(games);
    CHECK(std::count_if(games->begin(), games->end(), [&](const LanListing& g) {
              return g.endpoint.ends_with(":" + std::to_string(*port)) && g.map == "flat" &&
                     g.protocol == kProtocolVersion;
          }) == 1);
}

TEST_CASE("LAN: a replacement socket keeps both identities after an interrupted link") {
    std::promise<std::unique_ptr<Connection>> first, second;
    auto previous = first.get_future();
    auto replacement = second.get_future();
    auto host = session();
    bool initial = true;
    auto port = host->listen(0, [&](auto connection) {
        (std::exchange(initial, false) ? first : second).set_value(std::move(connection));
    });
    REQUIRE(port);
    auto guest = session();
    auto link = guest->join("127.0.0.1:" + std::to_string(*port));
    REQUIRE(link);
    REQUIRE(previous.wait_for(2s) == std::future_status::ready);
    previous.get()->close();
    REQUIRE(wait_until([&] { return !(*link)->open(); }));
    REQUIRE(wait_until([&] {
        link = guest->poll_reconnect();
        REQUIRE(link);
        return static_cast<bool>(*link);
    }));
    REQUIRE(replacement.wait_for(2s) == std::future_status::ready);
    auto restored = replacement.get();
    CHECK(restored->peer_id() == guest->fingerprint());
    CHECK((*link)->peer_id() == host->fingerprint());
}

TEST_CASE("Online bridge: internet rooms require the launcher and cannot advertise on LAN") {
    const LanGame game{"flat", "game"};
    CHECK_FALSE(Lan::create({}, game, {"", "password"}));
    CHECK_FALSE(Lan::create({}, game, {"short", ""}));
    const OnlineBridge bridge{std::string(48, 'a'), "password"};
    CHECK_FALSE(Lan::create({}, game, {bridge.key, std::string(129, 'b')}));
    auto host = Lan::create({}, game, bridge);
    REQUIRE(host);
    auto port = (*host)->listen(0, [](auto) {});
    REQUIRE(port);
    CHECK_FALSE((*host)->advertise());

    // A normal LAN client cannot use even a known loopback port to skip room admission.
    const std::string address = "127.0.0.1:" + std::to_string(*port);
    CHECK_FALSE(session()->join(address, (*host)->fingerprint()));
    auto guest = Lan::create({}, game, bridge);
    REQUIRE(guest);
    CHECK_FALSE((*guest)->join(address));
    CHECK_FALSE((*guest)->join("192.0.2.1:42140", (*host)->fingerprint()));
}

TEST_CASE("LAN: lobby tracks departures and lets only the host start") {
    Lobby lobby("host", true, true);
    auto host = session();
    auto port = host->listen(0, [&](auto link) { lobby.accept(std::move(link)); });
    REQUIRE(port);
    const auto address = "127.0.0.1:" + std::to_string(*port);
    auto guest = session();
    auto connection = guest->join(address);
    REQUIRE(connection);
    Lobby waiting(std::move(*connection), "guest");
    REQUIRE(wait_until([&] {
        REQUIRE(lobby.poll());
        REQUIRE(waiting.poll());
        return waiting.names().size() == 2;
    }));
    CHECK(waiting.names() == std::vector<std::string>{"host", "guest"});
    CHECK(waiting.room().seat == 2);
    CHECK(waiting.room().challenge);
    CHECK_FALSE(waiting.start());
    CHECK_FALSE(lobby.start());
    waiting.request({LobbyAction::Start, {}, {}});
    waiting.request({LobbyAction::Kick, sim::kHostPlayer, {}});
    waiting.request({LobbyAction::Chat, {}, "hello"});
    waiting.request({LobbyAction::Chat, {}, "too fast"});
    waiting.request({LobbyAction::Ready, {}, {}});
    REQUIRE(wait_until([&] {
        REQUIRE(lobby.poll());
        REQUIRE(waiting.poll());
        return waiting.room().ready[1] != 0;
    }));
    CHECK(waiting.room().chat == std::vector<std::string>{"guest: hello"});
    CHECK_FALSE(lobby.started());
    CHECK(lobby.identities() == std::vector<std::string>{guest->fingerprint()});
    auto second = session();
    {
        auto join = second->join(address);
        REQUIRE(join);
        Lobby other(std::move(*join), "other");
        REQUIRE(wait_until([&] {
            REQUIRE(lobby.poll());
            REQUIRE(waiting.poll());
            return waiting.names().size() == 3;
        }));
        CHECK_FALSE(lobby.start());
        lobby.request({LobbyAction::Kick, sim::PlayerId{3}, {}});
        REQUIRE(wait_until([&] { return !other.poll(); }));
    }
    REQUIRE(wait_until([&] {
        REQUIRE(lobby.poll());
        REQUIRE(waiting.poll());
        return waiting.names().size() == 2;
    }));
    REQUIRE(lobby.start());
    CHECK_FALSE(lobby.start());
    REQUIRE(wait_until([&] {
        REQUIRE(waiting.poll());
        return waiting.started();
    }));
    CHECK(lobby.names() == waiting.names());
}

TEST_CASE("LAN: sixteen seats share host-assigned control teams and reject stale readiness") {
    Lobby lobby("host", false, true, 16);
    auto host = session();
    auto port = host->listen(0, [&](auto link) { lobby.accept(std::move(link)); });
    REQUIRE(port);
    const auto address = "127.0.0.1:" + std::to_string(*port);
    std::vector<std::unique_ptr<Lan>> profiles;
    std::vector<std::unique_ptr<Lobby>> guests;
    for (unsigned seat = 2; seat <= 16; ++seat) {
        profiles.push_back(session());
        auto connection = profiles.back()->join(address);
        REQUIRE(connection);
        guests.push_back(std::make_unique<Lobby>(std::move(*connection), "P" + std::to_string(seat), 16));
        REQUIRE(wait_until([&] {
            REQUIRE(lobby.poll());
            REQUIRE(guests.back()->poll());
            return guests.back()->room().seat == seat;
        }));
    }
    REQUIRE(lobby.names().size() == 16);
    CHECK_FALSE(lobby.set_team(sim::kNoPlayer, 1));
    CHECK_FALSE(lobby.set_team(sim::PlayerId{17}, 1));
    CHECK_FALSE(lobby.set_team(sim::PlayerId{2}, 17));
    CHECK_FALSE(guests.front()->set_team(sim::PlayerId{2}, 1));
    REQUIRE(lobby.set_team(sim::PlayerId{16}, 3));
    // Last guest has yet to poll the new roster. Use a chat as a delivery barrier.
    guests.back()->request({LobbyAction::Ready, {}, {}});
    guests.back()->request({LobbyAction::Chat, {}, "before"});
    REQUIRE(wait_until([&] {
        REQUIRE(lobby.poll());
        REQUIRE(guests.back()->poll());
        return !lobby.room().chat.empty() && guests.back()->room().teams.back() == 3;
    }));
    CHECK(lobby.room().ready.back() == 0);
    guests.back()->request({LobbyAction::Ready, {}, {}});
    REQUIRE(wait_until([&] {
        REQUIRE(lobby.poll());
        return lobby.room().ready.back() == 1;
    }));
    REQUIRE(lobby.set_team(sim::PlayerId{5}, 3));
    CHECK(lobby.room().ready.back() == 0);
    lobby.request({LobbyAction::Kick, sim::PlayerId{2}, {}});
    REQUIRE(lobby.room().teams.size() == 15);
    CHECK(lobby.room().teams[3] == 3);
    CHECK(lobby.room().teams.back() == 3);
    CHECK_FALSE(lobby.start());
}

TEST_CASE("LAN: guests reject missing or out-of-range control assignments") {
    auto [mine, theirs] = make_local_connection();
    Lobby guest(std::move(mine), "guest");
    LobbyRoster roster;
    roster.names = {"host", "guest"};
    roster.ready = {1, 0};
    roster.seat = 2;
    SUBCASE("short") { roster.teams = {1}; }
    SUBCASE("invalid team") { roster.teams = {1, 5}; }
    REQUIRE(theirs->send(encode(ServerMessage{roster})));
    CHECK_FALSE(guest.poll());
    CHECK(guest.names().empty());
}
