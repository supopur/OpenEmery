#include "oe/net/client.hpp"
#include "oe/net/lan.hpp"
#include "oe/net/lobby.hpp"
#include "oe/server/server.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

using namespace oe;
using namespace std::chrono_literals;

namespace {
struct Temp {
    std::filesystem::path path =
        std::filesystem::temp_directory_path() /
        ("oe-lan-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    ~Temp() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

struct Guest {
    std::unique_ptr<net::Lan> session;
    std::unique_ptr<net::GameClient> client;
};

template <class F> bool wait_until(F ready) {
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (!ready()) {
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        std::this_thread::sleep_for(2ms);
    }
    return true;
}
} // namespace

TEST_CASE("LAN game: three guests, full room, identity rejoin and a lagging receiver") {
    Temp temp;
    vfs::Vfs vfs;
    server::ServerOptions options;
    options.map = "flat";
    options.scripts = false;
    options.multiplayer = true;
    options.max_players = 4;
    options.money = 100;
    auto created = server::GameServer::create(vfs, options);
    REQUIRE(created);
    auto& server = **created;
    CHECK(server.simulation().is_multiplayer());
    auto [mine, theirs] = net::make_local_connection();
    net::GameClient local(std::move(mine), "host");
    server.connect(std::move(theirs), true);
    server.poll();
    REQUIRE(local.update());
    REQUIRE(local.host());

    const net::LanGame game{"flat", "same files"};
    auto host = net::Lan::create({}, game);
    REQUIRE(host);
    auto port = (*host)->listen(0, [&](auto connection) {
        server.connect(std::move(connection), true); // even a mistaken host flag cannot elevate a remote
    });
    REQUIRE(port);
    const auto address = "127.0.0.1:" + std::to_string(*port);
    auto join = [&](std::string profile, std::string name = "same name", bool full = false,
                    std::unique_ptr<net::GameClient> player = {}) {
        auto session = net::Lan::create(temp.path / profile, game);
        REQUIRE(session);
        auto conn = (*session)->join(address);
        REQUIRE_MESSAGE(conn, (conn ? "" : conn.error().message));
        if (player) {
            player->reconnect(std::move(*conn), name);
            CHECK_FALSE(player->joined());
        } else {
            player = std::make_unique<net::GameClient>(std::move(*conn), name);
        }
        std::string error;
        REQUIRE(wait_until([&] {
            server.poll();
            if (auto result = player->update(); !result) {
                error = result.error().message;
                return true;
            }
            return player->joined();
        }));
        if (full) {
            CHECK(error.find("full") != std::string::npos);
        } else {
            REQUIRE_MESSAGE(player->joined(), error);
            CHECK_FALSE(player->host());
        }
        return Guest{std::move(*session), std::move(player)};
    };
    auto first = join("a");
    auto second = join("b");
    auto third = join("c");
    const auto seat = first.client->player();
    CHECK(seat == sim::PlayerId{2});
    CHECK(second.client->player() == sim::PlayerId{3});
    CHECK(third.client->player() == sim::PlayerId{4});
    auto refused = join("d", "fourth guest", true);
    CHECK_FALSE(refused.client->joined());
    const auto identity = first.session->fingerprint();
    first.session.reset();
    REQUIRE(wait_until([&] { return !first.client->update(); }));
    REQUIRE(wait_until([&] {
        server.poll();
        return (*host)->guests().size() == 2;
    }));
    server.poll();
    auto impostor = join("another");
    CHECK(impostor.client->player() != seat);
    impostor = {};
    REQUIRE(wait_until([&] {
        server.poll();
        return (*host)->guests().size() == 2;
    }));
    server.poll();
    auto back = join("a", "new display name", false, std::move(first.client));
    CHECK(back.client->player() == seat);
    CHECK(back.session->fingerprint() == identity);

    // Never consume second's messages until the server has had to skip deltas.
    back.client->game_command(sim::cmd::AddMoney{500});
    back.client->control(net::ControlKind::Pause);
    for (int i = 0; i < 95; ++i) {
        local.game_command(sim::cmd::AddMoney{1});
        server.step();
        REQUIRE(local.update());
        REQUIRE(back.client->update());
        REQUIRE(third.client->update());
    }
    REQUIRE(local.view().newest->money == 195);
    REQUIRE(wait_until([&] {
        server.poll();
        REQUIRE(second.client->update());
        return second.client->view().newest->money == 195;
    }));
    CHECK_FALSE(second.client->paused());
    const auto tick = local.view().newest->tick;
    CHECK(second.client->view().newest->tick == tick);
    REQUIRE(wait_until([&] {
        server.poll();
        REQUIRE(back.client->update());
        return back.client->view().newest->tick == tick;
    }));
}

TEST_CASE("LAN game: content check hashes effective gameplay files and ignores cosmetic or shadowed files") {
    Temp temp;
    const auto make = [&](std::string name, std::string base_proto, std::string mod_proto,
                          bool extra_cosmetics) {
        vfs::Vfs vfs;
        for (const std::string layer : {"base", "mod"}) {
            const auto root = temp.path / name / layer;
            std::filesystem::create_directories(root / "Prototypes" / "Vehicles");
            std::filesystem::create_directories(root / "Maps");
            std::filesystem::create_directories(root / "Specs");
            std::ofstream(root / "Prototypes" / "Vehicles" / "truck.e4p", std::ios::binary)
                << (layer == "base" ? base_proto : mod_proto);
            std::ofstream(root / "Maps" / "test.e4m", std::ios::binary) << "same map";
            std::ofstream(root / "Specs" / "materials.xml", std::ios::binary) << "<materials/>\n";
            if (extra_cosmetics) {
                std::filesystem::create_directories(root / "Save");
                std::filesystem::create_directories(root / "UI");
                std::filesystem::create_directories(root / "Lang" / "de");
                std::filesystem::create_directories(root / "Models" / "Vehicles");
                std::filesystem::create_directories(root / "Audio");
                std::filesystem::create_directories(root / "Scripts" / "Game");
                std::ofstream(root / "Save" / "local") << "personal";
                std::ofstream(root / "0001.TGA") << "capture";
                std::ofstream(root / "UI" / "desktop.xml") << "window layout";
                std::ofstream(root / "Lang" / "de" / "strings.xml") << "Deutsch";
                std::ofstream(root / "Models" / "Vehicles" / "truck.dds") << "hd skin";
                std::ofstream(root / "Models" / "Vehicles" / "truck.v3o") << "hd model";
                std::ofstream(root / "Audio" / "siren.wav") << "custom siren";
                std::ofstream(root / "Scripts" / "Game" / "mission.script") << "// server-only";
                std::ofstream(root / "Maps" / "test.eft") << "hd floor texture";
                std::ofstream(root / "Maps" / "other.e4m") << "unselected map";
                std::ofstream(root / "Specs" / "portraits.xml") << "portraits";
            }
            auto mount = vfs::DirectoryMount::open(root);
            REQUIRE(mount);
            vfs.add_mount(layer, std::move(*mount));
        }
        auto game = net::lan_game(vfs, "mod:Maps\\Test.e4m");
        REQUIRE(game);
        CHECK(game->map == "maps/test.e4m");
        return game->content;
    };
    // Different shadowed base prototype and cosmetic/non-gameplay files still match.
    CHECK(make("a", "old base", "same mod", false) == make("b", "different base", "same mod", true));
    // A difference in the effective gameplay prototype changes the digest.
    CHECK(make("c", "base", "mod v1", false) != make("d", "base", "mod v2", false));
}

TEST_CASE("LAN game: decomposed macOS filenames and Windows line endings match Linux") {
    Temp temp;
    const auto check = [&](bool mac_windows, const char* unit_xml, const char* proto_bytes) {
        const auto root = temp.path / (mac_windows ? "nfd_crlf" : "nfc_lf");
        std::filesystem::create_directories(root / "Prototypes");
        std::filesystem::create_directories(root / "Units" / (mac_windows ? u8"U\u0301jezd" : u8"Újezd"));
        std::filesystem::create_directories(root / "Maps");
        std::ofstream(root / (mac_windows ? u8"Prototypes/Bru\u0308cke.e4p" : u8"Prototypes/Brücke.e4p"),
                      std::ios::binary)
            << proto_bytes;
        std::ofstream(root / "Units" / (mac_windows ? u8"U\u0301jezd" : u8"Újezd") / "unit.xml",
                      std::ios::binary)
            << unit_xml;
        std::ofstream(root / (mac_windows ? u8"Maps/Hradis\u030cte\u030c.e4m" : u8"Maps/Hradiště.e4m"),
                      std::ios::binary)
            << "mapdata";
        auto mount = vfs::DirectoryMount::open(root);
        REQUIRE(mount);
        vfs::Vfs vfs;
        vfs.add_mount("base", std::move(*mount));
        auto game = net::lan_game(vfs, mac_windows ? "Maps/Hradis\u030cte\u030c.e4m" : "Maps/Hradiště.e4m");
        REQUIRE(game);
        CHECK(game->map == "maps/hradiště.e4m");
        return game->content;
    };
    const auto linux_digest = check(false, "<unit>\n  <id>RTW</id>\n</unit>\n", "proto");
    const auto win_mac_digest =
        check(true, "\xEF\xBB\xBF<unit>  \r\n\r\n  <id>RTW</id>\t\r\n</unit>\r\n", "proto");
    CHECK(win_mac_digest == linux_digest);
    CHECK(check(true, "<unit>\n  <id>TLF</id>\n</unit>\n", "proto") != linux_digest);
    CHECK(check(true, "<unit>\n  <id>RTW</id>\n</unit>\n", "other") != linux_digest);
}

TEST_CASE("LAN game: parallel content check is deterministic and supports cancellation") {
    Temp temp;
    std::filesystem::create_directories(temp.path / "Save");
    std::filesystem::create_directories(temp.path / "Prototypes");
    std::ofstream(temp.path / "Save" / "ignored") << "ignored";
    for (int i = 0; i < 64; ++i)
        std::ofstream(temp.path / "Prototypes" / (std::to_string(i) + ".e4p"), std::ios::binary)
            << "proto" << i;
    std::ofstream(temp.path / "Prototypes" / "large.e4p", std::ios::binary)
        << std::string(1048577, '\0');
    auto mount = vfs::DirectoryMount::open(temp.path);
    REQUIRE(mount);
    vfs::Vfs vfs;
    vfs.add_mount("base", std::move(*mount));
    std::size_t last = 0;
    bool saw_complete = false;
    auto game = net::lan_game(vfs, "flat", [&](std::size_t done, std::size_t total) {
        CHECK(total == 65);
        CHECK(done >= last);
        CHECK(done <= total);
        last = done;
        if (done == total)
            saw_complete = true;
        return true;
    });
    REQUIRE(game);
    CHECK(saw_complete);
    CHECK(game->content.size() == 32);
    auto again = net::lan_game(vfs, "flat");
    REQUIRE(again);
    CHECK(again->content == game->content);
    auto cancelled = net::lan_game(vfs, "flat", [](std::size_t, std::size_t) { return false; });
    REQUIRE_FALSE(cancelled);
    CHECK(cancelled.error().message == "File check cancelled");
}

TEST_CASE("LAN game: the guest remembers the host fingerprint across launches") {
    Temp temp;
    const net::LanGame game{"flat", "same files"};
    auto host = net::Lan::create({}, game);
    REQUIRE(host);
    auto port = (*host)->listen(0, [](auto) {});
    REQUIRE(port);
    const auto address = "127.0.0.1:" + std::to_string(*port);
    {
        auto guest = net::Lan::create(temp.path, game);
        REQUIRE(guest);
        auto joined = (*guest)->join(address);
        REQUIRE_MESSAGE(joined.ok(), joined.error().message);
    }
    // Simulate a different previous host on that endpoint without relying on port reuse.
    for (const auto& file : std::filesystem::directory_iterator(temp.path)) {
        if (file.path().extension() == ".pin") {
            std::string saved;
            std::ifstream(file.path()) >> saved;
            REQUIRE(saved == (*host)->fingerprint());
            std::ofstream(file.path()) << std::string(64, '0');
        }
    }
    auto guest = net::Lan::create(temp.path, game);
    REQUIRE(guest);
    auto changed = (*guest)->join(address);
    REQUIRE_FALSE(changed);
    CHECK(changed.error().message.find("identity changed") != std::string::npos);
}

TEST_CASE("LAN game: frozen seats wait for the slowest map and reject late players") {
    vfs::Vfs vfs;
    std::unique_ptr<server::GameServer> server;
    net::Lobby lobby("host");
    const net::LanGame game{"flat", "content"};
    auto host = net::Lan::create({}, game);
    Temp profile;
    auto first = net::Lan::create(profile.path, game);
    auto last = net::Lan::create({}, game);
    REQUIRE(host);
    REQUIRE(first);
    REQUIRE(last);
    auto port = (*host)->listen(0, [&](auto link) { lobby.accept(std::move(link)); });
    REQUIRE(port);
    const auto endpoint = "127.0.0.1:" + std::to_string(*port);
    auto join = [&](net::Lan& session, const char* name) {
        auto link = session.join(endpoint);
        REQUIRE(link);
        return std::make_unique<net::Lobby>(std::move(*link), name);
    };
    auto slow = join(**first, "slow");
    REQUIRE(wait_until([&] {
        REQUIRE(lobby.poll());
        return lobby.names().size() == 2;
    }));
    auto fast = join(**last, "fast");
    REQUIRE(wait_until([&] {
        REQUIRE(lobby.poll());
        return lobby.names().size() == 3;
    }));
    REQUIRE(lobby.set_team(sim::kHostPlayer, 1));
    REQUIRE(lobby.set_team(sim::PlayerId{2}, 1));
    REQUIRE(lobby.start());
    CHECK_FALSE(lobby.set_team(sim::PlayerId{3}, 1));
    REQUIRE(wait_until([&] {
        REQUIRE(slow->poll());
        REQUIRE(fast->poll());
        return slow->started() && fast->started();
    }));
    server::ServerOptions options;
    options.map = "flat";
    options.scripts = false;
    options.multiplayer = true;
    options.max_players = 4;
    options.lobby = lobby.identities();
    options.teams = lobby.room().teams;
    options.policy = sim::ControlPolicy::Owner;
    auto created = server::GameServer::create(vfs, options);
    REQUIRE(created);
    server = std::move(*created);
    auto [mine, theirs] = net::make_local_connection();
    net::GameClient local(std::move(mine), "host");
    server->connect(std::move(theirs), true);
    lobby.handoff([&](auto link) { server->connect(std::move(link)); });
    net::GameClient quick(fast->take_host(), "fast");
    const auto start = server->simulation().tick_count();
    REQUIRE(wait_until([&] {
        server->step();
        REQUIRE(quick.update());
        REQUIRE(local.update());
        return quick.player() == sim::PlayerId{3};
    }));
    CHECK_FALSE(quick.joined());
    CHECK_FALSE(local.joined());
    CHECK(server->simulation().tick_count() == start);
    SUBCASE("disconnect before load aborts the game") {
        slow.reset();
        REQUIRE(wait_until([&] {
            server->poll();
            return !local.update();
        }));
        CHECK(server->simulation().tick_count() == start);
    }
    SUBCASE("finish loading and reconnect with the same identity") {
        auto player = std::make_unique<net::GameClient>(slow->take_host(), "slow");
        REQUIRE(wait_until([&] {
            server->poll();
            REQUIRE(local.update());
            REQUIRE(player->update());
            REQUIRE(quick.update());
            return local.joined() && player->joined() && quick.joined();
        }));
        CHECK(player->player() == sim::PlayerId{2});
        CHECK(player->welcome().can_select_owner(sim::kHostPlayer));
        CHECK_FALSE(quick.welcome().can_select_owner(sim::kHostPlayer));
        CHECK_FALSE(quick.welcome().can_select_owner(sim::kNoPlayer));
        server->step();
        CHECK(server->simulation().tick_count() == start + 1);
        auto stranger = net::Lan::create({}, game);
        REQUIRE(stranger);
        auto late = join(**stranger, "slow");
        REQUIRE(wait_until([&] {
            server->poll();
            return !late->poll();
        }));
        player.reset();
        REQUIRE(wait_until([&] {
            server->poll();
            return (*host)->guests().size() == 1;
        }));
        auto returning = net::Lan::create(profile.path, game);
        REQUIRE(returning);
        auto back = join(**returning, "renamed");
        REQUIRE(wait_until([&] {
            server->poll();
            REQUIRE(back->poll());
            return back->started();
        }));
        net::GameClient rejoined(back->take_host(), "renamed");
        REQUIRE(wait_until([&] {
            server->poll();
            REQUIRE(rejoined.update());
            return rejoined.joined();
        }));
        CHECK(rejoined.player() == sim::PlayerId{2});
        CHECK(rejoined.welcome().teams == lobby.room().teams);
        CHECK(rejoined.welcome().can_select_owner(sim::kHostPlayer));
    }
}
