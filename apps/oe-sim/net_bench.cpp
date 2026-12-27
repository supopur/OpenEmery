#include "net_bench.hpp"

#include "oe/vfs/pack.hpp"
#include "oe/net/client.hpp"
#include "oe/server/server.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>

namespace oe::simtool {
namespace {

using namespace oe;
using Clock = std::chrono::steady_clock;

double ms_since(Clock::time_point t) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
}

struct Series {
    std::vector<double> values;
    void print(const char* what, const char* unit) {
        std::sort(values.begin(), values.end());
        double sum = 0;
        for (const double v : values) {
            sum += v;
        }
        const std::size_t n = values.size();
        std::printf("%-34s mean %9.3f  p99 %9.3f  max %9.3f %s\n", what, sum / static_cast<double>(n),
                    values[(n - 1) * 99 / 100], values.back(), unit);
    }
};

} // namespace

int net_bench(const std::vector<std::string>& folders, const std::string& map, int ticks) {
    vfs::Vfs vfs;
    for (std::size_t i = 0; i < folders.size(); ++i) {
        std::filesystem::path dir =
            std::filesystem::path(std::u8string(folders[i].begin(), folders[i].end()));
        if (i == 0 && std::filesystem::is_directory(dir / "Data")) {
            dir /= "Data";
        }
        auto mount = vfs::open_mount(dir);
        if (!mount) {
            std::fprintf(stderr, "%s\n", mount.error().message.c_str());
            return 1;
        }
        vfs.add_mount(i == 0 ? "base" : "mod" + std::to_string(i), std::move(*mount));
    }
    server::ServerOptions options;
    options.map = map;
    options.traffic = true;
    options.money = 100000;
    options.random_seed = 1; // the same work every run
    options.log = [](const std::string&) {};
    auto created = server::GameServer::create(vfs, std::move(options));
    if (!created) {
        std::fprintf(stderr, "%s\n", created.error().message.c_str());
        return 1;
    }
    server::GameServer& server = **created;
    auto [client_end, server_end] = net::make_local_connection();
    server.connect(std::move(server_end), true);
    net::GameClient client(std::move(client_end), "bench");

    auto begin = Clock::now();
    server.poll();
    const double join_server = ms_since(begin);
    begin = Clock::now();
    if (const auto joined = client.update(); !joined || !client.joined()) {
        std::fprintf(stderr, "the server did not answer\n");
        return 1;
    }
    std::printf("join: %llu bytes, server %.2f ms, client %.2f ms; %zu objects\n",
                static_cast<unsigned long long>(client.bytes_received()), join_server, ms_since(begin),
                client.objects().size());

    // Something to replicate: a squad at work and a few houses on fire.
    client.send(net::SpawnSquad{{0, 0, 0}, false, true, false, {}});
    int fires = 0;
    for (const net::Burnable& b : client.welcome().burnables) {
        if (fires < 5 && b.object && b.kind == sim::ObjectKind::House) {
            client.game_command(sim::cmd::Ignite{b.object, sim::kNoFire, 0});
            ++fires;
        }
    }

    // The first tick takes the requests above (it loads the squad's prototypes): apart.
    begin = Clock::now();
    server.step();
    std::printf("first tick, with those requests: %.2f ms\n", ms_since(begin));
    if (!client.update()) {
        return 1;
    }

    Series step, simulate, rest, take, bytes, encode_full;
    net::SharedState previous;
    Bytes scratch;
    Series delta;
    for (int i = 0; i < ticks; ++i) {
        const std::uint64_t before = client.bytes_received();
        previous = server.replicated();
        begin = Clock::now();
        server.step();
        const double total = ms_since(begin);
        begin = Clock::now();
        if (!client.update()) {
            return 1;
        }
        take.values.push_back(ms_since(begin));
        step.values.push_back(total);
        simulate.values.push_back(client.stats().total_ms);
        rest.values.push_back(total - client.stats().total_ms);
        bytes.values.push_back(static_cast<double>(client.bytes_received() - before));

        scratch.clear();
        begin = Clock::now();
        net::write_shared(&previous, server.replicated(), scratch);
        delta.values.push_back(ms_since(begin));
        scratch.clear();
        begin = Clock::now();
        net::write_shared(nullptr, server.replicated(), scratch);
        encode_full.values.push_back(ms_since(begin));
    }
    const auto view = client.view();
    std::printf("%d ticks, %zu moving objects, %zu fire emitters, a full state now %zu bytes\n", ticks,
                view.latest->objects.size(), view.latest->fire_emitters.size(), scratch.size());
    step.print("server step (tick + state)", "ms");
    simulate.print("  of it the simulation", "ms");
    rest.print("  of it snapshot, encode, send", "ms");
    delta.print("    of that the delta encoding", "ms");
    take.print("client update (decode, copy)", "ms");
    encode_full.print("full state encoding (per join)", "ms");
    bytes.print("sent to a client per tick", "bytes");
    return 0;
}

} // namespace oe::simtool
