#include "oe/net/lan.hpp"
#include "oe/net/lobby.hpp"
#include "oe/net/protocol.hpp"
// oe_net links the file system privately; these tests only need its public header.
#include "oe/vfs/pack.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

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
    // The host has not opted in: the guest is refused and has nothing to accept.
    CHECK(other_files.error().message.starts_with("The host does not admit"));
    CHECK_FALSE(is_content_mismatch(other_files.error().message));
    CHECK_FALSE(session()->join("[::1"));
    CHECK_FALSE(session()->join("host:65536"));
    CHECK_FALSE(session()->join("host:0"));
    CHECK(accepted.load() == 0);

    // The guest's flag alone never admits it, and the host is told.
    auto insisting = session("flat", "other")->join(endpoint, {}, {}, /*allow_mismatch=*/true);
    REQUIRE_FALSE(insisting);
    CHECK_FALSE(is_content_mismatch(insisting.error().message));
    REQUIRE(wait_until([&] { return !host->mismatches().empty(); }));
    CHECK_FALSE(host->mismatches().back().admitted);
    CHECK(accepted.load() == 0);

    // With the host's opt-in, accepting the risk lets the guest connect and reconnect.
    host->set_allow_mismatch(true);
    auto risking = session("flat", "other");
    auto denied = risking->join(endpoint);
    REQUIRE_FALSE(denied);
    CHECK(is_content_mismatch(denied.error().message));
    auto allowed = risking->join(endpoint, {}, {}, /*allow_mismatch=*/true);
    REQUIRE_MESSAGE(allowed, (allowed ? "" : allowed.error().message));
    REQUIRE(wait_until([&] { return accepted.load() == 1; }));
    REQUIRE_FALSE(host->mismatches().empty());
    CHECK(host->mismatches().back().admitted);
}

#ifndef _WIN32
TEST_CASE("LAN: idle connections do not lock players out") {
    auto host = session();
    auto port = host->listen(0, [](auto) {});
    REQUIRE(port);
    sockaddr_in target{};
    target.sin_family = AF_INET;
    target.sin_port = htons(*port);
    target.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    std::vector<int> idle;
    for (int i = 0; i < 40; ++i) {
        const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
        REQUIRE(fd >= 0);
        idle.push_back(fd);
        REQUIRE(::connect(fd, reinterpret_cast<const sockaddr*>(&target), sizeof target) == 0);
    }
    auto joined = session()->join("127.0.0.1:" + std::to_string(*port));
    CHECK_MESSAGE(joined, (joined ? "" : joined.error().message));
    for (const int fd : idle) {
        ::close(fd);
    }
}
#endif

namespace {
// A second SHA-256, so that the content fingerprint is checked against its documented format and
// not only against itself.
std::string sha256(const std::string& input) {
    constexpr std::array<std::uint32_t, 64> k{
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    std::array<std::uint32_t, 8> h{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                   0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    const auto rotr = [](std::uint32_t x, int n) { return (x >> n) | (x << (32 - n)); };
    std::string data = input;
    const std::uint64_t bits = std::uint64_t{input.size()} * 8;
    data += '\x80';
    while (data.size() % 64 != 56) {
        data += '\0';
    }
    for (int shift = 56; shift >= 0; shift -= 8) {
        data += static_cast<char>((bits >> shift) & 0xff);
    }
    for (std::size_t block = 0; block < data.size(); block += 64) {
        std::array<std::uint32_t, 64> w{};
        for (std::size_t i = 0; i < 64; ++i) {
            if (i < 16) {
                for (std::size_t b = 0; b < 4; ++b) {
                    w[i] = (w[i] << 8) | static_cast<unsigned char>(data[block + i * 4 + b]);
                }
            } else {
                const auto s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
                const auto s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
                w[i] = w[i - 16] + s0 + w[i - 7] + s1;
            }
        }
        auto v = h;
        for (std::size_t i = 0; i < 64; ++i) {
            const auto s1 = rotr(v[4], 6) ^ rotr(v[4], 11) ^ rotr(v[4], 25);
            const auto choose = (v[4] & v[5]) ^ (~v[4] & v[6]);
            const auto t1 = v[7] + s1 + choose + k[i] + w[i];
            const auto s0 = rotr(v[0], 2) ^ rotr(v[0], 13) ^ rotr(v[0], 22);
            const auto majority = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
            v = {t1 + s0 + majority, v[0], v[1], v[2], v[3] + t1, v[4], v[5], v[6]};
        }
        for (std::size_t i = 0; i < 8; ++i) {
            h[i] += v[i];
        }
    }
    std::string out;
    for (const auto word : h) {
        for (int shift = 24; shift >= 0; shift -= 8) {
            out += static_cast<char>((word >> shift) & 0xff);
        }
    }
    return out;
}

std::string u64le(std::uint64_t n) {
    std::string out;
    for (int i = 0; i < 8; ++i, n >>= 8) {
        out += static_cast<char>(n & 0xff);
    }
    return out;
}

std::string hashed_file(const std::string& key, const std::string& bytes) {
    return sha256(u64le(key.size()) + key + u64le(bytes.size()) + bytes);
}
} // namespace

TEST_CASE("LAN: the content fingerprint matches an independent computation of its format") {
    // The reference implementation itself, against the published "abc" vector.
    REQUIRE(sha256("abc").substr(0, 4) == std::string("\xba\x78\x16\xbf", 4));

    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto temp = std::filesystem::temp_directory_path() / ("oe-golden-" + std::to_string(stamp));
    // Sorted by key: count, then each file's digest. Names are NFC with only ASCII lowered;
    // text loses its BOM, CRs, trailing blanks and empty lines; maps are taken as they are.
    const std::string expected = sha256(
        u64le(3) + hashed_file("maps/hradi\xC5\xA1t\xC4\x9B.e4m", "map\r\ndata") +
        hashed_file("prototypes/br\xC3\xBC" "cke.e4p", "proto\n") +
        hashed_file("units/\xC3\x9A" "jezd/unit.xml", "<unit>\n  <id>RTW</id>\n</unit>\n"));
    const auto check = [&](bool decomposed, const char* unit) {
        const auto root = temp / (decomposed ? "nfd" : "nfc");
        std::filesystem::create_directories(root / "Prototypes");
        std::filesystem::create_directories(root / "Units" / (decomposed ? u8"U\u0301jezd" : u8"Újezd"));
        std::filesystem::create_directories(root / "Maps");
        std::ofstream(root / (decomposed ? u8"Prototypes/Bru\u0308cke.e4p" : u8"Prototypes/Brücke.e4p"),
                      std::ios::binary)
            << "proto";
        std::ofstream(root / "Units" / (decomposed ? u8"U\u0301jezd" : u8"Újezd") / "unit.xml",
                      std::ios::binary)
            << unit;
        std::ofstream(root / (decomposed ? u8"Maps/Hradis\u030cte\u030c.e4m" : u8"Maps/Hradiště.e4m"),
                      std::ios::binary)
            << "map\r\ndata";
        auto mount = vfs::DirectoryMount::open(root);
        REQUIRE(mount);
        vfs::Vfs files;
        files.add_mount("base", std::move(*mount));
        auto game = lan_game(files, "Maps/Hradiště.e4m");
        REQUIRE(game);
        return game->content;
    };
    CHECK(check(false, "<unit>\n  <id>RTW</id>\n</unit>\n") == expected);
    CHECK(check(true, "\xEF\xBB\xBF<unit>  \r\n\r\n  <id>RTW</id>\t\r\n</unit>\r\n") == expected);
    std::error_code ec;
    std::filesystem::remove_all(temp, ec);
}

TEST_CASE("LAN: a baked mod has the same content fingerprint as its folder") {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto temp = std::filesystem::temp_directory_path() / ("oe-pack-lan-" + std::to_string(stamp));
    const auto root = temp / "mod";
    std::filesystem::create_directories(root / "Prototypes");
    std::filesystem::create_directories(root / "Maps");
    std::ofstream(root / "Prototypes" / "Car.e4p", std::ios::binary) << "proto  \r\n\r\n";
    std::ofstream(root / "Maps" / "Town.e4m", std::ios::binary) << "map\r\ndata";

    const auto content = [](std::unique_ptr<vfs::Mount> mount) {
        vfs::Vfs files;
        files.add_mount("base", std::move(mount));
        auto game = lan_game(files, "Maps/Town.e4m");
        REQUIRE(game);
        return game->content;
    };
    // wrong_hash: the stored digest of the prototype is not that of its bytes.
    const auto bake = [&](const std::filesystem::path& file, bool hashes, bool wrong_hash) {
        auto folder = vfs::DirectoryMount::open(root);
        REQUIRE(folder);
        auto writer = vfs::PackWriter::create(file);
        REQUIRE(writer);
        (*folder)->for_each([&](const std::string& path) {
            const auto key = vfs::fold_case(vfs::normalize(path));
            auto data = (*folder)->read_raw(key);
            REQUIRE(data);
            vfs::ContentHash hash{};
            if (hashes) {
                CHECK(is_gameplay_content(key));
                auto digest = content_digest(key, *data);
                REQUIRE(digest);
                hash = *digest;
                if (wrong_hash && key.ends_with(".e4p"))
                    hash[0] ^= 1;
            }
            REQUIRE(writer->add(path, *data, vfs::PackCodec::Deflate, hash));
        });
        REQUIRE(writer->finish());
        auto pack = vfs::PackMount::open(file);
        REQUIRE(pack);
        return content(std::move(*pack));
    };
    auto folder = vfs::DirectoryMount::open(root);
    REQUIRE(folder);
    const auto expected = content(std::move(*folder));
    CHECK(bake(temp / "hashed.oemod", true, false) == expected);
    CHECK(bake(temp / "plain.oemod", false, false) == expected);
    CHECK(bake(temp / "wrong.oemod", true, true) != expected); // the stored digest is used
    std::error_code ec;
    std::filesystem::remove_all(temp, ec);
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
