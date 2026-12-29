#include "oe/crash/script_errors.hpp"

#include <doctest/doctest.h>

using namespace oe;

TEST_CASE("script errors: the code around a line") {
    std::string source;
    for (int i = 1; i <= 30; ++i) {
        source += "line " + std::to_string(i) + "\r\n";
    }
    const auto middle = crash::code_around(source, 15);
    CHECK(middle.first_line == 5);
    REQUIRE(middle.lines.size() == 21);
    CHECK(middle.lines.front() == "line 5");
    CHECK(middle.lines.back() == "line 25");
    CHECK(crash::code_around(source, 3).lines.size() == 13);
    CHECK(crash::code_around(source, 29).lines.back() == "line 30");
    CHECK(crash::code_around(source, 31).lines.empty()); // past the end
    CHECK(crash::code_around(source, 0).lines.empty());
    CHECK(crash::code_around("", 1).lines.empty());
    CHECK(crash::code_around("\tx();", 1).lines == std::vector<std::string>{"    x();"});
    CHECK(crash::code_around(std::string(5000, 'a'), 1).lines[0].size() == 303);
}

TEST_CASE("script errors: the same one is counted, not kept again") {
    crash::ScriptErrors errors;
    int asked = 0;
    const auto code = [&] {
        ++asked;
        return crash::ScriptCode{4, {"a", "b", "c"}};
    };
    for (int i = 0; i < 1000; ++i) {
        errors.add({"mod:a.script", 5, "null object 0x" + std::to_string(i), "OnTimer", {}}, code);
    }
    CHECK(asked == 1);
    REQUIRE(errors.list().size() == 1);
    CHECK(errors.list()[0].count == 1000);
    CHECK(crash::to_text(errors.list()[0]) == "mod:a.script:5\nnull object 0x0\nHappened 1000 times\n"
                                              "Running: OnTimer\n     4  a\n>    5  b\n     6  c\n");
    for (int i = 0; i < 100; ++i) {
        errors.add({"mod:b.script", i + 1, "other", {}, {}}, code);
    }
    CHECK(errors.list().size() == crash::ScriptErrors::kMost);
    CHECK(errors.left_out() == 51);
}
