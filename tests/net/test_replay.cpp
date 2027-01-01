// Replays (docs/studio-plan.md): recording a client's messages, the file and playing it back.

#include "oe/net/client.hpp"
#include "oe/net/protocol.hpp"
#include "oe/net/replay.hpp"
#include "oe/net/replication.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

using namespace oe;
using namespace oe::net;

namespace {

using Clock = std::chrono::steady_clock;

struct Fed final : Connection {
    bool send(Bytes) override { return true; }
    std::optional<Delivery> receive() override {
        if (queue.empty()) {
            return std::nullopt;
        }
        Delivery out = std::move(queue.front());
        queue.pop_front();
        return out;
    }
    std::size_t unread() const override { return 0; }
    bool open() const override { return true; }
    void close() override {}

    std::deque<Delivery> queue;
};

// A car driving along x; a house appears at tick 30.
SharedState state_at(std::uint64_t tick) {
    SharedState s;
    s.snapshot.tick = tick;
    s.snapshot.time = static_cast<double>(tick) * 0.05;
    sim::ObjectState car;
    car.id = sim::ObjectId{5};
    car.position = {static_cast<float>(tick) * 10.0f, 2, 3};
    car.flags = sim::kUpright;
    s.snapshot.objects = {car};
    if (tick >= 30) {
        WorldObject house;
        house.id = sim::ObjectId{12};
        house.kind = sim::ObjectKind::House;
        house.prototype = "mod:house.e4p";
        s.objects = std::make_shared<const ObjectList>(ObjectList{house});
    }
    return s;
}

// Runs a client fed `ticks` states at 20 a second through `recorder`.
void record(ReplayRecorder& recorder, std::uint64_t ticks) {
    auto fed = std::make_unique<Fed>();
    Fed* feed = fed.get();
    GameClient client(recorder.wrap(std::move(fed)), "test");
    const Clock::time_point t0 = Clock::now();
    const auto at = [&](std::uint64_t k) { return t0 + std::chrono::milliseconds(50 * k); };
    Welcome welcome;
    welcome.host = true;
    welcome.tick_rate = 20;
    welcome.map = "Maps/test.e4m";
    feed->queue.push_back({encode(ServerMessage{welcome}), t0});
    SharedState previous;
    const sim::Snapshot player;
    const sim::NavigatorState navigator;
    for (std::uint64_t k = 0; k < ticks; ++k) {
        SharedState next = state_at(k);
        if (next.objects->empty() == previous.objects->empty()) {
            next.objects = previous.objects;
        }
        State message;
        message.full = k == 0;
        write_shared(k == 0 ? nullptr : &previous, next, message.payload);
        write_player(k == 0 ? nullptr : &player, k == 0 ? nullptr : &navigator, player, navigator,
                     message.payload);
        feed->queue.push_back({encode(ServerMessage{std::move(message)}), at(k)});
        previous = std::move(next);
        REQUIRE(client.update(at(k)));
        recorder.frame(client);
        if (k == 40) {
            recorder.bookmark("here");
        }
    }
}

struct Playing {
    ReplayConnection* connection = nullptr;
    std::unique_ptr<GameClient> client;

    explicit Playing(const std::shared_ptr<const Replay>& replay) {
        auto owned = std::make_unique<ReplayConnection>(replay);
        connection = owned.get();
        client = std::make_unique<GameClient>(std::move(owned), "viewer");
    }
    // What the client holds at `time`, as bytes.
    Bytes at(double time) {
        connection->set_time(time);
        REQUIRE(client->update(connection->now()));
        const GameClient::View view = client->view();
        REQUIRE(view.newest);
        SharedState state;
        state.snapshot = *view.newest;
        state.objects = client->object_list();
        Bytes out;
        write_shared(nullptr, state, out);
        write_player(nullptr, nullptr, state.snapshot, client->navigator(), out);
        return out;
    }
};

ReplayMeta meta() {
    ReplayMeta m;
    m.mods = {{"BFERF", "abc"}};
    m.player = "Zoë";
    m.date = "2026-12-31";
    m.picture = {1, 2, 3};
    return m;
}

struct Folder {
    std::filesystem::path path;
    Folder() {
        std::random_device rd;
        path = std::filesystem::temp_directory_path() / ("oe_replay_test_" + std::to_string(rd()));
        std::filesystem::create_directories(path);
    }
    ~Folder() {
        std::error_code error;
        std::filesystem::remove_all(path, error);
    }
    std::string file() const {
        const auto name = (path / "game.oereplay").u8string();
        return std::string(name.begin(), name.end());
    }
};

Bytes file_bytes(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    const std::vector<char> chars{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    const auto* data = reinterpret_cast<const std::uint8_t*>(chars.data());
    return Bytes(data, data + chars.size());
}

} // namespace

TEST_CASE("net: a replay survives its file and plays back") {
    ReplayRecorder recorder({600, 1, std::size_t{1} << 24});
    recorder.start(ReplayRecorder::Mode::Ring);
    record(recorder, 100);
    const auto taken = recorder.take(meta());
    REQUIRE(taken);
    CHECK(taken->chunks.size() >= 4);

    const Folder folder;
    REQUIRE(write_replay(folder.file(), *taken));
    const auto info = read_replay_info(folder.file());
    REQUIRE(info);
    CHECK(info->protocol == kProtocolVersion);
    CHECK(info->map == "Maps/test.e4m");
    CHECK(info->player == "Zoë");
    CHECK(info->tick_rate == 20u);
    CHECK(info->picture == meta().picture);
    CHECK(info->length == doctest::Approx(4.95).epsilon(0.001));
    REQUIRE(info->mods.size() == 1u);
    CHECK(info->mods[0].fingerprint == "abc");
    REQUIRE(info->bookmarks.size() == 1u);
    CHECK(info->bookmarks[0].tick == 40u);
    CHECK(info->bookmarks[0].time == doctest::Approx(2.0));

    auto loaded = load_replay(folder.file());
    REQUIRE(loaded);
    Playing playing(std::make_shared<const Replay>(std::move(loaded).value()));
    playing.at(4.95);
    CHECK_FALSE(playing.client->host());
    CHECK(playing.client->view().newest->tick == 99u);
    CHECK(playing.client->objects().size() == 1u);
    CHECK(playing.connection->error().empty());
}

TEST_CASE("net: seeking a replay gives the same state as playing through") {
    ReplayRecorder recorder({600, 1, std::size_t{1} << 24});
    recorder.start(ReplayRecorder::Mode::Ring);
    record(recorder, 100);
    auto taken = recorder.take(meta());
    REQUIRE(taken);
    const auto replay = std::make_shared<const Replay>(std::move(taken).value());

    Playing through(replay);
    std::vector<Bytes> states;
    for (int k = 0; k < 99; ++k) {
        states.push_back(through.at(k * 0.05 + 0.01));
        CHECK(through.client->view().newest->tick == static_cast<std::uint64_t>(k));
    }
    Playing seeking(replay);
    for (const std::size_t k : {70u, 3u, 98u, 20u, 21u, 29u, 31u, 0u, 55u}) {
        CHECK(seeking.at(static_cast<double>(k) * 0.05 + 0.01) == states[k]);
    }
    CHECK(seeking.connection->seeks() > 0);
}

TEST_CASE("net: a replay with the exact clock shows the moment asked for") {
    ReplayRecorder recorder({600, 1, std::size_t{1} << 24});
    recorder.start(ReplayRecorder::Mode::Ring);
    record(recorder, 100);
    auto taken = recorder.take(meta());
    REQUIRE(taken);
    const auto replay = std::make_shared<const Replay>(std::move(taken).value());

    // 0.4 of the way from state k to the next.
    const auto check = [](Playing& playing, std::uint64_t k) {
        playing.at(static_cast<double>(k) * 0.05 + 0.02);
        const GameClient::View view = playing.client->view();
        CHECK(view.previous->tick == k);
        CHECK(view.latest->tick == k + 1);
        CHECK(view.newest->tick == k);
        CHECK(view.alpha == doctest::Approx(0.4).epsilon(0.001));
    };
    Playing through(replay);
    through.client->set_exact_clock(true);
    for (std::uint64_t k = 0; k < 99; ++k) {
        check(through, k);
        check(through, k); // time standing still
    }
    Playing seeking(replay);
    seeking.client->set_exact_clock(true);
    for (const std::uint64_t k : {70u, 3u, 98u, 19u, 20u, 0u, 55u}) {
        check(seeking, k);
    }
    for (Playing* playing : {&through, &seeking}) {
        playing->at(replay->info.length);
        CHECK(playing->client->view().latest->tick == 99u);
        CHECK(playing->client->view().alpha == 1.0f);
    }
    check(through, 11); // a jump back
    CHECK(through.client->objects().empty());
    check(through, 60);
    CHECK(through.client->objects().size() == 1u);

    // Another replay keeps the mode.
    auto again = std::make_unique<ReplayConnection>(replay);
    through.connection = again.get();
    through.client->reconnect(std::move(again), "viewer");
    check(through, 8);
}

TEST_CASE("net: the replay recorder keeps only the last seconds") {
    ReplayRecorder recorder({3, 1, std::size_t{1} << 24});
    recorder.start(ReplayRecorder::Mode::Ring);
    record(recorder, 200);
    CHECK(recorder.length() >= 3);
    CHECK(recorder.length() <= 4.2);
    const auto taken = recorder.take({});
    REQUIRE(taken);
    CHECK(taken->chunks.size() <= 5);
    CHECK(taken->chunks.front().first_tick > 100u);

    ReplayRecorder manual({3, 1, 100});
    manual.start(ReplayRecorder::Mode::Manual);
    record(manual, 100);
    CHECK(manual.full());
    CHECK(manual.mode() == ReplayRecorder::Mode::Off);
}

TEST_CASE("net: a damaged replay is refused without harm") {
    ReplayRecorder recorder({600, 1, std::size_t{1} << 24});
    recorder.start(ReplayRecorder::Mode::Ring);
    record(recorder, 50);
    const auto taken = recorder.take(meta());
    REQUIRE(taken);
    const Folder folder;
    REQUIRE(write_replay(folder.file(), *taken));
    const Bytes good = file_bytes(folder.path / "game.oereplay");
    REQUIRE(parse_replay(good));

    for (std::size_t n = 0; n < good.size(); ++n) {
        CHECK_FALSE(parse_replay(ByteView(good).first(n)));
    }
    Bytes damaged = good;
    for (std::size_t i = 0; i < good.size(); ++i) {
        damaged[i] ^= 0x5a;
        CHECK_FALSE(parse_replay(damaged));
        damaged[i] = good[i];
    }

    // A chunk that lies about its contents ends the playback.
    Replay hostile = *taken;
    hostile.chunks.front().data =
        std::make_shared<ReplayChunkData>(ReplayChunkData::Packed{Bytes{1, 2, 3, 4}, 64});
    Playing playing(std::make_shared<const Replay>(std::move(hostile)));
    CHECK_FALSE(playing.client->update(playing.connection->now()));
    CHECK_FALSE(playing.connection->error().empty());
}
