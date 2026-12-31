#pragma once
// Shared ABI between LegacyScriptHost (host process) and natively compiled legacy
// script shared libraries (.dylib / .so).
//
// When OE_NATIVE_SCRIPT_TU is defined (inside generated script C++ translation units),
// this header also brings in legacy_api.hpp and the inline runtime helpers that emulate
// Emergency 4's CINT dialect (string ==/!=, null-object containment, integer div-by-zero
// containment, watchdog checks, rvalue address-of, CINT bool slots, and script
// object base views).

#include <cstddef>
#include <cstdint>

inline constexpr std::uint32_t OE_NATIVE_ABI_VERSION = 2;

enum class OeNativeValKind : std::uint32_t {
    Void = 0,
    Bool = 1,
    Int64 = 2,
    Double = 3,
    CStr = 4,
    Ptr = 5,
};

struct OeNativeVal {
    OeNativeValKind kind = OeNativeValKind::Void;
    std::int64_t i64 = 0;
    double f64 = 0.0;
    void* ptr = nullptr;
    const char* type_name = nullptr;
};

struct OeNativeError {
    int failed = 0;
    int line = 0;
    char file[256] = {};
    char running[512] = {};
    char message[512] = {};
};

struct OeNativeRuntime {
    std::uint32_t abi_version = OE_NATIVE_ABI_VERSION;
    // Returns non-zero when the active call deadline has expired.
    int (*check_deadline)() = nullptr;
    // Registers a writable literal buffer's capacity for snprintf / GetGameString.
    void (*register_literal_cap)(const char* ptr, std::size_t cap) = nullptr;
    // Calls back into CINT for a function/method that fell back to the interpreter.
    // Returns 0 on success, non-zero on error.
    int (*call_cint)(std::uint32_t script_id, const char* object_name, const char* func_name,
                     int argc, const OeNativeVal* argv, OeNativeVal* out_ret,
                     OeNativeError* out_err) = nullptr;
};

struct OeNativeFnEntry {
    std::uint32_t script_index = 0;
    const char* object_name = ""; // empty for free functions
    const char* func_name = "";
    int min_args = 0;
    int max_args = 0;
    int (*invoke)(void* this_obj, int argc, const OeNativeVal* argv, OeNativeVal* out_ret,
                  OeNativeError* out_err) = nullptr;
};

struct OeNativeSlotDesc {
    std::uint32_t script_index = 0;
    const char* object_name = ""; // empty for namespace globals
    const char* member_name = ""; // variable or member name (empty for object base ptr)
    int is_base_ptr = 0;          // 1 = CommandScript/MissionScript/EditorScript base address
    int is_offset = 0;            // 1 = byte offset of member inside CINT object instance
};

struct OeNativeModuleInfo {
    std::uint32_t abi_version = OE_NATIVE_ABI_VERSION;
    std::uint32_t num_scripts = 0;
    std::uint32_t num_slots = 0;
    const OeNativeSlotDesc* slots = nullptr;
    std::uint32_t num_functions = 0;
    const OeNativeFnEntry* functions = nullptr;
    void (*bind)(const OeNativeRuntime* rt, const std::uint32_t* script_ids, void** slots,
                 const std::ptrdiff_t* offsets) = nullptr;
};

using OeNativeModuleInfoFn = const OeNativeModuleInfo* (*)();

// ---------------------------------------------------------------------------
// Everything below is compiled ONLY inside generated native script .cpp TUs.
// ---------------------------------------------------------------------------
#ifdef OE_NATIVE_SCRIPT_TU

#if !defined(__clang__)
// Script semantics rely on Clang: arguments evaluated left to right, as CINT does (GCC
// goes right to left). With another compiler the scripts stay in CINT.
#error "native scripts need Clang"
#endif

#include "legacy_api.hpp"

#include <cmath>
#include <exception>
#include <limits>
#include <string>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <type_traits>
#include <utility>

#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-value"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wfloat-conversion"
#pragma GCC diagnostic ignored "-Wdouble-promotion"
#pragma GCC diagnostic ignored "-Wformat"
#pragma GCC diagnostic ignored "-Wformat-security"
#pragma GCC diagnostic ignored "-Wformat-extra-args"
#pragma GCC diagnostic ignored "-Wswitch"
#pragma GCC diagnostic ignored "-Wreturn-type"
#pragma GCC diagnostic ignored "-Wparentheses"
#pragma GCC diagnostic ignored "-Wdangling-else"
#pragma GCC diagnostic ignored "-Wlogical-op-parentheses"
#pragma GCC diagnostic ignored "-Wbitwise-op-parentheses"
#pragma GCC diagnostic ignored "-Wshift-op-parentheses"
#pragma GCC diagnostic ignored "-Wuninitialized"
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#if defined(__clang__)
#pragma GCC diagnostic ignored "-Wwritable-strings"
#pragma GCC diagnostic ignored "-Wconstant-conversion"
#pragma GCC diagnostic ignored "-Wliteral-conversion"
#pragma GCC diagnostic ignored "-Wbool-conversion"
#pragma GCC diagnostic ignored "-Wnull-conversion"
#pragma GCC diagnostic ignored "-Winteger-overflow"
#pragma GCC diagnostic ignored "-Warray-bounds"
#pragma GCC diagnostic ignored "-Wsometimes-uninitialized"
#endif
#endif

namespace oe_rt {

using namespace ::oe::legacy_api;

inline const OeNativeRuntime* g_rt = nullptr;
// CINT refuses a call when more than 128 functions are running (G__DEFAULT_MAX_STACK_DEPTH).
inline constexpr int kMaxDepth = 128;
// The script thread's stack may be small: stop well before its end.
inline constexpr std::uintptr_t kMaxStackBytes = 384 * 1024;
inline const char* g_frames[kMaxDepth + 1] = {};
inline int g_depth = 0;
inline std::uintptr_t g_stack_base = 0;

struct Abort {
    const char* file;
    int line;
    char message[256]; // a copy: the caller's text may be on the stack this leaves
    char running[512];
};

inline void format_running(char* dst, std::size_t cap) noexcept {
    if (!dst || cap == 0) return;
    dst[0] = '\0';
    std::size_t pos = 0;
    for (int i = 0; i < g_depth && pos + 1 < cap; ++i) {
        if (!g_frames[i]) continue;
        if (pos > 0) {
            const char* sep = " > ";
            for (const char* s = sep; *s && pos + 1 < cap; ++s) dst[pos++] = *s;
        }
        for (const char* s = g_frames[i]; *s && pos + 1 < cap; ++s) dst[pos++] = *s;
    }
    dst[pos] = '\0';
}

[[noreturn]] inline void abort_script(const char* file, int line, const char* message) {
    Abort a{};
    a.file = file ? file : "";
    a.line = line;
    std::snprintf(a.message, sizeof(a.message), "%s", message ? message : "script error");
    format_running(a.running, sizeof(a.running));
    throw a;
}

struct Frame {
    Frame(const char* name, const char* file, int line) {
        const auto here = reinterpret_cast<std::uintptr_t>(__builtin_frame_address(0));
        if (g_depth == 0) g_stack_base = here;
        if (__builtin_expect(g_depth > kMaxDepth ||
                                 (g_stack_base > here && g_stack_base - here > kMaxStackBytes),
                             0)) {
            abort_script(file, line, "Error: Stack depth exceeded 128");
        }
        g_frames[g_depth++] = name;
    }
    ~Frame() noexcept { --g_depth; }
    Frame(const Frame&) = delete;
    Frame& operator=(const Frame&) = delete;
};

// A `bool` variable in CINT's memory: one byte (legacy_host.cpp checks that CINT is not built
// with G__BOOL4BYTE), normalised on every store as CINT does.
struct OeBool {
    unsigned char raw;
    operator bool() const noexcept { return raw != 0; }
    OeBool& operator=(bool b) noexcept {
        raw = b ? 1 : 0;
        return *this;
    }
    OeBool& operator=(int v) noexcept {
        raw = v ? 1 : 0;
        return *this;
    }
    OeBool& operator=(const OeBool& o) noexcept {
        raw = o.raw ? 1 : 0;
        return *this;
    }
    bool operator!() const noexcept { return raw == 0; }
    OeBool& operator&=(bool b) noexcept {
        raw = (raw != 0 && b) ? 1 : 0;
        return *this;
    }
    OeBool& operator|=(bool b) noexcept {
        raw = (raw != 0 || b) ? 1 : 0;
        return *this;
    }
};
static_assert(sizeof(OeBool) == 1);

inline bool operator==(const OeBool& a, const OeBool& b) noexcept { return (a.raw != 0) == (b.raw != 0); }
inline bool operator!=(const OeBool& a, const OeBool& b) noexcept { return (a.raw != 0) != (b.raw != 0); }
inline bool operator==(const OeBool& a, bool b) noexcept { return (a.raw != 0) == b; }
inline bool operator==(bool a, const OeBool& b) noexcept { return a == (b.raw != 0); }
inline bool operator!=(const OeBool& a, bool b) noexcept { return (a.raw != 0) != b; }
inline bool operator!=(bool a, const OeBool& b) noexcept { return a != (b.raw != 0); }
inline bool operator==(const OeBool& a, int b) noexcept { return (a.raw != 0) == (b != 0); }
inline bool operator==(int a, const OeBool& b) noexcept { return (a != 0) == (b.raw != 0); }
inline bool operator!=(const OeBool& a, int b) noexcept { return (a.raw != 0) != (b != 0); }
inline bool operator!=(int a, const OeBool& b) noexcept { return (a != 0) != (b.raw != 0); }

// String equality matching CINT change 17: non-null char* / char[] / string literals
// compare by text (strcmp); comparing against NULL / 0 / nullptr is a pointer check.
template <typename T>
inline constexpr bool is_cstr_v =
    std::is_same_v<std::decay_t<T>, const char*> || std::is_same_v<std::decay_t<T>, char*>;

inline bool eq(const char* a, const char* b) noexcept {
    if (a == b) return true;
    if (!a || !b) return false;
    return std::strcmp(a, b) == 0;
}
inline bool eq(const char* a, std::nullptr_t) noexcept { return a == nullptr; }
inline bool eq(std::nullptr_t, const char* b) noexcept { return b == nullptr; }
inline bool eq(const char* a, int b) noexcept { return b == 0 ? (a == nullptr) : false; }
inline bool eq(int a, const char* b) noexcept { return a == 0 ? (b == nullptr) : false; }
inline bool eq(const char* a, long b) noexcept { return b == 0 ? (a == nullptr) : false; }
inline bool eq(long a, const char* b) noexcept { return a == 0 ? (b == nullptr) : false; }
inline bool eq(const char* a, long long b) noexcept { return b == 0 ? (a == nullptr) : false; }
inline bool eq(long long a, const char* b) noexcept { return a == 0 ? (b == nullptr) : false; }

template <typename A, typename B>
requires(!is_cstr_v<A> && !is_cstr_v<B> &&
         (requires(const A& x, const B& y) { x == y; } ||
          (std::is_pointer_v<std::decay_t<A>> && std::is_integral_v<std::decay_t<B>>) ||
          (std::is_integral_v<std::decay_t<A>> && std::is_pointer_v<std::decay_t<B>>)))
inline constexpr bool eq(const A& a, const B& b) noexcept {
    if constexpr (std::is_pointer_v<std::decay_t<A>> && std::is_integral_v<std::decay_t<B>>) {
        return b == 0 ? (a == nullptr) : false;
    } else if constexpr (std::is_integral_v<std::decay_t<A>> && std::is_pointer_v<std::decay_t<B>>) {
        return a == 0 ? (b == nullptr) : false;
    } else {
        return a == b;
    }
}

template <typename A, typename B>
requires requires(const A& x, const B& y) { eq(x, y); }
inline constexpr bool neq(const A& a, const B& b) noexcept {
    return !eq(a, b);
}

// Null pointer containment: never dereference null or small sentinel addresses (< 4096).
template <typename T>
inline T* ptr(T* p, const char* file, int line) {
    if (__builtin_expect(reinterpret_cast<std::uintptr_t>(p) < 4096u, 0)) {
        abort_script(file, line, "called on a null object");
    }
    return p;
}

// Address-of helper that also accepts temporary rvalues (e.g. `Vehicle v(&Game::GetActor(id))`).
template <typename T>
inline T* addr(T& x) noexcept {
    return &x;
}
template <typename T>
inline const T* addr(const T& x) noexcept {
    return &x;
}
template <typename T>
inline T* addr(T&& x) noexcept {
    return &x;
}

// Only an lvalue's address may be stored: a temporary's would dangle.
template <typename T>
inline T* lvalue_addr(T& x) noexcept {
    return &x;
}
template <typename T>
T* lvalue_addr(const T&& x) = delete;

// CINT binds a temporary to a non-const reference parameter.
template <typename T>
inline T& lv(T&& x) noexcept {
    return x;
}

// CINT passes a `const char*` where `char*` is wanted. Everything else passes through.
template <typename T>
inline T&& nc(T&& x) noexcept {
    return std::forward<T>(x);
}
inline char* nc(const char* x) noexcept {
    return const_cast<char*>(x);
}

// `(int)x` / `int(x)`. A float out of range is undefined in C++; CINT converts to a 64-bit
// integer first and truncates.
template <typename To, typename From>
requires requires(From x) { (To)x; }
inline constexpr To to_int(From&& v) {
    if constexpr (std::is_floating_point_v<std::remove_cvref_t<From>>) {
        if (v != v) return To(0);
        if (v >= 9223372036854775807.0) return static_cast<To>(std::numeric_limits<long long>::max());
        if (v <= -9223372036854775807.0) return static_cast<To>(std::numeric_limits<long long>::min());
        return static_cast<To>(static_cast<long long>(v));
    } else {
        return (To)v;
    }
}

// Subscripts. An array of known extent is checked as CINT checks it (var.cxx): the
// linearised index of all dimensions against the number of elements. A pointer has no
// extent and is only checked for null.
[[noreturn]] inline void index_error(const char* file, int line, long long index) {
    char message[96];
    std::snprintf(message, sizeof(message), "Error: Array index out of range -> [%lld]", index);
    abort_script(file, line, message);
}

template <bool End, typename A, typename I, typename... Rest>
inline decltype(auto) subscript(const char* file, int line, A&& a, I index, Rest... rest);

// `a` is (part of) an array; `linear` counts the elements of the dimensions already taken.
template <bool End, typename T, std::size_t N, typename I, typename... Rest>
inline decltype(auto) subscript_array(const char* file, int line, long long linear, long long total, T (&a)[N],
                                      I index, Rest... rest) {
    const long long stride = static_cast<long long>(sizeof(T) / sizeof(std::remove_all_extents_t<T>));
    const long long i = static_cast<long long>(index);
    // Bounding i first keeps the multiplication from overflowing.
    if (__builtin_expect(i < -total || i > total, 0)) index_error(file, line, i);
    linear += i * stride;
    if constexpr (sizeof...(Rest) > 0 && std::is_array_v<T>) {
        return subscript_array<End>(file, line, linear, total, *(a + i), rest...);
    } else {
        if (__builtin_expect(linear < 0 || linear > total || (linear == total && !End), 0)) {
            index_error(file, line, linear);
        }
        if constexpr (sizeof...(Rest) > 0) {
            return subscript<End>(file, line, *(a + i), rest...); // an array of pointers
        } else {
            return (*(a + i));
        }
    }
}

template <bool End, typename A, typename I, typename... Rest>
inline decltype(auto) subscript(const char* file, int line, A&& a, I index, Rest... rest) {
    if constexpr (std::is_array_v<std::remove_reference_t<A>>) {
        using Array = std::remove_reference_t<A>;
        const long long total = static_cast<long long>(sizeof(Array) / sizeof(std::remove_all_extents_t<Array>));
        return subscript_array<End>(file, line, 0, total, a, index, rest...);
    } else if constexpr (std::is_pointer_v<std::remove_cvref_t<A>>) {
        if (__builtin_expect(reinterpret_cast<std::uintptr_t>(a) < 4096u, 0)) {
            abort_script(file, line, "called on a null object");
        }
        if constexpr (sizeof...(Rest) > 0) {
            return subscript<End>(file, line, a[static_cast<long long>(index)], rest...);
        } else {
            return (a[static_cast<long long>(index)]);
        }
    } else {
        if constexpr (sizeof...(Rest) > 0) {
            return subscript<End>(file, line, a[index], rest...);
        } else {
            return a[index];
        }
    }
}

template <typename A, typename I, typename... Rest>
requires(std::is_array_v<std::remove_reference_t<A>> || std::is_pointer_v<std::remove_cvref_t<A>> ||
         requires(A&& x, I i) { x[i]; })
inline decltype(auto) at(const char* file, int line, A&& a, I index, Rest... rest) {
    return subscript<false>(file, line, std::forward<A>(a), index, rest...);
}
// For `&a[n]`, where n may be the element count.
template <typename A, typename I, typename... Rest>
requires(std::is_array_v<std::remove_reference_t<A>> || std::is_pointer_v<std::remove_cvref_t<A>> ||
         requires(A&& x, I i) { x[i]; })
inline decltype(auto) at_end(const char* file, int line, A&& a, I index, Rest... rest) {
    return subscript<true>(file, line, std::forward<A>(a), index, rest...);
}

// Integer division: by zero is a script error; by -1 wraps (INT_MIN / -1 is undefined in
// C++, CINT computes it in 64 bits and truncates).
template <typename A, typename B>
requires requires(A a, B b) { +a / +b; }
inline constexpr auto div(A&& a, B&& b, const char* file, int line) {
    if constexpr (std::is_floating_point_v<std::decay_t<A>> || std::is_floating_point_v<std::decay_t<B>>) {
        return a / b;
    } else {
        const auto x = +a;
        const auto y = +b;
        if (__builtin_expect(y == 0, 0)) abort_script(file, line, "divided by zero");
        using R = std::remove_cvref_t<decltype(x / y)>;
        if constexpr (std::is_signed_v<R>) {
            if (static_cast<R>(y) == R(-1)) {
                return static_cast<R>(0ULL - static_cast<unsigned long long>(x));
            }
        }
        return static_cast<R>(x / y);
    }
}

template <typename A, typename B>
requires requires(A a, B b) { +a % +b; }
inline constexpr auto mod(A&& a, B&& b, const char* file, int line) {
    const auto x = +a;
    const auto y = +b;
    if (__builtin_expect(y == 0, 0)) abort_script(file, line, "divided by zero");
    using R = std::remove_cvref_t<decltype(x % y)>;
    if constexpr (std::is_signed_v<R>) {
        if (static_cast<R>(y) == R(-1)) return R(0);
    }
    return static_cast<R>(x % y);
}

template <typename A, typename B>
requires requires(A a, B b) { a = static_cast<A>(+a / +b); }
inline A& div_assign(A& a, B&& b, const char* file, int line) {
    a = static_cast<A>(div(a, b, file, line));
    return a;
}

template <typename A, typename B>
requires requires(A a, B b) { a = static_cast<A>(+a % +b); }
inline A& mod_assign(A& a, B&& b, const char* file, int line) {
    a = static_cast<A>(mod(a, b, file, line));
    return a;
}

// Shifts as CINT does them: in 64 bits, the count taken modulo 64, then truncated.
template <typename A, typename B>
requires requires(A a, B b) { +a << +b; }
inline constexpr auto shl(A a, B b) {
    const auto x = +a;
    const unsigned n = static_cast<unsigned>(+b) & 63u;
    return static_cast<std::remove_const_t<decltype(x)>>(static_cast<unsigned long long>(x) << n);
}

template <typename A, typename B>
requires requires(A a, B b) { +a >> +b; }
inline constexpr auto shr(A a, B b) {
    const auto x = +a;
    using R = std::remove_const_t<decltype(x)>;
    const unsigned n = static_cast<unsigned>(+b) & 63u;
    if constexpr (std::is_signed_v<R>) {
        return static_cast<R>(static_cast<long long>(x) >> n);
    } else {
        return static_cast<R>(static_cast<unsigned long long>(x) >> n);
    }
}

template <typename A, typename B>
requires requires(A a, B b) { a = static_cast<A>(+a << +b); }
inline A& shl_assign(A& a, B b) {
    a = static_cast<A>(shl(a, b));
    return a;
}

template <typename A, typename B>
requires requires(A a, B b) { a = static_cast<A>(+a >> +b); }
inline A& shr_assign(A& a, B b) {
    a = static_cast<A>(shr(a, b));
    return a;
}

// Tells the host how many bytes a writable literal holds, terminator included.
inline void lit_cap(const char* text, std::size_t capacity) {
    if (g_rt && g_rt->register_literal_cap) g_rt->register_literal_cap(text, capacity);
}

// The variadic API functions. The CINT stubs format the arguments themselves
// (cint_support.cpp, format_cint_args); this is the same formatting for typed values.
struct FormatArg {
    long long i = 0;
    double d = 0.0;
};

template <typename T>
inline FormatArg format_arg(const T& v) {
    FormatArg a;
    if constexpr (std::is_array_v<T> || std::is_pointer_v<T>) {
        a.i = static_cast<long long>(reinterpret_cast<std::uintptr_t>(static_cast<const void*>(v)));
        a.d = static_cast<double>(a.i);
    } else if constexpr (std::is_null_pointer_v<T>) {
        a.i = 0;
    } else if constexpr (std::is_floating_point_v<T>) {
        a.d = static_cast<double>(v);
        a.i = to_int<long long>(a.d);
    } else if constexpr (std::is_same_v<T, OeBool>) {
        a.i = v.raw;
        a.d = static_cast<double>(a.i);
    } else if constexpr (std::is_integral_v<T> || std::is_enum_v<T>) {
        a.i = static_cast<long long>(v);
        a.d = static_cast<double>(v);
    } else {
        a.i = static_cast<long long>(reinterpret_cast<std::uintptr_t>(static_cast<const void*>(&v)));
    }
    return a;
}

template <typename T>
inline void append_spec(std::string& out, const std::string& spec, T value) {
    const int n = std::snprintf(nullptr, 0, spec.c_str(), value);
    if (n <= 0) return;
    const std::size_t old = out.size();
    out.resize(old + static_cast<std::size_t>(n) + 1);
    std::snprintf(out.data() + old, static_cast<std::size_t>(n) + 1, spec.c_str(), value);
    out.resize(old + static_cast<std::size_t>(n));
}

inline std::string format_text(const char* format, const FormatArg* args, int count) {
    std::string out;
    if (format == nullptr) return out;
    int arg = 0;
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
        if (*p == '*') {
            ++p;
            if (arg < count) ++arg;
        }
        int longs = 0;
        while (*p == 'l' || *p == 'h' || *p == 'z' || *p == 'I' || *p == '6' || *p == '4') {
            if (*p == 'l' || *p == 'I') ++longs;
            ++p;
        }
        if (*p == '\0') break;
        const char conv = *p;
        if (arg >= count) {
            out += "(missing)";
            continue;
        }
        const FormatArg& v = args[arg++];
        switch (conv) {
        case 'd':
        case 'i':
            if (longs >= 2) append_spec(out, spec + "lld", v.i);
            else append_spec(out, spec + "d", static_cast<int>(v.i));
            break;
        case 'u':
        case 'x':
        case 'X':
        case 'o':
            if (longs >= 2) append_spec(out, spec + "ll" + conv, static_cast<unsigned long long>(v.i));
            else append_spec(out, spec + conv, static_cast<unsigned int>(v.i));
            break;
        case 'c': append_spec(out, spec + "c", static_cast<int>(v.i)); break;
        case 'f':
        case 'F':
        case 'e':
        case 'E':
        case 'g':
        case 'G': append_spec(out, spec + conv, v.d); break;
        case 's': {
            const auto address = static_cast<std::uintptr_t>(v.i);
            const char* text = v.i == -1 || address < 4096 ? nullptr : reinterpret_cast<const char*>(address);
            append_spec(out, spec + "s", text != nullptr ? text : "(null)");
            break;
        }
        case 'p':
            append_spec(out, std::string("%p"), reinterpret_cast<void*>(static_cast<std::uintptr_t>(v.i)));
            break;
        default: break;
        }
    }
    return out;
}

template <typename... A>
inline std::string format_values(const char* format, const A&... values) {
    const FormatArg args[] = {format_arg(values)..., FormatArg{}};
    return format_text(format, args, static_cast<int>(sizeof...(A)));
}

template <typename... A>
inline int fmt_snprintf(char* dst, unsigned int size, const char* format, const A&... values) {
    const std::string text = format_values(format, values...);
    return ::oe::legacy_api::snprintf(dst, size, "%s", text.c_str());
}

#define OE_RT_FMT_SYSTEM(name)                                                   \
    template <typename... A>                                                     \
    inline void fmt_##name(const char* format, const A&... values) {             \
        const std::string text = format_values(format, values...);               \
        ::oe::legacy_api::System::name("%s", text.c_str());                      \
    }
OE_RT_FMT_SYSTEM(Print)
OE_RT_FMT_SYSTEM(Error)
OE_RT_FMT_SYSTEM(Log)
OE_RT_FMT_SYSTEM(LogFile)
#undef OE_RT_FMT_SYSTEM

// Loop watchdog check: every 1024 iterations, ask the host if the deadline expired.
inline void loop_tick(std::uint32_t& ticks, const char* file, int line) {
    if (__builtin_expect((++ticks & 1023u) == 0u, 0)) {
        if (g_rt && g_rt->check_deadline && g_rt->check_deadline() != 0) {
            abort_script(file, line, "script stopped by the watchdog");
        }
    }
}

// Safe copy into a hoisted char buffer (for redeclared `char s[] = "..."`).
template <std::size_t N>
inline void strcpy_lit(char (&dst)[N], const char* src) noexcept {
    if (!src) {
        dst[0] = '\0';
        return;
    }
    const std::size_t len = std::strlen(src);
    const std::size_t n = len < N ? len : (N - 1);
    std::memcpy(dst, src, n);
    dst[n] = '\0';
}

// Implicit Actor construction / return from Actor* (Montana 2.5 `return &local;`).
template <typename Ret, typename T>
requires(requires(T&& x) { static_cast<Ret>(std::forward<T>(x)); } ||
         (std::is_same_v<Ret, Actor> && std::is_pointer_v<std::remove_cvref_t<T>>))
inline Ret ret_conv(T&& v) {
    using DT = std::remove_cvref_t<T>;
    if constexpr (std::is_same_v<Ret, Actor> && std::is_pointer_v<DT> &&
                  std::is_base_of_v<Actor, std::remove_cv_t<std::remove_pointer_t<DT>>>) {
        if (reinterpret_cast<std::uintptr_t>(v) < 4096u) return Actor{};
        return *v;
    } else {
        return static_cast<Ret>(std::forward<T>(v));
    }
}

// Argument extraction from OeNativeVal at the extern "C" entry trampoline.
template <typename T>
requires std::is_default_constructible_v<std::remove_cvref_t<T>>
inline T arg(const OeNativeVal& v) {
    using D = std::remove_cvref_t<T>;
    if constexpr (std::is_same_v<D, bool>) {
        return v.kind == OeNativeValKind::Double ? (v.f64 != 0.0) : (v.i64 != 0);
    } else if constexpr (std::is_same_v<D, const char*> || std::is_same_v<D, char*>) {
        if (v.kind == OeNativeValKind::CStr || v.kind == OeNativeValKind::Ptr) {
            return const_cast<D>(static_cast<const char*>(v.ptr));
        }
        return nullptr;
    } else if constexpr (std::is_pointer_v<D>) {
        if (v.kind == OeNativeValKind::Ptr || v.kind == OeNativeValKind::CStr) {
            return static_cast<D>(v.ptr);
        }
        return nullptr;
    } else if constexpr (std::is_floating_point_v<D>) {
        return v.kind == OeNativeValKind::Double ? static_cast<D>(v.f64) : static_cast<D>(v.i64);
    } else if constexpr (std::is_integral_v<D> || std::is_enum_v<D>) {
        return v.kind == OeNativeValKind::Double ? static_cast<D>(v.f64) : static_cast<D>(v.i64);
    } else {
        // Class/struct passed by value or reference via pointer in ObjectRef.
        if (v.kind == OeNativeValKind::Ptr && reinterpret_cast<std::uintptr_t>(v.ptr) >= 4096u) {
            return *static_cast<D*>(v.ptr);
        }
        return D{};
    }
}

template <typename T>
inline T& arg_ref(const OeNativeVal& v) {
    using D = std::remove_cv_t<T>;
    static thread_local D fallback{};
    if (v.kind == OeNativeValKind::Ptr && reinterpret_cast<std::uintptr_t>(v.ptr) >= 4096u) {
        return *static_cast<D*>(v.ptr);
    }
    fallback = D{};
    return fallback;
}

inline void store_void(OeNativeVal* out) noexcept {
    if (out) out->kind = OeNativeValKind::Void;
}

template <typename T>
inline void store_ret(OeNativeVal* out, T&& val) noexcept {
    if (!out) return;
    using D = std::remove_cvref_t<T>;
    if constexpr (std::is_same_v<D, bool> || std::is_same_v<D, OeBool>) {
        out->kind = OeNativeValKind::Bool;
        out->i64 = static_cast<bool>(val) ? 1 : 0;
    } else if constexpr (std::is_same_v<D, const char*> || std::is_same_v<D, char*>) {
        out->kind = OeNativeValKind::CStr;
        out->ptr = const_cast<char*>(static_cast<const char*>(val));
    } else if constexpr (std::is_floating_point_v<D>) {
        out->kind = OeNativeValKind::Double;
        out->f64 = static_cast<double>(val);
    } else if constexpr (std::is_integral_v<D> || std::is_enum_v<D>) {
        out->kind = OeNativeValKind::Int64;
        out->i64 = static_cast<std::int64_t>(val);
    } else if constexpr (std::is_pointer_v<D>) {
        out->kind = OeNativeValKind::Ptr;
        out->ptr = const_cast<void*>(static_cast<const void*>(val));
        out->type_name = "";
    } else {
        out->kind = OeNativeValKind::Void;
    }
}

inline void fill_error(OeNativeError* out, const char* file, int line, const char* message) noexcept {
    if (!out) return;
    out->failed = 1;
    out->line = line;
    std::snprintf(out->file, sizeof(out->file), "%s", file);
    std::snprintf(out->message, sizeof(out->message), "%s", message);
}

inline void fill_error(OeNativeError* out, const Abort& a) noexcept {
    if (!out) return;
    out->failed = 1;
    out->line = a.line;
    std::snprintf(out->file, sizeof(out->file), "%s", a.file ? a.file : "");
    std::snprintf(out->running, sizeof(out->running), "%s", a.running);
    std::snprintf(out->message, sizeof(out->message), "%s", a.message ? a.message : "script error");
}

// Base class forwarding views for script objects (bound to CINT's live base subobject).
struct CommandScriptView {
    CommandScript* _oe_base = nullptr;
    void SetBitmapName(const char* a) { if (_oe_base) _oe_base->SetBitmapName(a); }
    void SetActionCursor(const char* a) { if (_oe_base) _oe_base->SetActionCursor(a); }
    void SetIcon(const char* a) { if (_oe_base) _oe_base->SetIcon(a); }
    void SetCursor(const char* a) { if (_oe_base) _oe_base->SetCursor(a); }
    void SetCommandName(const char* a) { if (_oe_base) _oe_base->SetCommandName(a); }
    void SetInfotextVisible(bool a) { if (_oe_base) _oe_base->SetInfotextVisible(a); }
    void SetValidTargets(int a) { if (_oe_base) _oe_base->SetValidTargets(a); }
    void SetDoubleClickable(bool a) { if (_oe_base) _oe_base->SetDoubleClickable(a); }
    void SetActivationByLeftClick(bool a) { if (_oe_base) _oe_base->SetActivationByLeftClick(a); }
    void SetGroupID(int a) { if (_oe_base) _oe_base->SetGroupID(a); }
    void SetGroupLeader(bool a) { if (_oe_base) _oe_base->SetGroupLeader(a); }
    void SetRestrictions(int a) { if (_oe_base) _oe_base->SetRestrictions(a); }
    void AddRestriction(CommandRestriction a) { if (_oe_base) _oe_base->AddRestriction(a); }
    void RemoveRestriction(CommandRestriction a) { if (_oe_base) _oe_base->RemoveRestriction(a); }
    int GetRestrictions() const { return _oe_base ? _oe_base->GetRestrictions() : 0; }
    void SetRestrictions2(int a) { if (_oe_base) _oe_base->SetRestrictions2(a); }
    void AddRestriction2(CommandRestriction2 a) { if (_oe_base) _oe_base->AddRestriction2(a); }
    void RemoveRestriction2(CommandRestriction2 a) { if (_oe_base) _oe_base->RemoveRestriction2(a); }
    int GetRestrictions2() const { return _oe_base ? _oe_base->GetRestrictions2() : 0; }
    void SetHighlightingEnabled(bool a) { if (_oe_base) _oe_base->SetHighlightingEnabled(a); }
    void SetKeepAsCurrentCommand(bool a) { if (_oe_base) _oe_base->SetKeepAsCurrentCommand(a); }
    void SetDeselectCaller(bool a) { if (_oe_base) _oe_base->SetDeselectCaller(a); }
    void SetPossibleExists(int a) { if (_oe_base) _oe_base->SetPossibleExists(a); }
    void SetPossibleEquipment(int a) { if (_oe_base) _oe_base->SetPossibleEquipment(a); }
    void SetPossibleCallers(int a) { if (_oe_base) _oe_base->SetPossibleCallers(a); }
    void SetNeedsConnectedHose(CommandFirehoseNeed a) { if (_oe_base) _oe_base->SetNeedsConnectedHose(a); }
    void SetNeedsCarWithFlagSet(int a) { if (_oe_base) _oe_base->SetNeedsCarWithFlagSet(a); }
    void SetPriority(int a) { if (_oe_base) _oe_base->SetPriority(a); }
    void SetSelfClickActivation(bool a) { if (_oe_base) _oe_base->SetSelfClickActivation(a); }
};

struct StaticCommandScriptView {
    static void SetBitmapName(const char*) {}
    static void SetActionCursor(const char*) {}
    static void SetIcon(const char*) {}
    static void SetCursor(const char*) {}
    static void SetCommandName(const char*) {}
    static void SetInfotextVisible(bool) {}
    static void SetValidTargets(int) {}
    static void SetDoubleClickable(bool) {}
    static void SetActivationByLeftClick(bool) {}
    static void SetGroupID(int) {}
    static void SetGroupLeader(bool) {}
    static void SetRestrictions(int) {}
    static void AddRestriction(CommandRestriction) {}
    static void RemoveRestriction(CommandRestriction) {}
    static int GetRestrictions() { return 0; }
    static void SetRestrictions2(int) {}
    static void AddRestriction2(CommandRestriction2) {}
    static void RemoveRestriction2(CommandRestriction2) {}
    static int GetRestrictions2() { return 0; }
    static void SetHighlightingEnabled(bool) {}
    static void SetKeepAsCurrentCommand(bool) {}
    static void SetDeselectCaller(bool) {}
    static void SetPossibleExists(int) {}
    static void SetPossibleEquipment(int) {}
    static void SetPossibleCallers(int) {}
    static void SetNeedsConnectedHose(CommandFirehoseNeed) {}
    static void SetNeedsCarWithFlagSet(int) {}
    static void SetPriority(int) {}
    static void SetSelfClickActivation(bool) {}
};

struct MissionScriptView {
    MissionScript* _oe_base = nullptr;
};

struct EditorScriptView {
    EditorScript* _oe_base = nullptr;
    SDialog* LoadDialog(const char* a, const char* b) { return _oe_base ? _oe_base->LoadDialog(a, b) : nullptr; }
    void* GetMousePrototype() { return _oe_base ? _oe_base->GetMousePrototype() : nullptr; }
    Actor GetMouseObject() { return _oe_base ? _oe_base->GetMouseObject() : Actor{}; }
    void PlaceObject(void* a, float b, float c, float d, float e, float f, float g) {
        if (_oe_base) _oe_base->PlaceObject(a, b, c, d, e, f, g);
    }
    void BeginTerrainPaint() { if (_oe_base) _oe_base->BeginTerrainPaint(); }
    void EndTerrainPaint() { if (_oe_base) _oe_base->EndTerrainPaint(); }
    void TerrainPaint(int a, int b) { if (_oe_base) _oe_base->TerrainPaint(a, b); }
    void AddTerrainBitmap(int a, int b, int c, int d, unsigned short* e) {
        if (_oe_base) _oe_base->AddTerrainBitmap(a, b, c, d, e);
    }
    void ChangeTerrainMode(ETEditMode a) { if (_oe_base) _oe_base->ChangeTerrainMode(a); }
    void SetTerrainBrushSize(int a) { if (_oe_base) _oe_base->SetTerrainBrushSize(a); }
    void SetTerrainBrushStrength(int a) { if (_oe_base) _oe_base->SetTerrainBrushStrength(a); }
    void SetTerrainBrush(const char* a) { if (_oe_base) _oe_base->SetTerrainBrush(a); }
};

} // namespace oe_rt

#endif // OE_NATIVE_SCRIPT_TU
