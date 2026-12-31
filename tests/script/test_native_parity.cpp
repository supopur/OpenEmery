// The same script through CINT, the script engine and, where there is a compiler, as machine code:
// values and errors agree.

#include "oe/script/legacy_host.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <variant>
#include <vector>

#if defined(_WIN32)
#include <process.h>
#define OE_TEST_PID ::_getpid()
#else
#include <unistd.h>
#define OE_TEST_PID ::getpid()
#endif

using namespace oe;
using namespace oe::script;

namespace {

struct Call {
    const char* function;
    std::vector<Value> args;
    const char* error = nullptr; // part of the message both sides must report
};

struct Outcome {
    bool ok = false;
    std::int64_t value = 0;
    std::string error;
    std::string file;
    int line = 0;
};

std::int64_t parity_number(const Value& v) {
    if (const auto* i = std::get_if<std::int64_t>(&v)) return *i;
    if (const auto* b = std::get_if<bool>(&v)) return *b ? 1 : 0;
    if (const auto* d = std::get_if<double>(&v)) return static_cast<std::int64_t>(*d);
    return -999999;
}

// A fresh cache folder, so that no library of an older transpiler is loaded. One per process:
// CTest runs the cases of this file side by side.
std::string parity_cache_dir() {
    const auto path = std::filesystem::temp_directory_path() / ("openemery-native-parity-" + std::to_string(OE_TEST_PID));
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
    return path.string();
}

bool parity_compiler_available() {
    vfs::Vfs vfs;
    LegacyScriptHost::Options opts;
    opts.native_compile = true;
    opts.native_cache_dir = parity_cache_dir();
    auto created = LegacyScriptHost::create(vfs, opts);
    REQUIRE(created);
    auto id = (*created)->load_source("Scripts/Probe.script", "int Probe() { return 1; }\n");
    REQUIRE(id);
    (*created)->compile_native();
    return (*created)->is_function_native(*id, "Probe");
}

enum class Way { Cint, Engine, Native };

// Only one host may exist at a time, so each side has its own, one after the other.
std::vector<Outcome> parity_run(Way way, const char* source, const std::vector<Call>& calls,
                                const std::vector<const char*>& natives,
                                const std::vector<const char*>& interpreted) {
    vfs::Vfs vfs;
    Outcome* current = nullptr;
    LegacyScriptHost::Options opts;
    opts.native_compile = way == Way::Native;
    opts.engine = way == Way::Engine;
    opts.native_cache_dir = parity_cache_dir();
    opts.on_error = [&](const ScriptMessage& m, const std::string&, const std::function<std::string()>&) {
        if (current != nullptr && m.severity == ScriptMessage::Severity::Error) {
            current->file = m.file;
            current->line = m.line;
            current->error += m.text;
        }
    };
    auto created = LegacyScriptHost::create(vfs, opts);
    REQUIRE(created);
    auto& host = **created;
    auto id = host.load_source("Scripts/Parity.script", source);
    REQUIRE(id);
    if (way != Way::Cint) {
        host.compile_native();
        for (const char* name : natives) {
            INFO("expected native: " << name);
            REQUIRE(host.is_function_native(*id, name));
        }
        for (const char* name : interpreted) {
            INFO("expected interpreted: " << name);
            REQUIRE_FALSE(host.is_function_native(*id, name));
        }
    }
    std::vector<Outcome> out(calls.size());
    for (std::size_t i = 0; i < calls.size(); ++i) {
        current = &out[i];
        const auto result = host.call_function(*id, calls[i].function, calls[i].args);
        out[i].ok = static_cast<bool>(result);
        if (result) {
            out[i].value = parity_number(*result);
        } else {
            out[i].error += result.error().message;
        }
        current = nullptr;
    }
    return out;
}

void check_parity(const char* source, const std::vector<Call>& calls, const std::vector<const char*>& natives,
                  const std::vector<const char*>& interpreted = {}) {
    const auto cint = parity_run(Way::Cint, source, calls, natives, interpreted);
    std::vector<Way> ways = {Way::Engine};
    if (parity_compiler_available()) ways.push_back(Way::Native);
    for (const Way way : ways) {
        const auto compiled = parity_run(way, source, calls, natives, interpreted);
        for (std::size_t i = 0; i < calls.size(); ++i) {
            INFO((way == Way::Engine ? "engine" : "machine code") << ", call " << i << " of " << calls[i].function
                 << "; CINT: " << cint[i].error << "; compiled: " << compiled[i].error);
            CHECK(compiled[i].ok == cint[i].ok);
            if (calls[i].error == nullptr) {
                CHECK(cint[i].ok);
                CHECK(compiled[i].value == cint[i].value);
            } else {
                CHECK(cint[i].error.find(calls[i].error) != std::string::npos);
                CHECK(compiled[i].error.find(calls[i].error) != std::string::npos);
                CHECK(compiled[i].file == cint[i].file);
            }
        }
    }
    parity_cache_dir(); // removes the folder
}

Value num(std::int64_t v) { return Value{v}; }

} // namespace

TEST_CASE("script parity: array indices are checked in all dimensions") {
    const char* src = R"(
int g_line[4];
int g_grid[3][4];
int Global(int i) {
    g_line[i] = 7;
    return g_line[i];
}
int Local(int i) {
    int a[5];
    a[i] = 3;
    return a[i];
}
int Grid(int a, int b) {
    g_grid[a][b] = a * 10 + b;
    return g_grid[a][b];
}
)";
    const char* const range = "Array index out of range";
    check_parity(src,
                 {{"Global", {num(3)}},
                  {"Global", {num(9)}, range},
                  {"Global", {num(-1)}, range},
                  {"Local", {num(4)}},
                  {"Local", {num(100)}, range},
                  {"Grid", {num(1), num(7)}},
                  {"Grid", {num(3), num(1)}, range},
                  {"Global", {num(0)}}},
                 {"Global", "Local", "Grid"});
}

TEST_CASE("script parity: deep recursion is a script error") {
    const char* src = R"(
int Depth(int n) {
    if (n <= 0) return 0;
    return Depth(n - 1) + 1;
}
)";
    check_parity(src, {{"Depth", {num(40)}}, {"Depth", {num(5)}}}, {"Depth"});
    // Only the compiled sides: a debug build of CINT runs out of stack before its own limit.
    for (const Way way : {Way::Engine, Way::Native}) {
        if (way == Way::Native && !parity_compiler_available()) continue;
        const auto deep = parity_run(way, src, {{"Depth", {num(100000)}}, {"Depth", {num(5)}}}, {"Depth"}, {});
        CHECK_FALSE(deep[0].ok);
        CHECK(deep[0].error.find("Stack depth") != std::string::npos);
        CHECK(deep[1].ok);
    }
}

TEST_CASE("script parity: callers of an interpreted helper stay interpreted") {
    const char* src = R"(
int Add(int x) {
    static int seen = 0;
    seen += x;
    return seen;
}
int Middle(int x) {
    return Add(x) + 1;
}
int Outer(int x) {
    return Middle(x) * 2;
}
int Plain(int x) {
    return x + 1;
}
)";
    check_parity(src, {{"Outer", {num(3)}}, {"Outer", {num(4)}}, {"Middle", {num(0)}}, {"Plain", {num(1)}}},
                 {"Plain"}, {"Middle", "Outer"});
}

TEST_CASE("script parity: uninitialised locals are zero") {
    const char* src = R"(
int Zeroed() {
    int a;
    float f;
    int list[4];
    char text[8];
    int score = a + list[2];
    if (f == 0) score += 10;
    if (text[0] == 0) score += 100;
    return score;
}
)";
    check_parity(src, {{"Zeroed", {}}}, {"Zeroed"});
}

TEST_CASE("script parity: locals have function scope") {
    const char* src = R"(
int InLoop() {
    int sum = 0;
    for (int i = 0; i < 3; i++) {
        int n;
        n++;
        sum = sum * 10 + n;
    }
    return sum;
}
int AfterBlock(int x) {
    if (x > 0) {
        int q = 2;
    }
    return q;
}
int Jump(int x) {
    if (x > 0) goto done;
    x = 7;
done:
    return x;
}
int Cases(int x) {
    switch (x) {
    case 0:
        int v = 3;
        return v;
    case 1:
        v = 4;
        return v;
    }
    return -1;
}
)";
    check_parity(src,
                 {{"InLoop", {}},
                  {"AfterBlock", {num(1)}},
                  {"Jump", {num(0)}},
                  {"Jump", {num(5)}},
                  {"Cases", {num(0)}},
                  {"Cases", {num(1)}},
                  {"Cases", {num(2)}}},
                 {"InLoop", "AfterBlock", "Jump", "Cases"});
}

TEST_CASE("script parity: constants and macros keep their values") {
    const char* src = R"(
#define COUNT 4
#define TWICE_COUNT (COUNT * 2)
const float kTenth = 0.1f;
const float kThree = 3.0;
const int kBig = 2000000000;
int Tenth() {
    return kTenth * 1000000.0;
}
int Half() {
    return kThree / 2 * 10;
}
int Macro() {
    int a[COUNT];
    a[COUNT - 1] = TWICE_COUNT;
    return a[3] + kBig;
}
)";
    check_parity(src, {{"Tenth", {}}, {"Half", {}}, {"Macro", {}}}, {"Tenth", "Half", "Macro"});
}

TEST_CASE("script parity: shifts and integer division edges") {
    const char* src = R"(
int Left(int x, int n) {
    return x << n;
}
int Right(int x, int n) {
    x >>= n;
    return x;
}
int Quotient(int a, int b) {
    return a / b;
}
int Rest(int a, int b) {
    return a % b;
}
)";
    check_parity(src,
                 {{"Left", {num(1), num(4)}},
                  {"Left", {num(1), num(40)}},
                  {"Right", {num(1024), num(70)}},
                  {"Right", {num(-16), num(2)}},
                  {"Quotient", {num(-2147483648LL), num(-1)}},
                  {"Rest", {num(-2147483648LL), num(-1)}},
                  {"Quotient", {num(1), num(0)}, "divided by zero"},
                  {"Rest", {num(1), num(0)}, "divided by zero"}},
                 {"Left", "Right", "Quotient", "Rest"});
}

TEST_CASE("script parity: strings, literals and character escapes") {
    const char* src = R"(
int Compare() {
    char name[16] = "abc";
    char* other = "abc";
    int bits = 0;
    if (other == name) bits += 1;
    if ("\a" == "a") bits += 2;
    if ("\x41" == "A") bits += 4;
    return bits + 'a' + 1;
}
int Format(int n) {
    char text[32];
    snprintf(text, 32, "unit %d of %s", n, "four");
    if (text == "unit 2 of four") return 1;
    return 0;
}
int Pick(char* s) {
    switch (s) {
    case "one":
        return 1;
    case "two":
        return 2;
    }
    return 0;
}
int FromConst() {
    const char* c = "two";
    return Pick(c);
}
)";
    check_parity(src, {{"Compare", {}}, {"Format", {num(2)}}, {"FromConst", {}}},
                 {"Compare", "Format", "Pick", "FromConst"});
}

TEST_CASE("script parity: call arguments are evaluated left to right") {
    const char* src = R"(
int g_count = 0;
int Next() {
    g_count++;
    return g_count;
}
int Pair(int a, int b) {
    return a * 10 + b;
}
int Order() {
    g_count = 0;
    return Pair(Next(), Next());
}
)";
    check_parity(src, {{"Order", {}}}, {"Next", "Pair", "Order"});
}

TEST_CASE("script parity: `int i == 1` declares i without setting it") {
    const char* src = R"(
int Fresh() {
    int n = 0;
    for (int i == 1; i < 5; i++) n = n * 10 + i + 1;
    return n;
}
int Again() {
    int n = 0;
    for (int i = 0; i < 3; i++) n += i;
    for (int i == 1; i < 5; i++) n = n * 10 + i;
    return n;
}
)";
    check_parity(src, {{"Fresh", {}}, {"Again", {}}}, {"Fresh", "Again"});
}

TEST_CASE("script parity: a constant without a written size has the size of its text") {
    const char* src = R"(
const char kName[] = "gate1";
const char kEmpty[] = "";
const char kRoomy[16] = "gate1";
char g_text[] = "hello";
int Read() {
    int sum = 0;
    for (int i = 0; i < 5; i++) sum = sum * 3 + kName[i] + g_text[i];
    if (kName == "gate1") sum++;
    if (kEmpty == "") sum += 2;
    if (kRoomy == kName) sum += 4;
    return sum;
}
)";
    check_parity(src, {{"Read", {}}}, {"Read"});
}

TEST_CASE("script parity: a function with a very large local array stays interpreted") {
    const char* src = R"(
int Large() {
    int values[200000];
    values[199999] = 7;
    return values[199999];
}
int Small() { return 3; }
)";
    check_parity(src, {{"Large", {}}, {"Small", {}}}, {"Small"});
}

TEST_CASE("script parity: a local variable may be named like a C++ keyword") {
    const char* src = R"(
int Text(int n) {
    char new[14];
    snprintf(new, 14, "PERS%i", n);
    int or = 2;
    if (new == "PERS3") return or;
    return 0;
}
)";
    check_parity(src, {{"Text", {num(3)}}, {"Text", {num(4)}}}, {"Text"});
}

TEST_CASE("script parity: elements of a global bool array") {
    const char* src = R"(
const int kCount = 31;
bool g_day[kCount];
g_day[1] = true;
g_day[2] = false;
bool g_bed[kCount];
g_bed[1] = false;
g_bed[2] = false;;
g_bed[3] = true;
g_bed[10] = false;
g_bed[11] = true;
int Bits(int k) {
    int n = 0;
    for (int i = 0; i < 1; i++) {
        if (g_day[k]) n += 1;
        if (g_bed[k]) n += 2;
    }
    return n;
}
object Flags : CommandScript {
    bool first;
    bool second;
    bool third;
    int count;
    Flags() { first = false; second = true; third = true; count = 5; }
    int Turn() {
        first = !first;
        return (first ? 1 : 0) + (second ? 2 : 0) + (third ? 4 : 0) + count * 8;
    }
};
int Set(int k, int on) {
    g_bed[k] = on > 0;
    if (g_bed[k]) return 1;
    return 0;
}
)";
    std::vector<Call> calls;
    for (int k = 0; k < 14; ++k) calls.push_back({"Bits", {num(k)}});
    calls.push_back({"Set", {num(2), num(5)}});
    calls.push_back({"Bits", {num(2)}});
    check_parity(src, calls, {"Bits", "Set"});
}

TEST_CASE("script parity: enumerators are defined once") {
    const char* src = R"(
enum { kNone, kLanding, kDone = 7, };
enum State { STATE_WALK, STATE_WAIT = 4, STATE_RUN };
int Sum(int n) {
    switch (n) {
    case STATE_WAIT:
        return kDone;
    case kLanding:
        return STATE_RUN;
    }
    return STATE_WAIT * 10 + kLanding;
}
)";
    check_parity(src, {{"Sum", {num(4)}}, {"Sum", {num(1)}}, {"Sum", {num(9)}}}, {"Sum"});
}

TEST_CASE("script parity: structs, references, pointers and operators") {
    const char* src = R"(
struct Slot {
    int id;
    float weight;
    char name[12];
    bool used;
};
int g_seen = 0;
void Swap(int &a, int &b) { int t = a; a = b; b = t; }
void Fill(Slot *s, int id) { s->id = id; s->weight = id * 1.5f; s->used = true; snprintf(s->name, 12, "s%d", id); }
int Touch(int v) { g_seen = g_seen * 10 + v; return v; }
int Refs(int x, int y) {
    Swap(x, y);
    return x * 100 + y;
}
int Structs() {
    Slot slots[3];
    for (int i = 0; i < 3; i++) Fill(&slots[i], i + 4);
    Slot copy = slots[1];
    copy.id += 10;
    return copy.id * 1000 + slots[1].id * 100 + (copy.name == "s5" ? 10 : 0) + (int)(copy.weight * 2);
}
int Lazy(int x) {
    g_seen = 0;
    if (Touch(x) > 1 && Touch(2) || !Touch(3)) g_seen = g_seen * 10 + 9;
    return g_seen;
}
int Mixed(int x) {
    unsigned int u = 4000000000;
    char c = 200;
    short h = 70000;
    float f = 16777217;
    int n = x;
    n *= 1.5;
    n -= -3;
    int post = n++;
    ++n;
    int *p = &n;
    *p += 5;
    return (u > 5 ? 1 : 0) + c * 2 + h + (f == 16777216 ? 7 : 0) + n * 1000 + post;
}
int Walk() {
    char text[] = "abcd";
    char *p = text;
    int sum = 0;
    while (*p) { sum = sum * 2 + *p; p++; }
    do { sum--; if (sum % 7 == 0) break; } while (sum > 0);
    return sum;
}
)";
    check_parity(src,
                 {{"Refs", {num(3), num(8)}}, {"Structs", {}}, {"Lazy", {num(5)}}, {"Lazy", {num(0)}},
                  {"Mixed", {num(7)}}, {"Mixed", {num(-9)}}, {"Walk", {}}},
                 {"Refs", "Structs", "Lazy", "Mixed", "Walk"});
}

TEST_CASE("script engine: assigning makes an object whose declaration did not run") {
    const char* src = R"(
int Use(int x) {
    if (x > 0) {
        Vector v(1, 2, 3);
    }
    v = Vector(4, 5, 6);
    return v.x * 10 + v.z;
}
)";
    for (const Way way : {Way::Cint, Way::Engine}) {
        const auto out = parity_run(way, src, {{"Use", {num(1)}}, {"Use", {num(0)}}}, {"Use"}, {});
        CHECK(out[0].value == 46);
        CHECK(out[1].ok);
        CHECK(out[1].value == 46);
    }
}

TEST_CASE("script engine: an object whose declaration did not run is not defined") {
    const char* src = R"(
int Use(int x) {
    if (x > 0) {
        Vector v(3, 4, 5);
        GameObject o;
    }
    if (o.IsValid()) return 1;
    return 2;
}
int Number(int x) {
    if (x > 0) {
        int q = 2;
    }
    return q;
}
)";
    // As in CINT, also for simple variables. Machine code goes on with an object that is not valid.
    for (const Way way : {Way::Cint, Way::Engine}) {
        const auto out = parity_run(way, src, {{"Use", {num(1)}}, {"Use", {num(0)}}, {"Number", {num(1)}}, {"Number", {num(0)}}},
                                    {"Use", "Number"}, {});
        CHECK(out[0].ok);
        CHECK(out[0].value == 2);
        CHECK_FALSE(out[1].ok);
        CHECK(out[1].error.find("Symbol o is not defined") != std::string::npos);
        CHECK(out[2].value == 2);
        CHECK_FALSE(out[3].ok);
        CHECK(out[3].error.find("Symbol q is not defined") != std::string::npos);
    }
}

TEST_CASE("script parity: a function named like a type of the API") {
    const char* src = R"(
// OEDamage::Part exists.
int Part(int x) { return x + 1; }
int Post() { int n = 0; for (int i=0; i<12; i++) n += Part(i); return n; }
int Pre() { int n = 0; for (int i=0; i<12; ++i) n += Part(i); return n; }
int Once() { int n = 5; n += Part(3); return n; }
)";
    check_parity(src, {{"Post", {}}, {"Pre", {}}, {"Once", {}}}, {"Part", "Post", "Pre", "Once"});
}
