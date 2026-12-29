#include "oe/crash/crash.hpp"

#include "oe/crash/report.hpp"
#include "record.hpp"

#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace oe::crash {

namespace fs = std::filesystem;

Record* g_record = nullptr;
void (*g_script_stack)(char* out, int size) = nullptr;

namespace {

std::mutex g_facts;
fs::path g_folder;
std::string g_test;

std::string utf8(const fs::path& path) {
    const auto s = path.u8string();
    return {s.begin(), s.end()};
}

fs::path find_squasher(const fs::path& program) {
#ifdef _WIN32
    const char* file = "oe-bugsquasher.exe";
#else
    const char* file = "oe-bugsquasher";
#endif
    const fs::path here = program.parent_path();
    // Installed beside the program; in a build folder it has a folder of its own.
    for (const fs::path& path : {here / file, here.parent_path() / "oe-bugsquasher" / file}) {
        std::error_code ec;
        if (fs::is_regular_file(path, ec)) {
            return path;
        }
    }
    return {};
}

volatile bool g_deeper = true; // the compiler cannot know that it never ends

int overflow(int depth) {
    volatile char room[4096];
    room[0] = static_cast<char>(depth);
    return g_deeper ? overflow(depth + 1) + room[0] : 0;
}

void write_nowhere() {
    volatile int* volatile nowhere = nullptr;
    *nowhere = 1;
}

} // namespace

bool install(const Options& options) {
    if (g_record) {
        return true;
    }
    if (const char* test = std::getenv("OE_CRASH_TEST")) {
        g_test = test;
#ifdef _WIN32
        _putenv_s("OE_CRASH_TEST", "");
#else
        unsetenv("OE_CRASH_TEST");
#endif
    }
    std::error_code ec;
    fs::create_directories(options.folder, ec);
    const fs::path program = program_path(), squasher = find_squasher(program);
    for (const fs::path& left : pending(options.folder)) {
        if (squasher.empty() || !start_squasher(squasher, left, false)) {
            break;
        }
    }
    const fs::path file = options.folder / ("session-" + std::to_string(process_id()) + ".bin");
    Record* r = map_record(file, true);
    if (!r) {
        std::fprintf(stderr, "crash reports are off: cannot write %s\n", utf8(file).c_str());
        return false;
    }
    r->pid = process_id();
    put(r->name, options.name);
    put(r->program_version, *OE_COMMIT ? OE_VERSION " (" OE_COMMIT ")" : OE_VERSION);
    put(r->log_file, utf8(options.log));
    std::size_t n = 0;
    put(r->restart[n++], utf8(program));
    // An argument that does not fit would start something else: then only the program itself.
    for (std::size_t i = 1; i < options.arguments.size(); ++i) {
        const std::string& a = options.arguments[i];
        if (n + 1 >= kRestartArguments || a.empty() || a.size() >= sizeof r->restart[0]) {
            std::memset(r->restart[1], 0, sizeof r->restart - sizeof r->restart[0]);
            break;
        }
        put(r->restart[n++], a);
    }
    g_folder = options.folder;
    g_record = r;
    install_handlers();
    prepare_thread();
    if (squasher.empty() || !start_squasher(squasher, file, true)) {
        std::fprintf(stderr, "oe-bugsquasher is missing or did not start: a crash is shown at the next start\n");
        return false;
    }
    return true;
}

void context(std::string_view key, std::string_view value) {
    Record* r = g_record;
    if (!r || key.empty()) {
        return;
    }
    const std::scoped_lock lock(g_facts);
    for (auto& fact : r->facts) {
        const auto have = get(fact.key);
        if (have == key || have.empty()) {
            put(fact.value, value); // one without a value is left out; its place stays for the key
            put(fact.key, key);
            return;
        }
    }
}

std::optional<Session> session_facts() {
    Record* r = g_record;
    if (!r) {
        return std::nullopt;
    }
    const std::scoped_lock lock(g_facts);
    Session out{std::string(get(r->name)), std::string(get(r->program_version)), g_folder, {}};
    for (const auto& fact : r->facts) {
        if (fact.key[0] && fact.value[0]) {
            out.facts.emplace_back(get(fact.key), clean(get(fact.value)));
        }
    }
    return out;
}

void note(std::string_view line) {
    if (Record* r = g_record) {
        put(r->log[r->next_line.fetch_add(1, std::memory_order_relaxed) % kLogLines], line);
    }
}

void set_script_stack(void (*write)(char* out, int size)) {
    g_script_stack = write;
}

void test_point() {
    const std::string kind = std::exchange(g_test, {});
    if (kind == "memory") {
        write_nowhere();
    } else if (kind == "stack") {
        overflow(0);
    } else if (kind == "abort") {
        std::abort();
    } else if (kind == "exception") {
        std::thread([] { throw std::runtime_error("a test of the crash report"); }).join();
    } else if (kind == "thread") {
        std::thread([] {
            prepare_thread();
            overflow(0);
        }).join();
    }
}

void rotate_log(const fs::path& file, int keep) {
    const auto old = [&](int n) {
        fs::path path = file;
        path.replace_filename(file.stem());
        path += "." + std::to_string(n);
        path += file.extension();
        return path;
    };
    std::error_code ec;
    if (!fs::exists(file, ec)) {
        return;
    }
    fs::remove(old(keep), ec);
    for (int n = keep; n > 1; --n) {
        fs::rename(old(n - 1), old(n), ec);
    }
    fs::rename(file, old(1), ec);
}

} // namespace oe::crash
