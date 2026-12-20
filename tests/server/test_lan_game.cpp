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

TEST_CASE("LAN game: content check includes shadowed layers and ignores install paths") {
    Temp temp;
    const auto make = [&](std::string name, std::string base) {
        vfs::Vfs vfs;
        for (const std::string layer : {"base", "mod"}) {
            const auto root = temp.path / name / layer;
            std::filesystem::create_directories(root);
            std::ofstream(root / "file") << (layer == "base" ? base : "same overlay");
            if (layer == "base" && name == "b") {
                std::filesystem::create_directories(root / "Save");
                std::ofstream(root / "Save" / "local") << "personal";
                std::ofstream(root / "0001.TGA") << "capture";
            }
            auto mount = vfs::DirectoryMount::open(root);
            REQUIRE(mount);
            vfs.add_mount(layer, std::move(*mount));
        }
        auto game = net::lan_game(vfs, "mod:Maps\\Test");
        REQUIRE(game);
        CHECK(game->map == "maps/test");
        return game->content;
    };
    CHECK(make("a", "one") == make("b", "one"));
    CHECK(make("c", "one") != make("d", "two"));
}

TEST_CASE("LAN game: decomposed filenames keep the protocol 38 composed fingerprint") {
    Temp temp;
    const auto check = [&](bool decomposed, const char* content) {
        const auto root = temp.path / (decomposed ? "nfd" : "nfc");
        std::filesystem::create_directories(root / "Models");
        std::filesystem::create_directories(root / "Units");
        std::ofstream(root / (decomposed ? u8"Models/Bru\u0308cke" : u8"Models/Brücke")) << content;
        std::ofstream(root / (decomposed ? u8"Units/U\u0301jezd" : u8"Units/Újezd")) << "unit";
        auto mount = vfs::DirectoryMount::open(root);
        REQUIRE(mount);
        vfs::Vfs vfs;
        vfs.add_mount("base", std::move(*mount));
        auto game = net::lan_game(vfs, decomposed ? "Maps/Hradis\u030cte\u030c" : "Maps/Hradiště");
        REQUIRE(game);
        CHECK(game->map == "maps/hradiště");
        return game->content;
    };
    // Independent digest for the names and bytes sent by an unmodified DevPreview-5 peer.
    const std::string expected = "\x82\xad\x5a\x89\x16\x5e\x58\x35\x1d\xcb\xab\x78\xcc\x1f\xc0\x2e"
                                 "\x26\x35\x3a\xd5\xf5\xfc\xbe\xf3\x88\x86\xd2\x3a\xe9\xc7\x27\x6d";
    CHECK(check(false, "bridge") == expected);
    CHECK(check(true, "bridge") == expected);
    CHECK(check(true, "different") != expected);
}

TEST_CASE("LAN game: local window layout and blank script lines do not prevent joining") {
    Temp temp;
    const auto base = temp.path / "Data";
    const auto mod = temp.path / "Mod";
    std::filesystem::create_directories(base / "UI");
    std::filesystem::create_directories(mod / "Scripts" / "Game");
    const auto script = mod / "Scripts" / "Game" / "Mission.script";
    const auto check = [&](const std::string& code) {
        std::ofstream(script, std::ios::binary) << code;
        vfs::Vfs vfs;
        auto data = vfs::DirectoryMount::open(base);
        auto overlay = vfs::DirectoryMount::open(mod);
        REQUIRE(data);
        REQUIRE(overlay);
        vfs.add_mount("base", std::move(*data));
        vfs.add_mount("mod", std::move(*overlay));
        auto game = net::lan_game(vfs, "Maps/Test");
        REQUIRE(game);
        return game->content;
    };
    const std::string original = "void run() {\n  log(\"two words\");\n}";
    const auto expected = check(original);
    std::ofstream(base / "UI" / "Desktop.xml") << "personal window positions";
    CHECK(check("void run() {\r\n\r\n  log(\"two words\");\r\n \t\r\n}") == expected);
    CHECK(check("void run() {\n  log(\"twowords\");\n}") != expected);
    CHECK(check("void run() {\n  stop();\n}") != expected);
    CHECK(check("\n__LINE__") != check("__LINE__"));
    CHECK(check("a\\\n\nb") != check("a\\\nb"));
    CHECK(check(std::string("a\0\nb", 4)) != check(std::string("a\0\n\nb", 5)));
    std::filesystem::create_directories(mod / "UI");
    std::ofstream(mod / "UI" / "Desktop.xml") << "mod asset";
    CHECK(check(original) != expected);
}

TEST_CASE("LAN game: bounded read-ahead preserves the serial digest and reports cancellable progress") {
    Temp temp;
    std::filesystem::create_directories(temp.path / "Save");
    std::ofstream(temp.path / "Save" / "ignored") << "ignored";
    for (int i = 0; i < 28; ++i)
        std::ofstream(temp.path / std::to_string(i)) << "file" << i;
    std::ofstream(temp.path / "large", std::ios::binary) << std::string(1048577, 'z');
    auto mount = vfs::DirectoryMount::open(temp.path);
    REQUIRE(mount);
    CHECK_FALSE((*mount)->read_limited("large", 1048576));
    vfs::Vfs vfs;
    vfs.add_mount("base", std::move(*mount));
    std::size_t next = 0;
    auto game = net::lan_game(vfs, "flat", [&](std::size_t done, std::size_t total) {
        CHECK(total == 29);
        CHECK(done == next);
        ++next;
        return true;
    });
    REQUIRE(game);
    CHECK(next == 30);
    // Independent SHA-256 over count, then sorted length-prefixed paths and contents.
    CHECK(game->content == "\x3b\xd2\x73\x49\xbe\x64\x73\x90\x41\x4b\x3d\x02\xea\xfe\x25\x2b"
                           "\x6d\x40\xf3\x71\x14\x6f\xb7\xe9\x98\xee\x1a\xd1\x77\xe4\x55\xf1");
    auto cancelled = net::lan_game(vfs, "flat", [](std::size_t done, std::size_t) { return done < 3; });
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
        REQUIRE((*guest)->join(address));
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
    REQUIRE(lobby.start());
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
    }
}
