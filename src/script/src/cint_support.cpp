#include "cint_support.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace oe::script::detail {

int null_object_error(G__value* result, const char* function)
{
    const std::string message = std::string("Error: ") + function + " called on a null object";
    G__genericerror(message.c_str());
    G__setnull(result);
    return 1;
}

int null_source_error(G__value* result, const char* type)
{
    const std::string message = std::string("Error: ") + type + " copied from a null object";
    G__genericerror(message.c_str());
    G__setnull(result);
    return 1;
}

namespace {

// snprintf into a growing buffer.
template <class... Args> void append_formatted(std::string& out, const std::string& spec, Args... args)
{
    char small[256];
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
#endif
    const int n = std::snprintf(small, sizeof small, spec.c_str(), args...);
    if (n < 0) return;
    if (static_cast<std::size_t>(n) < sizeof small) {
        out.append(small, static_cast<std::size_t>(n));
        return;
    }
    std::vector<char> big(static_cast<std::size_t>(n) + 1);
    std::snprintf(big.data(), big.size(), spec.c_str(), args...);
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
    out.append(big.data(), static_cast<std::size_t>(n));
}

} // namespace

std::string format_cint_args(const char* format, const G__param* libp, int first)
{
    std::string out;
    if (format == nullptr) return out;
    int arg = first;
    for (const char* p = format; *p != '\0'; ++p) {
        if (*p != '%') {
            out += *p;
            continue;
        }
        if (p[1] == '%') {
            out += '%';
            ++p;
            continue;
        }
        std::string spec = "%";
        ++p;
        while (*p != '\0' && std::strchr("-+ #0123456789.", *p) != nullptr) spec += *p++;
        if (*p == '*') { // width from an argument: not used by any script; treat as absent
            ++p;
            if (arg < libp->paran) ++arg;
        }
        int longs = 0;
        while (*p == 'l' || *p == 'h' || *p == 'z' || *p == 'I' || *p == '6' || *p == '4') {
            if (*p == 'l' || *p == 'I') ++longs;
            ++p;
        }
        if (*p == '\0') break;
        const char conv = *p;
        if (arg >= libp->paran) {
            out += "(missing)";
            continue;
        }
        const G__value& v = libp->para[arg++];
        // The original runs on 32-bit Windows: int and long are 32 bits there, so
        // %d, %ld and %u see the low 32 bits. %lld (two 'l's) sees all 64.
        switch (conv) {
        case 'd':
        case 'i':
            if (longs >= 2) {
                append_formatted(out, spec + "lld", static_cast<long long>(G__Longlong(v)));
            } else {
                append_formatted(out, spec + "d", static_cast<int>(G__int(v)));
            }
            break;
        case 'u':
        case 'x':
        case 'X':
        case 'o':
            if (longs >= 2) {
                append_formatted(out, spec + "ll" + conv, static_cast<unsigned long long>(G__ULonglong(v)));
            } else {
                append_formatted(out, spec + conv, static_cast<unsigned int>(G__int(v)));
            }
            break;
        case 'c':
            append_formatted(out, spec + "c", static_cast<int>(G__int(v)));
            break;
        case 'f':
        case 'F':
        case 'e':
        case 'E':
        case 'g':
        case 'G':
            append_formatted(out, spec + conv, G__double(v));
            break;
        case 's': {
            const long raw = G__int(v);
            const auto addr = static_cast<std::uintptr_t>(raw);
            const char* s = (raw == -1 || (addr != 0 && addr < 4096))
                                ? nullptr
                                : reinterpret_cast<const char*>(raw);
            append_formatted(out, spec + "s", s != nullptr ? s : "(null)");
            break;
        }
        case 'p':
            append_formatted(out, std::string("%p"), reinterpret_cast<void*>(G__int(v)));
            break;
        default:
            break;
        }
    }
    return out;
}

} // namespace oe::script::detail
