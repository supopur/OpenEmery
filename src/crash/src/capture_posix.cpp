// macOS and Linux: the crash is recorded by the crashing process itself, in a signal handler. It uses
// only memory that was there before (the record and the alternate stack).
#include "oe/crash/crash.hpp"
#include "record.hpp"

#include <array>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <ctime>
#include <exception>
#include <initializer_list>
#include <string>

#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#include <sys/ucontext.h>
#else
#include <execinfo.h>
#include <ucontext.h>
#endif

extern char** environ;

namespace oe::crash {
namespace {

constexpr int kSignals[] = {SIGSEGV, SIGBUS, SIGABRT, SIGFPE, SIGILL, SIGTRAP};
constexpr std::size_t kHandlerStack = 128 * 1024;
bool g_watched = false;

const char* signal_name(int n) {
    switch (n) {
    case SIGSEGV:
        return "SIGSEGV";
    case SIGBUS:
        return "SIGBUS";
    case SIGABRT:
        return "SIGABRT";
    case SIGFPE:
        return "SIGFPE";
    case SIGILL:
        return "SIGILL";
    default:
        return "SIGTRAP";
    }
}

struct Registers {
    std::uintptr_t pc = 0, sp = 0, fp = 0, lr = 0;
};
Registers registers(const void* context) {
    Registers r;
    [[maybe_unused]] const auto* u = static_cast<const ucontext_t*>(context);
#if defined(__APPLE__) && defined(__arm64__)
    const auto& s = u->uc_mcontext->__ss;
    r = {s.__pc, s.__sp, s.__fp, s.__lr};
#elif defined(__APPLE__) && defined(__x86_64__)
    const auto& s = u->uc_mcontext->__ss;
    r = {s.__rip, s.__rsp, s.__rbp, 0};
#elif defined(__linux__) && defined(__x86_64__)
    const auto& g = u->uc_mcontext.gregs;
    r = {static_cast<std::uintptr_t>(g[REG_RIP]), static_cast<std::uintptr_t>(g[REG_RSP]),
         static_cast<std::uintptr_t>(g[REG_RBP]), 0};
#elif defined(__linux__) && defined(__aarch64__)
    r = {u->uc_mcontext.pc, u->uc_mcontext.sp, u->uc_mcontext.regs[29], u->uc_mcontext.regs[30]};
#endif
    return r;
}

std::uint32_t walk(const Registers& r, std::uint64_t* out) {
    std::uint32_t n = 0;
    out[n++] = r.pc;
#ifdef __APPLE__
    // Every function on macOS keeps the chain of frame pointers. backtrace() is no use here: it looks at
    // the stack it is called on, which is the handler's.
    const auto top = reinterpret_cast<std::uintptr_t>(pthread_get_stackaddr_np(pthread_self()));
    const auto bottom = top - pthread_get_stacksize_np(pthread_self());
    constexpr std::uintptr_t kAddress = 0x7fffffffffff; // without a pointer signature
    std::uintptr_t fp = r.fp;
    const auto inside = [&](std::uintptr_t p) { return p >= bottom && p + 16 <= top && p % 8 == 0; };
    // A function that calls nothing, or a call to nowhere, has its caller only in the link register.
    if (const auto lr = r.lr & kAddress; lr != 0 && (!inside(fp) || (reinterpret_cast<std::uintptr_t*>(fp)[1] & kAddress) != lr)) {
        out[n++] = lr;
    }
    while (n < kFrames && inside(fp)) {
        const auto* frame = reinterpret_cast<const std::uintptr_t*>(fp);
        const auto back = frame[1] & kAddress;
        if (back == 0) {
            break;
        }
        out[n++] = back;
        if (frame[0] <= fp) {
            break;
        }
        fp = frame[0];
    }
#else
    // Unwinds through the signal's frame; what is above it is this handler.
    void* all[kFrames + 16];
    const int count = backtrace(all, static_cast<int>(std::size(all)));
    int first = 0;
    for (int i = 0; i < count; ++i) {
        if (reinterpret_cast<std::uintptr_t>(all[i]) == r.pc) {
            first = i + 1;
        }
    }
    if (first == 0 && r.lr != 0) {
        out[n++] = r.lr;
    }
    for (int i = first; i < count && n < kFrames; ++i) {
        out[n++] = reinterpret_cast<std::uintptr_t>(all[i]);
    }
#endif
    return n;
}

void on_signal(int number, siginfo_t* info, void* context) {
    static std::atomic_flag taken = ATOMIC_FLAG_INIT;
    if (taken.test_and_set()) {
        for (;;) {
            pause(); // another thread is writing the report and will end the process
        }
    }
    // Looking up names can wait for a lock that this very thread holds. Then the process ends here,
    // with what the record has by that time.
    std::signal(SIGALRM, SIG_DFL);
    alarm(5);
    Record& r = *g_record;
    const Registers at = registers(context);
    r.crashed_at = std::time(nullptr);
    if (r.reason == 0) { // else an exception said it
        const auto fault = reinterpret_cast<std::uintptr_t>(info->si_addr);
        const bool memory = number == SIGSEGV || number == SIGBUS;
        // Just beyond the end of the stack: a function with many variables skips some of it.
        const bool stack = memory && at.sp != 0 && fault + 64 * 1024 > at.sp && fault < at.sp + 64 * 1024;
        r.reason = static_cast<std::uint32_t>(stack                ? Reason::Stack
                                              : memory             ? Reason::Memory
                                              : number == SIGFPE   ? Reason::Arithmetic
                                              : number == SIGILL   ? Reason::Instruction
                                              : Reason::Abort);
        put(r.detail, signal_name(number));
        if (memory) {
            char* p = r.detail + std::strlen(r.detail);
            std::memcpy(p, " at 0x", 6);
            p += 6;
            int shift = 60;
            while (shift > 0 && (fault >> shift) == 0) {
                shift -= 4;
            }
            for (; shift >= 0; shift -= 4) {
                *p++ = "0123456789abcdef"[(fault >> shift) & 15];
            }
            *p = 0;
        }
    }
    r.state.store(static_cast<std::uint32_t>(State::Crashed));
    r.frame_count = walk(at, r.addresses);
    for (std::uint32_t i = 0; i < r.frame_count; ++i) {
        Dl_info found{};
        if (dladdr(reinterpret_cast<void*>(r.addresses[i]), &found) && found.dli_fname) {
            const char* name = std::strrchr(found.dli_fname, '/');
            put(r.frames[i].module, name ? name + 1 : found.dli_fname);
            r.frames[i].offset = r.addresses[i] - reinterpret_cast<std::uintptr_t>(found.dli_fbase);
            put(r.frames[i].symbol, found.dli_sname ? found.dli_sname : "");
        }
    }
    if (g_script_stack) {
        g_script_stack(r.script, sizeof r.script); // may fault: the rest is already written
    }
    if (g_watched) {
        _exit(128 + number); // our window is enough, without the system's
    }
    std::signal(number, SIG_DFL);
    raise(number);
}

[[noreturn]] void on_terminate() {
    if (Record* r = g_record; r && r->reason == 0) {
        if (const auto thrown = std::current_exception()) {
            std::string what = "an exception of unknown type";
            try {
                std::rethrow_exception(thrown);
            } catch (const std::exception& e) {
                what = e.what();
            } catch (...) {
            }
            put(r->detail, "Unhandled exception: " + what);
            r->reason = static_cast<std::uint32_t>(Reason::Exception);
        }
    }
    std::abort();
}

struct HandlerStack {
    void* memory = nullptr;
    ~HandlerStack() {
        if (memory) {
            stack_t off{};
            off.ss_flags = SS_DISABLE;
            off.ss_size = kHandlerStack;
            sigaltstack(&off, nullptr);
            munmap(memory, kHandlerStack);
        }
    }
};

} // namespace

Record* map_record(const std::filesystem::path& file, bool create) {
    const int fd = ::open(file.c_str(), O_RDWR | O_CLOEXEC | (create ? O_CREAT | O_TRUNC : 0), 0600);
    if (fd < 0) {
        return nullptr;
    }
    struct stat info{};
    const bool sized = create ? ftruncate(fd, sizeof(Record)) == 0
                              : fstat(fd, &info) == 0 && info.st_size == static_cast<off_t>(sizeof(Record));
    void* memory = sized ? mmap(nullptr, sizeof(Record), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
    ::close(fd);
    if (memory == MAP_FAILED) {
        return nullptr;
    }
    auto* r = static_cast<Record*>(memory);
    if (create) {
        r->magic = kRecordMagic;
        r->version = kRecordVersion;
    } else if (r->magic != kRecordMagic || r->version != kRecordVersion) {
        munmap(memory, sizeof(Record));
        return nullptr;
    }
    return r;
}

void unmap_record(Record* record) {
    munmap(record, sizeof(Record));
}

bool process_alive(std::uint64_t pid) {
    return kill(static_cast<pid_t>(pid), 0) == 0 || errno == EPERM;
}

std::uint64_t process_id() {
    return static_cast<std::uint64_t>(getpid());
}

std::filesystem::path program_path() {
    std::error_code ec;
#ifdef __APPLE__
    char path[4096];
    std::uint32_t size = sizeof path;
    if (_NSGetExecutablePath(path, &size) != 0) {
        return {};
    }
    return std::filesystem::canonical(path, ec);
#else
    return std::filesystem::read_symlink("/proc/self/exe", ec);
#endif
}

void install_handlers() {
#ifndef __APPLE__
    void* warm[4];
    (void)backtrace(warm, 4); // loads the unwinder now, not in the handler
#endif
    struct sigaction action{};
    action.sa_sigaction = on_signal;
    action.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigfillset(&action.sa_mask);
    sigdelset(&action.sa_mask, SIGALRM);
    for (const int n : kSignals) {
        sigaction(n, &action, nullptr);
    }
    std::set_terminate(on_terminate);
}

void prepare_thread() {
    thread_local HandlerStack own;
    if (own.memory) {
        return;
    }
    void* memory = mmap(nullptr, kHandlerStack, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (memory == MAP_FAILED) {
        return;
    }
    stack_t stack{};
    stack.ss_sp = memory;
    stack.ss_size = kHandlerStack;
    if (sigaltstack(&stack, nullptr) == 0) {
        own.memory = memory;
    } else {
        munmap(memory, kHandlerStack);
    }
}

// The watcher reads from a pipe whose other end only this process holds: it ends when we do.
bool start_squasher(const std::filesystem::path& squasher, const std::filesystem::path& record, bool watch) {
    int ends[2] = {-1, -1};
    if (watch) {
        if (pipe(ends) != 0) {
            return false;
        }
        for (const int fd : ends) {
            fcntl(fd, F_SETFD, FD_CLOEXEC);
        }
    }
    posix_spawn_file_actions_t files;
    posix_spawn_file_actions_init(&files);
    if (watch) {
        posix_spawn_file_actions_adddup2(&files, ends[0], STDIN_FILENO);
    }
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    // A process group of its own: Ctrl+C in a terminal is for the game only.
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
    posix_spawnattr_setpgroup(&attributes, 0);
    std::string program = squasher.string(), mode = watch ? "--watch" : "--open", file = record.string();
    std::array<char*, 4> arguments{program.data(), mode.data(), file.data(), nullptr};
    pid_t child = 0;
    const bool started = posix_spawn(&child, program.c_str(), &files, &attributes, arguments.data(), environ) == 0;
    posix_spawnattr_destroy(&attributes);
    posix_spawn_file_actions_destroy(&files);
    if (watch) {
        ::close(ends[0]);
        if (!started) {
            ::close(ends[1]);
        }
        g_watched = started;
    }
    return started;
}

} // namespace oe::crash
