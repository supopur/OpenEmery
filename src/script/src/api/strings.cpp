// Stdutil: the string helpers the engine gives scripts (CINT has no snprintf).
#include "host_hooks.hpp"
#include "legacy_api.hpp"

#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace oe::legacy_api {

// The bindings format the script's arguments and call this with ("%s", text).
int snprintf(char* buffer, unsigned int size, const char* format, ...)
{
    if (buffer == nullptr || size == 0 || format == nullptr) return -1;
    va_list args;
    va_start(args, format);
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
#endif
    const int n = std::vsnprintf(buffer, script::detail::output_buffer_size(buffer, size), format, args);
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
    va_end(args);
    return n;
}

// Likely strcmp: scripts compare the result with 0. Two asset paths ("mod:...") are compared as
// file names, without case: BFERF spawns "mod:.../__RD_Feuerwehr/RTW_BFE_FW_182_1.e4p" and its
// downgrade command compares GetPrototypeFileName with "mod:.../__RD_FEUERWEHR/...".
int StrCompare(const char* a, const char* b)
{
    if (a == nullptr) a = "";
    if (b == nullptr) b = "";
    if (std::strncmp(a, "mod:", 4) != 0 || std::strncmp(b, "mod:", 4) != 0) return std::strcmp(a, b);
    const auto lower = [](char c) {
        return static_cast<int>(static_cast<unsigned char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c));
    };
    while (*a != '\0' && lower(*a) == lower(*b)) {
        ++a;
        ++b;
    }
    return lower(*a) - lower(*b);
}

// Likely strstr: scripts test the result against NULL.
char* StrFind(const char* text, const char* what)
{
    if (text == nullptr || what == nullptr) return nullptr;
    return const_cast<char*>(std::strstr(text, what));
}

} // namespace oe::legacy_api
