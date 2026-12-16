#include "crash_log.hpp"

#include <algorithm>
#include <array>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <sys/stat.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif
#if defined(__APPLE__) || defined(__GLIBC__)
#include <execinfo.h>
#define OE_HAS_BACKTRACE 1
#endif

namespace oe::editor_app {
namespace {

// Everything the handler reads is ready before the crash: it must not allocate.
constexpr std::size_t kLines = 32, kLineBytes = 256;
std::array<std::array<char, kLineBytes>, kLines> g_lines{};
std::size_t g_next = 0;
std::filesystem::path::string_type g_file;

void put(int fd, const char* text) {
#ifdef _WIN32
    (void)_write(fd, text, static_cast<unsigned>(std::strlen(text)));
#else
    if (::write(fd, text, std::strlen(text)) < 0) {
        return;
    }
#endif
}

void report(const char* what) {
#ifdef _WIN32
    int fd = -1;
    (void)_wsopen_s(&fd, g_file.c_str(), _O_WRONLY | _O_CREAT | _O_TRUNC | _O_BINARY, _SH_DENYNO,
                    _S_IREAD | _S_IWRITE);
#else
    const int fd = ::open(g_file.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
#endif
    if (fd < 0) {
        return;
    }
    put(fd, "oe-editor crashed: ");
    put(fd, what);
    put(fd, "\n\nlast log lines:\n");
    for (std::size_t i = 0; i < kLines; ++i) {
        const auto& line = g_lines[(g_next + i) % kLines];
        if (line[0]) {
            put(fd, line.data());
            put(fd, "\n");
        }
    }
#ifdef OE_HAS_BACKTRACE
    put(fd, "\ncall stack:\n");
    void* frames[64];
    backtrace_symbols_fd(frames, backtrace(frames, 64), fd);
#endif
#ifdef _WIN32
    (void)_close(fd);
#else
    (void)::close(fd);
#endif
}

extern "C" void on_signal(int number) {
    report(number == SIGSEGV   ? "invalid memory access (SIGSEGV)"
           : number == SIGABRT ? "abort (SIGABRT)"
           : number == SIGFPE  ? "arithmetic error (SIGFPE)"
           : number == SIGILL  ? "illegal instruction (SIGILL)"
                               : "bus error (SIGBUS)");
    // The default action again, so that the system's own report is made too.
    std::signal(number, SIG_DFL);
    std::raise(number);
}

} // namespace

void install_crash_log(const std::filesystem::path& file) {
    g_file = file.native();
    for (int number : {SIGSEGV, SIGABRT, SIGFPE, SIGILL}) {
        std::signal(number, on_signal);
    }
#ifdef SIGBUS
    std::signal(SIGBUS, on_signal);
#endif
    std::set_terminate([] {
        report("unhandled C++ exception");
        std::signal(SIGABRT, SIG_DFL);
        std::abort();
    });
}

void crash_log_note(std::string_view line) {
    auto& slot = g_lines[g_next];
    const std::size_t n = std::min(line.size(), kLineBytes - 1);
    std::memcpy(slot.data(), line.data(), n);
    slot[n] = '\0';
    g_next = (g_next + 1) % kLines;
}

} // namespace oe::editor_app
