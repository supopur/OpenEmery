// `oe-tool script-bench`: repeatable headless script performance benchmark and
// profiler harness for Base game, BFERF, and Kralovske Hradiste (KH).

#include "script_bench.hpp"

#include "oe/codec/legacy/collision.hpp"
#include "oe/codec/legacy/e4m.hpp"
#include "oe/codec/legacy/fire.hpp"
#include "oe/codec/legacy/prototype_source.hpp"
#include "oe/codec/legacy/terrain_types.hpp"
#include "oe/codec/legacy/ui.hpp"
#include "oe/codec/legacy/units.hpp"
#include "oe/codec/legacy/vehicle_sizes.hpp"
#include "oe/core/parallel.hpp"
#include "oe/model/compat.hpp"
#include "oe/script/legacy_api_table.hpp"
#include "oe/script/legacy_command_dispatch.hpp"
#include "oe/script/legacy_dispatch.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/server/compat.hpp"
#include "oe/server/map_source.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"
#include "oe/vfs/pack.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using oe::Bytes;
using oe::Vec3;
using oe::sim::operator+;
using oe::script::LegacyScriptHost;
using oe::script::ScriptMessage;
using oe::sim::ObjectId;
using oe::sim::ObjectKind;
using oe::sim::PlayerId;
using oe::sim::Simulation;

constexpr const char* kBenchUsage = R"(usage: oe-tool script-bench [options] <game dir> [<mod dir>...]

Runs repeatable headless script benchmarks for Base game, BFERF, and KH.
If no <mod dir> is passed, auto-discovers "BFERF v1.0.2" and "Kralovske Hradiste mod"
under <game dir>/../../mods (or $OE_MODS_DIR) when present.

Options:
  --only <filter>         run only scenarios whose name contains <filter> (case-insensitive: base, bferf, kh)
  --no-base               skip base game scenario
  --seed <N>              RNG seed (default: 1)
  --base-ticks <N>        base game ticks to run (default: 200)
  --bferf-ticks <N>       BFERF ticks after VCmdStartInit (default: 1800 = 90s)
  --kh-ticks <N>          KH headless freeplay ticks (default: 1000 = 50s)
  --bar-iters <N>         iterations per command_bar/check_target/choose_command bench (default: 20)
  --slow-ms <N>           LegacyScriptHost slow_call_ms threshold (default: 0 for per-call attribution)
  --no-timing             disable slow_call_log / ScriptTiming (measures without ApiTimer overhead)
  --engine                run the scripts on the script engine (compiling is timed separately)
  --native                compile the scripts to machine code first (needs Clang; timed separately)
  --profile-phase <name>  after setup, loop a KH phase for macOS `sample` profiling:
                          onload | loop | board | bar | ticks | load
  --profile-seconds <S>   duration of --profile-phase loop in seconds (default: 4.0)
  --help                  show this message
)";

struct BenchOptions {
    std::string only;
    bool no_base = false;
    std::uint32_t seed = 1;
    int base_ticks = 200;
    int bferf_ticks = 1800;
    int kh_ticks = 1000;
    int bar_iters = 20;
    std::uint32_t slow_ms = 0;
    bool no_timing = false;
    bool native = false;
    bool engine = false;
    std::string profile_phase;
    double profile_seconds = 4.0;
    std::vector<std::string> positional;
};

std::string lower_ascii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

double ms_since(Clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

double us_since(Clock::time_point t0) {
    return std::chrono::duration<double, std::micro>(Clock::now() - t0).count();
}

struct Stats {
    std::size_t count = 0;
    double sum = 0;
    double mean = 0;
    double min = 0;
    double p50 = 0;
    double p95 = 0;
    double p99 = 0;
    double max = 0;
};

Stats compute_stats(std::vector<double> values) {
    Stats s;
    if (values.empty()) return s;
    std::sort(values.begin(), values.end());
    s.count = values.size();
    s.sum = std::accumulate(values.begin(), values.end(), 0.0);
    s.mean = s.sum / static_cast<double>(s.count);
    s.min = values.front();
    s.max = values.back();
    auto pct = [&](double p) {
        const double idx = p * static_cast<double>(values.size() - 1);
        const auto lo = static_cast<std::size_t>(idx);
        const auto hi = std::min(lo + 1, values.size() - 1);
        const double frac = idx - static_cast<double>(lo);
        return values[lo] * (1.0 - frac) + values[hi] * frac;
    };
    s.p50 = pct(0.50);
    s.p95 = pct(0.95);
    s.p99 = pct(0.99);
    return s;
}

struct SlowCallRecord {
    int tick = 0;
    std::string file;
    std::string label;
    double ms = 0;
    std::string top_api;
};

struct MethodAgg {
    std::vector<double> times_ms;
    std::string file;
    std::string last_top_api;
};

struct TickTrace {
    int tick = 0;
    double tick_ms = 0;
    int gameloop_pass = -1;
    double gameloop_call_ms = -1;
    std::string gameloop_top_api;
    std::vector<double> reload_board_ms;
    std::vector<std::string> reload_board_top_api;
    std::vector<double> spawn_all_ms;
    std::vector<std::string> spawned_protos;
    std::vector<std::pair<std::string, double>> slow_calls;
};

bool parse_slow_line(std::string_view line, SlowCallRecord& out) {
    constexpr std::string_view kPrefix = "slow script ";
    if (!line.starts_with(kPrefix)) return false;
    std::string_view rest = line.substr(kPrefix.size());
    std::string_view head = rest;
    if (const std::size_t bar = rest.find(" | "); bar != std::string_view::npos) {
        head = rest.substr(0, bar);
        out.top_api = std::string(rest.substr(bar + 3));
    }
    if (!head.ends_with(" ms")) return false;
    head.remove_suffix(3);
    const std::size_t sp_num = head.rfind(' ');
    if (sp_num == std::string_view::npos) return false;
    const std::string num_str(head.substr(sp_num + 1));
    char* end = nullptr;
    out.ms = std::strtod(num_str.c_str(), &end);
    if (end == num_str.c_str()) return false;
    head = head.substr(0, sp_num);
    const std::size_t sp_lbl = head.rfind(' ');
    if (sp_lbl == std::string_view::npos) {
        out.label = std::string(head);
        out.file.clear();
    } else {
        out.file = std::string(head.substr(0, sp_lbl));
        out.label = std::string(head.substr(sp_lbl + 1));
    }
    return true;
}

bool has_command(const Simulation& sim, ObjectId id, std::string_view command) {
    const std::uint32_t slot = sim.world().slot(id);
    if (slot == oe::sim::World::kNoSlot) return false;
    const std::string want = lower_ascii(command);
    for (const auto& c : sim.world().commands(slot)) {
        if (lower_ascii(c.name) == want) return true;
    }
    return false;
}

struct Fingerprint {
    std::uint64_t value = 14695981039346656037ull;

    void bytes(const void* data, std::size_t size) {
        const auto* p = static_cast<const unsigned char*>(data);
        for (std::size_t i = 0; i < size; ++i) value = (value ^ p[i]) * 1099511628211ull;
    }
    void add(std::string_view text) {
        bytes(text.data(), text.size());
        bytes("", 1);
    }
    template <class T>
        requires std::is_trivially_copyable_v<T> && (!std::is_convertible_v<T, std::string_view>)
    void add(const T& v) {
        bytes(&v, sizeof(v));
    }
};

std::vector<std::string> mod_crew(const oe::vfs::Vfs& vfs) {
    std::vector<std::string> out;
    if (auto bytes = vfs.read("mod:Strings/Command_childs.xml")) {
        oe::model::StringTable table;
        if (oe::codec::legacy::read_string_table(*bytes, table)) {
            for (int n = 1; n < 200; ++n) {
                if (const std::string* p = table.find("Squad" + std::to_string(n)); p && !p->empty()) {
                    out.push_back(*p);
                }
            }
        }
    }
    return out;
}

void apply_default_transports(oe::model::UnitPrototype& unit,
                              const std::map<std::int32_t, std::int32_t>& places) {
    if (unit.person || unit.transports >= 0) return;
    if (const auto it = places.find(unit.type); it != places.end()) unit.transports = it->second;
}

struct BenchEnv {
    oe::vfs::Vfs vfs;
    std::optional<oe::model::TerrainTypes> terrain_types;
    std::optional<oe::model::FireMaterials> materials, base_materials;
    oe::model::Map map;
    std::unique_ptr<Simulation> sim;
    std::unique_ptr<LegacyScriptHost> host;

    double sim_setup_ms = 0;
    double host_create_ms = 0;
    double cmd_scripts_load_ms = 0;
    std::size_t cmd_script_files = 0;
    std::size_t cmd_script_failed = 0;
    std::size_t commands_registered = 0;

    bool has_fp_script = false;
    oe::script::ScriptId fp_script_id = 0;
    double fp_load_ms = 0;
    double fp_onload_ms = 0;

    int current_tick = 0;
    Fingerprint log_print;
    std::size_t log_lines = 0;
    // OE_BENCH_LOG=<file>: every line the scripts log, to find where two runs part.
    std::FILE* log_file = std::getenv("OE_BENCH_LOG") ? std::fopen(std::getenv("OE_BENCH_LOG"), "w") : nullptr;
    bool recording_ticks = false;
    TickTrace active_tick;
    std::vector<TickTrace> tick_traces;
    std::map<std::string, MethodAgg> method_aggs;
    std::size_t script_errors = 0;
    std::vector<std::string> sample_errors;

    ~BenchEnv() {
        if (host) host->set_simulation(nullptr);
    }

    bool init(const fs::path& base_data, const std::optional<fs::path>& mod_dir, const BenchOptions& opt,
              const std::vector<std::string>& extra_protos = {}) {
        auto base = oe::vfs::open_mount(base_data);
        if (!base) {
            std::fprintf(stderr, "error: cannot mount base %s: %s\n", base_data.string().c_str(),
                         base.error().message.c_str());
            return false;
        }
        vfs.add_mount("base", std::move(*base));
        if (mod_dir) {
            auto mod = oe::vfs::open_mount(*mod_dir);
            if (!mod) {
                std::fprintf(stderr, "error: cannot mount mod %s: %s\n", mod_dir->string().c_str(),
                             mod.error().message.c_str());
                return false;
            }
            vfs.add_mount("mod1", std::move(*mod));
        }

        const auto t_sim = Clock::now();
        const oe::codec::legacy::FileReader read = [this](const std::string& p) -> std::optional<Bytes> {
            auto r = vfs.read(p);
            return r ? std::optional<Bytes>(std::move(*r)) : std::nullopt;
        };

        auto loaded_map = oe::server::read_map(vfs, "mod:Maps/freeplay.e4m");
        if (!loaded_map) {
            std::fprintf(stderr, "error: cannot read mod:Maps/freeplay.e4m: %s\n",
                         loaded_map.error().message.c_str());
            return false;
        }
        map = std::move(*loaded_map);

        const oe::model::CompatRules compat = oe::server::load_compat(vfs, [](const std::string&) {});

        if (auto xml = vfs.read("Specs/terrain.xml")) {
            if (auto types = oe::codec::legacy::read_terrain_types(*xml)) {
                terrain_types = std::move(*types);
            }
        }

        oe::sim::SimSetup setup;
        setup.compat = compat;
        setup.terrain_types = terrain_types ? &*terrain_types : nullptr;
        setup.freeplay = true;
        setup.traffic = false;
        setup.async_planning = false;
        setup.seed = opt.seed;
        setup.person_traits = oe::codec::legacy::person_traits;
        setup.vehicle_sizes = oe::codec::legacy::vehicle_sizes(read, map);

        // Collision shapes for placed map objects (matches Session::create).
        struct ShapeItem {
            std::string key;
            const std::string* prototype;
            std::vector<oe::model::CollisionShape> collision;
        };
        std::vector<ShapeItem> shapes;
        std::unordered_map<std::string, std::size_t> shapes_of;
        for (const auto& obj : map.objects) {
            std::string key = lower_ascii(obj.prototype);
            if (key.empty()) continue;
            if (shapes_of.try_emplace(key, shapes.size()).second) {
                shapes.push_back({std::move(key), &obj.prototype, {}});
            }
        }
        oe::parallel_for(
            shapes.size(),
            [&](std::size_t i) {
                if (const auto doc = oe::codec::legacy::read_prototype_tree(read, *shapes[i].prototype)) {
                    shapes[i].collision = oe::codec::legacy::collision_shapes(*doc);
                }
            },
            8);
        for (auto& s : shapes) {
            setup.collision.emplace(std::move(s.key), std::move(s.collision));
        }

        std::unordered_map<std::string, std::pair<int, int>> seats;
        std::unordered_map<std::string, int> speeds;
        if (auto xml = vfs.read("Specs/vehicles.xml")) {
            if (auto parsed = oe::codec::legacy::read_vehicle_seats(*xml)) seats = std::move(*parsed);
            if (auto parsed = oe::codec::legacy::read_vehicle_speeds(*xml)) speeds = std::move(*parsed);
        }

        const auto catalog = oe::codec::legacy::load_unit_catalog(vfs.list(), read, nullptr, 0);
        std::vector<std::string> more = mod_crew(vfs);
        for (const auto& u : catalog.units) {
            if (!u.prototype.empty()) {
                more.push_back(u.prototype);
                if (u.vehicle && (u.space > 0 || u.load_space > 0)) {
                    seats.try_emplace(lower_ascii(u.prototype), std::max(0, u.space), u.load_space);
                }
            }
        }
        for (const std::string& p : extra_protos) {
            if (!p.empty()) more.push_back(p);
        }
        setup.units = oe::codec::legacy::unit_prototypes(read, map, seats, more, compat.rotor_animations);
        for (const auto& u : catalog.units) {
            if (!u.vehicle || u.prototype.empty() || u.speed <= 0) continue;
            if (auto it = setup.units.find(lower_ascii(u.prototype));
                it != setup.units.end() && it->second.speed <= 0) {
                it->second.speed = static_cast<float>(u.speed);
            }
        }
        for (const auto& [proto, spd] : speeds) {
            if (spd <= 0) continue;
            if (auto it = setup.units.find(proto); it != setup.units.end() && it->second.speed <= 0) {
                it->second.speed = static_cast<float>(spd);
            }
        }
        for (auto& [_, unit] : setup.units) {
            apply_default_transports(unit, compat.default_transports);
        }

        if (auto xml = vfs.read("base:Specs/materials.xml")) {
            if (auto m = oe::codec::legacy::read_fire_materials(*xml)) base_materials = std::move(m->materials);
        }
        if (auto xml = vfs.read("Specs/materials.xml")) {
            if (auto m = oe::codec::legacy::read_fire_materials(*xml)) materials = std::move(m->materials);
        }
        setup.fire.materials = materials ? &*materials : nullptr;
        setup.fire.base_materials = base_materials ? &*base_materials : nullptr;
        setup.fire.prototypes = oe::codec::legacy::fire_prototypes(read, map);
        setup.initial_fires = oe::codec::legacy::initial_fires(map, setup.fire.prototypes);
        setup.fire.map_fires = oe::codec::legacy::map_fire_objects(map);

        setup.load_prototype = [this, seats, places = compat.default_transports,
                                rotor = compat.rotor_animations](const std::string& path) {
            auto made = oe::codec::legacy::prototype_data(
                [this](const std::string& p) -> std::optional<Bytes> {
                    auto data = vfs.read(p);
                    return data ? std::optional<Bytes>(std::move(*data)) : std::nullopt;
                },
                path, seats, rotor);
            if (made.unit) apply_default_transports(*made.unit, places);
            return made;
        };

        oe::script::seed_script_random(opt.seed);
        auto strings =
            std::make_shared<oe::model::StringTable>(oe::codec::legacy::load_string_tables(read, "us", nullptr));
        std::unordered_map<std::string, const std::string*> folded_strings;
        folded_strings.reserve(strings->entries.size());
        for (const auto& [k, v] : strings->entries) {
            const auto [it, unique] = folded_strings.emplace(lower_ascii(k), &v);
            if (!unique) it->second = nullptr;
        }

        sim = std::make_unique<Simulation>(map, setup);
        sim_setup_ms = ms_since(t_sim);

        const auto t_host = Clock::now();
        LegacyScriptHost::Options host_opt;
        host_opt.call_time_limit_ms = 5000;
        host_opt.slow_call_ms = opt.slow_ms;
        host_opt.on_message = [this](const ScriptMessage& m) {
            log_print.add(m.text);
            ++log_lines;
            if (log_file != nullptr) std::fprintf(log_file, "%d %s\n", current_tick, m.text.c_str());
            if (m.severity == ScriptMessage::Severity::Error) {
                ++script_errors;
                if (sample_errors.size() < 5) {
                    sample_errors.push_back(m.file + ":" + std::to_string(m.line) + ": " + m.text);
                }
            } else if (recording_ticks && m.severity == ScriptMessage::Severity::Log) {
                int pass = -1;
                if (std::sscanf(m.text.c_str(), "GameLoop : %d seconds", &pass) == 1) {
                    active_tick.gameloop_pass = pass;
                } else if (m.text.starts_with(" ~~ Spawning ")) {
                    active_tick.spawned_protos.push_back(m.text.substr(13));
                }
            }
        };
        if (!opt.no_timing) {
            host_opt.slow_call_log = [this](const std::string& line) {
                if (!recording_ticks) return;
                SlowCallRecord rec;
                if (!parse_slow_line(line, rec)) return;
                rec.tick = current_tick;
                auto& agg = method_aggs[rec.label];
                if (agg.file.empty()) agg.file = rec.file;
                agg.times_ms.push_back(rec.ms);
                if (!rec.top_api.empty()) agg.last_top_api = rec.top_api;

                if (rec.label == "TenSecondGameLoop::PushActions") {
                    active_tick.gameloop_call_ms = rec.ms;
                    active_tick.gameloop_top_api = rec.top_api;
                } else if (rec.label == "ReloadBoard::PushActions") {
                    active_tick.reload_board_ms.push_back(rec.ms);
                    active_tick.reload_board_top_api.push_back(rec.top_api);
                } else if (rec.label == "SpawnAll::PushActions") {
                    active_tick.spawn_all_ms.push_back(rec.ms);
                }
                if (rec.ms >= 0.5) {
                    active_tick.slow_calls.emplace_back(rec.label, rec.ms);
                }
            };
        }

        host_opt.native_compile = opt.native;
        host_opt.engine = opt.engine;
        host_opt.native_log = [](const std::string& line) { std::printf("  native: %s\n", line.c_str()); };

        auto created = LegacyScriptHost::create(vfs, std::move(host_opt));
        if (!created) {
            std::fprintf(stderr, "error: LegacyScriptHost::create: %s\n", created.error().message.c_str());
            return false;
        }
        host = std::move(*created);
        host->set_game_string([strings, folded = std::move(folded_strings)](std::string_view key)
                                  -> std::optional<std::string> {
            if (const std::string* s = strings->find(key)) return *s;
            const auto it = folded.find(lower_ascii(key));
            if (it != folded.end() && it->second) return *it->second;
            return std::nullopt;
        });
        host_create_ms = ms_since(t_host);

        // Load all command scripts in deterministic sorted order.
        std::vector<std::string> cmd_paths;
        for (const auto& path : vfs.list()) {
            const std::string f = lower_ascii(path);
            if (f.starts_with("scripts/game/command/") && f.ends_with(".script")) {
                cmd_paths.push_back(path);
            }
        }
        std::sort(cmd_paths.begin(), cmd_paths.end());

        const auto t_cmd = Clock::now();
        for (const auto& path : cmd_paths) {
            ++cmd_script_files;
            if (!host->load(path)) ++cmd_script_failed;
        }
        cmd_scripts_load_ms = ms_since(t_cmd);
        commands_registered = host->commands().size();

        host->set_simulation(sim.get());

        // Reset error count from command-script loading noise (matching FreePlay harness).
        script_errors = 0;
        sample_errors.clear();
        std::fill_n(oe::legacy_api::g_call_counts, oe::legacy_api::kFunctionCount, 0);

        constexpr std::string_view kFpPath = "Scripts/Game/Mission/fp_freeplay.script";
        if (vfs.exists(kFpPath)) {
            has_fp_script = true;
            const auto t_fp_load = Clock::now();
            auto id = host->load(kFpPath);
            fp_load_ms = ms_since(t_fp_load);
            if (!id) {
                std::fprintf(stderr, "error: failed to load %s: %s\n", std::string(kFpPath).c_str(),
                             id.error().message.c_str());
                return false;
            }
            fp_script_id = *id;
            compile_native(opt.native || opt.engine);
            const auto t_onload = Clock::now();
            auto started = host->run_on_load(fp_script_id);
            fp_onload_ms = ms_since(t_onload);
            if (!started) {
                std::fprintf(stderr, "error: OnLoad failed: %s\n", started.error().message.c_str());
                return false;
            }
        } else {
            compile_native(opt.native || opt.engine);
        }
        return true;
    }

    void compile_native(bool wanted) {
        if (!wanted) return;
        const auto t_native = Clock::now();
        host->compile_native();
        const auto s = host->native_stats();
        std::printf("  Native compile: %.2f ms  (%zu of %zu functions native, %zu cached, %zu built, %zu failed)\n",
                    ms_since(t_native), s.functions_native, s.functions_total, s.cache_hits, s.cache_misses,
                    s.libraries_failed);
        std::printf("  Script engine: %.2f ms  (%zu of %zu functions)\n", s.engine_ms, s.functions_engine,
                    s.functions_seen);
    }

    // What the scripts did to the world and what they logged: the same for two runs that differ
    // only in how the scripts are executed (--native).
    void print_fingerprint() const {
        Fingerprint f;
        const auto& world = sim->world();
        for (std::uint32_t s = 0; s < world.size(); ++s) {
            f.add(world.id(s));
            f.add(world.kind(s));
            f.add(world.position(s));
            f.add(world.rotation(s));
            f.add(world.flags(s));
            f.add(world.user_data(s));
            f.add(world.owner(s));
            f.add(world.name(s));
            f.add(world.prototype(s));
            f.add(world.model(s));
            for (const auto& c : world.commands(s)) {
                f.add(c.name);
                f.add(c.enabled);
            }
            if (log_file != nullptr) {
                const auto at = world.position(s);
                std::string commands;
                for (const auto& c : world.commands(s)) commands += (c.enabled ? " " : " -") + c.name;
                std::fprintf(log_file, "%d object %u '%s' %s flags=%x data=%d owner=%d at %.4f %.4f %.4f:%s\n",
                             current_tick, static_cast<unsigned>(world.id(s).value), world.name(s).c_str(),
                             world.prototype(s).c_str(), world.flags(s), world.user_data(s),
                             static_cast<int>(world.owner(s).value), at.x, at.y, at.z, commands.c_str());
            }
        }
        std::printf("  Fingerprint at tick %d: world %016llx, script log %016llx (%zu lines)\n", current_tick,
                    static_cast<unsigned long long>(f.value), static_cast<unsigned long long>(log_print.value),
                    log_lines);
    }

    void run_ticks(int n, bool record) {
        recording_ticks = record;
        if (record) tick_traces.reserve(tick_traces.size() + static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) {
            ++current_tick;
            active_tick = TickTrace{};
            active_tick.tick = current_tick;
            const auto t0 = Clock::now();
            sim->tick();
            active_tick.tick_ms = ms_since(t0);
            if (record) tick_traces.push_back(std::move(active_tick));
            if (record && current_tick % 200 == 0) print_fingerprint();
        }
        recording_ticks = false;
        print_fingerprint();
    }
};

struct MicroBenchResult {
    Stats us;
    std::size_t last_count = 0;
    std::string detail;
};

template <class Fn>
MicroBenchResult run_microbench(int iters, Fn&& fn) {
    // 2 warmup iterations
    for (int i = 0; i < 2; ++i) (void)fn();
    std::vector<double> samples;
    samples.reserve(static_cast<std::size_t>(iters));
    std::size_t count = 0;
    for (int i = 0; i < iters; ++i) {
        const auto t0 = Clock::now();
        count = fn();
        samples.push_back(us_since(t0));
    }
    return {compute_stats(std::move(samples)), count, {}};
}

void print_micro(const char* label, const MicroBenchResult& r, const char* unit_note = "") {
    std::printf("  %-40s median %7.1f us (%.3f ms)  mean %7.1f us  min %7.1f  max %7.1f  [%zu%s]\n",
                label, r.us.p50, r.us.p50 / 1000.0, r.us.mean, r.us.min, r.us.max, r.last_count, unit_note);
}

void print_top_methods(const std::map<std::string, MethodAgg>& aggs, std::size_t limit) {
    if (aggs.empty()) return;
    struct Row {
        std::string name;
        std::size_t calls;
        Stats ms;
        std::string top_api;
    };
    std::vector<Row> rows;
    rows.reserve(aggs.size());
    for (const auto& [name, agg] : aggs) {
        rows.push_back({name, agg.times_ms.size(), compute_stats(agg.times_ms), agg.last_top_api});
    }
    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.ms.sum > b.ms.sum; });
    std::printf("  Top script methods (by total call.Execute time):\n");
    std::printf("    %-38s %6s %9s %8s %8s %8s  %s\n", "method", "calls", "total ms", "p50 ms", "p99 ms", "max ms",
                "sample top APIs");
    for (std::size_t i = 0; i < rows.size() && i < limit; ++i) {
        const auto& r = rows[i];
        std::printf("    %-38s %6zu %9.2f %8.2f %8.2f %8.2f  %s\n", r.name.c_str(), r.calls, r.ms.sum, r.ms.p50,
                    r.ms.p99, r.ms.max, r.top_api.c_str());
    }
}

void print_tick_summary(const char* title, const std::vector<TickTrace>& traces) {
    std::vector<double> ms;
    ms.reserve(traces.size());
    std::size_t gt1 = 0, gt5 = 0, gt16 = 0, gt50 = 0;
    for (const auto& t : traces) {
        ms.push_back(t.tick_ms);
        if (t.tick_ms >= 1.0) ++gt1;
        if (t.tick_ms >= 5.0) ++gt5;
        if (t.tick_ms >= 16.67) ++gt16;
        if (t.tick_ms >= 50.0) ++gt50;
    }
    const Stats s = compute_stats(std::move(ms));
    std::printf("  %s (%zu ticks): total %.1f ms | median %.3f ms (%.0f us) | mean %.3f ms | p95 %.3f ms | p99 %.3f ms | max %.3f ms\n",
                title, s.count, s.sum, s.p50, s.p50 * 1000.0, s.mean, s.p95, s.p99, s.max);
    std::printf("    ticks >=1ms: %zu, >=5ms: %zu, >=16.67ms: %zu, >=50ms: %zu\n", gt1, gt5, gt16, gt50);
    std::vector<const TickTrace*> top;
    top.reserve(traces.size());
    for (const auto& t : traces) top.push_back(&t);
    const std::size_t kShow = std::min<std::size_t>(5, top.size());
    std::partial_sort(top.begin(), top.begin() + static_cast<std::ptrdiff_t>(kShow), top.end(),
                      [](const TickTrace* a, const TickTrace* b) { return a->tick_ms > b->tick_ms; });
    std::printf("    top %zu slowest ticks:", kShow);
    for (std::size_t i = 0; i < kShow; ++i) {
        std::printf(" #%d=%.2fms", top[i]->tick, top[i]->tick_ms);
        if (!top[i]->slow_calls.empty()) {
            std::printf("(%s=%.2fms", top[i]->slow_calls[0].first.c_str(), top[i]->slow_calls[0].second);
            if (top[i]->slow_calls.size() > 1) std::printf("+%zu", top[i]->slow_calls.size() - 1);
            std::printf(")");
        }
    }
    std::printf("\n");
}

void print_top_api_calls(std::size_t limit) {
    std::vector<std::pair<std::uint64_t, std::size_t>> ranked;
    for (std::size_t i = 0; i < oe::legacy_api::kFunctionCount; ++i) {
        if (oe::legacy_api::g_call_counts[i] > 0) {
            ranked.emplace_back(oe::legacy_api::g_call_counts[i], i);
        }
    }
    std::sort(ranked.rbegin(), ranked.rend());
    std::uint64_t total_calls = 0;
    for (const auto& [c, _] : ranked) total_calls += c;
    std::printf("  Legacy API calls total: %llu across %zu distinct functions (top %zu):\n",
                static_cast<unsigned long long>(total_calls), ranked.size(), std::min(limit, ranked.size()));
    for (std::size_t i = 0; i < ranked.size() && i < limit; ++i) {
        const auto& [cnt, id] = ranked[i];
        const auto& fn = oe::legacy_api::kFunctions[id];
        std::string full = fn.scope[0] ? (std::string(fn.scope) + "::" + fn.name) : std::string(fn.name);
        std::printf("    %8llu  %-42s%s\n", static_cast<unsigned long long>(cnt), full.c_str(),
                    fn.implemented ? "" : " [stub]");
    }
}

void print_load_header(const char* name, const BenchEnv& env) {
    std::printf("\n====================================================================\n");
    std::printf("SCENARIO: %s\n", name);
    std::printf("====================================================================\n");
    std::printf("  Sim setup (map+protos+nav):   %8.2f ms\n", env.sim_setup_ms);
    std::printf("  Host create (CINT init):      %8.2f ms\n", env.host_create_ms);
    std::printf("  Command scripts load:         %8.2f ms  (%zu files, %zu failed, %zu commands)\n",
                env.cmd_scripts_load_ms, env.cmd_script_files, env.cmd_script_failed, env.commands_registered);
    if (env.has_fp_script) {
        std::printf("  fp_freeplay.script load:      %8.2f ms\n", env.fp_load_ms);
        std::printf("  fp_freeplay.script OnLoad():  %8.2f ms\n", env.fp_onload_ms);
        std::printf("  Total script startup:         %8.2f ms  (cmd load + fp load + OnLoad)\n",
                    env.cmd_scripts_load_ms + env.fp_load_ms + env.fp_onload_ms);
    } else {
        std::printf("  fp_freeplay.script:           (none)\n");
    }
}

// ------------------------------------------------------------------ Base game

int run_base(const fs::path& base_data, const BenchOptions& opt) {
    constexpr const char* kFf = "mod:Prototypes/Persons/Fire Department/firefighternorm.e4p";
    constexpr const char* kTlf = "mod:Prototypes/Vehicles/Fire Department/tlf.e4p";

    BenchEnv env;
    if (!env.init(base_data, std::nullopt, opt, {kFf, kTlf})) return 1;
    print_load_header("Base game (Maps/freeplay.e4m)", env);

    auto& sim = *env.sim;
    auto& host = *env.host;
    const auto bounds = oe::server::playable_bounds(env.map);
    const Vec3 centre{(bounds[0] + bounds[2]) * 0.5f, (bounds[1] + bounds[3]) * 0.5f, 0};

    const ObjectId tlf = sim.world().next_id();
    sim.execute(oe::sim::cmd::Spawn{ObjectKind::Vehicle, kTlf, "bench_tlf", centre, 0, PlayerId{1}});
    const ObjectId ff = sim.world().next_id();
    sim.execute(oe::sim::cmd::Spawn{ObjectKind::Person, kFf, "bench_ff",
                                    {centre.x + 300.f, centre.y, centre.z}, 0, PlayerId{1}});
    env.run_ticks(opt.base_ticks, true);
    print_tick_summary("Headless freeplay ticks", env.tick_traces);

    const Vec3 ground_pt = sim.world().position(sim.world().slot(ff)) + Vec3{400, 0, 0};
    const Vec3 tlf_pos = sim.world().position(sim.world().slot(tlf));
    const ObjectId ff_sel[] = {ff};
    const ObjectId tlf_sel[] = {tlf};

    std::printf("  UI dispatch (%d iters after 2 warmups):\n", opt.bar_iters);
    print_micro("command_bar (firefighter)",
                run_microbench(opt.bar_iters, [&] { return oe::script::command_bar(host, sim, ff_sel).size(); }),
                " buttons");
    print_micro("command_bar (TLF vehicle)",
                run_microbench(opt.bar_iters, [&] { return oe::script::command_bar(host, sim, tlf_sel).size(); }),
                " buttons");
    print_micro("check_target (ff MoveTo ground)",
                run_microbench(opt.bar_iters, [&] {
                    return oe::script::check_target(host, sim, "MoveTo", ff, oe::sim::kNoObject, ground_pt).valid ? 1u
                                                                                                                  : 0u;
                }),
                " valid");
    print_micro("check_target (ff EnterCar TLF)",
                run_microbench(opt.bar_iters, [&] {
                    return oe::script::check_target(host, sim, "EnterCar", ff, tlf, tlf_pos).valid ? 1u : 0u;
                }),
                " valid");
    print_micro("choose_command (ff hover ground)",
                run_microbench(opt.bar_iters, [&] {
                    return oe::script::choose_command(host, sim, ff_sel, oe::sim::kNoObject, ground_pt).command.empty()
                               ? 0u
                               : 1u;
                }),
                " matched");
    print_micro("choose_command (ff hover TLF)",
                run_microbench(opt.bar_iters, [&] {
                    return oe::script::choose_command(host, sim, ff_sel, tlf, tlf_pos).command.empty() ? 0u : 1u;
                }),
                " matched");
    print_top_api_calls(10);
    std::printf("  Script errors: %zu\n", env.script_errors);
    return 0;
}

// ------------------------------------------------------------------ BFERF

int run_bferf(const fs::path& base_data, const fs::path& mod_dir, const BenchOptions& opt) {
    constexpr const char* kFfm = "mod:Prototypes/Persons/__ Bieberfelde/FFM.e4p";
    constexpr const char* kDesk = "mod:Prototypes/Vehicles/__Leitstand/BFE_ALL.e4p";

    BenchEnv env;
    if (!env.init(base_data, mod_dir, opt, {kFfm, kDesk})) return 1;
    print_load_header("BFERF (BFERF v1.0.2)", env);

    auto& sim = *env.sim;
    auto& host = *env.host;

    const ObjectId desk = sim.world().next_id();
    sim.execute(oe::sim::cmd::Spawn{ObjectKind::Vehicle, kDesk, "BFE_ALL", {0, 0, 0}, 0, PlayerId{1}});
    env.run_ticks(20, false); // 1s settle
    const Vec3 desk_pos = sim.world().position(sim.world().slot(desk));

    const auto t_init = Clock::now();
    const auto init_run = oe::script::run_command(host, sim, "VCmdStartInit", desk, desk, desk_pos);
    const double init_ms = ms_since(t_init);
    std::printf("  VCmdStartInit::PushActions:   %8.2f ms  (ran=%s%s)\n", init_ms, init_run.ran ? "yes" : "no",
                init_run.refused.empty() ? "" : (std::string(", refused=") + std::string(init_run.refused)).c_str());

    env.run_ticks(opt.bferf_ticks, true);
    print_tick_summary("Headless freeplay ticks after VCmdStartInit", env.tick_traces);

    // Count spawned vehicles with VCmdEinsteigen.
    std::size_t vehicles_ready = 0;
    ObjectId sample_vehicle = oe::sim::kNoObject;
    std::string sample_vehicle_name;
    const auto& world = sim.world();
    for (std::uint32_t s = 0; s < world.size(); ++s) {
        if (world.kind(s) != ObjectKind::Vehicle) continue;
        const ObjectId id = world.id(s);
        if (!has_command(sim, id, "VCmdEinsteigen")) continue;
        ++vehicles_ready;
        if (!sample_vehicle || world.name(s) == "01_46_01") {
            sample_vehicle = id;
            sample_vehicle_name = std::string(world.name(s));
        }
    }
    std::printf("  Vehicles with VCmdEinsteigen: %zu (sample: %s)\n", vehicles_ready,
                sample_vehicle_name.empty() ? "none" : sample_vehicle_name.c_str());

    print_top_methods(env.method_aggs, 12);

    // UI dispatch benchmarks
    std::printf("  UI dispatch (%d iters after 2 warmups):\n", opt.bar_iters);
    if (sample_vehicle) {
        const Vec3 vpos = world.position(world.slot(sample_vehicle));
        const ObjectId ff = sim.world().next_id();
        sim.execute(oe::sim::cmd::Spawn{ObjectKind::Person, kFfm, "bench_ff",
                                        {vpos.x + 350.f, vpos.y - 250.f, vpos.z}, 0, PlayerId{1}});
        env.run_ticks(2, false);
        const Vec3 ff_pos = world.position(world.slot(ff));
        const Vec3 ground_pt = ff_pos + Vec3{400, 0, 0};
        const ObjectId ff_sel[] = {ff};
        const ObjectId veh_sel[] = {sample_vehicle};

        print_micro("command_bar (BFERF firefighter)",
                    run_microbench(opt.bar_iters, [&] { return oe::script::command_bar(host, sim, ff_sel).size(); }),
                    " buttons");
        print_micro("command_bar (BFERF vehicle)",
                    run_microbench(opt.bar_iters, [&] { return oe::script::command_bar(host, sim, veh_sel).size(); }),
                    " buttons");
        print_micro("check_target (ff MoveTo ground)",
                    run_microbench(opt.bar_iters, [&] {
                        return oe::script::check_target(host, sim, "MoveTo", ff, oe::sim::kNoObject, ground_pt).valid
                                   ? 1u
                                   : 0u;
                    }),
                    " valid");
        print_micro("choose_command (ff hover ground)",
                    run_microbench(opt.bar_iters, [&] {
                        return oe::script::choose_command(host, sim, ff_sel, oe::sim::kNoObject, ground_pt)
                                       .command.empty()
                                   ? 0u
                                   : 1u;
                    }),
                    " matched");
        print_micro("choose_command (ff hover vehicle)",
                    run_microbench(opt.bar_iters, [&] {
                        return oe::script::choose_command(host, sim, ff_sel, sample_vehicle, vpos).command.empty() ? 0u
                                                                                                                   : 1u;
                    }),
                    " matched");
    }
    for (int g = 1; g <= 5; ++g) {
        if (sim.group(g).empty()) continue;
        const ObjectId gd = sim.group(g).front();
        const ObjectId sel[] = {gd};
        char lbl[64];
        std::snprintf(lbl, sizeof lbl, "command_bar (group(%d) desk)", g);
        print_micro(lbl, run_microbench(opt.bar_iters, [&] { return oe::script::command_bar(host, sim, sel).size(); }),
                    " buttons");
    }
    print_top_api_calls(10);
    std::printf("  Script errors: %zu\n", env.script_errors);
    return 0;
}

// ------------------------------------------------------------------ KH

void run_kh_profile_loop(BenchEnv& env, const BenchOptions& opt, ObjectId ff, ObjectId veh) {
    auto& sim = *env.sim;
    auto& host = *env.host;
    const std::string phase = lower_ascii(opt.profile_phase);
    const double target_s = opt.profile_seconds;

#if !defined(_WIN32)
    const int pid = static_cast<int>(::getpid());
#else
    const int pid = 0;
#endif
    std::fprintf(stderr, "PROFILE_BEGIN pid=%d phase=%s seconds=%.1f\n", pid, phase.c_str(), target_s);
    std::fflush(stderr);

    const auto t_start = Clock::now();
    std::size_t iters = 0;

    if (phase == "onload") {
        while (ms_since(t_start) < target_s * 1000.0) {
            (void)host.run_on_load(env.fp_script_id);
            ++iters;
        }
    } else if (phase == "board") {
        const auto* cmd = host.find_command("ReloadBoard");
        ObjectId caller = sim.world().find_by_name("FOXA5");
        if (!caller && !sim.group(1).empty()) caller = sim.group(1).front();
        if (cmd && caller) {
            while (ms_since(t_start) < target_s * 1000.0) {
                const oe::script::Value args[] = {oe::script::game_object_ref(caller),
                                                  oe::script::game_object_ref(caller), std::int64_t{0}};
                (void)host.call_method(cmd->script, cmd->name, "PushActions", args);
                ++iters;
            }
        }
    } else if (phase == "loop") {
        // Call TenSecondGameLoop::PushActions directly in a loop, clearing queued actions on FOXA5
        // so every 10th call runs the full 6x93 station/vehicle sweep cleanly without queue growth.
        const auto* cmd = host.find_command("TenSecondGameLoop");
        const ObjectId caller = sim.world().find_by_name("FOXA5");
        if (cmd && caller) {
            while (ms_since(t_start) < target_s * 1000.0) {
                const oe::script::Value args[] = {oe::script::game_object_ref(caller),
                                                  oe::script::game_object_ref(caller), std::int64_t{0}};
                (void)host.call_method(cmd->script, cmd->name, "PushActions", args);
                sim.execute(oe::sim::cmd::ClearActions{caller});
                ++iters;
            }
        }
    } else if (phase == "bar") {
        std::vector<ObjectId> targets;
        if (ff) targets.push_back(ff);
        if (veh) targets.push_back(veh);
        for (int g = 1; g <= 5; ++g) {
            if (!sim.group(g).empty()) targets.push_back(sim.group(g).front());
        }
        while (ms_since(t_start) < target_s * 1000.0) {
            for (const ObjectId u : targets) {
                const ObjectId sel[] = {u};
                (void)oe::script::command_bar(host, sim, sel);
            }
            ++iters;
        }
    } else if (phase == "ticks") {
        while (ms_since(t_start) < target_s * 1000.0) {
            sim.tick();
            ++iters;
        }
    }

    std::fprintf(stderr, "PROFILE_END phase=%s iters=%zu elapsed_ms=%.1f\n", phase.c_str(), iters,
                 ms_since(t_start));
    std::fflush(stderr);
}

int run_kh(const fs::path& base_data, const fs::path& mod_dir, const BenchOptions& opt) {
    constexpr const char* kFfm = "mod:Prototypes/Persons/__ Bieberfelde/FFM.e4p";

    BenchEnv env;
    if (!env.init(base_data, mod_dir, opt, {kFfm})) return 1;
    print_load_header("KH (Kralovske Hradiste mod)", env);

    // Special early profile phase for OnLoad before advancing ticks.
    if (lower_ascii(opt.profile_phase) == "onload") {
        run_kh_profile_loop(env, opt, oe::sim::kNoObject, oe::sim::kNoObject);
        return 0;
    }

    auto& sim = *env.sim;
    auto& host = *env.host;

    env.run_ticks(opt.kh_ticks, true);
    print_tick_summary("Headless freeplay ticks", env.tick_traces);

    // Isolate TenSecondGameLoop passes (10, 20, 30, 5/60s scan, and normal 1s passes).
    std::vector<double> loop_10s_tick_ms, loop_10s_call_ms;
    std::vector<double> loop_1s_tick_ms, loop_1s_call_ms;
    std::vector<const TickTrace*> notable_loop_passes;

    // Isolate ReloadBoard and SpawnAll ticks.
    struct BoardSample {
        int tick;
        double tick_ms;
        double call_ms;
        std::string top_api;
    };
    std::vector<BoardSample> board_samples;

    struct SpawnSample {
        int tick;
        double tick_ms;
        double call_ms;
        std::string proto;
    };
    std::vector<SpawnSample> spawn_samples;

    for (const auto& t : env.tick_traces) {
        if (t.gameloop_pass > 0) {
            if (t.gameloop_pass % 10 == 0) {
                loop_10s_tick_ms.push_back(t.tick_ms);
                if (t.gameloop_call_ms >= 0) loop_10s_call_ms.push_back(t.gameloop_call_ms);
                notable_loop_passes.push_back(&t);
            } else if (t.gameloop_pass == 1 || t.gameloop_pass % 60 == 5) {
                notable_loop_passes.push_back(&t);
            } else {
                loop_1s_tick_ms.push_back(t.tick_ms);
                if (t.gameloop_call_ms >= 0) loop_1s_call_ms.push_back(t.gameloop_call_ms);
            }
        }
        for (std::size_t i = 0; i < t.reload_board_ms.size(); ++i) {
            board_samples.push_back({t.tick, t.tick_ms, t.reload_board_ms[i], t.reload_board_top_api[i]});
        }
        if (!t.spawn_all_ms.empty() || !t.spawned_protos.empty()) {
            double sum_call = 0;
            for (double v : t.spawn_all_ms) sum_call += v;
            std::string proto;
            for (std::size_t i = 0; i < t.spawned_protos.size(); ++i) {
                if (i > 0) proto += ", ";
                proto += t.spawned_protos[i];
            }
            spawn_samples.push_back({t.tick, t.tick_ms, t.spawn_all_ms.empty() ? -1.0 : sum_call, std::move(proto)});
        }
    }

    std::printf("\n  Isolated TenSecondGameLoop passes:\n");
    for (const TickTrace* t : notable_loop_passes) {
        const char* kind = (t->gameloop_pass == 1)          ? "pass 1 (board)"
                           : (t->gameloop_pass % 10 == 0)   ? "10s sweep"
                                                            : "60s world scan";
        if (t->gameloop_call_ms >= 0) {
            std::printf("    pass %2d (%-14s) tick %4d: tick %7.2f ms | call %7.2f ms | %s\n", t->gameloop_pass, kind,
                        t->tick, t->tick_ms, t->gameloop_call_ms, t->gameloop_top_api.c_str());
        } else {
            std::printf("    pass %2d (%-14s) tick %4d: tick %7.2f ms\n", t->gameloop_pass, kind, t->tick,
                        t->tick_ms);
        }
    }
    if (!loop_10s_tick_ms.empty()) {
        const Stats st = compute_stats(loop_10s_tick_ms);
        const Stats sc = compute_stats(loop_10s_call_ms);
        if (sc.count > 0) {
            std::printf("    10s passes (%zu):   tick median %.2f ms (max %.2f) | call median %.2f ms (mean %.2f, max %.2f)\n",
                        st.count, st.p50, st.max, sc.p50, sc.mean, sc.max);
        } else {
            std::printf("    10s passes (%zu):   tick median %.2f ms (mean %.2f, max %.2f)\n", st.count, st.p50,
                        st.mean, st.max);
        }
    }
    if (!loop_1s_tick_ms.empty()) {
        const Stats st = compute_stats(loop_1s_tick_ms);
        const Stats sc = compute_stats(loop_1s_call_ms);
        if (sc.count > 0) {
            std::printf("    normal 1s (%zu):   tick median %.3f ms (p99 %.3f, max %.3f) | call median %.3f ms (max %.3f)\n",
                        st.count, st.p50, st.p99, st.max, sc.p50, sc.max);
        } else {
            std::printf("    normal 1s (%zu):   tick median %.3f ms (mean %.3f, p99 %.3f, max %.3f)\n", st.count,
                        st.p50, st.mean, st.p99, st.max);
        }
    }

    std::printf("\n  Isolated ReloadBoard calls (%zu):\n", board_samples.size());
    if (!board_samples.empty()) {
        std::vector<double> b_call, b_tick;
        for (const auto& b : board_samples) {
            b_call.push_back(b.call_ms);
            b_tick.push_back(b.tick_ms);
            std::printf("    tick %4d: tick %7.2f ms | call %7.2f ms | %s\n", b.tick, b.tick_ms, b.call_ms,
                        b.top_api.c_str());
        }
        const Stats sc = compute_stats(b_call);
        const Stats st = compute_stats(b_tick);
        std::printf("    summary: tick median %.2f ms | call median %.2f ms (mean %.2f, max %.2f)\n", st.p50, sc.p50,
                    sc.mean, sc.max);
    }

    std::printf("\n  Isolated SpawnAll ticks (%zu):\n", spawn_samples.size());
    if (!spawn_samples.empty()) {
        std::vector<double> sp_tick, sp_call;
        for (const auto& s : spawn_samples) {
            sp_tick.push_back(s.tick_ms);
            if (s.call_ms >= 0) sp_call.push_back(s.call_ms);
        }
        const Stats st = compute_stats(sp_tick);
        const Stats sc = compute_stats(sp_call);
        std::printf("    tick: total %.1f ms | median %.3f ms | mean %.3f ms | p95 %.3f ms | p99 %.3f ms | max %.3f ms\n",
                    st.sum, st.p50, st.mean, st.p95, st.p99, st.max);
        if (sc.count > 0) {
            std::printf("    call: total %.1f ms | median %.3f ms | mean %.3f ms | p95 %.3f ms | p99 %.3f ms | max %.3f ms\n",
                        sc.sum, sc.p50, sc.mean, sc.p95, sc.p99, sc.max);
        }
        std::sort(spawn_samples.begin(), spawn_samples.end(),
                  [](const SpawnSample& a, const SpawnSample& b) { return a.tick_ms > b.tick_ms; });
        std::printf("    top 10 slowest SpawnAll ticks:\n");
        for (std::size_t i = 0; i < spawn_samples.size() && i < 10; ++i) {
            const auto& s = spawn_samples[i];
            std::printf("      tick %4d: tick %7.2f ms (call %7.2f ms)  %s\n", s.tick, s.tick_ms,
                        s.call_ms >= 0 ? s.call_ms : 0.0, s.proto.c_str());
        }
    }

    std::printf("\n");
    print_top_methods(env.method_aggs, 15);

    // Count spawned vehicles and locate a firefighter + vehicle + alarm desks (group 1..5).
    const auto& world = sim.world();
    std::size_t vehicles_ready = 0;
    ObjectId sample_vehicle = oe::sim::kNoObject;
    std::string sample_vehicle_name;
    for (std::uint32_t s = 0; s < world.size(); ++s) {
        if (world.kind(s) != ObjectKind::Vehicle) continue;
        const ObjectId id = world.id(s);
        if (!has_command(sim, id, "VCmdEinsteigen")) continue;
        ++vehicles_ready;
        if (!sample_vehicle || world.name(s) == "01_42_01") {
            sample_vehicle = id;
            sample_vehicle_name = std::string(world.name(s));
        }
    }
    std::printf("\n  World at tick %d: %zu objects, %zu vehicles with VCmdEinsteigen (sample: %s)\n", env.current_tick,
                static_cast<std::size_t>(world.size()), vehicles_ready,
                sample_vehicle_name.empty() ? "none" : sample_vehicle_name.c_str());

    ObjectId ff = oe::sim::kNoObject;
    if (sample_vehicle) {
        const Vec3 vpos = world.position(world.slot(sample_vehicle));
        ff = sim.world().next_id();
        sim.execute(oe::sim::cmd::Spawn{ObjectKind::Person, kFfm, "bench_ff",
                                        {vpos.x + 350.f, vpos.y - 250.f, vpos.z}, 0, PlayerId{1}});
        env.run_ticks(2, false);
    }

    // UI dispatch benchmarks
    std::printf("\n  UI dispatch (%d iters after 2 warmups):\n", opt.bar_iters);
    if (ff && sample_vehicle) {
        const Vec3 ff_pos = world.position(world.slot(ff));
        const Vec3 veh_pos = world.position(world.slot(sample_vehicle));
        const Vec3 ground_pt = ff_pos + Vec3{400, 0, 0};
        const ObjectId ff_sel[] = {ff};
        const ObjectId veh_sel[] = {sample_vehicle};

        print_micro("command_bar (KH firefighter)",
                    run_microbench(opt.bar_iters, [&] { return oe::script::command_bar(host, sim, ff_sel).size(); }),
                    " buttons");
        print_micro("command_bar (KH vehicle)",
                    run_microbench(opt.bar_iters, [&] { return oe::script::command_bar(host, sim, veh_sel).size(); }),
                    " buttons");
        print_micro("check_target (ff MoveTo ground)",
                    run_microbench(opt.bar_iters, [&] {
                        return oe::script::check_target(host, sim, "MoveTo", ff, oe::sim::kNoObject, ground_pt).valid
                                   ? 1u
                                   : 0u;
                    }),
                    " valid");
        print_micro("check_target (ff EnterCar vehicle)",
                    run_microbench(opt.bar_iters, [&] {
                        return oe::script::check_target(host, sim, "EnterCar", ff, sample_vehicle, veh_pos).valid ? 1u
                                                                                                                  : 0u;
                    }),
                    " valid");
        print_micro("choose_command (ff hover ground)",
                    run_microbench(opt.bar_iters, [&] {
                        return oe::script::choose_command(host, sim, ff_sel, oe::sim::kNoObject, ground_pt)
                                       .command.empty()
                                   ? 0u
                                   : 1u;
                    }),
                    " matched");
        print_micro("choose_command (ff hover vehicle)",
                    run_microbench(opt.bar_iters, [&] {
                        return oe::script::choose_command(host, sim, ff_sel, sample_vehicle, veh_pos).command.empty()
                                   ? 0u
                                   : 1u;
                    }),
                    " matched");
        print_micro("choose_command (vehicle hover ground)",
                    run_microbench(opt.bar_iters, [&] {
                        return oe::script::choose_command(host, sim, veh_sel, oe::sim::kNoObject, ground_pt)
                                       .command.empty()
                                   ? 0u
                                   : 1u;
                    }),
                    " matched");
    }

    for (int g = 1; g <= 5; ++g) {
        if (sim.group(g).empty()) {
            std::printf("  command_bar (alarm desk group(%d))       (empty)\n", g);
            continue;
        }
        const ObjectId desk = sim.group(g).front();
        const ObjectId sel[] = {desk};
        const std::size_t ncmds = world.commands(world.slot(desk)).size();
        char lbl[64];
        std::snprintf(lbl, sizeof lbl, "command_bar (desk group(%d), %zu cmds)", g, ncmds);
        print_micro(lbl, run_microbench(opt.bar_iters, [&] { return oe::script::command_bar(host, sim, sel).size(); }),
                    " buttons");
    }
    if (!sim.group(1).empty()) {
        const ObjectId desk = sim.group(1).front();
        const ObjectId sel[] = {desk};
        const Vec3 pt = world.position(world.slot(desk)) + Vec3{500, 500, 0};
        print_micro("choose_command (desk group(1) hover)",
                    run_microbench(opt.bar_iters, [&] {
                        return oe::script::choose_command(host, sim, sel, oe::sim::kNoObject, pt).command.empty() ? 0u
                                                                                                                  : 1u;
                    }),
                    " matched");
    }

    std::printf("\n");
    print_top_api_calls(15);
    std::printf("  Script errors: %zu\n", env.script_errors);
    for (const auto& e : env.sample_errors) {
        std::printf("    err: %s\n", e.c_str());
    }

    if (!opt.profile_phase.empty()) {
        run_kh_profile_loop(env, opt, ff, sample_vehicle);
    }
    return 0;
}

bool matches_filter(std::string_view name, std::string_view filter) {
    if (filter.empty()) return true;
    return lower_ascii(name).find(lower_ascii(filter)) != std::string::npos;
}

} // namespace

int cmd_script_bench(const std::vector<std::string>& args) {
    BenchOptions opt;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string_view a = args[i];
        if (a == "--help" || a == "-h") {
            std::fputs(kBenchUsage, stdout);
            return 0;
        } else if (a == "--only" && i + 1 < args.size()) {
            opt.only = args[++i];
        } else if (a == "--no-base") {
            opt.no_base = true;
        } else if (a == "--seed" && i + 1 < args.size()) {
            opt.seed = static_cast<std::uint32_t>(std::strtoul(args[++i].c_str(), nullptr, 10));
        } else if (a == "--base-ticks" && i + 1 < args.size()) {
            opt.base_ticks = std::atoi(args[++i].c_str());
        } else if (a == "--bferf-ticks" && i + 1 < args.size()) {
            opt.bferf_ticks = std::atoi(args[++i].c_str());
        } else if (a == "--kh-ticks" && i + 1 < args.size()) {
            opt.kh_ticks = std::atoi(args[++i].c_str());
        } else if (a == "--bar-iters" && i + 1 < args.size()) {
            opt.bar_iters = std::max(1, std::atoi(args[++i].c_str()));
        } else if (a == "--slow-ms" && i + 1 < args.size()) {
            opt.slow_ms = static_cast<std::uint32_t>(std::strtoul(args[++i].c_str(), nullptr, 10));
        } else if (a == "--no-timing") {
            opt.no_timing = true;
        } else if (a == "--engine") {
            opt.engine = true;
        } else if (a == "--native") {
            opt.native = true;
        } else if (a == "--profile-phase" && i + 1 < args.size()) {
            opt.profile_phase = args[++i];
        } else if (a == "--profile-seconds" && i + 1 < args.size()) {
            opt.profile_seconds = std::strtod(args[++i].c_str(), nullptr);
        } else if (a.starts_with("--")) {
            std::fprintf(stderr, "script-bench: unknown option %s\n%s", args[i].c_str(), kBenchUsage);
            return 2;
        } else {
            opt.positional.push_back(args[i]);
        }
    }

    if (opt.positional.empty()) {
        std::fprintf(stderr, "script-bench: <game dir> is required\n%s", kBenchUsage);
        return 2;
    }

    fs::path game_root(opt.positional[0]);
    fs::path base_data = fs::is_directory(game_root / "Data") ? (game_root / "Data") : game_root;
    if (!fs::is_directory(base_data)) {
        std::fprintf(stderr, "script-bench: base game dir not found: %s\n", base_data.string().c_str());
        return 2;
    }

    std::vector<fs::path> mod_dirs;
    if (opt.positional.size() > 1) {
        for (std::size_t i = 1; i < opt.positional.size(); ++i) {
            mod_dirs.emplace_back(opt.positional[i]);
        }
    } else {
        fs::path mods_root;
        if (const char* env_mods = std::getenv("OE_MODS_DIR")) {
            mods_root = env_mods;
        } else {
            // <repo>/reference/game/911 - First Responders -> <repo>/reference/mods
            const fs::path root = fs::is_directory(game_root / "Data") ? game_root : game_root.parent_path();
            mods_root = root.parent_path().parent_path() / "mods";
        }
        for (const char* name : {"BFERF v1.0.2", "Kralovske Hradiste mod"}) {
            const fs::path candidate = mods_root / name;
            if (fs::is_directory(candidate)) mod_dirs.push_back(candidate);
        }
    }

    std::printf("oe-tool script-bench | seed=%u | timing=%s (slow_ms=%u) | bar_iters=%d\n", opt.seed,
                opt.no_timing ? "off" : "on", opt.slow_ms, opt.bar_iters);

    int rc = 0;
    bool ran = false;
    if (!opt.no_base && matches_filter("base", opt.only)) {
        ran = true;
        if (run_base(base_data, opt) != 0) rc = 1;
    }
    for (const fs::path& mod : mod_dirs) {
        const std::string name = mod.filename().string();
        const std::string low = lower_ascii(name);
        if (low.find("bferf") != std::string::npos) {
            if (!matches_filter("bferf " + name, opt.only)) continue;
            ran = true;
            if (run_bferf(base_data, mod, opt) != 0) rc = 1;
        } else if (low.find("kralovske") != std::string::npos || low.find("kh") != std::string::npos) {
            if (!matches_filter("kh " + name, opt.only)) continue;
            ran = true;
            if (run_kh(base_data, mod, opt) != 0) rc = 1;
        } else {
            if (!matches_filter(name, opt.only)) continue;
            // Fallback: treat other mods with KH-style freeplay tick benchmark.
            ran = true;
            if (run_kh(base_data, mod, opt) != 0) rc = 1;
        }
    }
    if (!ran) {
        std::fprintf(stderr, "script-bench: nothing to run for this filter; pass the mod folder or set OE_MODS_DIR\n");
        return 1;
    }
    return rc;
}
