// Unit tests and game-data benchmarks for the Native `.script` Compiler / JIT
// (`oe::script::native::NativeCompiler` integrated into `LegacyScriptHost`).

#include "freeplay_harness.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/script/script_report.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace oe;
using namespace oe::script;

#if defined(_WIN32)

TEST_CASE("native compiler: Windows makes no machine code") {
    vfs::Vfs vfs;
    LegacyScriptHost::Options options;
    options.native_compile = true;
    auto created = LegacyScriptHost::create(vfs, options);
    REQUIRE(created);
    auto id = (*created)->load_source("Scripts/One.script", "int One() { return 1; }\n");
    REQUIRE(id);
    (*created)->compile_native();
    CHECK((*created)->native_stats().functions_native == 0);
    CHECK((*created)->call_function(*id, "One"));
}

#else

namespace {

std::int64_t as_i64(const Value& v) {
    if (const auto* i = std::get_if<std::int64_t>(&v)) return *i;
    if (const auto* b = std::get_if<bool>(&v)) return *b ? 1 : 0;
    if (const auto* d = std::get_if<double>(&v)) return static_cast<std::int64_t>(*d);
    return -999999;
}

std::string unique_cache_dir(const char* tag) {
    auto p = std::filesystem::temp_directory_path() / ("openemery-native-test-" + std::string(tag));
    std::error_code ec;
    std::filesystem::remove_all(p, ec);
    return p.string();
}

// Options whose libraries stay out of the user's cache folder.
LegacyScriptHost::Options native_options() {
    LegacyScriptHost::Options opts;
    opts.native_compile = true;
    opts.native_cache_dir = (std::filesystem::temp_directory_path() / "openemery-native-test-shared").string();
    return opts;
}

// A compiler that only says what it is, and does `body` when asked to compile.
std::string fake_compiler(const std::string& tag, const std::string& body) {
    const std::filesystem::path path = unique_cache_dir((tag + "_compiler").c_str());
    {
        std::ofstream out(path);
        out << "#!/bin/sh\nif [ \"$1\" = --version ]; then echo fake compiler 1; exit 0; fi\n" << body << "\n";
    }
    std::filesystem::permissions(path, std::filesystem::perms::owner_all);
    return path.string();
}

std::string read_all(const std::string& path) {
    std::ifstream in(path);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

std::unique_ptr<LegacyScriptHost> make_host(const vfs::Vfs& vfs, const LegacyScriptHost::Options& opts) {
    auto created = LegacyScriptHost::create(vfs, opts);
    REQUIRE(created);
    return std::move(*created);
}

ScriptId load(LegacyScriptHost& host, const char* path, const char* src) {
    auto id = host.load_source(path, src);
    REQUIRE(id);
    return *id;
}

std::int64_t run(LegacyScriptHost& host, ScriptId id, const char* function) {
    auto r = host.call_function(id, function);
    INFO((r ? std::string() : r.error().message));
    REQUIRE(r);
    return as_i64(*r);
}

constexpr const char* kCounter = R"(
int Count = 0;
int Next() {
    Count++;
    return Count;
}
)";

} // namespace

TEST_CASE("native compiler: compiles in the background and then switches over") {
    vfs::Vfs vfs;
    auto opts = native_options();
    opts.native_cache_dir = unique_cache_dir("background");
    auto host = make_host(vfs, opts);
    const ScriptId id = load(*host, "Scripts/Counter.script", kCounter);

    std::int64_t expected = 1;
    CHECK(run(*host, id, "Next") == expected);
    CHECK_FALSE(host->is_function_native(id, "Next"));
    const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (!host->is_function_native(id, "Next") && std::chrono::steady_clock::now() < limit) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        CHECK(run(*host, id, "Next") == ++expected);
    }
    REQUIRE(host->is_function_native(id, "Next"));
    // The variable is the interpreter's own, before and after.
    CHECK(run(*host, id, "Next") == ++expected);
}

TEST_CASE("native compiler: a script unloaded while it compiles is left out") {
    vfs::Vfs vfs;
    auto opts = native_options();
    opts.native_cache_dir = unique_cache_dir("unload");
    auto host = make_host(vfs, opts);
    const ScriptId gone = load(*host, "Scripts/Gone.script", kCounter);
    CHECK(run(*host, gone, "Next") == 1);
    host->unload(gone);
    const ScriptId kept = load(*host, "Scripts/Kept.script", kCounter);
    host->compile_native();
    CHECK(host->is_function_native(kept, "Next"));
    CHECK_FALSE(host->is_function_native(gone, "Next"));
    CHECK(run(*host, kept, "Next") == 1);
}

TEST_CASE("native compiler: unloading and quitting do not wait for the compiler") {
    vfs::Vfs vfs;
    auto opts = native_options();
    opts.native_cache_dir = unique_cache_dir("quit");
    opts.native_compiler = fake_compiler("quit", "sleep 60");
    auto host = make_host(vfs, opts);
    const ScriptId id = load(*host, "Scripts/Counter.script", kCounter);
    const auto start = std::chrono::steady_clock::now();
    CHECK(run(*host, id, "Next") == 1);
    std::this_thread::sleep_for(std::chrono::milliseconds(200)); // the compiler is running
    host->unload(id);
    host.reset();
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(15));
}

TEST_CASE("native compiler: a failed build is reported and not tried again") {
    vfs::Vfs vfs;
    const std::string runs = unique_cache_dir("failure_runs");
    std::vector<std::string> log;
    auto opts = native_options();
    opts.native_cache_dir = unique_cache_dir("failure");
    opts.native_compiler = fake_compiler("failure", "echo run >> '" + runs + "'\necho 'x: error: nope' >&2\nexit 1");
    opts.native_log = [&log](const std::string& line) { log.push_back(line); };
    for (int start = 0; start < 2; ++start) {
        log.clear();
        auto host = make_host(vfs, opts);
        const ScriptId id = load(*host, "Scripts/Counter.script", kCounter);
        host->compile_native();
        CHECK(host->native_stats().libraries_failed == 1);
        CHECK(run(*host, id, "Next") == 1);
        REQUIRE(log.size() == 1);
        CHECK(log[0].find("error: nope") != std::string::npos);
        CHECK((log[0].find("failed before") != std::string::npos) == (start == 1));
    }
    CHECK(read_all(runs) == "run\n");
}

#if defined(__APPLE__)
TEST_CASE("native compiler: a compiler that takes too much memory is stopped") {
    vfs::Vfs vfs;
    std::vector<std::string> log;
    auto opts = native_options();
    opts.native_cache_dir = unique_cache_dir("memory");
    // Stops by itself at 3 GB, should the limit not work.
    opts.native_compiler = fake_compiler(
        "memory", "exec /usr/bin/perl -e 'my @a; for (1..48) { push @a, \"x\" x 67108864; select(undef,undef,undef,0.05); } sleep 5;'");
    opts.native_log = [&log](const std::string& line) { log.push_back(line); };
    auto host = make_host(vfs, opts);
    const ScriptId id = load(*host, "Scripts/Counter.script", kCounter);
    host->compile_native();
    CHECK(run(*host, id, "Next") == 1);
    REQUIRE(log.size() == 1);
    CHECK(log[0].find("too much memory") != std::string::npos);
}
#endif

TEST_CASE("native compiler: a cache folder that others can write is refused") {
    namespace fs = std::filesystem;
    vfs::Vfs vfs;
    std::vector<std::string> log;
    auto opts = native_options();
    opts.native_compiler = fake_compiler("refused", "exit 1");
    opts.native_log = [&log](const std::string& line) { log.push_back(line); };

    const std::string open_dir = unique_cache_dir("open");
    fs::create_directory(open_dir);
    fs::permissions(open_dir, fs::perms::all);
    const std::string target = unique_cache_dir("link_target");
    fs::create_directory(target);
    fs::permissions(target, fs::perms::owner_all);
    const std::string link = unique_cache_dir("link");
    fs::create_directory_symlink(target, link);

    for (const std::string& dir : {open_dir, link}) {
        log.clear();
        opts.native_cache_dir = dir;
        auto host = make_host(vfs, opts);
        const ScriptId id = load(*host, "Scripts/Counter.script", kCounter);
        host->compile_native();
        CHECK(run(*host, id, "Next") == 1);
        CHECK_FALSE(host->is_function_native(id, "Next"));
        REQUIRE(log.size() == 1);
        CHECK(log[0].find("cache folder") != std::string::npos);
        CHECK(fs::is_empty(dir));
    }
}

TEST_CASE("native compiler: without a compiler scripts run interpreted") {
    vfs::Vfs vfs;
    auto opts = native_options();
    opts.native_compiler = "/nonexistent/clang++";
    auto host = make_host(vfs, opts);
    const ScriptId id = load(*host, "Scripts/Counter.script", kCounter);
    host->compile_native();
    CHECK(run(*host, id, "Next") == 1);
    CHECK_FALSE(host->is_function_native(id, "Next"));
}

TEST_CASE("native compiler: reporting calls runs scripts in the interpreter") {
    vfs::Vfs vfs;
    auto host = make_host(vfs, native_options());
    const ScriptId id = load(*host, "Scripts/Random.script", "int Roll() { int x = Math::rand(); return 1; }\n");
    host->compile_native();
    REQUIRE(host->is_function_native(id, "Roll"));
    const std::string log = unique_cache_dir("call_log");
    start_call_log(log, true);
    CHECK_FALSE(host->is_function_native(id, "Roll"));
    CHECK(run(*host, id, "Roll") == 1);
    finish_report();
    CHECK(read_all(log).find("Math::rand") != std::string::npos);
    CHECK(host->is_function_native(id, "Roll"));
}

TEST_CASE("native compiler: a char constant made from a string keeps the cache key") {
    // KH has `const char DUMMY_SHIPTRAILER = "DUMMYShipTrailer";`: the value is part of the
    // literal's address, another on every run.
    const char* src = R"(
const char DUMMY = "DUMMYShipTrailer";
int Read() {
    return DUMMY == DUMMY;
}
)";
    auto opts = native_options();
    opts.native_cache_dir = unique_cache_dir("address_const");
    for (int start = 0; start < 2; ++start) {
        vfs::Vfs vfs;
        auto host = make_host(vfs, opts);
        const ScriptId id = load(*host, "Scripts/Dummy.script", src);
        host->compile_native();
        CHECK(host->native_stats().cache_hits == (start == 1 ? 1u : 0u));
        CHECK(host->native_stats().cache_misses == (start == 0 ? 1u : 0u));
        CHECK(run(*host, id, "Read") == 1);
    }
}

TEST_CASE("native compiler: string ==, !=, == NULL and string switch with const char[] and fallthrough") {
    vfs::Vfs vfs;
    LegacyScriptHost::Options opts = native_options();
    auto created = LegacyScriptHost::create(vfs, opts);
    REQUIRE(created);
    auto& host = **created;

    const char* src = R"(
const char TIMER_HINT[] = "hint";
const char TIMER_END[] = "end";
const char* kPtr = "ptr";

object StrTest : CommandScript {
    StrTest() {}

    int SwitchStr(const char* s) {
        switch (s) {
            case "literal": return 1;
            case TIMER_HINT: return 2;
            case kPtr: return 3;
            case TIMER_END: return 4;
            default: return 0;
        }
    }

    int FallThrough(const char* s) {
        int acc = 0;
        switch (s) {
            case "a":
                acc += 1;
            case "b":
                acc += 10;
                break;
            case "c":
                if (acc == 0) {
                    acc += 100;
                    break;
                }
                acc += 1000;
            default:
                acc += 500;
                break;
        }
        return acc;
    }

    int Compare(const char* s) {
        int bits = 0;
        if (s == "literal") bits |= 1;
        if ("literal" == s) bits |= 2;
        if (s == TIMER_HINT) bits |= 4;
        if (s != TIMER_END) bits |= 8;
        if (s == NULL) bits |= 16;
        if (NULL != s) bits |= 32;
        return bits;
    }
};
)";
    auto id = host.load_source("Scripts/Game/Command/StrTest.script", src);
    REQUIRE(id);
    host.compile_native();
    REQUIRE(host.is_method_native(*id, "StrTest", "SwitchStr"));
    REQUIRE(host.is_method_native(*id, "StrTest", "FallThrough"));
    REQUIRE(host.is_method_native(*id, "StrTest", "Compare"));

    auto call = [&](const char* method, Value arg) -> std::int64_t {
        const Value args[] = {std::move(arg)};
        auto r = host.call_method(*id, "StrTest", method, args);
        INFO((r ? std::string() : r.error().message));
        REQUIRE(r);
        return as_i64(*r);
    };

    CHECK(call("SwitchStr", std::string("literal")) == 1);
    CHECK(call("SwitchStr", std::string("hint")) == 2);
    CHECK(call("SwitchStr", std::string("ptr")) == 3);
    CHECK(call("SwitchStr", std::string("end")) == 4);
    CHECK(call("SwitchStr", std::string("Hint")) == 0);

    CHECK(call("FallThrough", std::string("a")) == 11);
    CHECK(call("FallThrough", std::string("b")) == 10);
    CHECK(call("FallThrough", std::string("c")) == 100);
    CHECK(call("FallThrough", std::string("other")) == 500);

    CHECK(call("Compare", std::string("literal")) == (1 | 2 | 8 | 32));
    CHECK(call("Compare", std::string("hint")) == (4 | 8 | 32));
    CHECK(call("Compare", std::string("end")) == 32);
    CHECK(call("Compare", std::int64_t{0}) == (8 | 16));
}

TEST_CASE("native compiler: static-less helper classes and forward class calls") {
    vfs::Vfs vfs;
    LegacyScriptHost::Options opts = native_options();
    auto created = LegacyScriptHost::create(vfs, opts);
    REQUIRE(created);
    auto& host = **created;

    const char* src = R"(
class Xmlutil : CommandScript {
    int ForwardDouble(int x) {
        return AlarmHelper::AddTen(x) * 2;
    }
    int StrLenHelper(char* s) {
        return strlen(s);
    }
};

class AlarmHelper : CommandScript {
    void UnusedCtorStyle() {
        SetIcon("alarm");
    }
    int AddTen(int v) {
        return v + 10;
    }
};

object HelperCaller : CommandScript {
    HelperCaller() {}
    int Run(int v) {
        return Xmlutil::ForwardDouble(v) + Xmlutil::StrLenHelper("hello");
    }
};
)";
    auto id = host.load_source("Scripts/Game/Command/HelperCaller.script", src);
    REQUIRE(id);
    host.compile_native();
    REQUIRE(host.is_method_native(*id, "HelperCaller", "Run"));

    const Value args[] = {std::int64_t{7}};
    auto r = host.call_method(*id, "HelperCaller", "Run", args);
    REQUIRE(r);
    CHECK(as_i64(*r) == (7 + 10) * 2 + 5);
}

TEST_CASE("native compiler: function-scoped variables, loop redeclarations, and missing semicolons") {
    vfs::Vfs vfs;
    LegacyScriptHost::Options opts = native_options();
    auto created = LegacyScriptHost::create(vfs, opts);
    REQUIRE(created);
    auto& host = **created;

    const char* src = R"(
object ScopeQuirks : CommandScript {
    ScopeQuirks() {}

    int EscapingForAndIf(int cond) {
        for (int i = 0; i < 5; i++) {
            if (i == 3) break;
        }
        if (cond) {
            Vector v(10.0f, 20.0f, 0.0f)
        } else {
            Vector v(3.0f, 4.0f, 0.0f)
        }
        return i * 100 + int(v.x) + int(v.y);
    }

    int RedeclaredCharArrays() {
        int total = 0;
        for (int k = 0; k < 4; k++) {
            if (k < 2) char t[] = "ab";
            else char t[] = "abcd";
            total += strlen(t);
        }
        return total;
    }
};
)";
    auto id = host.load_source("Scripts/Game/Command/ScopeQuirks.script", src);
    REQUIRE(id);
    host.compile_native();
    REQUIRE(host.is_method_native(*id, "ScopeQuirks", "EscapingForAndIf"));
    REQUIRE(host.is_method_native(*id, "ScopeQuirks", "RedeclaredCharArrays"));

    const Value one[] = {std::int64_t{1}};
    const Value zero[] = {std::int64_t{0}};
    auto r1 = host.call_method(*id, "ScopeQuirks", "EscapingForAndIf", one);
    REQUIRE(r1);
    CHECK(as_i64(*r1) == 330);
    auto r0 = host.call_method(*id, "ScopeQuirks", "EscapingForAndIf", zero);
    REQUIRE(r0);
    CHECK(as_i64(*r0) == 307);

    auto r2 = host.call_method(*id, "ScopeQuirks", "RedeclaredCharArrays");
    REQUIRE(r2);
    CHECK(as_i64(*r2) == 12);
}

TEST_CASE("native compiler: shared globals, bools, member state, and per-function fallback") {
    vfs::Vfs vfs;
    LegacyScriptHost::Options opts = native_options();
    auto created = LegacyScriptHost::create(vfs, opts);
    REQUIRE(created);
    auto& host = **created;

    // `FallbackMutate` uses a variadic parameter (unsupported by native thunk -> falls back to CINT),
    // `BrokenDead` references an undeclared symbol (isolated by compile retry -> falls back to CINT),
    // while `NativeStep` and `NativeRead` run natively and share the EXACT SAME live memory!
    const char* src = R"(
const int ROWS = 3;
const int COLS = 4;
int OpenCalls[ROWS][COLS];
OpenCalls[1][2] = 50;
bool CheckTag = true;
int VUNum[4];
VUNum[2] = 7;

object HybridObj : CommandScript {
    int runningIndex = 10;
    bool active = false;

    HybridObj() {}

    int NativeStep(int delta) {
        runningIndex += delta;
        OpenCalls[1][2] += delta;
        CheckTag = !CheckTag;
        active = !active;
        return runningIndex + OpenCalls[1][2] + VUNum[2] + (CheckTag ? 1000 : 0) + (active ? 100 : 0);
    }

    int FallbackMutate(int delta, ...) {
        runningIndex += delta;
        OpenCalls[1][2] += delta * 2;
        CheckTag = !CheckTag;
        active = !active;
        return runningIndex * 1000 + OpenCalls[1][2];
    }

    int BrokenDead() {
        Vehicle v(UndeclaredTarget);
        return 1;
    }

    int NativeRead() {
        return runningIndex * 10000 + OpenCalls[1][2] * 10 + (CheckTag ? 1 : 0) + (active ? 2 : 0);
    }
};
)";
    auto id = host.load_source("Scripts/Game/Command/HybridObj.script", src);
    REQUIRE(id);
    host.compile_native();

    CHECK(host.is_method_native(*id, "HybridObj", "NativeStep"));
    CHECK(host.is_method_native(*id, "HybridObj", "NativeRead"));
    CHECK_FALSE(host.is_method_native(*id, "HybridObj", "FallbackMutate"));
    CHECK_FALSE(host.is_method_native(*id, "HybridObj", "BrokenDead"));

    // CINT ignores the initialiser of a member: runningIndex starts at 0.
    // 1. Native mutates: runningIndex 0->5, OpenCalls[1][2] 50->55, CheckTag true->false, active false->true
    const Value five[] = {std::int64_t{5}};
    auto s1 = host.call_method(*id, "HybridObj", "NativeStep", five);
    REQUIRE(s1);
    CHECK(as_i64(*s1) == 5 + 55 + 7 + 0 + 100);

    // 2. CINT fallback reads & mutates the EXACT SAME memory:
    // runningIndex 5->8, OpenCalls[1][2] 55->61, CheckTag false->true, active true->false
    const Value three[] = {std::int64_t{3}};
    auto s2 = host.call_method(*id, "HybridObj", "FallbackMutate", three);
    REQUIRE(s2);
    CHECK(as_i64(*s2) == 8 * 1000 + 61);

    // 3. Native reads back the mutations CINT made!
    auto s3 = host.call_method(*id, "HybridObj", "NativeRead");
    REQUIRE(s3);
    CHECK(as_i64(*s3) == 8 * 10000 + 61 * 10 + 1 + 0);
}

TEST_CASE("native compiler: null pointer containment, div-by-zero containment, and loop watchdog") {
    vfs::Vfs vfs;
    std::string last_running;
    int last_line = 0;
    LegacyScriptHost::Options opts = native_options();
    opts.call_time_limit_ms = 120;
    opts.on_error = [&](const ScriptMessage& m, const std::string& running,
                        const std::function<std::string()>&) {
        last_running = running;
        last_line = m.line;
    };
    auto created = LegacyScriptHost::create(vfs, opts);
    REQUIRE(created);
    auto& host = **created;

    const char* src = R"(
void InnerNull() {
    GameObject* p = 0;
    p->GetName();
}
void OuterNull() {
    InnerNull();
}
int DivZero(int d) {
    return 100 / d;
}
int Endless() {
    int x = 0;
    while (true) {
        x++;
    }
    return x;
}
)";
    auto id = host.load_source("Scripts/Safety.script", src);
    REQUIRE(id);
    host.compile_native();
    REQUIRE(host.is_function_native(*id, "OuterNull"));
    REQUIRE(host.is_function_native(*id, "DivZero"));
    REQUIRE(host.is_function_native(*id, "Endless"));

    // Null deref contained + call stack preserved!
    auto rn = host.call_function(*id, "OuterNull");
    CHECK_FALSE(rn);
    CHECK(last_running == "OuterNull > InnerNull");
    CHECK(last_line == 4);

    // Div by zero contained!
    const Value zero[] = {std::int64_t{0}};
    auto rd = host.call_function(*id, "DivZero", zero);
    CHECK_FALSE(rd);
    CHECK(rd.error().message.find("divided by zero") != std::string::npos);

    // Endless loop caught by watchdog!
    const auto t0 = std::chrono::steady_clock::now();
    auto re = host.call_function(*id, "Endless");
    const auto elapsed_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    CHECK_FALSE(re);
    CHECK(re.error().message.find("watchdog") != std::string::npos);
    CHECK(elapsed_ms < 2000);
}

TEST_CASE("native compiler: disk cache hits cleanly on second host") {
    const std::string cache = unique_cache_dir("cache_hit");
    const char* src = R"(
int Fib(int n) {
    if (n <= 1) return n;
    return Fib(n - 1) + Fib(n - 2);
}
)";
    {
        vfs::Vfs vfs;
        LegacyScriptHost::Options opts;
        opts.native_compile = true;
        opts.native_cache_dir = cache;
        auto h = LegacyScriptHost::create(vfs, opts);
        REQUIRE(h);
        auto id = (*h)->load_source("Scripts/Fib.script", src);
        REQUIRE(id);
        (*h)->compile_native();
        const Value ten[] = {std::int64_t{10}};
        auto r = (*h)->call_function(*id, "Fib", ten);
        REQUIRE(r);
        CHECK(as_i64(*r) == 55);
        CHECK((*h)->native_stats().cache_misses == 1);
        CHECK((*h)->native_stats().cache_hits == 0);
    }
    {
        vfs::Vfs vfs;
        LegacyScriptHost::Options opts;
        opts.native_compile = true;
        opts.native_cache_dir = cache;
        auto h = LegacyScriptHost::create(vfs, opts);
        REQUIRE(h);
        auto id = (*h)->load_source("Scripts/Fib.script", src);
        REQUIRE(id);
        const auto t0 = std::chrono::steady_clock::now();
        (*h)->compile_native();
        const auto ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        MESSAGE("Warm cache dlopen+bind time: ", ms, " ms");
        CHECK((*h)->native_stats().cache_hits == 1);
        CHECK((*h)->native_stats().cache_misses == 0);
        const Value ten[] = {std::int64_t{10}};
        auto r = (*h)->call_function(*id, "Fib", ten);
        REQUIRE(r);
        CHECK(as_i64(*r) == 55);
    }
    std::error_code ec;
    std::filesystem::remove_all(cache, ec);
}

TEST_CASE("native compiler: Base, BFERF, and KH compilation coverage & speedup benchmark" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    const std::filesystem::path game_root = std::getenv("OE_GAME_DIR");
    const std::filesystem::path game_data =
        std::filesystem::is_directory(game_root / "Data") ? game_root / "Data" : game_root;

    auto measure_corpus = [&](const char* label, const char* mod_folder) {
        vfs::Vfs vfs;
        auto base = vfs::DirectoryMount::open(game_data);
        REQUIRE(base);
        vfs.add_mount("base", std::move(*base));
        if (mod_folder) {
            const auto mod = freeplay_test::mod_path(mod_folder);
            if (!std::filesystem::is_directory(mod)) return;
            auto mm = vfs::DirectoryMount::open(mod);
            REQUIRE(mm);
            vfs.add_mount("mod1", std::move(*mm));
        }

        LegacyScriptHost::Options opts = native_options();
        opts.on_message = [](const ScriptMessage&) {};
        auto created = LegacyScriptHost::create(vfs, opts);
        REQUIRE(created);
        auto& host = **created;

        std::size_t loaded = 0;
        for (const auto& path : vfs.list()) {
            const std::string f = freeplay_test::folded(path);
            if ((f.starts_with("scripts/game/command/") || f.starts_with("scripts/game/mission/")) &&
                f.ends_with(".script")) {
                if (host.load(path)) ++loaded;
            }
        }
        const auto t0 = std::chrono::steady_clock::now();
        host.compile_native();
        const auto compile_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        const auto st = host.native_stats();
        const double pct =
            st.functions_total > 0 ? (100.0 * static_cast<double>(st.functions_native) / static_cast<double>(st.functions_total)) : 0.0;
        MESSAGE(label, ": loaded=", loaded, " scripts, native=", st.functions_native, "/", st.functions_total,
                " (", pct, "%), fallback=", st.functions_fallback, ", cache_hits=", st.cache_hits,
                ", compile_ms=", compile_ms);
        CHECK(st.functions_total > 0);
        CHECK(pct > 80.0);
    };

    measure_corpus("Base game", nullptr);
    measure_corpus("BFERF v1.0.2", "BFERF v1.0.2");
    measure_corpus("Kralovske Hradiste mod", "Kralovske Hradiste mod");
}

#endif
