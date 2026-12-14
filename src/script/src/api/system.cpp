// System: script output. The bindings have already formatted the arguments, so each
// function receives ("%s", text).
#include "host_hooks.hpp"
#include "legacy_api.hpp"

#include <cstdarg>
#include <cstdio>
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

} // namespace oe::legacy_api
