#include "oe/crash/script_errors.hpp"
#include "oe/crash/send.hpp"
#include "record.hpp"

#include <doctest/doctest.h>

#include <filesystem>
#include <string_view>

using namespace oe;

TEST_CASE("sending: a crash as the server's message") {
    crash::Report report;
    report.version = "0.1.4 (0123456789)";
    report.reason = "It divided by zero";
    report.detail = "SIGFPE";
    report.facts = {{"Mod", "A \"mod\"\\"}, {"Map", "m\xff"}, {"System", "Linux"}, {"Memory", "8 GB"}, {"Other", "x"}};
    report.frames = {{0x10, "game", 7, "f()"}, {0x20, "", 0, ""}};
    const auto [kind, body] = crash::message(report, "ab");
    CHECK(kind == "crash");
    // Not inside CHECK: MSVC cannot turn a raw string with \" into the macro's text.
    constexpr std::string_view kStart =
        R"({"version":"0.1.4","commit":"0123456789","player":"ab","mod":"A \"mod\"\\","map":"m?",)"
        R"("system":"Linux; 8 GB","reason":"It divided by zero: SIGFPE",)"
        R"x("stack":[{"module":"game","function":"f()","offset":7},{"offset":32}],"details":")x";
    CHECK(body.starts_with(kStart));
    CHECK(body.find('\n') == body.npos);
    CHECK(body.ends_with("\"}"));
    report.log.assign(5000, std::string(400, '"'));
    CHECK(crash::message(report, "ab").body.size() < 256 * 1024);
}

TEST_CASE("sending: a script error as the server's message") {
    const crash::ScriptError error{"mod:a.script", 3, "bad", "OnLoad > Load", {3, {"x();"}}, 1};
    const auto [kind, body] = crash::message(error, "0.1.4", {{"Mod", "M"}}, "ab");
    CHECK(kind == "script");
    CHECK(body == R"({"version":"0.1.4","player":"ab","mod":"M","message":"bad","file":"mod:a.script","line":3,)"
                  R"("function":"Load","details":"Mod: M\n\nmod:a.script:3\nbad\nRunning: OnLoad > Load\n)"
                  R"x(>    3  x();\n"})x");
}

TEST_CASE("sending: a player's report as the server's message") {
    const crash::BugReport report{"It\nbroke", "Mod: M\n", {'a', 'b', 'c', 'd'}};
    const auto [kind, body] = crash::message(report, "0.1.4", {{"Mod", "M"}}, "ab");
    CHECK(kind == "bug");
    CHECK(body == R"({"version":"0.1.4","player":"ab","mod":"M","note":"It\nbroke\n","details":"Mod: M\n",)"
                  R"("screenshot":"YWJjZA=="})");
    CHECK(crash::message(crash::BugReport{"x", "", {'a', 'b', 'c'}}, "1", {}, "").body.ends_with(R"("YWJj"})"));
    CHECK(crash::message(crash::BugReport{"x", "", {}}, "1", {}, "").body.find("screenshot") == std::string::npos);
}

TEST_CASE("sending: the random number is made once") {
    const auto folder = std::filesystem::temp_directory_path() / "oe_test_report_id";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    const std::string id = crash::player_id(folder);
    CHECK(id.size() == 32);
    CHECK(crash::player_id(folder) == id);
    std::filesystem::remove_all(folder);
}

TEST_CASE("sending: no server is an answer too") {
    CHECK(crash::post("http://127.0.0.1:9/v1/crash", "OpenEmery/0", "{}") == 0);
}
