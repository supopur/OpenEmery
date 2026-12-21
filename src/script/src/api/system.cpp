// System: script output. The bindings have already formatted the arguments, so each
// function receives ("%s", text).
#include "bridge.hpp"
#include "host_hooks.hpp"
#include "legacy_api.hpp"

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <map>
#include <string>

namespace oe::legacy_api {
namespace {

std::string format(const char* fmt, va_list args)
{
    if (fmt == nullptr) return {};
    va_list copy;
    va_copy(copy, args);
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
#endif
    const int n = std::vsnprintf(nullptr, 0, fmt, copy);
    va_end(copy);
    if (n <= 0) return {};
    std::string out(static_cast<std::size_t>(n) + 1, '\0');
    std::vsnprintf(out.data(), out.size(), fmt, args);
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
    out.resize(static_cast<std::size_t>(n));
    return out;
}

using Severity = oe::script::ScriptMessage::Severity;

// The engine variables scripts set and read back (e4_*, s_language). We act on none of them.
std::map<std::string, std::string, std::less<>>& environment() {
    static std::map<std::string, std::string, std::less<>> values{{"s_language", "en"}};
    return values;
}

bool set_variable(const char* name, std::string value) {
    if (!name || !*name) {
        return false;
    }
    environment()[name] = std::move(value);
    return true;
}

} // namespace

void System::Print(const char* fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    oe::script::detail::script_output(Severity::Log, format(fmt, args));
    va_end(args);
}

void System::Log(const char* fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    oe::script::detail::script_output(Severity::Log, format(fmt, args));
    va_end(args);
}

void System::LogFile(const char* fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    oe::script::detail::script_output(Severity::Log, format(fmt, args));
    va_end(args);
}

void System::Error(const char* fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    // A script reporting a problem is not an interpreter error: the script keeps running.
    oe::script::detail::script_output(Severity::Warning, format(fmt, args));
    va_end(args);
}

const char* System::GetEnvString(const char* name) {
    const auto it = environment().find(name ? name : "");
    return it != environment().end() ? it->second.c_str() : "";
}

bool System::SetEnv(const char* name, int value) {
    return set_variable(name, std::to_string(value));
}

bool System::SetEnv(const char* name, const char* value) {
    return set_variable(name, value ? value : "");
}

bool System::SetEnv(const char* name, float value) {
    return set_variable(name, std::to_string(value));
}

unsigned int System::GetTickCount() {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<unsigned int>(std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
}

// **likely** as the radar and sound see it: a storm has lightning.
bool Weather::IsFlashing() {
    const sim::Simulation* s = bridge::simulation();
    return s && (s->weather().flash_until > s->time() || s->current_weather().now().storm > 0);
}

// **likely** seconds of wall clock since the first call; scripts only log it.
float Game::GetRealTime() {
    static const auto start = std::chrono::steady_clock::now();
    return std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
}

} // namespace oe::legacy_api
