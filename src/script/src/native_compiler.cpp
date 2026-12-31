#include "native_compiler.hpp"

#if defined(_WIN32)

// Windows runs scripts in CINT.
namespace oe::script::native {

struct NativeCompiler::State {
    std::string problem = "native script compilation is not supported on Windows";
};

LoadedBatch::~LoadedBatch() = default;
NativeCompiler::NativeCompiler(const std::string&, const std::string&) : state_(std::make_unique<State>()) {}
NativeCompiler::~NativeCompiler() = default;
bool NativeCompiler::available() const { return false; }
const std::string& NativeCompiler::problem() const { return state_->problem; }
std::string NativeCompiler::key(const std::vector<ScriptInput>&) const { return {}; }
BuildResult NativeCompiler::find_cached(BuildJob job) const {
    BuildResult result;
    result.job = std::move(job);
    return result;
}
void NativeCompiler::discard(const std::string&) const {}
void NativeCompiler::mark_failed(const std::string&, const std::string&) const {}
void NativeCompiler::submit(BuildJob) {}
bool NativeCompiler::has_finished() const { return false; }
bool NativeCompiler::busy() const { return false; }
std::vector<BuildResult> NativeCompiler::take_finished() { return {}; }
void NativeCompiler::wait() {}
std::unique_ptr<LoadedBatch> NativeCompiler::load(const std::string&, const std::vector<std::uint32_t>&,
                                                  const OeNativeRuntime*, const SlotResolver&,
                                                  std::string*) const {
    return nullptr;
}

} // namespace oe::script::native

#else

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <thread>
#include <utility>

#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <libproc.h>
#include <mach-o/dyld.h>
#include <sys/sysctl.h>
#endif

extern "C" char** environ;

namespace oe::script::native {
namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

#if defined(__APPLE__)
constexpr const char* kSharedExt = ".dylib";
#else
constexpr const char* kSharedExt = ".so";
#endif

constexpr std::uintmax_t kCacheLimit = 256ull * 1024 * 1024;
constexpr std::chrono::seconds kProbeTime{15};
constexpr std::chrono::seconds kCompileTime{120};
// A compiler that needs more is stopped, and its scripts stay interpreted. A batch of a large
// mod takes a few hundred MB; without a limit one bad input can take the whole machine down.
constexpr std::uint64_t kCompileMemory = 1536ull * 1024 * 1024;
constexpr std::size_t kMaxOutput = 8u * 1024 * 1024;
constexpr int kBackgroundNice = 10; // the game is running

// Two-lane 64-bit hash (128 bits = 32 hex chars) for cache keys.
struct Hasher128 {
    std::uint64_t h1 = 14695981039346656037ull;
    std::uint64_t h2 = 0x9e3779b97f4a7c15ull;

    void update(std::string_view s) noexcept {
        for (unsigned char c : s) {
            h1 = (h1 ^ c) * 1099511628211ull;
            h2 = (h2 ^ (static_cast<std::uint64_t>(c) + 0x517cc1b727220a95ull)) * 6364136223846793005ull +
                 1442695040888963407ull;
        }
        // Domain separator
        h1 = (h1 ^ 0xffu) * 1099511628211ull;
        h2 ^= h1 >> 17;
    }

    void update_u64(std::uint64_t v) noexcept {
        char buf[8];
        std::memcpy(buf, &v, 8);
        update(std::string_view(buf, 8));
    }

    std::string hex() const {
        auto mix = [](std::uint64_t x) {
            x ^= x >> 30;
            x *= 0xbf58476d1ce4e5b9ull;
            x ^= x >> 27;
            x *= 0x94d049bb133111ebull;
            x ^= x >> 31;
            return x;
        };
        char out[33];
        std::snprintf(out, sizeof(out), "%016llx%016llx", static_cast<unsigned long long>(mix(h1)),
                      static_cast<unsigned long long>(mix(h2)));
        return std::string(out, 32);
    }
};

struct ProcResult {
    int exit_code = -1; // -1: not run, killed or crashed
    const char* stopped = nullptr; // why the program was killed, if a limit did it
    std::string output; // combined stdout + stderr
};

// Memory the processes of a group use, swapped and compressed pages included.
std::uint64_t group_memory([[maybe_unused]] pid_t group) {
    std::uint64_t total = 0;
#if defined(__APPLE__)
    pid_t pids[64];
    const int count = std::min(proc_listpgrppids(group, pids, static_cast<int>(sizeof(pids))), 64);
    for (int i = 0; i < count; ++i) {
        rusage_info_v2 info{};
        if (proc_pid_rusage(pids[i], RUSAGE_INFO_V2, reinterpret_cast<rusage_info_t*>(&info)) == 0) {
            total += info.ri_phys_footprint;
        }
    }
#endif
    return total;
}

std::uint64_t physical_memory() {
#if defined(__APPLE__)
    std::uint64_t bytes = 0;
    std::size_t size = sizeof(bytes);
    return sysctlbyname("hw.memsize", &bytes, &size, nullptr, 0) == 0 ? bytes : 0;
#else
    const long pages = sysconf(_SC_PHYS_PAGES);
    const long page = sysconf(_SC_PAGESIZE);
    return pages > 0 && page > 0 ? static_cast<std::uint64_t>(pages) * static_cast<std::uint64_t>(page) : 0;
#endif
}

// Runs a program without a shell, stdin empty, in its own process group. The whole group is
// killed when `limit` passes, it uses more than kCompileMemory, or `stop` becomes true.
ProcResult run_process(const std::vector<std::string>& args, std::chrono::seconds limit,
                       const std::atomic<bool>* stop = nullptr, bool background = false) {
    ProcResult res;
    if (args.empty()) return res;

    int fds[2] = {-1, -1};
    if (pipe(fds) != 0) return res;
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&actions, fds[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, fds[1], STDERR_FILENO);

    posix_spawnattr_t attr;
    posix_spawnattr_init(&attr);
    sigset_t none;
    sigset_t defaults;
    sigemptyset(&none);
    sigemptyset(&defaults);
    sigaddset(&defaults, SIGPIPE);
    sigaddset(&defaults, SIGINT);
    sigaddset(&defaults, SIGTERM);
    posix_spawnattr_setsigmask(&attr, &none);
    posix_spawnattr_setsigdefault(&attr, &defaults);
    posix_spawnattr_setpgroup(&attr, 0);
    posix_spawnattr_setflags(&attr, static_cast<short>(POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGMASK |
                                                       POSIX_SPAWN_SETSIGDEF));

    std::vector<char*> argv;
    argv.reserve(args.size() + 1);
    for (const std::string& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);

    pid_t pid = -1;
    const int spawned = posix_spawnp(&pid, argv[0], &actions, &attr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attr);
    close(fds[1]);
    if (spawned != 0) {
        close(fds[0]);
        return res;
    }
    // What the compiler driver starts inherits it.
    if (background) (void)setpriority(PRIO_PGRP, static_cast<id_t>(pid), kBackgroundNice);

#if defined(__linux__)
    // Inherited by what the driver starts. Address space, so with room for what is only mapped.
    const rlimit memory{kCompileMemory * 2, kCompileMemory * 2};
    (void)prlimit(pid, RLIMIT_AS, &memory, nullptr);
#endif

    const auto deadline = Clock::now() + limit;
    bool eof = false;
    bool exited = false;
    int status = 0;
    for (;;) {
        if (!exited) {
            const pid_t r = waitpid(pid, &status, WNOHANG);
            if (r == pid) {
                exited = true;
            } else if (r < 0 && errno != EINTR) {
                exited = true;
                status = -1;
            }
        }
        if (eof && exited) break;
        if (Clock::now() > deadline) res.stopped = "the compiler took too long";
        if (!exited && group_memory(pid) > kCompileMemory) res.stopped = "the compiler used too much memory";
        if (res.stopped != nullptr || (stop != nullptr && stop->load())) {
            kill(-pid, SIGKILL);
            if (!exited) {
                while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
                }
            }
            close(fds[0]);
            return res;
        }
        if (eof) {
            poll(nullptr, 0, 10);
            continue;
        }
        pollfd p{fds[0], POLLIN, 0};
        const int ready = poll(&p, 1, 20);
        if (ready > 0) {
            char buf[4096];
            const ssize_t n = read(fds[0], buf, sizeof(buf));
            if (n > 0) {
                if (res.output.size() < kMaxOutput) res.output.append(buf, static_cast<std::size_t>(n));
            } else if (n == 0 || (errno != EINTR && errno != EAGAIN)) {
                eof = true;
            }
        } else if (ready == 0 && exited) {
            break; // something it started keeps the pipe open
        }
    }
    close(fds[0]);
    res.exit_code = status != -1 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return res;
}

#if defined(__APPLE__)
// Without developer tools /usr/bin/clang++ is a stub that opens an install dialog. xcode-select
// only prints, so ask it first.
bool apple_developer_tools() {
    ProcResult pr = run_process({"/usr/bin/xcode-select", "-p"}, kProbeTime);
    if (pr.exit_code != 0) return false;
    while (!pr.output.empty() && (pr.output.back() == '\n' || pr.output.back() == '\r')) pr.output.pop_back();
    if (pr.output.empty() || pr.output.front() != '/') return false;
    const fs::path dir(pr.output);
    std::error_code ec;
    return fs::exists(dir / "usr/bin/clang++", ec) ||
           fs::exists(dir / "Toolchains/XcodeDefault.xctoolchain/usr/bin/clang++", ec);
}
#endif

// Every error of the compiler followed by the line of generated code it is about.
std::string quote_errors(const std::string& output, const std::string& source) {
    std::vector<std::string_view> lines;
    for (std::size_t at = 0; at < source.size();) {
        const std::size_t end = std::min(source.find('\n', at), source.size());
        lines.push_back(std::string_view(source).substr(at, end - at));
        at = end + 1;
    }
    std::string out;
    std::istringstream in(output);
    for (std::string line; std::getline(in, line);) {
        const std::size_t error = line.find(": error: ");
        const std::size_t cpp = line.find(".cpp:");
        if (error == std::string::npos || cpp == std::string::npos) continue;
        const std::size_t number = std::strtoul(line.c_str() + cpp + 5, nullptr, 10);
        out += line.substr(error + 2) + "\n    ";
        if (number > 0 && number <= lines.size()) out += lines[number - 1];
        out += "\n";
    }
    return out;
}

struct Toolchain {
    std::vector<std::string> command; // the compiler and its flags
    std::string abi_hash;
    bool ok = false;
};

Toolchain probe_toolchain(const std::string& requested) {
    Toolchain out;
    std::vector<std::string> candidates;
    if (!requested.empty()) {
        candidates.push_back(requested);
    } else {
        if (const char* env = std::getenv("OE_SCRIPT_COMPILER"); env != nullptr && *env != '\0') {
            candidates.emplace_back(env);
        }
#if defined(__APPLE__)
        candidates.emplace_back("/usr/bin/clang++"); // others on the PATH may be the same stub
#else
        candidates.emplace_back("clang++");
        candidates.emplace_back("g++");
        candidates.emplace_back("c++");
#endif
    }

    std::string compiler;
    std::string version;
#if defined(__APPLE__)
    std::optional<bool> tools;
#endif
    for (const std::string& c : candidates) {
#if defined(__APPLE__)
        if (c.find('/') == std::string::npos || c.starts_with("/usr/bin/")) {
            if (!tools) tools = apple_developer_tools();
            if (!*tools) continue;
        }
#endif
        const ProcResult pr = run_process({c, "--version"}, kProbeTime);
        if (pr.exit_code == 0 && !pr.output.empty()) {
            compiler = c;
            version = pr.output.substr(0, pr.output.find('\n'));
            break;
        }
    }
    if (compiler.empty()) return out;

    // -O1: the time goes into the engine's functions, and a mod is compiled while it is played.
    // The rest keeps script arithmetic as the interpreter does it: wrapping integers, no fused
    // multiply-add, and nothing that assumes a script has no undefined behaviour. All errors
    // at once, or a large mod never gets every failing function left out.
    out.command = {compiler,
                   "-std=c++20",
                   "-O1",
                   "-fPIC",
                   "-fvisibility=hidden",
                   "-fwrapv",
                   "-fno-strict-aliasing",
                   "-fno-delete-null-pointer-checks",
                   "-ffp-contract=off",
                   "-w"};
    if (version.find("clang") != std::string::npos) {
        out.command.emplace_back("-ferror-limit=0");
        out.command.emplace_back("-fno-strict-float-cast-overflow");
        out.command.emplace_back("-fno-caret-diagnostics");
    } else {
        out.command.emplace_back("-fmax-errors=0");
        out.command.emplace_back("-fno-diagnostics-show-caret");
    }
#if defined(__APPLE__)
    out.command.emplace_back("-arch");
#if defined(__aarch64__)
    out.command.emplace_back("arm64");
#else
    out.command.emplace_back("x86_64");
#endif
#endif

    Hasher128 h;
    h.update("OE_NATIVE_ABI_V");
    h.update_u64(OE_NATIVE_ABI_VERSION);
    h.update_u64(sizeof(void*));
#if defined(__APPLE__)
    h.update("apple");
#elif defined(__linux__)
    h.update("linux");
#else
    h.update("other");
#endif
    h.update(version);
    for (std::size_t i = 1; i < out.command.size(); ++i) h.update(out.command[i]);
    h.update(embedded_legacy_api_header());
    h.update(embedded_native_runtime_header());
    h.update(embedded_generator_id());
    out.abi_hash = h.hex();
    out.ok = true;
    return out;
}

// Once per process and requested compiler.
Toolchain detect_toolchain(const std::string& requested) {
    static std::mutex mutex;
    static std::map<std::string, Toolchain> found;
    const std::lock_guard lock(mutex);
    const auto it = found.find(requested);
    if (it != found.end()) return it->second;
    return found.emplace(requested, probe_toolchain(requested)).first->second;
}

std::string default_cache_dir() {
    const char* home = std::getenv("HOME");
#if defined(__APPLE__)
    if (home != nullptr && home[0] == '/') return std::string(home) + "/Library/Caches/OpenEmery/scripts";
#else
    if (const char* xdg = std::getenv("XDG_CACHE_HOME"); xdg != nullptr && xdg[0] == '/') {
        return std::string(xdg) + "/openemery/scripts";
    }
    if (home != nullptr && home[0] == '/') return std::string(home) + "/.cache/openemery/scripts";
#endif
    return {};
}

// Changes when the program is rebuilt: a library it could not load may load then.
std::string program_stamp() {
    std::string path;
#if defined(__APPLE__)
    char buf[4096];
    std::uint32_t size = sizeof(buf);
    if (_NSGetExecutablePath(buf, &size) == 0) path = buf;
#else
    path = "/proc/self/exe";
#endif
    struct stat st{};
    if (path.empty() || stat(path.c_str(), &st) != 0) return "unknown";
    return std::to_string(static_cast<long long>(st.st_size)) + "-" +
           std::to_string(static_cast<long long>(st.st_mtime));
}

// Ours alone to write: what we load from there runs with the game's rights.
bool private_to_us(const struct stat& st) {
    return st.st_uid == geteuid() && (st.st_mode & (S_IWGRP | S_IWOTH)) == 0;
}

bool secure_directory(const fs::path& dir) {
    std::error_code ec;
    if (dir.has_parent_path()) fs::create_directories(dir.parent_path(), ec);
    if (mkdir(dir.c_str(), 0700) != 0 && errno != EEXIST) return false;
    struct stat st{};
    // lstat: a link is not a directory.
    return lstat(dir.c_str(), &st) == 0 && S_ISDIR(st.st_mode) && private_to_us(st);
}

bool secure_file(const fs::path& file) {
    struct stat st{};
    return lstat(file.c_str(), &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 && private_to_us(st);
}

std::string temp_suffix() {
    static std::atomic<std::uint64_t> seq{0};
    return ".tmp." + std::to_string(static_cast<long>(getpid())) + "." + std::to_string(++seq);
}

bool write_file_atomic(const fs::path& file, std::string_view text, const fs::path& tmp) {
    {
        std::ofstream out(tmp, std::ios::binary);
        if (!out) return false;
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!out) return false;
    }
    chmod(tmp.c_str(), 0600);
    std::error_code ec;
    fs::rename(tmp, file, ec);
    if (ec) {
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

bool is_hash(std::string_view s) {
    return s.size() == 32 && std::all_of(s.begin(), s.end(), [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
           });
}

// Removes the least recently used libraries beyond the size limit, old notes and leftovers
// of interrupted compiles. Only files named the way this file names them.
void prune_cache(const fs::path& dir, const std::string& abi_hash) {
    struct Item {
        fs::file_time_type used;
        std::uintmax_t size;
        fs::path path;
    };
    std::vector<Item> libraries;
    std::uintmax_t total = 0;
    const auto now = fs::file_time_type::clock::now();
    const auto old = std::chrono::hours(24 * 30);
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code item_ec;
        const std::string name = it->path().filename().string();
        const auto used = fs::last_write_time(it->path(), item_ec);
        if (item_ec) continue;
        if (name.starts_with("include-") && is_hash(std::string_view(name).substr(8))) {
            if (name.substr(8) != abi_hash && now - used > old) fs::remove_all(it->path(), item_ec);
            continue;
        }
        if (name.size() < 33 || !is_hash(std::string_view(name).substr(0, 32))) continue;
        const std::string_view rest = std::string_view(name).substr(32);
        if (rest.starts_with(".tmp.")) {
            if (now - used > std::chrono::hours(1)) fs::remove(it->path(), item_ec);
        } else if (rest == ".failed" || rest == ".disabled") {
            if (now - used > old) fs::remove(it->path(), item_ec);
        } else if (rest == kSharedExt) {
            const std::uintmax_t size = fs::file_size(it->path(), item_ec);
            if (item_ec) continue;
            total += size;
            libraries.push_back({used, size, it->path()});
        }
    }
    std::sort(libraries.begin(), libraries.end(), [](const Item& a, const Item& b) { return a.used < b.used; });
    for (const Item& item : libraries) {
        if (total <= kCacheLimit || now - item.used < std::chrono::minutes(1)) break;
        std::error_code item_ec;
        fs::remove(item.path, item_ec);
        fs::path meta = item.path;
        fs::remove(meta.replace_extension(".meta"), item_ec);
        total -= item.size;
    }
}

// The line number if `line` begins with `<cpp_path>:<number>:`, else 0.
int line_in(std::string_view line, std::string_view cpp_path) {
    const std::size_t at = line.find(cpp_path);
    if (at == std::string_view::npos) return 0;
    std::size_t colon = at + cpp_path.size();
    if (colon >= line.size() || line[colon] != ':') return 0;
    int number = 0;
    for (++colon; colon < line.size() && line[colon] >= '0' && line[colon] <= '9'; ++colon) {
        number = number * 10 + (line[colon] - '0');
    }
    return number;
}

struct Errors {
    std::vector<int> lines; // of the generated file
    std::string first;      // the first error as printed
};

// An error in an included header counts for the line of the generated file that led to it:
// clang names it in a note after the error, GCC in the context before.
Errors parse_errors(std::string_view output, std::string_view cpp_path) {
    Errors out;
    int context = 0;
    bool unplaced = false;
    for (std::size_t pos = 0; pos < output.size();) {
        std::size_t nl = output.find('\n', pos);
        if (nl == std::string_view::npos) nl = output.size();
        const std::string_view line = output.substr(pos, nl - pos);
        pos = nl + 1;

        const int number = line_in(line, cpp_path);
        const bool error = line.find("error:") != std::string_view::npos;
        if (error) {
            if (out.first.empty()) out.first = std::string(line.substr(0, 400));
            const int at = number != 0 ? number : context;
            if (at != 0) out.lines.push_back(at);
            unplaced = at == 0;
            context = 0;
        } else if (number != 0) {
            if (unplaced && line.find("note:") != std::string_view::npos) {
                out.lines.push_back(number);
                unplaced = false;
            } else if (line.find("required from") != std::string_view::npos) {
                context = number;
            }
        }
    }
    return out;
}

struct Disabled {
    std::set<std::uint32_t> functions;
    std::set<std::uint32_t> scripts;
    std::string first_error;
};

Disabled read_disabled(const fs::path& file) {
    Disabled out;
    if (!secure_file(file)) return out;
    std::ifstream in(file);
    std::getline(in, out.first_error);
    char kind = 0;
    std::uint32_t id = 0;
    while (in >> kind >> id) (kind == 's' ? out.scripts : out.functions).insert(id);
    return out;
}

std::string write_disabled(const Disabled& disabled) {
    std::string out = disabled.first_error + "\n";
    for (const std::uint32_t id : disabled.functions) out += "f " + std::to_string(id) + "\n";
    for (const std::uint32_t id : disabled.scripts) out += "s " + std::to_string(id) + "\n";
    return out;
}

void hash_variable(Hasher128& h, const VarBinding& v) {
    h.update(v.name);
    h.update(v.cpp_type);
    h.update_u64(v.dims.size());
    for (const std::size_t d : v.dims) h.update_u64(d);
    h.update_u64((v.is_const ? 1u : 0u) | (v.is_static ? 2u : 0u) | (v.is_cstr ? 4u : 0u) |
                 (v.supported ? 8u : 0u) | (v.const_int ? 16u : 0u) | (v.const_float ? 32u : 0u) |
                 (v.const_str ? 64u : 0u));
    if (v.const_int) h.update_u64(static_cast<std::uint64_t>(*v.const_int));
    if (v.const_float) {
        std::uint64_t bits = 0;
        std::memcpy(&bits, &*v.const_float, sizeof(bits));
        h.update_u64(bits);
    }
    if (v.const_str) h.update(*v.const_str);
}

} // namespace

struct NativeCompiler::State {
    Toolchain toolchain;
    fs::path cache_dir;
    bool available = false;
    bool keep_cpp = false;
    std::string problem;

    mutable std::mutex mutex;
    std::condition_variable work;
    std::condition_variable done;
    std::deque<BuildJob> queue;
    std::vector<BuildResult> finished;
    std::size_t running = 0;
    std::atomic<bool> stop{false};
    std::atomic<bool> any_finished{false};
    std::vector<std::thread> workers;

    fs::path library(const std::string& key) const { return cache_dir / (key + kSharedExt); }
    fs::path note(const std::string& key, const char* ext) const { return cache_dir / (key + ext); }
    void write_note(const std::string& key, const char* ext, const std::string& text) const {
        write_file_atomic(note(key, ext), text, cache_dir / (key + temp_suffix() + ext));
    }

    void compile(BuildResult& result) const;
    void run();
};

// On a worker: only `result` and the constants of this object.
void NativeCompiler::State::compile(BuildResult& result) const {
    const std::string& key = result.job.key;
    const fs::path include_dir = cache_dir / ("include-" + toolchain.abi_hash);
    if (!secure_directory(cache_dir) || !secure_directory(include_dir)) {
        result.first_error = "the script cache folder is not private: " + cache_dir.string();
        return;
    }
    const std::pair<const char*, std::string_view> headers[] = {
        {"legacy_api.hpp", embedded_legacy_api_header()},
        {"native_runtime.hpp", embedded_native_runtime_header()},
    };
    for (const auto& [name, text] : headers) {
        const fs::path file = include_dir / name;
        std::error_code ec;
        if (secure_file(file) && fs::file_size(file, ec) == text.size()) continue;
        if (!write_file_atomic(file, text, cache_dir / (key + temp_suffix() + ".hpp"))) {
            result.first_error = "cannot write " + file.string();
            return;
        }
    }

    const std::string suffix = temp_suffix();
    const fs::path cpp_path = cache_dir / (key + suffix + ".cpp");
    const fs::path tmp_library = cache_dir / (key + suffix + kSharedExt);
    const std::string include_flag = "-I" + include_dir.string();

    std::vector<std::string> check = toolchain.command;
    check.insert(check.end(), {"-fsyntax-only", include_flag, cpp_path.string()});
    std::vector<std::string> build = toolchain.command;
    build.insert(build.end(), {"-shared", include_flag, cpp_path.string(), "-o", tmp_library.string()});
#if defined(__APPLE__)
    build.insert(build.end(), {"-undefined", "dynamic_lookup"});
#endif

    // What an earlier, interrupted or pruned build of the same inputs had to leave out.
    Disabled disabled = read_disabled(note(key, ".disabled"));
    TranspileBatchResult last;
    std::string rejected_lines; // with keep_cpp only
    bool compiled = false;
    bool rejected = false; // the compiler ran and said no: the same inputs will fail again
    bool generate = true;
    std::error_code ec;
    constexpr int kMaxPasses = 12;
    for (int pass = 0; pass < kMaxPasses && !stop.load(); ++pass) {
        if (generate) {
            last = transpile_batch(result.job.scripts, disabled.functions, disabled.scripts);
            std::ofstream out(cpp_path, std::ios::binary);
            if (!out) break;
            out.write(last.cpp_source.data(), static_cast<std::streamsize>(last.cpp_source.size()));
            if (!out) break;
            generate = false;
        }
        // Errors are found by checking only, which is much cheaper than compiling.
        ProcResult pr = run_process(check, kCompileTime, &stop, true);
        if (pr.exit_code == 0) {
            pr = run_process(build, kCompileTime, &stop, true);
            if (pr.exit_code == 0 && fs::exists(tmp_library, ec)) {
                compiled = true;
                break;
            }
        }
        if (pr.exit_code <= 0) {
            disabled.first_error = pr.stopped != nullptr ? pr.stopped : "the compiler did not finish";
            // A limit would stop the same inputs again at every start.
            rejected = pr.stopped != nullptr;
            break;
        }
        rejected = true;

        const Errors errors = parse_errors(pr.output, cpp_path.string());
        if (keep_cpp) rejected_lines += quote_errors(pr.output, last.cpp_source);
        if (disabled.first_error.empty()) {
            disabled.first_error = errors.first.empty() ? pr.output.substr(0, pr.output.find('\n')) : errors.first;
        }
        // Leave out the failing functions (or scripts) and try again.
        bool newly_disabled = false;
        for (const int line : errors.lines) {
            bool matched = false;
            for (const auto& span : last.fn_spans) {
                if (line >= span.start_line && line <= span.end_line) {
                    if (disabled.functions.insert(span.fn_id).second) newly_disabled = true;
                    matched = true;
                    break;
                }
            }
            if (matched) continue;
            for (const auto& span : last.script_spans) {
                if (line >= span.start_line && line <= span.end_line) {
                    if (disabled.scripts.insert(span.script_index).second) newly_disabled = true;
                    break;
                }
            }
        }
        if (!newly_disabled) break;
        write_note(key, ".disabled", write_disabled(disabled));
        generate = true;
    }

    if (!keep_cpp) {
        fs::remove(cpp_path, ec);
    } else if (!last.cpp_source.empty()) {
        // For whoever reads the kept source: what stayed interpreted, and why.
        std::string list = rejected_lines;
        for (const SkippedFunction& f : last.skipped) {
            for (const ScriptInput& script : result.job.scripts) {
                if (script.script_index == f.script_index) list += script.path + " ";
            }
            list += (f.class_name.empty() ? "" : f.class_name + "::") + f.func_name + ": " + f.reason + "\n";
        }
        write_file_atomic(cache_dir / (key + ".skipped"), list, cache_dir / (key + suffix + ".txt"));
    }
    if (!disabled.first_error.empty()) result.first_error = disabled.first_error;
    if (!compiled) {
        fs::remove(tmp_library, ec);
        if (rejected && !stop.load()) write_note(key, ".failed", "compile\n" + result.first_error + "\n");
        return;
    }

    result.functions_total = last.functions.size();
    result.functions_native = static_cast<std::size_t>(std::count_if(
        last.functions.begin(), last.functions.end(),
        [](const FunctionRecord& f) { return f.exported && !f.skipped; }));

    chmod(tmp_library.c_str(), 0700); // whatever the umask was
    fs::rename(tmp_library, library(key), ec);
    if (ec) {
        fs::remove(tmp_library, ec);
        return;
    }
    fs::remove(note(key, ".failed"), ec);
    write_note(key, ".meta",
               std::to_string(result.functions_total) + " " + std::to_string(result.functions_native) + "\n" +
                   result.first_error + "\n");
    prune_cache(cache_dir, toolchain.abi_hash);
    result.ok = true;
}

void NativeCompiler::State::run() {
    std::unique_lock lock(mutex);
    for (;;) {
        work.wait(lock, [this] { return stop.load() || !queue.empty(); });
        if (stop.load()) return;
        BuildResult result;
        result.job = std::move(queue.front());
        queue.pop_front();
        ++running;
        lock.unlock();

        const auto start = Clock::now();
        try {
            compile(result);
        } catch (const std::exception& e) {
            result.ok = false;
            result.first_error = e.what();
        }
        result.milliseconds = std::chrono::duration<double, std::milli>(Clock::now() - start).count();

        lock.lock();
        --running;
        finished.push_back(std::move(result));
        any_finished.store(true);
        done.notify_all();
    }
}

LoadedBatch::~LoadedBatch() {
    if (dl_handle != nullptr) {
        dlclose(dl_handle);
        dl_handle = nullptr;
    }
}

NativeCompiler::NativeCompiler(const std::string& cache_dir, const std::string& compiler)
    : state_(std::make_unique<State>()) {
    state_->toolchain = detect_toolchain(compiler);
    if (!state_->toolchain.ok) {
        state_->problem = "no C++20 compiler found";
        return;
    }
    state_->keep_cpp = std::getenv("OE_SCRIPT_KEEP_CPP") != nullptr;
    state_->cache_dir = cache_dir.empty() ? default_cache_dir() : cache_dir;
    if (state_->cache_dir.empty() || !secure_directory(state_->cache_dir)) {
        state_->problem = "the script cache folder cannot be used (it must be a folder of your own that "
                          "others cannot write): " +
                          state_->cache_dir.string();
        return;
    }
    state_->available = true;
}

NativeCompiler::~NativeCompiler() {
    {
        const std::lock_guard lock(state_->mutex);
        state_->stop.store(true);
        state_->queue.clear();
    }
    state_->work.notify_all();
    for (std::thread& t : state_->workers) t.join();
}

bool NativeCompiler::available() const { return state_->available; }

const std::string& NativeCompiler::problem() const { return state_->problem; }

std::string NativeCompiler::key(const std::vector<ScriptInput>& scripts) const {
    Hasher128 h;
    h.update(state_->toolchain.abi_hash);
    h.update_u64(scripts.size());
    for (const ScriptInput& sc : scripts) {
        h.update_u64(sc.script_index);
        h.update(sc.path);
        h.update(sc.ns);
        h.update_u64(static_cast<std::uint64_t>(sc.process_id));
        h.update(sc.source);
        h.update_u64(sc.globals.size());
        for (const VarBinding& g : sc.globals) hash_variable(h, g);
        h.update_u64(sc.objects.size());
        for (const ObjectMeta& o : sc.objects) {
            h.update(o.name);
            h.update(o.class_name);
            h.update(o.base);
            h.update_u64(o.members.size());
            for (const VarBinding& m : o.members) hash_variable(h, m);
        }
        h.update_u64(sc.cross_script_consts.size());
        for (const VarBinding& g : sc.cross_script_consts) hash_variable(h, g);
    }
    return h.hex();
}

BuildResult NativeCompiler::find_cached(BuildJob job) const {
    BuildResult result;
    result.job = std::move(job);
    if (!state_->available) return result;
    const std::string& key = result.job.key;
    const fs::path library = state_->library(key);
    if (secure_file(library)) {
        std::ifstream meta(state_->note(key, ".meta"));
        meta >> result.functions_total >> result.functions_native;
        meta.ignore(1000, '\n');
        std::getline(meta, result.first_error);
        std::error_code ec;
        fs::last_write_time(library, fs::file_time_type::clock::now(), ec); // used now: pruned last
        result.ok = true;
        result.cache_hit = true;
        return result;
    }
    const fs::path failed = state_->note(key, ".failed");
    if (secure_file(failed)) {
        std::ifstream in(failed);
        std::string what;
        std::getline(in, what);
        std::getline(in, result.first_error);
        // A load failure holds only for the program that saw it.
        result.cache_hit = what == "compile" || what == "load " + program_stamp();
    }
    return result;
}

void NativeCompiler::discard(const std::string& key) const {
    std::error_code ec;
    fs::remove(state_->library(key), ec);
    fs::remove(state_->note(key, ".meta"), ec);
}

void NativeCompiler::mark_failed(const std::string& key, const std::string& why) const {
    if (!state_->available) return;
    discard(key);
    state_->write_note(key, ".failed",
                       "load " + program_stamp() + "\n" + why.substr(0, why.find('\n')) + "\n");
}

void NativeCompiler::submit(BuildJob job) {
    if (!state_->available) return;
    {
        const std::lock_guard lock(state_->mutex);
        state_->queue.push_back(std::move(job));
    }
    if (state_->workers.empty()) {
        // A few compilers at most: the game runs beside them.
        const auto by_memory = static_cast<unsigned>(std::min<std::uint64_t>(physical_memory() / (kCompileMemory * 4), 4));
        const unsigned count = std::clamp(std::min(std::thread::hardware_concurrency() / 3u, by_memory), 1u, 4u);
        for (unsigned i = 0; i < count; ++i) state_->workers.emplace_back([s = state_.get()] { s->run(); });
    }
    state_->work.notify_all();
}

bool NativeCompiler::has_finished() const { return state_->any_finished.load(std::memory_order_relaxed); }

bool NativeCompiler::busy() const {
    const std::lock_guard lock(state_->mutex);
    return !state_->queue.empty() || state_->running != 0 || !state_->finished.empty();
}

std::vector<BuildResult> NativeCompiler::take_finished() {
    const std::lock_guard lock(state_->mutex);
    state_->any_finished.store(false);
    return std::exchange(state_->finished, {});
}

void NativeCompiler::wait() {
    std::unique_lock lock(state_->mutex);
    state_->done.wait(lock, [this] { return state_->queue.empty() && state_->running == 0; });
}

std::unique_ptr<LoadedBatch> NativeCompiler::load(const std::string& key,
                                                  const std::vector<std::uint32_t>& script_ids,
                                                  const OeNativeRuntime* runtime,
                                                  const SlotResolver& resolve_slot, std::string* diag_out) const {
    const auto fail = [diag_out](std::string why) {
        if (diag_out != nullptr) *diag_out = std::move(why);
        return std::unique_ptr<LoadedBatch>();
    };
    if (!state_->available) return fail(state_->problem);
    const fs::path library = state_->library(key);
    if (!secure_directory(state_->cache_dir) || !secure_file(library)) {
        return fail("the cached library is missing or not private: " + library.string());
    }
    auto batch = std::make_unique<LoadedBatch>();
    batch->dl_handle = dlopen(library.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (batch->dl_handle == nullptr) {
        const char* error = dlerror();
        return fail(error != nullptr ? error : "dlopen failed");
    }
    const auto info_fn = reinterpret_cast<OeNativeModuleInfoFn>(dlsym(batch->dl_handle, "oe_native_module_info"));
    const OeNativeModuleInfo* info = info_fn != nullptr ? info_fn() : nullptr;
    if (info == nullptr || info->abi_version != OE_NATIVE_ABI_VERSION || info->num_scripts != script_ids.size() ||
        info->bind == nullptr) {
        return fail("not a script library of this version: " + library.string());
    }
    batch->info = info;
    batch->script_ids = script_ids;
    batch->unbound.assign(script_ids.size(), false);
    batch->slot_ptrs.assign(info->num_slots, nullptr);
    batch->slot_offsets.assign(info->num_slots, 0);
    for (std::uint32_t i = 0; i < info->num_slots; ++i) {
        const OeNativeSlotDesc& desc = info->slots[i];
        if (desc.script_index >= script_ids.size()) return fail("bad slot table in " + library.string());
        // Scripts use only their own slots, so one unresolved slot spoils only its script.
        if (!resolve_slot(script_ids[desc.script_index], desc, batch->slot_ptrs[i], batch->slot_offsets[i])) {
            batch->unbound[desc.script_index] = true;
        }
    }
    info->bind(runtime, batch->script_ids.data(), batch->slot_ptrs.data(), batch->slot_offsets.data());
    return batch;
}

} // namespace oe::script::native

#endif
