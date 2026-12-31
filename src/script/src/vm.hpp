#pragma once
// The script engine (D-197): a function of a `.script` compiled to compact instructions when the
// script loads, and the machine that runs them. Plain C++ without generated machine code, so it
// is the same on every system and needs nothing installed.
//
// It works on CINT's own memory (globals, members of script objects) and calls the same
// oe::legacy_api functions, so compiled and interpreted functions mix freely. A function the
// compiler does not understand completely stays in CINT.

#include "native_runtime.hpp"
#include "native_transpiler.hpp"
#include "vm_api.hpp"

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace oe::script::vm {

// a, b, c are registers, `n` the immediate. Integers live in registers sign- or zero-extended to
// 64 bits from their type; every floating-point value is a double.
enum class Op : std::uint16_t {
    Move,     // a = b
    Const,    // a = n
    AddImm,   // a = b + n (64 bits; also addresses)
    // Loads a = [b + n], stores [a + n] = b
    LoadBool, LoadI8, LoadU8, LoadI16, LoadU16, LoadI32, LoadU32, LoadI64, LoadF32, LoadF64,
    Store8, Store16, Store32, Store64, StoreF32, StoreF64,
    // Conversions a = (type) b
    ToBool, ToI8, ToU8, ToI16, ToU16, ToI32, ToU32, IntToReal, ULongToReal, RealToInt, RealToFloat, RealToBool,
    // Integers: 32 bits signed, 32 bits unsigned, 64 bits
    AddI, SubI, MulI, AddU, SubU, MulU, AddL, SubL, MulL,
    AddImmI,  // a = (int) (b + n)
    DivI, DivL, DivU, ModI, ModL, ModU, // the unsigned ones for both sizes
    And, Or, Xor,
    ShlI, ShlU, ShlL, ShrI, ShrU, // right shifts: signed, unsigned
    NegI, NegU, NegL, NotI, NotU, NotL, IsZero,
    // Numbers
    AddD, SubD, MulD, DivD, NegD, IsZeroD,
    // Comparisons a = b ? c
    Eq, Ne, Lt, Le, LtU, LeU, EqD, NeD, LtD, LeD, EqText, NeText,
    // Jumps to n; compares b and c
    Jump, JumpZero, JumpNotZero, // tests a
    JumpEq, JumpNe, JumpLt, JumpLe, JumpGt, JumpGe,
    JumpLtD, JumpLeD, JumpNotLtD, JumpNotLeD,
    Tick,        // the watchdog
    CheckObject, // a is an address of something, else a script error
    CheckTable,  // a is the address of an object that was constructed
    CheckDeclared, // a is not 0: the declaration of the variable named n ran
    CheckIndex,  // 0 <= a < n (b set: a == n is allowed too)
    Scale,       // a = b + c * n
    // Memory: at address a
    ZeroMemory,  // n bytes
    CopyMemory,  // n bytes from b
    CopyText,    // the text at b into n bytes
    Construct,   // class n (ApiClass)
    CopyObject,  // class n, constructs a copy of b
    AssignObject,
    ActorFromPointer, // constructs an Actor from the Actor* b, which may be null
    // Calls: result in a, arguments from register b on, object in c
    CallApi,        // n: ApiFunction, not a member
    CallMethod,     // ... of the object c
    CallVirtual,    // ... whose table must exist
    CallFormat,     // n: FormatSite
    CallScript,     // n: Function
    Return,         // a
    ReturnNothing,
};

struct Instruction {
    Op op;
    std::uint16_t a = 0;
    std::uint16_t b = 0;
    std::uint16_t c = 0;
    Slot n{};
};
static_assert(sizeof(Instruction) == 16);

// A call of a function with a printf format.
struct FormatSite {
    const ApiFunction* function = nullptr;
    std::uint16_t fixed = 0;                // arguments before the format
    std::vector<std::uint8_t> value_is_real; // one for each value after it
};

struct Function {
    enum class Kind : std::uint8_t { Nothing, Bool, Integer, Real, Text, Pointer, Object };
    // A parameter as the host passes it. Integers are narrowed by `narrow`.
    struct Param {
        Kind kind = Kind::Integer;
        Op narrow = Op::Move;
        bool single = false;    // a float
        bool reference = false; // Object: use the host's own, not a copy
        const ApiClass* object = nullptr;
        bool has_default = false;
        Slot value{};
    };

    std::string name;
    const char* file = "";
    int line = 0;
    std::vector<Instruction> code;
    std::vector<int> lines; // of each instruction
    std::uint16_t param_count = 0;
    std::uint16_t register_count = 0; // even
    std::uint32_t memory = 0;         // bytes after the registers, a multiple of 16
    std::vector<Param> params;
    Kind returns = Kind::Nothing;
    bool callable = false; // by the host

    // Registers after the parameters with a fixed meaning.
    static constexpr int kZero = 0;
    static constexpr int kMemory = 1;
    static constexpr int kThis = 2;
    static constexpr int kResult = 3; // where a returned object goes
    static constexpr int kReserved = 4;
};

struct Export {
    std::string object; // empty for free functions
    std::string name;
    int min_args = 0;
    int max_args = 0;
    const Function* function = nullptr;
};

// A compiled script. Its instructions hold addresses of its literals and of CINT's variables, so
// it must go before the script is unloaded.
struct Module {
    Module() = default;
    ~Module();
    Module(const Module&) = delete;
    Module& operator=(const Module&) = delete;

    std::string file;
    std::deque<Function> functions;
    std::deque<std::vector<char>> literals;
    std::deque<FormatSite> formats;
    std::vector<Export> exports;
    std::vector<native::SkippedFunction> skipped;
    std::size_t total = 0; // functions looked at
    // Has constants of other scripts, copied: compiled again when scripts come or go.
    bool uses_other_scripts = false;
};

// Finds a script variable in CINT's memory: an address, or an offset in a script object.
using Resolver = std::function<bool(const OeNativeSlotDesc&, void*& address, std::ptrdiff_t& offset)>;

std::unique_ptr<Module> compile_script(const native::ScriptInput& input, const Resolver& resolve);

// Runs `function`. 0: done. Else the error is in `error`. `expired` is asked now and then while
// loops run and stops the script when it answers non-zero.
int run(const Function& function, void* self, int argc, const OeNativeVal* argv, OeNativeVal* result,
        OeNativeError* error, int (*expired)());

// The bytes a text literal of a compiled script has room for, or 0: scripts write into them.
std::size_t literal_capacity(const char* text);

// The text of a printf-like call, formatted as the interpreter's stubs do (cint_support.cpp).
std::string format_values(const char* format, const Slot* values, const std::uint8_t* is_real, std::size_t count);

} // namespace oe::script::vm
