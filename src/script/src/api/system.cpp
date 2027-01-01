// System: script output. The bindings have already formatted the arguments, so each
// function receives ("%s", text).
#include "bridge.hpp"
#include "host_hooks.hpp"
#include "legacy_api.hpp"
#include "oe/model/controls.hpp"

#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <map>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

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

bool same(std::string_view a, std::string_view b) {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    return std::ranges::equal(a, b, [&](char x, char y) { return lower(x) == lower(y); });
}

std::vector<std::string_view> words(std::string_view line) {
    constexpr std::string_view kSpace = " \t\r\n";
    std::vector<std::string_view> out;
    for (std::size_t at = line.find_first_not_of(kSpace); at != std::string_view::npos;) {
        const std::size_t end = std::min(line.find_first_of(kSpace, at), line.size());
        out.push_back(line.substr(at, end - at));
        at = line.find_first_not_of(kSpace, end);
    }
    return out;
}

void warn(std::string text) { oe::script::detail::script_output(Severity::Warning, std::move(text)); }

// invertcontrol [context] <control> <on|off>: the control does the opposite of its binding. Only
// the mouse wheel has an opposite here; that inverting swaps scrolling up and down is **likely**.
void invert_control(const std::vector<std::string_view>& args) {
    const bool on = !args.empty() && same(args.back(), "on");
    if ((args.size() != 3 && args.size() != 4) || (!on && !same(args.back(), "off"))) {
        warn("System::Execute: usage: invertcontrol [context] <control> <on|off>");
        return;
    }
    const std::string_view control = args[args.size() - 2];
    const std::uint8_t direction = same(control, "Mouse0.Z0+")   ? oe::model::kInvertWheelUp
                                   : same(control, "Mouse0.Z0-") ? oe::model::kInvertWheelDown
                                                                 : std::uint8_t{0};
    if (direction == 0 || (args.size() == 4 && !same(args[1], "ui"))) {
        warn("System::Execute: invertcontrol works only on the mouse wheel (ui Mouse0.Z0+ and Mouse0.Z0-)");
        return;
    }
    if (const sim::Simulation* s = bridge::simulation()) {
        bridge::execute(sim::cmd::InvertWheel{direction, on, s->camera_target()});
    }
}

} // namespace

// A line of the original's console. Unknown commands do nothing but say so.
void System::Execute(const char* line) {
    const auto args = words(line ? line : "");
    if (args.empty()) {
        return;
    }
    if (same(args.front(), "invertcontrol")) {
        invert_control(args);
    } else {
        warn("System::Execute: console command not supported: " + std::string(args.front()));
    }
}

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

void System::Sleep(int milliseconds) {
    if (milliseconds < 0) return;
    if (milliseconds == 0) {
        std::this_thread::yield();
        return;
    }

    // The legacy call is synchronous. Bound all such waits together so a bad script
    // cannot stall the server for seconds or hours, even by issuing many short sleeps.
    constexpr int max_wait_ms = 50;
    if (const auto* simulation = bridge::simulation()) {
        struct Budget {
            const sim::Simulation* owner = nullptr;
            std::uint64_t tick = 0;
            int left = 0;
        };
        thread_local Budget budget;
        if (budget.owner != simulation || budget.tick != simulation->tick_count()) {
            const int tick_ms = static_cast<int>(simulation->dt() * 1000.0f);
            budget = {simulation, simulation->tick_count(), std::clamp(tick_ms, 1, max_wait_ms)};
        }
        milliseconds = std::min(milliseconds, budget.left);
        budget.left -= milliseconds;
    }
    if (milliseconds > 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(std::min(milliseconds, max_wait_ms)));
    }
}

unsigned int System::GetTickCount() {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<unsigned int>(std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
}

bool Weather::IsFlashing() {
    const sim::Simulation* s = bridge::simulation();
    return s && s->weather().flash_until > s->time();
}

// **likely** seconds of wall clock since the first call; scripts only log it.
float Game::GetRealTime() {
    static const auto start = std::chrono::steady_clock::now();
    return std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
}

} // namespace oe::legacy_api
