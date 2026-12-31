#include "vm.hpp"

#include "legacy_api.hpp"
#include "oe/script/legacy_api_table.hpp"
#include "oe/script/script_report.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <exception>
#include <limits>
#include <memory>
#include <new>

namespace oe::script::vm {
namespace {

// CINT refuses a call when more than 128 functions are running.
constexpr int kMaxDepth = 128;
constexpr std::size_t kStackSlots = 1u << 20; // 8 MB, touched only as deep as scripts go

struct Machine {
    std::unique_ptr<Slot[]> storage{new Slot[kStackSlots]};
    Slot* top = storage.get();
    Slot* end = storage.get() + kStackSlots;
    const Function* frames[kMaxDepth + 1] = {};
    int depth = 0;
    std::uint32_t ticks = 0;
    int (*expired)() = nullptr;
    // The error being passed up.
    const char* error_file = "";
    int error_line = 0;
    char error_text[256] = {};
    char error_running[512] = {};
};

// Scripts run on one thread at a time, and only one host exists.
Machine& machine()
{
    static Machine m;
    return m;
}

bool is_object(const void* p) { return reinterpret_cast<std::uintptr_t>(p) >= 4096u; }

bool same_text(const char* a, const char* b)
{
    if (a == b) return true;
    if (a == nullptr || b == nullptr) return false;
    return std::strcmp(a, b) == 0;
}

// Out of range is undefined in C++; CINT converts to 64 bits first.
std::int64_t to_integer(double v)
{
    if (v != v) return 0;
    if (v >= 9223372036854775807.0) return std::numeric_limits<std::int64_t>::max();
    if (v <= -9223372036854775807.0) return std::numeric_limits<std::int64_t>::min();
    return static_cast<std::int64_t>(v);
}

// Summed as integers: globals of scripts are "0 + address", which pointers must not do.
void* address(const Slot& base, std::int64_t offset)
{
    return reinterpret_cast<void*>(static_cast<std::uintptr_t>(static_cast<std::uint64_t>(base.i) +
                                                               static_cast<std::uint64_t>(offset)));
}

template <class T> std::int64_t load(const Slot& base, std::int64_t offset)
{
    T v;
    std::memcpy(&v, address(base, offset), sizeof v);
    return static_cast<std::int64_t>(v);
}

template <class T> void store(const Slot& base, std::int64_t offset, T v)
{
    std::memcpy(address(base, offset), &v, sizeof v);
}

std::uint64_t bits(const Slot& s) { return static_cast<std::uint64_t>(s.i); }
std::int64_t wrap(std::uint64_t v) { return static_cast<std::int64_t>(v); }
std::int64_t wrap32(std::uint64_t v) { return static_cast<std::int32_t>(static_cast<std::uint32_t>(v)); }
std::int64_t wrapu32(std::uint64_t v) { return static_cast<std::int64_t>(static_cast<std::uint32_t>(v)); }

bool fail(Machine& m, const Function& f, const Instruction* at, const char* text)
{
    m.error_file = f.file;
    m.error_line = f.lines[static_cast<std::size_t>(at - f.code.data())];
    std::snprintf(m.error_text, sizeof m.error_text, "%s", text);
    std::size_t used = 0;
    m.error_running[0] = '\0';
    for (int i = 0; i < m.depth && used + 1 < sizeof m.error_running; ++i) {
        const int n = std::snprintf(m.error_running + used, sizeof m.error_running - used, "%s%s", i > 0 ? " > " : "",
                                    m.frames[i]->name.c_str());
        if (n > 0) used += static_cast<std::size_t>(n);
    }
    return false;
}

bool fail_null(Machine& m, const Function& f, const Instruction* at, const ApiFunction& api)
{
    char text[256];
    std::snprintf(text, sizeof text, "Error: illegal pointer to class object: %s::%s called on a null object", api.scope, api.name);
    return fail(m, f, at, text);
}

void count_call(const ApiFunction& api)
{
    ++legacy_api::g_call_counts[api.id];
    if (detail::ActiveApiFrame* frame = detail::g_active_api_frame) {
        if (frame->calls[api.id]++ == 0) frame->used[frame->used_count++] = api.id;
    }
}

void call_formatted(const FormatSite& site, const Slot* args, Slot* result)
{
    const std::string text = format_values(static_cast<const char*>(args[site.fixed].p), args + site.fixed + 1,
                                           site.value_is_real.data(), site.value_is_real.size());
    Slot fixed[4]{};
    for (std::size_t i = 0; i < site.fixed && i < 3; ++i) fixed[i] = args[i];
    fixed[site.fixed].p = const_cast<char*>(text.c_str());
    count_call(*site.function);
    site.function->call(nullptr, fixed, result);
}

// Runs `f`, whose arguments are in the first registers of `r`, at the top of the stack.
bool execute(Machine& m, const Function& f, Slot* r, void* self, void* result_object, Slot* result)
{
    const Instruction* pc = f.code.data();
    const std::size_t slots = f.register_count + f.memory / sizeof(Slot);
    if (m.depth > kMaxDepth || static_cast<std::size_t>(m.end - r) < slots + 64) {
        return fail(m, f, pc, "Error: Stack depth exceeded 128");
    }
    m.frames[m.depth++] = &f;
    Slot* const fixed = r + f.param_count;
    std::memset(static_cast<void*>(fixed), 0, (slots - f.param_count) * sizeof(Slot));
    fixed[Function::kMemory].p = r + f.register_count;
    fixed[Function::kThis].p = self;
    fixed[Function::kResult].p = result_object;
    m.top = r + slots;

    for (;; ++pc) {
        const Instruction& I = *pc;
#define A r[I.a]
#define B r[I.b]
#define C r[I.c]
        switch (I.op) {
        case Op::Move: A = B; break;
        case Op::Const: A = I.n; break;
        case Op::AddImm: A.i = wrap(bits(B) + bits(I.n)); break;

        case Op::LoadBool: A.i = load<std::uint8_t>(B, I.n.i) != 0; break;
        case Op::LoadI8: A.i = load<std::int8_t>(B, I.n.i); break;
        case Op::LoadU8: A.i = load<std::uint8_t>(B, I.n.i); break;
        case Op::LoadI16: A.i = load<std::int16_t>(B, I.n.i); break;
        case Op::LoadU16: A.i = load<std::uint16_t>(B, I.n.i); break;
        case Op::LoadI32: A.i = load<std::int32_t>(B, I.n.i); break;
        case Op::LoadU32: A.i = load<std::uint32_t>(B, I.n.i); break;
        case Op::LoadI64: A.i = load<std::int64_t>(B, I.n.i); break;
        case Op::LoadF32: {
            float v;
            std::memcpy(&v, address(B, I.n.i), sizeof v);
            A.d = static_cast<double>(v);
            break;
        }
        case Op::LoadF64: std::memcpy(&A.d, address(B, I.n.i), sizeof(double)); break;
        case Op::Store8: store(A, I.n.i, static_cast<std::uint8_t>(B.i)); break;
        case Op::Store16: store(A, I.n.i, static_cast<std::uint16_t>(B.i)); break;
        case Op::Store32: store(A, I.n.i, static_cast<std::uint32_t>(B.i)); break;
        case Op::Store64: store(A, I.n.i, B.i); break;
        case Op::StoreF32: store(A, I.n.i, static_cast<float>(B.d)); break;
        case Op::StoreF64: store(A, I.n.i, B.d); break;

        case Op::ToBool: A.i = B.i != 0; break;
        case Op::ToI8: A.i = static_cast<std::int8_t>(B.i); break;
        case Op::ToU8: A.i = static_cast<std::uint8_t>(B.i); break;
        case Op::ToI16: A.i = static_cast<std::int16_t>(B.i); break;
        case Op::ToU16: A.i = static_cast<std::uint16_t>(B.i); break;
        case Op::ToI32: A.i = wrap32(bits(B)); break;
        case Op::ToU32: A.i = wrapu32(bits(B)); break;
        case Op::IntToReal: A.d = static_cast<double>(B.i); break;
        case Op::ULongToReal: A.d = static_cast<double>(bits(B)); break;
        case Op::RealToInt: A.i = to_integer(B.d); break;
        case Op::RealToFloat: A.d = static_cast<double>(static_cast<float>(B.d)); break;
        case Op::RealToBool: A.i = B.d != 0.0; break;

        case Op::AddI: A.i = wrap32(bits(B) + bits(C)); break;
        case Op::SubI: A.i = wrap32(bits(B) - bits(C)); break;
        case Op::MulI: A.i = wrap32(bits(B) * bits(C)); break;
        case Op::AddU: A.i = wrapu32(bits(B) + bits(C)); break;
        case Op::SubU: A.i = wrapu32(bits(B) - bits(C)); break;
        case Op::MulU: A.i = wrapu32(bits(B) * bits(C)); break;
        case Op::AddL: A.i = wrap(bits(B) + bits(C)); break;
        case Op::SubL: A.i = wrap(bits(B) - bits(C)); break;
        case Op::MulL: A.i = wrap(bits(B) * bits(C)); break;
        case Op::AddImmI: A.i = wrap32(bits(B) + bits(I.n)); break;
        case Op::DivI:
        case Op::DivL:
        case Op::ModI:
        case Op::ModL: {
            const std::int64_t x = B.i;
            const std::int64_t y = C.i;
            if (y == 0) {
                return fail(m, f, pc, I.op == Op::DivI || I.op == Op::DivL ? "Error: operator '/' divided by zero"
                                                                          : "Error: operator '%' divided by zero");
            }
            std::int64_t v = 0; // by -1 wraps: the smallest number has no positive counterpart
            if (I.op == Op::DivI || I.op == Op::DivL) v = y == -1 ? wrap(0 - static_cast<std::uint64_t>(x)) : x / y;
            else v = y == -1 ? 0 : x % y;
            A.i = I.op == Op::DivI ? wrap32(static_cast<std::uint64_t>(v)) : v;
            break;
        }
        case Op::DivU:
            if (C.i == 0) return fail(m, f, pc, "Error: operator '/' divided by zero");
            A.i = wrap(bits(B) / bits(C));
            break;
        case Op::ModU:
            if (C.i == 0) return fail(m, f, pc, "Error: operator '%' divided by zero");
            A.i = wrap(bits(B) % bits(C));
            break;
        case Op::And: A.i = B.i & C.i; break;
        case Op::Or: A.i = B.i | C.i; break;
        case Op::Xor: A.i = B.i ^ C.i; break;
        case Op::ShlI: A.i = wrap32(bits(B) << (bits(C) & 63u)); break;
        case Op::ShlU: A.i = wrapu32(bits(B) << (bits(C) & 63u)); break;
        case Op::ShlL: A.i = wrap(bits(B) << (bits(C) & 63u)); break;
        case Op::ShrI: A.i = B.i >> (bits(C) & 63u); break;
        case Op::ShrU: A.i = wrap(bits(B) >> (bits(C) & 63u)); break;
        case Op::NegI: A.i = wrap32(0 - bits(B)); break;
        case Op::NegU: A.i = wrapu32(0 - bits(B)); break;
        case Op::NegL: A.i = wrap(0 - bits(B)); break;
        case Op::NotI: A.i = wrap32(~bits(B)); break;
        case Op::NotU: A.i = wrapu32(~bits(B)); break;
        case Op::NotL: A.i = ~B.i; break;
        case Op::IsZero: A.i = B.i == 0; break;

        case Op::AddD: A.d = B.d + C.d; break;
        case Op::SubD: A.d = B.d - C.d; break;
        case Op::MulD: A.d = B.d * C.d; break;
        case Op::DivD: A.d = B.d / C.d; break;
        case Op::NegD: A.d = -B.d; break;
        case Op::IsZeroD: A.i = B.d == 0.0; break;

        case Op::Eq: A.i = B.i == C.i; break;
        case Op::Ne: A.i = B.i != C.i; break;
        case Op::Lt: A.i = B.i < C.i; break;
        case Op::Le: A.i = B.i <= C.i; break;
        case Op::LtU: A.i = bits(B) < bits(C); break;
        case Op::LeU: A.i = bits(B) <= bits(C); break;
        case Op::EqD: A.i = B.d == C.d; break;
        case Op::NeD: A.i = B.d != C.d; break;
        case Op::LtD: A.i = B.d < C.d; break;
        case Op::LeD: A.i = B.d <= C.d; break;
        case Op::EqText: A.i = same_text(static_cast<const char*>(B.p), static_cast<const char*>(C.p)); break;
        case Op::NeText: A.i = !same_text(static_cast<const char*>(B.p), static_cast<const char*>(C.p)); break;

        // The loop's ++pc leads to the target.
#define OE_JUMP_IF(condition)                                                                                         \
    if (condition) pc = f.code.data() + I.n.i - 1;                                                                    \
    break
        case Op::Jump: OE_JUMP_IF(true);
        case Op::JumpZero: OE_JUMP_IF(A.i == 0);
        case Op::JumpNotZero: OE_JUMP_IF(A.i != 0);
        case Op::JumpEq: OE_JUMP_IF(B.i == C.i);
        case Op::JumpNe: OE_JUMP_IF(B.i != C.i);
        case Op::JumpLt: OE_JUMP_IF(B.i < C.i);
        case Op::JumpLe: OE_JUMP_IF(B.i <= C.i);
        case Op::JumpGt: OE_JUMP_IF(B.i > C.i);
        case Op::JumpGe: OE_JUMP_IF(B.i >= C.i);
        case Op::JumpLtD: OE_JUMP_IF(B.d < C.d);
        case Op::JumpLeD: OE_JUMP_IF(B.d <= C.d);
        case Op::JumpNotLtD: OE_JUMP_IF(!(B.d < C.d));
        case Op::JumpNotLeD: OE_JUMP_IF(!(B.d <= C.d));
#undef OE_JUMP_IF

        case Op::Tick:
            if ((++m.ticks & 1023u) == 0 && m.expired != nullptr && m.expired() != 0) {
                return fail(m, f, pc, "script stopped by the watchdog");
            }
            break;
        case Op::CheckObject:
            if (!is_object(A.p)) return fail(m, f, pc, "Error: illegal pointer to class object: null object");
            break;
        case Op::CheckDeclared:
            if (A.i == 0) {
                char text[256];
                std::snprintf(text, sizeof text, "Error: Symbol %s is not defined in current scope",
                              static_cast<const char*>(I.n.p));
                return fail(m, f, pc, text);
            }
            break;
        case Op::CheckTable: {
            const void* table;
            std::memcpy(&table, A.p, sizeof table);
            if (table == nullptr) return fail(m, f, pc, "Error: an object is used whose declaration did not run");
            break;
        }
        case Op::CheckIndex:
            if (bits(A) >= bits(I.n) && !(I.b != 0 && A.i == I.n.i)) {
                char text[96];
                std::snprintf(text, sizeof text, "Error: Array index out of range -> [%lld]",
                              static_cast<long long>(A.i));
                return fail(m, f, pc, text);
            }
            break;
        case Op::Scale: A.i = wrap(bits(B) + bits(C) * bits(I.n)); break;

        case Op::ZeroMemory: std::memset(A.p, 0, static_cast<std::size_t>(I.n.i)); break;
        case Op::CopyMemory: std::memmove(A.p, B.p, static_cast<std::size_t>(I.n.i)); break;
        case Op::CopyText: {
            const auto size = static_cast<std::size_t>(I.n.i);
            const char* text = B.p != nullptr ? static_cast<const char*>(B.p) : "";
            const std::size_t n = std::min(std::strlen(text), size - 1);
            std::memmove(A.p, text, n);
            std::memset(static_cast<char*>(A.p) + n, 0, size - n);
            break;
        }
        case Op::Construct: static_cast<const ApiClass*>(I.n.p)->construct(A.p); break;
        case Op::CopyObject: static_cast<const ApiClass*>(I.n.p)->copy_construct(A.p, B.p); break;
        case Op::AssignObject: static_cast<const ApiClass*>(I.n.p)->assign(A.p, B.p); break;
        case Op::ActorFromPointer:
            if (is_object(B.p)) new (A.p) legacy_api::Actor(*static_cast<const legacy_api::Actor*>(B.p));
            else new (A.p) legacy_api::Actor();
            break;

        case Op::CallApi: {
            const auto& api = *static_cast<const ApiFunction*>(I.n.p);
            count_call(api);
            api.call(nullptr, &B, &A);
            break;
        }
        case Op::CallMethod:
        case Op::CallVirtual: {
            const auto& api = *static_cast<const ApiFunction*>(I.n.p);
            void* object = C.p;
            if (!is_object(object)) return fail_null(m, f, pc, api);
            if (I.op == Op::CallVirtual) {
                const void* table;
                std::memcpy(&table, object, sizeof table);
                if (table == nullptr) return fail_null(m, f, pc, api);
            }
            count_call(api);
            api.call(object, &B, &A);
            break;
        }
        case Op::CallFormat: call_formatted(*static_cast<const FormatSite*>(I.n.p), &B, &A); break;
        case Op::CallScript: {
            const auto& callee = *static_cast<const Function*>(I.n.p);
            // Recursion can take forever without a loop.
            if ((++m.ticks & 1023u) == 0 && m.expired != nullptr && m.expired() != 0) {
                return fail(m, f, pc, "script stopped by the watchdog");
            }
            Slot* next = m.top;
            if (static_cast<std::size_t>(m.end - next) < std::size_t{callee.param_count} + 64) {
                return fail(m, f, pc, "Error: Stack depth exceeded 128");
            }
            std::memcpy(static_cast<void*>(next), &B, callee.param_count * sizeof(Slot));
            Slot value{};
            if (!execute(m, callee, next, C.p, A.p, &value)) return false;
            m.top = next;
            // An object is where A says already.
            if (callee.returns != Function::Kind::Object) A = value;
            break;
        }
        case Op::Return:
            *result = A;
            --m.depth;
            return true;
        case Op::ReturnNothing:
            --m.depth;
            return true;
        }
#undef A
#undef B
#undef C
    }
}

std::int64_t narrowed(Op op, std::int64_t v)
{
    switch (op) {
    case Op::ToBool: return v != 0;
    case Op::ToI8: return static_cast<std::int8_t>(v);
    case Op::ToU8: return static_cast<std::uint8_t>(v);
    case Op::ToI16: return static_cast<std::int16_t>(v);
    case Op::ToU16: return static_cast<std::uint16_t>(v);
    case Op::ToI32: return static_cast<std::int32_t>(v);
    case Op::ToU32: return static_cast<std::int64_t>(static_cast<std::uint32_t>(v));
    default: return v;
    }
}

template <class T> void append_spec(std::string& out, const std::string& spec, T value)
{
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
#endif
    const int n = std::snprintf(nullptr, 0, spec.c_str(), value);
    if (n <= 0) return;
    const std::size_t old = out.size();
    out.resize(old + static_cast<std::size_t>(n) + 1);
    std::snprintf(out.data() + old, static_cast<std::size_t>(n) + 1, spec.c_str(), value);
    out.resize(old + static_cast<std::size_t>(n));
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
}

} // namespace

std::string format_values(const char* format, const Slot* values, const std::uint8_t* is_real, std::size_t count)
{
    std::string out;
    if (format == nullptr) return out;
    std::size_t next = 0;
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
            if (next < count) ++next;
        }
        int longs = 0;
        while (*p == 'l' || *p == 'h' || *p == 'z' || *p == 'I' || *p == '6' || *p == '4') {
            if (*p == 'l' || *p == 'I') ++longs;
            ++p;
        }
        if (*p == '\0') break;
        const char conversion = *p;
        if (next >= count) {
            out += "(missing)";
            continue;
        }
        const bool real = is_real[next] != 0;
        const Slot& value = values[next++];
        const std::int64_t i = real ? to_integer(value.d) : value.i;
        const double d = real ? value.d : static_cast<double>(value.i);
        switch (conversion) {
        case 'd':
        case 'i':
            if (longs >= 2) append_spec(out, spec + "lld", static_cast<long long>(i));
            else append_spec(out, spec + "d", static_cast<int>(i));
            break;
        case 'u':
        case 'x':
        case 'X':
        case 'o':
            if (longs >= 2) append_spec(out, spec + "ll" + conversion, static_cast<unsigned long long>(i));
            else append_spec(out, spec + conversion, static_cast<unsigned int>(i));
            break;
        case 'c': append_spec(out, spec + "c", static_cast<int>(i)); break;
        case 'f':
        case 'F':
        case 'e':
        case 'E':
        case 'g':
        case 'G': append_spec(out, spec + conversion, d); break;
        case 's': {
            const auto at = static_cast<std::uintptr_t>(i);
            const char* text = i == -1 || at < 4096 ? nullptr : reinterpret_cast<const char*>(at);
            append_spec(out, spec + "s", text != nullptr ? text : "(null)");
            break;
        }
        case 'p': append_spec(out, std::string("%p"), reinterpret_cast<void*>(static_cast<std::uintptr_t>(i))); break;
        default: break;
        }
    }
    return out;
}

int run(const Function& function, void* self, int argc, const OeNativeVal* argv, OeNativeVal* result,
        OeNativeError* error, int (*expired)())
{
    Machine& m = machine();
    // API calls can come back here through the host, and can throw.
    struct Restore {
        Machine& m;
        Slot* top;
        int depth;
        int (*expired)();
        ~Restore()
        {
            m.top = top;
            m.depth = depth;
            m.expired = expired;
        }
    } restore{m, m.top, m.depth, m.expired};
    m.expired = expired;

    const auto report = [&](const char* file, int line, const char* running, const char* text) {
        error->failed = 1;
        error->line = line;
        std::snprintf(error->file, sizeof error->file, "%s", file);
        std::snprintf(error->running, sizeof error->running, "%s", running);
        std::snprintf(error->message, sizeof error->message, "%s", text);
        return 1;
    };
    if (static_cast<std::size_t>(m.end - m.top) < 4096) {
        return report(function.file, function.line, function.name.c_str(), "Error: Stack depth exceeded 128");
    }

    Slot args[32]{};
    if (function.param_count > 32) return 2;
    for (std::size_t i = 0; i < function.param_count; ++i) {
        const Function::Param& p = function.params[i];
        if (i >= static_cast<std::size_t>(argc)) {
            args[i] = p.value;
            continue;
        }
        const OeNativeVal& v = argv[i];
        const bool real = v.kind == OeNativeValKind::Double;
        const bool address = v.kind == OeNativeValKind::Ptr || v.kind == OeNativeValKind::CStr;
        switch (p.kind) {
        case Function::Kind::Bool: args[i].i = real ? v.f64 != 0.0 : v.i64 != 0; break;
        case Function::Kind::Integer: args[i].i = narrowed(p.narrow, real ? to_integer(v.f64) : v.i64); break;
        case Function::Kind::Real:
            args[i].d = real ? v.f64 : static_cast<double>(v.i64);
            if (p.single) args[i].d = static_cast<double>(static_cast<float>(args[i].d));
            break;
        case Function::Kind::Text:
        case Function::Kind::Pointer: args[i].p = address ? v.ptr : nullptr; break;
        case Function::Kind::Object: {
            const bool valid = address && is_object(v.ptr);
            if (valid && p.reference) {
                args[i].p = v.ptr;
                break;
            }
            void* copy = m.top;
            m.top += (p.object->size + 15) / 16 * 2;
            if (valid) p.object->copy_construct(copy, v.ptr);
            else p.object->construct(copy);
            args[i].p = copy;
            break;
        }
        case Function::Kind::Nothing: break;
        }
    }

    Slot* registers = m.top;
    std::memcpy(static_cast<void*>(registers), args, function.param_count * sizeof(Slot));
    Slot value{};
    try {
        if (!execute(m, function, registers, self, nullptr, &value)) {
            return report(m.error_file, m.error_line, m.error_running, m.error_text);
        }
    } catch (const std::exception& e) {
        return report(function.file, function.line, function.name.c_str(), e.what());
    }
    switch (function.returns) {
    case Function::Kind::Nothing:
    case Function::Kind::Object: result->kind = OeNativeValKind::Void; break;
    case Function::Kind::Bool:
        result->kind = OeNativeValKind::Bool;
        result->i64 = value.i != 0;
        break;
    case Function::Kind::Integer:
        result->kind = OeNativeValKind::Int64;
        result->i64 = value.i;
        break;
    case Function::Kind::Real:
        result->kind = OeNativeValKind::Double;
        result->f64 = value.d;
        break;
    case Function::Kind::Text:
        result->kind = OeNativeValKind::CStr;
        result->ptr = value.p;
        break;
    case Function::Kind::Pointer:
        result->kind = OeNativeValKind::Ptr;
        result->ptr = value.p;
        result->type_name = "";
        break;
    }
    return 0;
}

} // namespace oe::script::vm
