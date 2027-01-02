#include "oe/core/text.hpp"
#include "oe/script/legacy_api_table.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/script/legacy_preprocess.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <span>
#include <string>
#include <vector>

using namespace oe::script;

namespace {

std::size_t count_lines(const std::string& s) { return static_cast<std::size_t>(std::count(s.begin(), s.end(), '\n')); }

std::uint64_t calls_of(std::string_view scope, std::string_view name)
{
    std::uint64_t total = 0;
    for (std::size_t i = 0; i < oe::legacy_api::kFunctionCount; ++i) {
        if (scope == oe::legacy_api::kFunctions[i].scope && name == oe::legacy_api::kFunctions[i].name) {
            total += oe::legacy_api::g_call_counts[i];
        }
    }
    return total;
}

bool has_error(const LegacyScriptHost& host, ScriptId id, std::string_view part)
{
    for (const ScriptMessage& m : host.messages(id)) {
        if (m.severity == ScriptMessage::Severity::Error && m.text.find(part) != std::string::npos) return true;
    }
    return false;
}

Value neutral(std::string_view type) { return ObjectRef{std::string(type), oe::legacy_api::neutral_object(type)}; }

const char* kCommand = R"(// A command in the original dialect.
object VcmdTest : CommandScript
{
	VcmdTest()
	{
		SetIcon("test");
	}

	bool CheckPossible(GameObject *Caller)
	{
		if (!Caller->IsValid())
			return false;
		return true;
	}

	int Twice(int v) { return 2 * v; }
	float Half(float v) { return v / 2.0f; }
	const char* Name() { return "object VcmdTest in a string"; }
};
)";

std::string preprocessed_blob(std::string_view source)
{
    auto put = [](std::string& out, std::string_view s) {
        const auto n = static_cast<std::uint32_t>(s.size());
        for (int i = 0; i < 4; ++i) out += static_cast<char>((n >> (8 * i)) & 0xFF);
        out += s;
    };
    std::string blob = "\x01\x02\x03\x04";
    put(blob, "mod:Scripts/x.script1234");
    put(blob, "_x1234");
    put(blob, source);
    return blob;
}

} // namespace

TEST_CASE("legacy preprocessing turns objects into classes and keeps line numbers")
{
    const PreprocessedScript pp = preprocess_legacy_script(kCommand, "mod:Scripts/Game/Command/Test.script", 7);
    REQUIRE(pp.objects.size() == 1);
    CHECK(pp.objects[0].name == "VcmdTest");
    CHECK(pp.objects[0].base == "CommandScript");
    CHECK(pp.objects[0].line == 2);
    CHECK(pp.objects[0].had_constructor);
    CHECK(pp.source.find("class CLASS_VcmdTest : public CommandScript") != std::string::npos);
    CHECK(pp.source.find("CLASS_VcmdTest()") != std::string::npos);
    CHECK(pp.source.find(": CommandScript(\"CLASS_VcmdTest\", \"VcmdTest\")") != std::string::npos);
    CHECK(pp.source.find("}; CLASS_VcmdTest VcmdTest;") != std::string::npos);
    CHECK(pp.source.find("const int PROCESS_ID = 7;") != std::string::npos);
    CHECK(pp.source.rfind("namespace " + pp.namespace_name + " {", 0) == 0);
    // Strings and comments are left alone; lines stay where they were (+2 for the end).
    CHECK(pp.source.find("\"object VcmdTest in a string\"") != std::string::npos);
    CHECK(count_lines(pp.source) == count_lines(kCommand) + 2);
}

TEST_CASE("legacy preprocessing repairs a numeric case before a local constant")
{
    const std::string source = R"(
object Test : CommandScript {
    void Run(int n) {
        const char* text = "case 3 const int";
        switch(n) {
            case 1: const int a = 1; break;
            case 2 /* choice */ const int b = 2; break;
        }
    }
};
)";
    const auto pp = preprocess_legacy_script(source, "test.script", 1);
    CHECK(pp.source.find("case 1: const int") != std::string::npos);
    CHECK(pp.source.find("case 2: /* choice */ const int") != std::string::npos);
    CHECK(pp.source.find("case 3 const int") != std::string::npos);
    CHECK(count_lines(pp.source) == count_lines(source) + 2);
}

TEST_CASE("legacy preprocessing adds a constructor when the object has none")
{
    const std::string src = "object\r\nNoCtor :CommandScript\r\n{\r\n\tint x;\r\n};\r\n";
    const PreprocessedScript pp = preprocess_legacy_script(src, "a.script", 1);
    REQUIRE(pp.objects.size() == 1);
    CHECK_FALSE(pp.objects[0].had_constructor);
    CHECK(pp.source.find("CLASS_NoCtor() : CommandScript(\"CLASS_NoCtor\", \"NoCtor\") {}") != std::string::npos);
    CHECK(pp.source.find('\r') == std::string::npos);
    CHECK(count_lines(pp.source) == 5 + 2);
}

TEST_CASE("legacy preprocessing: \"Object\" spelling and void constructors")
{
    const std::string src = "Object Upper : CommandScript\n{\n\tUpper() {}\n};\n"
                            "object VoidCtor: CommandScript\n{\n\tvoid VoidCtor() { }\n};\n";
    const PreprocessedScript pp = preprocess_legacy_script(src, "a.script", 1);
    REQUIRE(pp.objects.size() == 2);
    CHECK(pp.objects[0].name == "Upper");
    CHECK(pp.objects[1].name == "VoidCtor");
    CHECK(pp.objects[1].had_constructor);
}

TEST_CASE("preprocessed scripts with a [longpath] header are recognized")
{
    using namespace std::string_literals;
    const std::string blob = "\x12\x12\x12\x12\x12\0\0\0[longpath]d16209\0\0\0_Ad16209\x12\0\0"s
                             "namespace A { const int PROCESS_ID=99;\nclass CLASS_A : public CommandScript\n{\npublic:\n"
                             "CLASS_A() : CommandScript(\"CLASS_A\", \"A\") {}\n};\nCLASS_A A;\n};"s;
    const auto pp = read_preprocessed_legacy_script(blob, "Scripts/Game/Command/A.script", 5);
    REQUIRE(pp.has_value());
    REQUIRE(pp->objects.size() == 1);
    CHECK(pp->objects[0].name == "A");
    CHECK(pp->source.rfind("namespace " + pp->namespace_name + " {", 0) == 0);
    CHECK(pp->source.find("PROCESS_ID=5;") != std::string::npos);
}

TEST_CASE("legacy commands with pragma compile run in the interpreter")
{
    oe::vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    auto& host = **created;
    const auto id = host.load_source("Scripts/Game/Command/Hint.script", R"(
#pragma compile
object Hint : CommandScript
{
    int Run() { return 42; }
};
)");
    REQUIRE(id);
    const auto result = host.call_method(*id, "Hint", "Run");
    REQUIRE(result);
    CHECK(std::get<std::int64_t>(*result) == 42);
}

TEST_CASE("legacy source tolerates a stray SOH after a string argument")
{
    const auto pp = preprocess_legacy_script("void F() { log(\"a\x01z\"\x01); }\n",
                                              "control.script", 1);
    REQUIRE(pp.warnings.size() == 1);
    CHECK(pp.source.find("log(\"a\x01z\" );") != std::string::npos);
}

TEST_CASE("legacy preprocessing decodes Windows-1252 / Latin-1 text to UTF-8")
{
    const std::string raw = "// \xE4\xF6\xFC\xDF \xC4\xD6\xDC \x80\nvoid F() {}\n";
    const auto pp = preprocess_legacy_script(raw, "umlaut.script", 1);
    CHECK(oe::text::is_valid_utf8(pp.source));
    CHECK(pp.source.find("// \xC3\xA4\xC3\xB6\xC3\xBC\xC3\x9F \xC3\x84\xC3\x96\xC3\x9C \xE2\x82\xAC") !=
          std::string::npos);
}

TEST_CASE("legacy preprocessing hoists top-level #include directives above the namespace")
{
    const std::string src =
        "#include <stdio.h>\n"
        "#ifdef SOME_FLAG\n"
        "#include \"helper.h\"\n"
        "#endif\n"
        "// #include <ignored_in_comment.h>\n"
        "object IncTest : CommandScript\n"
        "{\n"
        "    void Foo() {\n"
        "        // #include <inside_braces.h>\n"
        "    }\n"
        "};\n";
    const auto pp = preprocess_legacy_script(src, "inc.script", 3);
    const std::size_t inc_stdio = pp.source.find("#include <stdio.h>\n");
    const std::size_t inc_helper = pp.source.find("#include \"helper.h\"\n");
    const std::size_t ns_pos = pp.source.find("namespace " + pp.namespace_name + " {");
    REQUIRE(inc_stdio != std::string::npos);
    REQUIRE(inc_helper != std::string::npos);
    REQUIRE(ns_pos != std::string::npos);
    CHECK(inc_stdio < ns_pos);
    CHECK(inc_helper < ns_pos);
    CHECK(pp.source.find("#line 1\n") < ns_pos);
    // Directives other than top-level #include remain inside the namespace.
    CHECK(pp.source.find("#ifdef SOME_FLAG\n") > ns_pos);
    CHECK(pp.source.find("#endif\n") > ns_pos);
    // Original object line number is unchanged.
    REQUIRE(pp.objects.size() == 1);
    CHECK(pp.objects[0].line == 6);
}

TEST_CASE("loop switch without a matching case stops at its closing brace")
{
    oe::vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    auto& host = **created;
    const auto id = host.load_source("search.script", R"(
int Search() {
    int selected = 0;
    int count = 0;
    for (int i = 0; i < 3; ++i) {
        switch (i) {
            case 2: selected = 1; break;
        }
        count++;
    }
    return count * 10 + selected;
}
)");
    REQUIRE(id);
    const auto result = host.call_function(*id, "Search", {});
    REQUIRE(result);
    CHECK(std::get<std::int64_t>(*result) == 31);
}

TEST_CASE("legacy host: FireObject SetMaterial uses the mod's material table")
{
    namespace sim = oe::sim;
    oe::model::FireMaterial old_mat;
    old_mat.name = "Straw";
    old_mat.heat_output = 1600;
    auto new_mat = old_mat;
    new_mat.name = "NoBurn";
    new_mat.heat_output = 100;
    new_mat.ignition_heat = 1000000;
    new_mat.heat_resistance = 1000;
    oe::model::FireMaterials materials{{old_mat, new_mat}};
    sim::SimSetup setup;
    setup.fire.materials = &materials;
    auto& child = setup.fire.prototypes["box.e4p"].children.emplace_back();
    child.material = old_mat.name;
    sim::Simulation world(setup);
    const auto box = world.world().next_id();
    world.execute(sim::cmd::Spawn{sim::ObjectKind::Object, "box.e4p", "box", {}, 0, sim::kNoPlayer});
    const auto point = world.fire().fire_child(box, 0);
    REQUIRE(world.fire().fire(point));
    oe::vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    auto& host = **created;
    host.set_simulation(&world);
    const auto id = host.load_source("material.script", R"(
        int Change() {
            GameObjectList boxes = Game::GetGameObjects("box");
            GameObject box(boxes.GetObject(0));
            FireObject f = box.GetFireChild(0);
            f.SetMaterial("NoBurn");
            f.Burn();
            return f.IsBurning() ? 0 : 1;
        }
    )");
    REQUIRE(id);
    const auto result = host.call_function(*id, "Change", {});
    REQUIRE(result);
    CHECK(std::get<std::int64_t>(*result) == 1);
    CHECK(world.fire().fire(point)->material == new_mat.name);
    CHECK(world.fire().fire(point)->max_temperature == new_mat.heat_output);
}

TEST_CASE("loop compilation reports an undefined local only on a taken branch")
{
    oe::vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    auto& host = **created;
    const auto id = host.load_source("branches.script", R"(
int Run(int limit) {
    int total = 0;
    for (int i = 0; i < 3; ++i) {
        if (i < limit) total = missing;
        total++;
    }
    return total;
}
int Later() {
    int total = 0;
    for (int i = 0; i < 3; ++i) {
        if (i == 1) total = missing;
    }
    return total;
}
)");
    REQUIRE(id);
    const Value zero[] = {std::int64_t{0}};
    const auto result = host.call_function(*id, "Run", zero);
    REQUIRE(result);
    CHECK(std::get<std::int64_t>(*result) == 3);
    CHECK_FALSE(host.call_function(*id, "Later"));
    CHECK(has_error(host, *id, "missing"));
}

TEST_CASE("legacy call errors identify the current failure after a log and an earlier error")
{
    oe::vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    auto& host = **created;
    const auto id = host.load_source("messages.script", R"(
void First() { System::Log("starting"); absentOne(); }
void Second() { absentTwo(); }
)");
    REQUIRE(id);
    const auto first = host.call_function(*id, "First");
    REQUIRE_FALSE(first);
    CHECK(first.error().message.find("absentOne") != std::string::npos);
    const auto second = host.call_function(*id, "Second");
    REQUIRE_FALSE(second);
    CHECK(second.error().message.find("absentTwo") != std::string::npos);
}

TEST_CASE("legacy unsized local string pointer accepts assignment in a switch")
{
    oe::vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    auto& host = **created;
    const auto id = host.load_source("hint.script", R"(
int Hint(int choice) {
    char *hint[];
    switch (choice) { case 1: hint = "ready"; break; default: return 0; }
    return hint[0];
}
)");
    REQUIRE(id);
    const Value one[] = {std::int64_t{1}};
    const auto result = host.call_function(*id, "Hint", one);
    REQUIRE(result);
    CHECK(std::get<std::int64_t>(*result) == 'r');
}

TEST_CASE("legacy local string lists infer their length from the initializer")
{
    oe::vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    auto& host = **created;
    const auto id = host.load_source("crew.script", R"(
const char *Role(int seat) {
    const char *roles[] = {"driver", "medic", "officer"};
    return roles[seat];
}
)");
    REQUIRE(id);
    const Value last[] = {std::int64_t{2}};
    const auto result = host.call_function(*id, "Role", last);
    REQUIRE(result);
    CHECK(std::get<std::string>(*result) == "officer");
}

TEST_CASE("legacy arrays allow an end pointer but reject reads and writes at the end")
{
    oe::vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    auto& host = **created;
    const auto id = host.load_source("bounds.script", R"(
int data[2];
int End() { int *end = &data[2]; return end == data + 2; }
int Read(int i) { return data[i]; }
void Write(int i) { data[i] = 7; }
)");
    REQUIRE(id);
    const auto end = host.call_function(*id, "End");
    REQUIRE(end);
    CHECK(std::get<std::int64_t>(*end) == 1);
    const Value last[] = {std::int64_t{1}};
    REQUIRE(host.call_function(*id, "Write", last));
    const auto read = host.call_function(*id, "Read", last);
    REQUIRE(read);
    CHECK(std::get<std::int64_t>(*read) == 7);
    const Value past[] = {std::int64_t{2}};
    CHECK_FALSE(host.call_function(*id, "Read", past));
    CHECK_FALSE(host.call_function(*id, "Write", past));
    CHECK(has_error(host, *id, "Array index out of range"));
}

TEST_CASE("legacy empty arrays and skipped loops leave later calls executable")
{
    oe::vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    auto& host = **created;
    const auto id = host.load_source("loops.script", R"(
int Empty() { const char *names[] = {}; return 7; }
void Missing() {
    GameObjectList list;
    for (int i = 0; i < list.GetNumObjects(); ++i) {
        GameObject *entry = list.GetObject(i);
    }
    entry->GetPosition();
}
void Skipped() {
    for (int i = 0; i < 0; ++i) { UnknownFunction(); }
}
const char *Next() { return "ready"; }
)");
    REQUIRE(id);
    const auto empty = host.call_function(*id, "Empty");
    REQUIRE(empty);
    CHECK(std::get<std::int64_t>(*empty) == 7);
    CHECK_FALSE(host.call_function(*id, "Missing"));
    CHECK(host.call_function(*id, "Skipped"));
    const auto next = host.call_function(*id, "Next");
    REQUIRE(next);
    CHECK(std::get<std::string>(*next) == "ready");
}

TEST_CASE("a namespace function called from a method writes the namespace's globals")
{
    // AUBMP's lang.lib: CINT added the calling object's address to the global's.
    oe::vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    LegacyScriptHost& host = **created;
    const auto id = host.load_source("Scripts/Game/Command/Ns.script", R"(
namespace Lang {
bool init = false;
int count = 1;
void runInit() { count = count + 1; init = true; }
int state() { return init ? count : -1; }
}
object NsCmd : CommandScript
{
	int Run() { if (!Lang::init) Lang::runInit(); return Lang::state(); }
};
)");
    REQUIRE(id);
    const auto result = host.call_method(*id, "NsCmd", "Run");
    REQUIRE(result);
    CHECK(std::get<std::int64_t>(*result) == 2);
}

TEST_CASE("script random numbers follow the seed of the game")
{
    const oe::vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    LegacyScriptHost& host = **created;
    const auto id = host.load_source("Scripts/Game/Command/Random.script",
                                     "int Ours() { return Math::rand(); }\nint Plain() { return rand(); }\n");
    REQUIRE(id);
    const auto draw = [&](std::uint32_t seed, const char* function) {
        seed_script_random(seed);
        std::vector<int> out;
        for (int i = 0; i < 8; ++i) {
            const auto value = host.call_function(*id, function);
            REQUIRE(value);
            out.push_back(static_cast<int>(std::get<std::int64_t>(*value)));
        }
        return out;
    };
    for (const char* function : {"Ours", "Plain"}) {
        CHECK(draw(1234, function) == draw(1234, function));
        CHECK(draw(1234, function) != draw(5678, function));
    }
}

TEST_CASE("scripts the original engine preprocessed are recognized")
{
    const std::string source = "namespace _x1234 { const int PROCESS_ID=99;\nclass CLASS_A :  public  CommandScript\n{\npublic:\n"
                               "CLASS_A() : CommandScript(\"CLASS_A\", \"A\") {}\n};\nCLASS_A A;\n};\n";
    const std::string blob = preprocessed_blob(source);
    const auto pp = read_preprocessed_legacy_script(blob, "Scripts/Game/Command/A.script", 5);
    REQUIRE(pp.has_value());
    REQUIRE(pp->objects.size() == 1);
    CHECK(pp->objects[0].name == "A");
    CHECK(pp->objects[0].base == "CommandScript");
    CHECK(pp->source.find("namespace " + pp->namespace_name + " {") == 0);
    CHECK(pp->source.find("PROCESS_ID=5;") != std::string::npos);
    CHECK_FALSE(read_preprocessed_legacy_script("object A : CommandScript {};", "a.script", 1).has_value());
    CHECK_FALSE(read_preprocessed_legacy_script(blob.substr(0, blob.size() - 1), "a.script", 1).has_value());
}

TEST_CASE("headerless generated mission source keeps its object and gets a fresh process id")
{
    const std::string source = "namespace _sample { const int PROCESS_ID=123;\n"
                               "class CLASS_Demo : public MissionScript {};\nCLASS_Demo Demo;\n#line 12\n};";
    const auto pp = read_preprocessed_legacy_script(source, "demo.script", 7);
    REQUIRE(pp);
    REQUIRE(pp->objects.size() == 1);
    CHECK(pp->objects.front().name == "Demo");
    CHECK(pp->objects.front().base == "MissionScript");
    CHECK(pp->source.starts_with("namespace " + pp->namespace_name + " { const int PROCESS_ID=7;"));
    CHECK_FALSE(read_preprocessed_legacy_script(source + " object X : CommandScript {};", "x", 1));
    CHECK_FALSE(read_preprocessed_legacy_script(source.substr(0, source.size() - 2), "x", 1));
    CHECK_FALSE(read_preprocessed_legacy_script("namespace _helper { int x; };", "x", 1));
    CHECK_FALSE(read_preprocessed_legacy_script("namespace _x { const int PROCESS_ID=; };", "x", 1));
}

TEST_CASE("overstated preprocessed lengths need a complete generated ending") {
    const auto overstated = [](std::string body) {
        auto blob = preprocessed_blob(body + std::string(55, ' '));
        blob.resize(blob.size() - 55);
        return read_preprocessed_legacy_script(blob, "x.script", 1);
    };
    const std::string head = "namespace _x1234 { const int PROCESS_ID=1;\n";
    const auto pp = overstated(head + "#line 62\n\n};\n");
    REQUIRE(pp);
    CHECK(pp->source.ends_with("#line 62\n\n};\n"));
    CHECK(pp->warnings.front().find("long by 55") != std::string::npos);
    CHECK_FALSE(overstated("namespace _x1234"));
    CHECK_FALSE(overstated(head + "#line 62\n}"));
    CHECK_FALSE(overstated(head + "#line 62\n};\nother();\n"));
    CHECK_FALSE(overstated(head + "/*\n#line 62\n*/\n};\n"));
    CHECK_FALSE(overstated(head + "void f() {\n#line 62\n};\n"));
    CHECK_FALSE(overstated(head + "};\n"));
}

TEST_CASE("a short preprocessed source length can end inside a mission method")
{
    using namespace std::string_view_literals;
    const auto prefix = "namespace _x1234 { const int PROCESS_ID=99;\n"
                        "class CLASS_Demo : public MissionScript { public:\n"
                        "CLASS_Demo() : MissionScript(\"CLASS_Demo\", \"Demo\") {}\n"
                        "int Answer() { /* } */ const char *s = \"}\"; return 40"sv;
    const auto suffix = " + 2; }\n};\nCLASS_Demo Demo;\n#line 7\n};\r\n"sv;
    const auto path = "mod:Scripts/Game/Mission/Temporary.em4save"sv;
    std::string blob = preprocessed_blob(prefix);
    blob += suffix;

    const auto pp = read_preprocessed_legacy_script(blob, path, 7);
    REQUIRE(pp);
    CHECK(pp->source.ends_with(suffix));
    CHECK(pp->source.starts_with("namespace " + pp->namespace_name + " { const int PROCESS_ID=7;"));
    REQUIRE(pp->objects.size() == 1);
    CHECK(pp->objects[0].base == "MissionScript");
    CHECK(pp->objects[0].name == "Demo");

    oe::vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    LegacyScriptHost& host = **created;
    const auto id = host.load_source(path, blob);
    REQUIRE(id);
    const auto answer = host.call_method(*id, "Demo", "Answer");
    REQUIRE(answer);
    CHECK(std::get<std::int64_t>(*answer) == 42);
}

TEST_CASE("preprocessed source recovery rejects unrelated trailers and incomplete namespaces")
{
    const std::string prefix = "namespace _x1234 { const int PROCESS_ID=99;\n";
    const std::string blob = preprocessed_blob(prefix);
    const auto rejected = [](std::string_view data) {
        return !read_preprocessed_legacy_script(data, "x.script", 1);
    };
    CHECK(rejected(preprocessed_blob(prefix + "};") + "namespace other { };"));
    CHECK(rejected(blob + "int x; // };"));
    CHECK(rejected(blob + "class A { int x; };"));
    CHECK(rejected(blob + "}; garbage"));
    CHECK(rejected(blob + "}; namespace other { };"));
    CHECK(rejected(blob + '\0' + "};"));
    CHECK(rejected(preprocessed_blob("namespace _x12345 { ") + "int x; };"));
}

TEST_CASE("the legacy API dictionary initializes without script errors")
{
    oe::vfs::Vfs vfs;
    LegacyScriptHost::Options options;
    options.on_message = [](const ScriptMessage& message) {
        INFO(message.text);
        CHECK(message.severity != ScriptMessage::Severity::Error);
    };
    REQUIRE(LegacyScriptHost::create(vfs, options));
}

TEST_CASE("the legacy script host loads scripts and calls into them")
{
    oe::vfs::Vfs vfs;
    std::vector<std::string> log;
    LegacyScriptHost::Options options;
    options.call_time_limit_ms = 1000;
    options.on_message = [&](const ScriptMessage& m) { log.push_back(m.text); };
    auto created = LegacyScriptHost::create(vfs, options);
    REQUIRE(created);
    LegacyScriptHost& host = **created;

    SUBCASE("only one host at a time")
    {
        CHECK_FALSE(LegacyScriptHost::create(vfs));
    }

    SUBCASE("objects, methods and argument conversion")
    {
        auto id = host.load_source("Scripts/Game/Command/Test.script", kCommand);
        REQUIRE(id);
        const auto objects = host.objects(*id);
        REQUIRE(objects.size() == 1);
        CHECK(objects[0].name == "VcmdTest");
        CHECK(objects[0].base == "CommandScript");
        CHECK(host.has_method(*id, "VcmdTest", "CheckPossible"));
        CHECK_FALSE(host.has_method(*id, "VcmdTest", "PushActions"));

        const std::uint64_t is_valid_before = calls_of("Actor", "IsValid") + calls_of("GameObject", "IsValid");
        const Value caller[] = {neutral("GameObject")};
        auto r = host.call_method(*id, "VcmdTest", "CheckPossible", caller);
        REQUIRE(r);
        // The stub says the object is not valid.
        CHECK(std::get<bool>(*r) == false);
        CHECK(calls_of("Actor", "IsValid") + calls_of("GameObject", "IsValid") == is_valid_before + 1);

        const Value seven[] = {std::int64_t{7}};
        auto twice = host.call_method(*id, "VcmdTest", "Twice", seven);
        REQUIRE(twice);
        CHECK(std::get<std::int64_t>(*twice) == 14);
        const Value three[] = {3.0};
        auto half = host.call_method(*id, "VcmdTest", "Half", three);
        REQUIRE(half);
        CHECK(std::get<double>(*half) == doctest::Approx(1.5));
        auto name = host.call_method(*id, "VcmdTest", "Name");
        REQUIRE(name);
        CHECK(std::get<std::string>(*name) == "object VcmdTest in a string");

        CHECK_FALSE(host.call_method(*id, "VcmdTest", "NoSuchMethod"));
        CHECK_FALSE(host.call_method(*id, "NoSuchObject", "CheckPossible", caller));
        host.unload(*id);
        CHECK(host.objects(*id).empty());
    }

    SUBCASE("free functions, engine output and variadic formatting")
    {
        const char* src = R"(
char gText[128];
bool OnLoad()
{
	snprintf(gText, 128, "%s=%d %.2f %u", "n", -3, 0.5f, 7);
	System::Log("log %d", 42);
	return true;
}
const char* Text() { return gText; }
)";
        auto id = host.load_source("Scripts/startup.script", src);
        REQUIRE(id);
        CHECK(host.has_function(*id, "OnLoad"));
        auto r = host.call_function(*id, "OnLoad");
        REQUIRE(r);
        CHECK(std::get<bool>(*r));
        auto text = host.call_function(*id, "Text");
        REQUIRE(text);
        CHECK(std::get<std::string>(*text) == "n=-3 0.50 7");
        REQUIRE_FALSE(host.messages(*id).empty());
        CHECK(host.messages(*id).back().severity == ScriptMessage::Severity::Log);
        CHECK(host.messages(*id).back().text == "log 42");
        CHECK(std::find(log.begin(), log.end(), "log 42") != log.end());
        // Same names in another script do not clash: every script has its own namespace.
        auto other = host.load_source("Scripts/other.script", src);
        REQUIRE(other);
        CHECK(host.call_function(*other, "OnLoad"));
    }

    SUBCASE("source positions survive long seeks, switching files and reload")
    {
        const auto long_script = [](int offset) {
            return "int Part(int x) { return x + " + std::to_string(offset) + "; }\r\n//" +
                   std::string(65536, ' ') +
                   "\r\nint Run() { int n = 0; for (int i=0; i<12; ++i) n += Part(i); return n; }\r\n";
        };
        const auto one = host.load_source("one.script", long_script(1));
        REQUIRE(one);
        for (int offset : {2, 3}) {
            const auto other = host.load_source("other.script", long_script(offset));
            REQUIRE(other);
            for (int round = 0; round < 3; ++round) {
                const auto a = host.call_function(*one, "Run");
                REQUIRE(a);
                CHECK(std::get<std::int64_t>(*a) == 78);
                const auto b = host.call_function(*other, "Run");
                REQUIRE(b);
                CHECK(std::get<std::int64_t>(*b) == 66 + 12 * offset);
            }
            host.unload(*other);
        }
    }

    SUBCASE("a line break can terminate a constructor declaration")
    {
        const auto id = host.load_source("constructor.script", R"(
int Count()
{
    int total = 0;
    VehicleList vehicles("absent")
    if (vehicles.GetNumVehicles() == 0) total += 1;
    Vector a(1, 0, 0)
    for (int i = 0; i < 2; ++i) total += 10;
    Vector b(2, 0, 0) // a comment before the next statement
    while (total < 100) total += 100;
    Vector c(3, 0, 0)
    total += 1000;
    Vector d(4, 0, 0)

    Vector e(5, 0, 0)
    return total + (int)(a.x + b.x + c.x + d.x + e.x);
}
)");
        REQUIRE(id);
        const auto result = host.call_function(*id, "Count");
        REQUIRE(result);
        CHECK(std::get<std::int64_t>(*result) == 1136);
    }

    SUBCASE("strtok continues a dispatch list with NULL and reports its end")
    {
        const auto id = host.load_source("dispatch_list.script", R"(
int Parse()
{
    char list[32];
    snprintf(list, 32, "%s", "21+31+11");
    int first = Math::atoi(strtok(list, "+"));
    int second = Math::atoi(strtok(NULL, "+"));
    int third = Math::atoi(strtok(NULL, "+"));
    if (strtok(NULL, "+") != NULL) return -1;
    return first * 10000 + second * 100 + third;
}
)");
        REQUIRE(id);
        const auto result = host.call_function(*id, "Parse");
        REQUIRE(result);
        CHECK(std::get<std::int64_t>(*result) == 213111);
    }

    SUBCASE("script errors are reported and contained")
    {
        auto bad = host.load_source("bad.script", "int f() { return 1 }\n}}}");
        CHECK_FALSE(bad);
        auto runtime = host.load_source("runtime.script", "int Broken() { return UndefinedThing + 1; }\nint Fine() { return 5; }\n");
        REQUIRE(runtime);
        auto r = host.call_function(*runtime, "Broken");
        CHECK_FALSE(r);
        CHECK(has_error(host, *runtime, "UndefinedThing"));
        auto fine = host.call_function(*runtime, "Fine");
        REQUIRE(fine);
        CHECK(std::get<std::int64_t>(*fine) == 5);

        // A null engine object: CINT refuses to call through it instead of crashing.
        auto null_call = host.load_source("null.script", "bool F(GameObject* o) { return o->IsValid(); }\n");
        REQUIRE(null_call);
        const Value null_arg[] = {ObjectRef{"GameObject", nullptr}};
        CHECK_FALSE(host.call_function(*null_call, "F", null_arg));
        CHECK(has_error(host, *null_call, "illegal pointer to class object"));
        // Copying from a null object is refused too (by the bindings).
        auto null_copy = host.load_source("nullcopy.script", "bool G(Actor* a) { Actor b; b = *a; return true; }\n");
        REQUIRE(null_copy);
        const Value null_actor[] = {ObjectRef{"Actor", nullptr}};
        CHECK_FALSE(host.call_function(*null_copy, "G", null_actor));
        CHECK(has_error(host, *null_copy, "null object"));
        for (const ScriptMessage& m : host.messages(*null_copy)) CHECK(m.text.rfind("!!!", 0) == std::string::npos);
    }

    SUBCASE("a script that fails to load does not break the next one")
    {
        // A conflicting declaration inside a namespace must not leak its scope to the next load.
        // Array element declarations are valid in this dialect (CINT patch 25).
        const char* bad = "const int MaxSounds = 4;\nchar * SoundOpen[MaxSounds];\n"
                          "float SoundOpen;\nint after = 1;\n";
        CHECK_FALSE(host.load_source("broken.script", bad));
        const char* good = "const int Personal = 8;\nconst int FM = 5;\nconst int RH = 32;\n"
                           "object Uses : CommandScript\n{\n\tint Get(bool t) { return (t ? FM : RH) + Personal; }\n};\n";
        auto id = host.load_source("good.script", good);
        REQUIRE(id);
        const Value yes[] = {true};
        auto r = host.call_method(*id, "Uses", "Get", yes);
        REQUIRE(r);
        CHECK(std::get<std::int64_t>(*r) == 13);
    }

    SUBCASE("the watchdog stops endless loops")
    {
        auto id = host.load_source("loop.script",
                                   "int Forever() { int i = 0; while (true) { i++; } return i; }\n"
                                   "int Nested() { for (int a = 0; a >= 0; a++) { for (int b = 0; b < 2; b++) {} } return 1; }\n"
                                   "int Ok() { int s = 0; for (int i = 0; i < 1000; i++) s += i; return s; }\n");
        REQUIRE(id);
        auto r = host.call_function(*id, "Forever");
        CHECK_FALSE(r);
        CHECK(has_error(host, *id, "watchdog"));
        CHECK_FALSE(host.call_function(*id, "Nested"));
        auto ok = host.call_function(*id, "Ok");
        REQUIRE(ok);
        CHECK(std::get<std::int64_t>(*ok) == 499500);
    }

    SUBCASE("character arrays in the script's namespace have storage")
    {
        // The original scripts name things with `const char NAME[] = "...";` at file
        // level, which is inside the script's namespace (CINT left these null).
        const char* src = "const char A[] = \"dealer\";\nchar B[] = \"b\";\nconst char C[10] = \"ccc\";\n"
                          "static const char D[] = \"d\";\nint Sizes() { return sizeof(C); }\n"
                          "const char* Get(int i) { if (i == 0) return A; if (i == 1) return B; if (i == 2) return C; return D; }\n";
        auto id = host.load_source("arrays.script", src);
        REQUIRE(id);
        const char* expected[] = {"dealer", "b", "ccc", "d"};
        for (int i = 0; i < 4; ++i) {
            const Value arg[] = {std::int64_t{i}};
            auto r = host.call_function(*id, "Get", arg);
            REQUIRE(r);
            REQUIRE(std::holds_alternative<std::string>(*r));
            CHECK(std::get<std::string>(*r) == expected[i]);
        }
        auto size = host.call_function(*id, "Sizes");
        REQUIRE(size);
        CHECK(std::get<std::int64_t>(*size) == 10);
    }

    SUBCASE("engine objects at file level, single and in arrays, are built and destroyed")
    {
        const char* src = "Vehicle gOne;\nVehicle gMany[4];\nPerson p; Actor a, b;\n"
                          "int Count() { gMany[2] = gOne; return 4; }\n";
        for (int round = 0; round < 2; ++round) {
            auto id = host.load_source("globals.script", src);
            REQUIRE(id);
            auto r = host.call_function(*id, "Count");
            REQUIRE(r);
            CHECK(std::get<std::int64_t>(*r) == 4);
            host.unload(*id);
        }
    }

    SUBCASE("loops over member arrays of engine objects")
    {
        // Mission 3 of the base game: methods with default arguments on array elements,
        // inside a loop that CINT compiles to bytecode.
        const char* src = R"(
const int MAX_DEALERS = 2;
const char NAME_PATH_HIDE[] = "dealer_hide";
object LoopTest : MissionScript
{
	Person mDealers[MAX_DEALERS];
	LoopTest() {}
	int Run()
	{
		for (int i = 0; i < MAX_DEALERS; ++i)
		{
			mDealers[i].SetObjectPath(NAME_PATH_HIDE);
			mDealers[i].SetFleeing(true, false);
			mDealers[i].SetEquipment(EQUIP_PISTOL);
		}
		return MAX_DEALERS;
	}
};
)";
        auto id = host.load_source("Scripts/Game/Mission/looptest.script", src);
        REQUIRE(id);
        for (int round = 0; round < 3; ++round) {
            auto r = host.call_method(*id, "LoopTest", "Run");
            REQUIRE(r);
            CHECK(std::get<std::int64_t>(*r) == 2);
        }
    }
}

namespace {

std::string read_test_script(const char* name)
{
    const std::string path = std::string(OE_TEST_SCRIPT_DIR) + "/" + name;
    std::string text;
    if (FILE* f = std::fopen(path.c_str(), "rb")) {
        char buf[4096];
        std::size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, n);
        std::fclose(f);
    }
    return text;
}

std::int64_t call_int(LegacyScriptHost& host, ScriptId id, const char* method, std::span<const Value> args)
{
    auto r = host.call_method(id, "StringCompare", method, args);
    REQUIRE(r);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

} // namespace

TEST_CASE("legacy host: only the leaving person's post action sees the house just left")
{
    namespace sim = oe::sim;
    sim::Simulation world(sim::SimSetup{});
    const auto person = world.world().next_id();
    world.execute(sim::cmd::Spawn{sim::ObjectKind::Person, "", "leaving", {}, 0, sim::kNoPlayer});
    world.execute(sim::cmd::Spawn{sim::ObjectKind::Person, "", "outside", {}, 0, sim::kNoPlayer});
    const auto house = world.world().next_id();
    world.execute(sim::cmd::Spawn{sim::ObjectKind::OpenHouse, "", "first", {}, 0, sim::kNoPlayer});
    world.execute(sim::cmd::EnterHouse{person, house});
    world.tick();
    REQUIRE(world.world().mover(person));
    REQUIRE(world.world().mover(person)->house == house);

    oe::vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    auto& host = **created;
    host.set_simulation(&world);
    const auto id = host.load_source("Scripts/Game/Mission/exit.script", R"(
        object ReadHouse : CommandScript {
            void PushActions(GameObject *caller, Actor *target, int child) {
                Person p(caller);
                Mission::SetCounter("nested", p.GetEnteredHouseID());
            }
        };
        object ExitMission : MissionScript {
            ActionCallbackResult OnPostAction(const char *name, ActionCallback *action) {
                if (StrCompare(name, "EActionLeaveHouse") != 0) return ACTION_CONTINUE;
                Person p(action->Owner);
                GameObjectList others = Game::GetGameObjects("outside");
                Person other(others.GetObject(0));
                if (other.IsValid()) Mission::SetCounter("other", other.GetEnteredHouseID());
                Game::ExecuteCommand("ReadHouse", action->Owner);
                Mission::SetCounter("left", p.GetEnteredHouseID());
                int next = Mission::GetCounter("relocate");
                if (next > 0) {
                    p.SetEnteredHouseID(next);
                    Mission::SetCounter("changed", p.GetEnteredHouseID());
                }
                return ACTION_CONTINUE;
            }
            void OnAbortAction(const char *name, ActionCallback *action) {
                Person p(action->Owner);
                Mission::SetCounter("aborted", p.GetEnteredHouseID());
            }
        };
        int CurrentHouse() {
            GameObjectList people = Game::GetGameObjects("leaving");
            Person p(people.GetObject(0));
            return p.GetEnteredHouseID();
        }
    )");
    REQUIRE(id);
    world.execute(sim::cmd::SetMissionActive{true});
    sim::ObjectId expected = sim::kNoObject;
    SUBCASE("the person stays outside") {}
    SUBCASE("a new house takes precedence even inside the callback")
    {
        expected = world.world().next_id();
        world.execute(sim::cmd::Spawn{sim::ObjectKind::OpenHouse, "", "next", {}, 0, sim::kNoPlayer});
        world.execute(sim::cmd::SetMissionCounter{"relocate", static_cast<int>(expected.value)});
    }
    world.execute(sim::cmd::LeaveHouse{person, {}});
    world.tick();
    REQUIRE(world.world().mover(person));
    CHECK(world.world().mover(person)->house == expected);
    const int current = expected ? static_cast<int>(expected.value) : -1;
    CHECK(world.mission_counter("left") == static_cast<int>(house.value));
    CHECK(world.mission_counter("other") == -1);
    CHECK(world.mission_counter("nested") == -1);
    if (current > 0) CHECK(world.mission_counter("changed") == current);
    const auto result = host.call_function(*id, "CurrentHouse");
    REQUIRE(result);
    CHECK(std::get<std::int64_t>(*result) == current);

    world.execute(sim::cmd::LeaveHouse{person, house}); // Already outside or in a different house.
    world.tick();
    CHECK(world.mission_counter("aborted") == current);
}

TEST_CASE("strings compare by text in switch, == and != (tests/script/scripts/string_compare.script)")
{
    oe::vfs::Vfs vfs;
    std::vector<std::string> log;
    LegacyScriptHost::Options options;
    options.on_message = [&](const ScriptMessage& m) { log.push_back(m.text); };
    auto created = LegacyScriptHost::create(vfs, options);
    REQUIRE(created);
    LegacyScriptHost& host = **created;

    const std::string source = read_test_script("string_compare.script");
    REQUIRE_FALSE(source.empty());
    auto id = host.load_source("Scripts/Game/Mission/string_compare.script", source);
    REQUIRE(id);

    // The strings come from the host, as the engine's callback arguments do: equal text
    // at another address.
    const auto arg = [](const char* s) { return std::vector<Value>{std::string(s)}; };

    CHECK(call_int(host, *id, "Switch", arg("literal")) == 1);
    CHECK(call_int(host, *id, "Switch", arg("hint")) == 2);
    CHECK(call_int(host, *id, "Switch", arg("ptr")) == 3);
    CHECK(call_int(host, *id, "Switch", arg("end")) == 4);
    CHECK(call_int(host, *id, "Switch", arg("Hint")) == 0); // case matters
    CHECK(call_int(host, *id, "Switch", arg("")) == 0);

    CHECK(call_int(host, *id, "FallThrough", arg("a")) == 11);
    CHECK(call_int(host, *id, "FallThrough", arg("b")) == 10);
    CHECK(call_int(host, *id, "FallThrough", arg("c")) == 100);
    CHECK(call_int(host, *id, "FallThrough", arg("d")) == 0);

    CHECK(call_int(host, *id, "Equal", arg("literal")) == (1 | 2 | 8));
    CHECK(call_int(host, *id, "Equal", arg("hint")) == (4 | 16));
    CHECK(call_int(host, *id, "Equal", arg("none")) == 0);

    CHECK(call_int(host, *id, "NotEqual", arg("literal")) == (2 | 4));
    CHECK(call_int(host, *id, "NotEqual", arg("hint")) == 1);

    CHECK(call_int(host, *id, "Null", arg("x")) == (4 | 16));
    CHECK(call_int(host, *id, "Null", std::vector<Value>{std::int64_t{0}}) == (1 | 2 | 4));

    CHECK(call_int(host, *id, "InLoop", arg("loop")) == 4 * (1 + 10 + 100));
    CHECK(call_int(host, *id, "InLoop", arg("hint")) == 4 * (10 + 1000));
    CHECK(call_int(host, *id, "InLoop", arg("end")) == 0);

    const Value two_objects[] = {neutral("GameObject"), neutral("GameObject")};
    auto same = host.call_method(*id, "StringCompare", "SameObject", two_objects);
    REQUIRE(same);
    CHECK(std::get<bool>(*same));
    const Value different[] = {neutral("GameObject"), ObjectRef{"GameObject", nullptr}};
    auto diff = host.call_method(*id, "StringCompare", "SameObject", different);
    REQUIRE(diff);
    CHECK_FALSE(std::get<bool>(*diff));

    const Value hint_timer[] = {std::string("hint"), std::int64_t{3}};
    REQUIRE(host.call_method(*id, "StringCompare", "OnTimer", hint_timer));
    const Value spark_timer[] = {std::string("spark_timer1"), std::int64_t{0}};
    REQUIRE(host.call_method(*id, "StringCompare", "OnTimer", spark_timer));
    CHECK(std::find(log.begin(), log.end(), "timer hint 3") != log.end());
    CHECK(std::find(log.begin(), log.end(), "spark 1") != log.end());
    CHECK(std::find(log.begin(), log.end(), "timer other") == log.end());
}

// CINT has no block scope, so a loop or both arms of an `if` declare the same array again;
// KH's call manager does (third_party/cint/README.md).
TEST_CASE("legacy scripts may declare a char array from a string more than once")
{
    oe::vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    LegacyScriptHost& host = **created;
    const char* src = R"(
int Lengths()
{
    int n = 0;
    for (int k = 0; k < 4; k++) {
        if (k < 2) char t[] = "ab";
        else char t[] = "abcd";
        n += strlen(t);
    }
    return n;
}
// The same for an object of an engine class: the arm not taken must leave it alone.
int Arm(int first)
{
    int n = 0;
    for (int k = 0; k < 3; k++) {
        if (first) { Vector v(1.0f, 0.0f, 0.0f); }
        else Vector v(2.0f, 0.0f, 0.0f);
        n += int(v.x);
    }
    return n;
}
int Arms() { return Arm(1) * 10 + Arm(0); }
)";
    auto id = host.load_source("Scripts/startup.script", src);
    REQUIRE(id);
    auto arms = host.call_function(*id, "Arms");
    REQUIRE(arms);
    CHECK(std::visit([](const auto& v) {
        if constexpr (std::is_arithmetic_v<std::decay_t<decltype(v)>>) return static_cast<int>(v);
        else return -1;
    }, *arms) == 36);
    auto r = host.call_function(*id, "Lengths");
    REQUIRE(r);
    CHECK(std::visit([](const auto& v) {
        if constexpr (std::is_arithmetic_v<std::decay_t<decltype(v)>>) return static_cast<int>(v);
        else return -1;
    }, *r) == 12);
}

TEST_CASE("a data member may be assigned a temporary object inside a loop") {
    // Base missions 6, 8 and the tutorial: `mInformant = Person(obj);` while walking the
    // map's objects. CINT's loop bytecode lost the member's address (third_party/cint).
    oe::vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    LegacyScriptHost& host = **created;
    auto id = host.load_source("Scripts/startup.script", R"(
struct Holder {
    Person mPerson;
    int Take()
    {
        GameObject o;
        int n = 0;
        for (int i = 0; i < 4; i++) {
            if (i == 2) {
                mPerson = Person(&o);
                n += 10;
            }
            n++;
        }
        return n;
    }
};
int Run() { Holder h; return h.Take(); }
)");
    REQUIRE(id);
    const auto result = host.call_function(*id, "Run");
    REQUIRE_MESSAGE(result, result.error().message);
    CHECK(std::get<std::int64_t>(*result) == 14);
}

TEST_CASE("a conditional with a scope operator in a branch splits at its own colon (tests/script/scripts/ternary_scope.script)")
{
    oe::vfs::Vfs vfs;
    std::vector<std::string> log;
    LegacyScriptHost::Options options;
    options.on_message = [&](const ScriptMessage& m) { log.push_back(m.text); };
    auto created = LegacyScriptHost::create(vfs, options);
    REQUIRE(created);
    LegacyScriptHost& host = **created;

    const std::string source = read_test_script("ternary_scope.script");
    REQUIRE_FALSE(source.empty());
    auto id = host.load_source("Scripts/Game/Mission/ternary_scope.script", source);
    REQUIRE(id);

    const auto call = [&](const char* method, std::vector<Value> args) {
        auto r = host.call_method(*id, "TernaryScope", method, args);
        REQUIRE(r);
        REQUIRE(std::holds_alternative<std::int64_t>(*r));
        return std::get<std::int64_t>(*r);
    };
    const auto ints = [](std::initializer_list<int> v) {
        std::vector<Value> out;
        for (const int i : v) out.emplace_back(std::int64_t{i});
        return out;
    };

    CHECK(call("Pick", ints({1})) == 7);
    CHECK(call("Pick", ints({0})) == 3);
    CHECK(call("PickNoSpaces", ints({1})) == 7);
    CHECK(call("PickNoSpaces", ints({0})) == 3);
    CHECK(call("PickFalse", ints({1})) == 3);
    CHECK(call("PickFalse", ints({0})) == 9);
    CHECK(call("Nested", ints({1, 1})) == 10);
    CHECK(call("Nested", ints({0, 1})) == 20);
    for (const std::string& line : log) {
        MESSAGE(line);
        CHECK(line.find("Symbol") == std::string::npos); // no "Symbol Math is not defined in current scope"
    }
}

TEST_CASE("a call that matches no overload, or no function, is an error and not a crash (tests/script/scripts/bad_call.script)")
{
    oe::vfs::Vfs vfs;
    LegacyScriptHost::Options options;
    options.on_message = [](const ScriptMessage&) {};
    auto created = LegacyScriptHost::create(vfs, options);
    REQUIRE(created);
    LegacyScriptHost& host = **created;

    const std::string source = read_test_script("bad_call.script");
    REQUIRE_FALSE(source.empty());
    auto id = host.load_source("Scripts/Game/Mission/bad_call.script", source);
    REQUIRE(id);

    for (const char* method : {"Overload", "Missing", "Overload", "Missing"}) {
        const std::vector<Value> args{std::int64_t{3}};
        // Either way the host comes back: with an error, or with the statement skipped.
        const auto r = host.call_method(*id, "BadCall", method, args);
        MESSAGE(method, ": ", r ? "returned" : "error");
    }
}

TEST_CASE("script: compound integer division by zero reports an error without killing the host") {
    oe::vfs::Vfs vfs;
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host);
    for (const std::string op : {"%=", "/="}) {
        auto id = (*host)->load_source("zero.script", "int Probe(int n) { int x = 7; x " + op + " n; return x; }");
        REQUIRE(id);
        const Value zero[] = {std::int64_t{0}};
        (void)(*host)->call_function(*id, "Probe", zero);
        CHECK(has_error(**host, *id, "divided by zero"));
        (*host)->unload(*id);
    }
}

TEST_CASE("legacy script errors are told with their place, the functions running and the source")
{
    struct Told {
        ScriptMessage message;
        std::string running, source;
    };
    std::vector<Told> told;
    oe::vfs::Vfs vfs;
    LegacyScriptHost::Options options;
    options.on_error = [&](const ScriptMessage& m, const std::string& running,
                           const std::function<std::string()>& source) { told.push_back({m, running, source()}); };
    auto host = LegacyScriptHost::create(vfs, options);
    REQUIRE(host);
    told.clear(); // the interpreter's start
    const auto id = (*host)->load_source("mod:Scripts/fails.script", R"(void Inner()
{
	GameObject *none = 0;
	none->GetName();
}

bool Outer()
{
	Inner();
	return true;
}
)");
    REQUIRE(id);
    CHECK(told.empty());
    CHECK_FALSE((*host)->call_function(*id, "Outer"));
    REQUIRE(told.size() == 1);
    CHECK(told[0].message.file == "mod:Scripts/fails.script");
    CHECK(told[0].message.line == 4);
    CHECK(told[0].running == "Outer > Inner");
    CHECK(told[0].source.find("none->GetName();") != std::string::npos);

    told.clear();
    CHECK_FALSE((*host)->load_source("mod:Scripts/broken.script", "int a = 1;\nint b = NoSuchThing(3);\nvoid F() {\n"));
    REQUIRE_FALSE(told.empty());
    CHECK(told[0].message.line > 0);
}

TEST_CASE("Slow script diagnostics separate calls and leave script messages alone")
{
    oe::vfs::Vfs vfs;
    std::vector<std::string> lines;
    LegacyScriptHost::Options options;
    options.slow_call_ms = 0; // exercise the log deterministically
    options.slow_call_log = [&](const std::string& line) { lines.push_back(line); };
    auto created = LegacyScriptHost::create(vfs, options);
    REQUIRE(created);
    auto& host = **created;
    auto id = host.load_source("Scripts/Game/Command/Test.script", kCommand);
    REQUIRE(id);
    const auto messages = host.messages(*id).size();
    const Value caller[] = {neutral("GameObject")};
    for (int n = 0; n < 2; ++n) {
        REQUIRE(host.call_method(*id, "VcmdTest", "CheckPossible", caller));
    }
    REQUIRE(lines.size() == 2);
    for (const auto& line : lines) {
        CHECK(line.find("Test.script") != std::string::npos);
        CHECK(line.find("VcmdTest::CheckPossible") != std::string::npos);
        CHECK(line.find(" ms") != std::string::npos);
        CHECK(line.find("IsValid x1") != std::string::npos);
    }
    CHECK(host.messages(*id).size() == messages);
}

TEST_CASE("Declarative fast-paths detect trivial command bodies conservatively")
{
    const char* src = R"(
object DummyFlag : CommandScript
{
	DummyFlag() {}
	bool CheckPossible(GameObject *Caller)
	{
		// always possible
		return true;
	}
	bool CheckGroupVisibility(GameObject *Caller)
	{
		/* never shown */ return false;
	}
	bool CheckTarget(GameObject *Caller, Actor *Target, int childID)
	{
		return true;
	}
	void PushActions(GameObject *Caller, Actor *Target, int childID)
	{
		/* dummy flag command */
	}
};

object NonTrivialCmd : CommandScript
{
	NonTrivialCmd() { SetPriority(1); }
	bool CheckPossible(GameObject *Caller)
	{
		SetPriority(42);
		return true;
	}
	void PushActions(GameObject *Caller, Actor *Target, int childID)
	{
		SetPriority(99);
	}
};
)";
    oe::vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    auto& host = **created;
    auto id = host.load_source("Scripts/Game/Command/DummyFlags.script", src);
    REQUIRE(id);

    const CommandInfo* dummy = host.find_command("dummyflag");
    REQUIRE(dummy != nullptr);
    CHECK(dummy->name == "DummyFlag");
    CHECK(host.has_method(*id, "DummyFlag", "PushActions"));
    CHECK((dummy->fast.present_mask & CommandFastMethods::kCheckPossible) != 0);
    CHECK((dummy->fast.present_mask & CommandFastMethods::kCheckGroupVisibility) != 0);
    CHECK((dummy->fast.present_mask & CommandFastMethods::kCheckTarget) != 0);
    CHECK((dummy->fast.present_mask & CommandFastMethods::kPushActions) != 0);
    CHECK((dummy->fast.present_mask & CommandFastMethods::kPushActionsWithPosition) == 0);
    CHECK(dummy->fast.check_possible == TrivialMethodResult::ReturnTrue);
    CHECK(dummy->fast.check_group_visibility == TrivialMethodResult::ReturnFalse);
    CHECK(dummy->fast.check_target == TrivialMethodResult::ReturnTrue);
    CHECK(dummy->fast.push_actions == TrivialMethodResult::ReturnVoid);

    const Value one[] = {neutral("GameObject")};
    const Value three[] = {neutral("GameObject"), neutral("Actor"), std::int64_t{0}};
    auto r1 = host.call_method(*id, "DummyFlag", "CheckPossible", one);
    REQUIRE(r1);
    CHECK(std::get<bool>(*r1) == true);
    auto r2 = host.call_method(*id, "DummyFlag", "CheckGroupVisibility", one);
    REQUIRE(r2);
    CHECK(std::get<bool>(*r2) == false);
    auto r3 = host.call_method(*id, "DummyFlag", "PushActions", three);
    REQUIRE(r3);
    CHECK(std::holds_alternative<std::monostate>(*r3));

    const CommandInfo* real = host.find_command("NonTrivialCmd");
    REQUIRE(real != nullptr);
    CHECK(real->fast.check_possible == TrivialMethodResult::None);
    CHECK(real->fast.push_actions == TrivialMethodResult::None);
    REQUIRE(host.call_method(*id, "NonTrivialCmd", "CheckPossible", one));
    CHECK(real->settings.priority == 42);
    REQUIRE(host.call_method(*id, "NonTrivialCmd", "PushActions", three));
    CHECK(real->settings.priority == 99);
}

TEST_CASE("cint: static-style call to unrelated class method uses per-class singleton") {
    oe::vfs::Vfs vfs;
    LegacyScriptHost::Options opts;
    std::vector<std::string> logs;
    opts.on_message = [&](const ScriptMessage& m) { logs.push_back(m.text); };
    auto created = LegacyScriptHost::create(vfs, opts);
    REQUIRE(created);
    auto& host = **created;
    const std::string src = R"(
class HelperState {
    int a;
    int b;
    int c;
    int d;
    void init(int v) {
        a = v;
        b = v + 1;
        c = v + 2;
        d = v + 3;
    }
    int sum() {
        return a + b + c + d;
    }
};
object CallerCmd : CommandScript {
    CallerCmd() {}
    bool CheckTarget(GameObject* Caller, Actor* Target, int childID) { return true; }
    void PushActions(GameObject* Caller, Actor* Target, int childID) {
        if (childID == 0) {
            HelperState::init(10);
        } else {
            System::Log("sum=%d", HelperState::sum());
        }
    }
};
)";
    auto id = host.load_source("singleton_call.script", src);
    REQUIRE(id);
    const Value call0[] = {neutral("GameObject"), neutral("Actor"), std::int64_t{0}};
    const Value call1[] = {neutral("GameObject"), neutral("Actor"), std::int64_t{1}};
    REQUIRE(host.call_method(*id, "CallerCmd", "PushActions", call0));
    REQUIRE(host.call_method(*id, "CallerCmd", "PushActions", call1));
    REQUIRE(logs.size() == 1);
    CHECK(logs[0] == "sum=46");
}
