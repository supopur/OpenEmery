#include "oe/crash/report.hpp"
#include "record.hpp"

#include <cerrno>
#include <cstdlib>
#include <fstream>

#include <cxxabi.h>
#include <pwd.h>
#include <sys/utsname.h>
#include <unistd.h>
#ifdef __APPLE__
#include <sys/sysctl.h>
#endif

namespace oe::crash {
namespace {

#ifdef __APPLE__
std::string system_value(const char* name) {
    char text[256] = {};
    std::size_t size = sizeof text - 1;
    return sysctlbyname(name, text, &size, nullptr, 0) == 0 ? std::string(text) : std::string();
}
#else
// The value after `key` and a separator in a file such as /etc/os-release.
std::string file_value(const char* file, std::string_view key, char separator) {
    std::ifstream in(file);
    for (std::string line; std::getline(in, line);) {
        const auto at = line.find(separator);
        if (at == std::string::npos || !line.starts_with(key)) {
            continue;
        }
        std::string value = line.substr(at + 1);
        std::erase(value, '"');
        const auto first = value.find_first_not_of(" \t");
        return first == std::string::npos ? std::string() : value.substr(first);
    }
    return {};
}
#endif

} // namespace

bool wait_for_crash(const std::filesystem::path& record) {
    char byte;
    for (;;) {
        const auto n = ::read(STDIN_FILENO, &byte, 1);
        if (n == 0 || (n < 0 && errno != EINTR)) {
            break;
        }
    }
    Record* r = map_record(record, false);
    if (!r) {
        return false;
    }
    const bool crashed = r->state.load() == static_cast<std::uint32_t>(State::Crashed);
    unmap_record(r);
    return crashed;
}

void add_system_facts(Report& report) {
    std::string system, cpu;
    utsname name{};
    uname(&name);
#ifdef __APPLE__
    system = "macOS " + system_value("kern.osproductversion");
    cpu = system_value("machdep.cpu.brand_string");
#else
    system = file_value("/etc/os-release", "PRETTY_NAME", '=');
    if (system.empty()) {
        system = "Linux";
    }
    system += std::string(", kernel ") + name.release;
    cpu = file_value("/proc/cpuinfo", "model name", ':');
#endif
    report.facts.emplace_back("System", system + ", " + name.machine);
    report.facts.emplace_back("Processor", cpu + ", " + std::to_string(sysconf(_SC_NPROCESSORS_ONLN)) + " threads");
    const auto bytes = static_cast<double>(sysconf(_SC_PHYS_PAGES)) * static_cast<double>(sysconf(_SC_PAGESIZE));
    report.facts.emplace_back("Memory", std::to_string(static_cast<int>(bytes / (1 << 30) + 0.5)) + " GB");
    for (Frame& f : report.frames) {
        int failed = 0;
        if (char* text = f.symbol.starts_with("_Z") ? abi::__cxa_demangle(f.symbol.c_str(), nullptr, nullptr, &failed)
                                                    : nullptr) {
            f.symbol = text;
            std::free(text);
        }
    }
}

Private private_names() {
    Private p;
    if (const char* home = std::getenv("HOME")) {
        p.home = home;
    }
    if (const passwd* user = getpwuid(getuid())) {
        p.user = user->pw_name;
    }
    char host[256] = {};
    if (gethostname(host, sizeof host - 1) == 0) {
        p.computer = host;
        p.computer = p.computer.substr(0, p.computer.find('.'));
    }
    return p;
}

} // namespace oe::crash
