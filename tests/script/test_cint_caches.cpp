// The lookup caches and pools added to the vendored CINT (third_party/cint/README.md):
// each case would answer wrongly, or crash, if a cache outlived what it described.
// Native compilation is off so that CINT itself runs the scripts.

#include "oe/script/legacy_host.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

using namespace oe::script;

namespace {

struct Interpreter {
    oe::vfs::Vfs vfs;
    std::unique_ptr<LegacyScriptHost> host;

    Interpreter()
    {
        LegacyScriptHost::Options options;
        options.native_compile = false;
        options.call_time_limit_ms = 0;
        auto created = LegacyScriptHost::create(vfs, options);
        REQUIRE(created);
        host = std::move(*created);
    }

    ScriptId load(std::string_view path, std::string_view source)
    {
        const auto id = host->load_source(path, source);
        REQUIRE(id);
        return *id;
    }

    std::int64_t number(ScriptId id, std::string_view function)
    {
        const auto result = host->call_function(id, function);
        REQUIRE(result);
        return std::get<std::int64_t>(*result);
    }

    std::int64_t number(ScriptId id, std::string_view function, std::int64_t argument)
    {
        const Value args[] = {argument};
        const auto result = host->call_function(id, function, args);
        REQUIRE(result);
        return std::get<std::int64_t>(*result);
    }
};

// The same function and variable names every time, with values that depend on the round.
std::string reload_source(int round)
{
    const std::string n = std::to_string(round);
    std::string source = "int gValue = " + n + ";\n";
    source += "int gCount = 0;\n";
    // A different number of functions, so that a stale table has other entries in place.
    for (int i = 0; i < round % 4; ++i) source += "int Filler" + std::to_string(i) + "() { return 0; }\n";
    source += "int Value() { return gValue; }\n";
    source += "int Scaled(int f) { return f * " + n + "; }\n";
    source += "int Bump() { gCount = gCount + 1; return gCount; }\n";
    source += "int Both() { return Value() + Scaled(10) + Bump(); }\n";
    return source;
}

} // namespace

TEST_CASE("cint caches: reloading a script with the same names finds the new definitions")
{
    Interpreter cint;
    const ScriptId kept = cint.load("Scripts/kept.script", "int gValue = 7;\nint Value() { return gValue; }\n");
    for (int round = 1; round <= 40; ++round) {
        const ScriptId id = cint.load("Scripts/again.script", reload_source(round));
        CHECK(cint.number(id, "Both") == round + 10 * round + 1);
        CHECK(cint.number(id, "Both") == round + 10 * round + 2);
        CHECK(cint.number(id, "Value") == round);
        CHECK(cint.number(kept, "Value") == 7);
        cint.host->unload(id);
    }
    CHECK(cint.number(kept, "Value") == 7);
}

TEST_CASE("cint caches: a constant of another script follows its reload")
{
    Interpreter cint;
    // Loaded first, so that unloading the script with the constant leaves it in place.
    const ScriptId reader = cint.load("Scripts/reader.script", "int Read() { return SHARED_LIMIT; }\n");
    for (int round = 1; round <= 5; ++round) {
        const ScriptId id = cint.load("Scripts/limit.script",
                                      "const int SHARED_LIMIT = " + std::to_string(round * 3) + ";\n");
        CHECK(cint.number(reader, "Read") == round * 3);
        CHECK(cint.number(reader, "Read") == round * 3);
        cint.host->unload(id);
        CHECK_FALSE(cint.host->call_function(reader, "Read"));
    }
}

TEST_CASE("cint caches: overloads are chosen across base and derived classes")
{
    Interpreter cint;
    const ScriptId id = cint.load("Scripts/overloads.script", R"(
class Base {
public:
    int Plain() { return 1; }
    int Twice(int v) { return 2 * v; }
    int Kind(int v) { return 100; }
};
class Derived : public Base {
public:
    int Kind(int v) { return 200; }
    int Kind(const char* v) { return 300; }
    int Kind() { return 400; }
    int Kind(int a, int b) { return 500 + a + b; }
};
int Free() { return 1; }
int Free(int a) { return 2; }
int Free(const char* a) { return 3; }
int Sum()
{
    Base b;
    Derived d;
    int total = 0;
    for (int i = 0; i < 20; i++) {
        total += b.Plain() + b.Kind(1) + b.Twice(i);
        total += d.Plain() + d.Twice(i) + d.Kind(1) + d.Kind("x") + d.Kind() + d.Kind(1, 2);
    }
    return total;
}
int Picks() { return Free() * 100 + Free(1) * 10 + Free("a"); }
)");
    // b: 20 * (1 + 100) + 380; d: 20 * (1 + 200 + 300 + 400 + 503) + 380.
    CHECK(cint.number(id, "Sum") == 20 * 101 + 380 + 20 * 1404 + 380);
    CHECK(cint.number(id, "Picks") == 123);
    CHECK(cint.number(id, "Picks") == 123);
}

TEST_CASE("cint caches: an error in nested calls leaves later calls working")
{
    Interpreter cint;
    const ScriptId id = cint.load("Scripts/errors.script", R"(
int gDepth = 0;
int Inner(int n)
{
    int a = n;
    if (n == 0) NoSuchFunction();
    return a;
}
int Middle(int n)
{
    int b = 10;
    return b + Inner(n);
}
int Outer(int n)
{
    int c = 100;
    gDepth = gDepth + 1;
    return c + Middle(n);
}
int Depth() { return gDepth; }
)");
    for (int round = 1; round <= 100; ++round) {
        CHECK(cint.number(id, "Outer", 5) == 115);
        const Value zero[] = {std::int64_t{0}};
        CHECK_FALSE(cint.host->call_function(id, "Outer", zero));
    }
    CHECK(cint.number(id, "Outer", 2) == 112);
    CHECK(cint.number(id, "Depth") == 201);
}

TEST_CASE("cint caches: recursion keeps every level's locals")
{
    Interpreter cint;
    const ScriptId id = cint.load("Scripts/recursion.script", R"(
int Sum(int n)
{
    if (n <= 0) return 0;
    int mine = n;
    int twice = 0;
    for (int i = 0; i < 2; i++) twice += mine;
    int below = Sum(n - 1);
    return below + twice - mine;
}
)");
    CHECK(cint.number(id, "Sum", 40) == 40 * 41 / 2);
    CHECK(cint.number(id, "Sum", 40) == 40 * 41 / 2);
    CHECK(cint.number(id, "Sum", 3) == 6);
}

TEST_CASE("cint caches: many locals and globals are each found")
{
    constexpr int kCount = 300;
    std::string source;
    for (int i = 0; i < kCount; ++i) {
        source += "int g" + std::to_string(i) + " = " + std::to_string(i) + ";\n";
    }
    source += "int Locals()\n{\n";
    for (int i = 0; i < kCount; ++i) {
        source += "    int v" + std::to_string(i) + " = " + std::to_string(i) + ";\n";
    }
    source += "    int total = 0;\n";
    for (int i = 0; i < kCount; ++i) {
        source += "    total += v" + std::to_string(i) + " + g" + std::to_string(i) + ";\n";
    }
    source += "    return total;\n}\n";

    Interpreter cint;
    const ScriptId id = cint.load("Scripts/locals.script", source);
    for (int round = 0; round < 3; ++round) {
        CHECK(cint.number(id, "Locals") == kCount * (kCount - 1));
    }
}

TEST_CASE("cint caches: repeated string literals keep their text")
{
    Interpreter cint;
    const ScriptId id = cint.load("Scripts/literals.script", R"(
int Check()
{
    const char* a = "alpha";
    const char* b = "beta";
    const char* empty = "";
    const char* escaped = "tab\t\"quoted\"";
    int good = 0;
    if (a == "alpha") good++;
    if (b == "beta") good++;
    if (a != b) good++;
    if (empty == "") good++;
    if (escaped == "tab\t\"quoted\"") good++;
    return good;
}
int Many()
{
    int good = 0;
    for (int i = 0; i < 3000; i++) good += Check();
    return good;
}
)");
    CHECK(cint.number(id, "Many") == 3000 * 5);

    // Longer than the buffers that are kept on the stack.
    const std::string text(5000, 'x');
    const ScriptId longer =
        cint.load("Scripts/long.script", "const char* Long() { return \"" + text + "\"; }\n");
    for (int round = 0; round < 3; ++round) {
        const auto result = cint.host->call_function(longer, "Long");
        REQUIRE(result);
        CHECK(std::get<std::string>(*result) == text);
    }
}

TEST_CASE("cint caches: error lines count comments and CRLF line ends")
{
    std::string source = R"(/* first
   } { */
// } ) "
int Run()
{
    if (0) {
        // } a brace and a "quote in a comment
        /* another }
           ) */
        return 1;
    }
    NoSuchFunction();
    return 0;
}
)";
    std::string crlf;
    for (const char c : source) {
        if (c == '\n') crlf += '\r';
        crlf += c;
    }

    Interpreter cint;
    for (const std::string& text : {source, crlf}) {
        const ScriptId id = cint.load("Scripts/lines.script", text);
        CHECK_FALSE(cint.host->call_function(id, "Run"));
        bool found = false;
        std::string seen;
        for (const ScriptMessage& m : cint.host->messages(id)) {
            seen += std::to_string(m.line) + ": " + m.text + "\n";
            if (m.severity == ScriptMessage::Severity::Error && m.line == 12) found = true;
        }
        CAPTURE(seen);
        CHECK(found);
        cint.host->unload(id);
    }
}
