// oeconfig.toml and the saved values (oe/codec/native/mod_config.hpp).
#include "oe/codec/native/mod_config.hpp"

#include <doctest/doctest.h>

#include <string>
#include <vector>

using namespace oe;
using codec::native::apply_config_values;
using codec::native::read_mod_config;
using codec::native::write_config_values;

namespace {

constexpr const char* kFile = R"(
id = "my mod/../x"
title = "My mod"

[[setting]]
key = "m.on"
type = "bool"
default = true
label = "On"
tooltip = "Whether"

[[setting]]
key = "m.count"
type = "int"
default = 40
min = 1
max = 12

[[setting]]
key = "m.speed"
type = "float"
default = 1
min = 0.5
max = 2.5

[[setting]]
key = "m.level"
type = "choice"
choices = ["a", "b", "b"]
default = "b"

[[setting]]
key = "m.name"
type = "string"
default = "x"

[[setting]]
key = "bad key"
type = "bool"

[[setting]]
key = "m.none"
type = "colour"

[[setting]]
key = "m.empty"
type = "choice"

[[setting]]
key = "m.on"
type = "int"

[[setting]]
key = "m.wrong"
type = "int"
default = "four"
)";

std::vector<model::ConfigSetting*> pointers(std::vector<model::ConfigSetting>& v) {
    std::vector<model::ConfigSetting*> out;
    for (auto& s : v) {
        out.push_back(&s);
    }
    return out;
}

std::vector<const model::ConfigSetting*> views(const std::vector<model::ConfigSetting>& v) {
    std::vector<const model::ConfigSetting*> out;
    for (const auto& s : v) {
        out.push_back(&s);
    }
    return out;
}

} // namespace

TEST_CASE("mod config: every type is read, and bad settings are left out with a warning") {
    auto read = read_mod_config(kFile, "folder");
    REQUIRE(read);
    const auto& s = read->settings;
    REQUIRE(s.size() == 6);
    CHECK(s[0].key == "m.on");
    CHECK(s[0].type == model::ConfigType::Bool);
    CHECK(s[0].value.integer == 1);
    CHECK(s[0].tooltip == "Whether");
    CHECK(s[0].mod == "my mod____x"); // a file name, never a path
    CHECK(s[0].title == "My mod");
    CHECK(s[1].value.integer == 12); // the default is clamped
    CHECK(s[1].label == "m.count");  // the key stands in for a missing label
    CHECK(s[1].step_int == 1);
    CHECK(s[2].value.number == 1.0f);
    CHECK(s[2].step_float == doctest::Approx(0.2f));
    CHECK(s[3].choices == std::vector<std::string>{"a", "b"});
    CHECK(s[3].value.integer == 1);
    CHECK(s[4].value.text == "x");
    CHECK(s[5].key == "m.wrong");
    CHECK(s[5].value.integer == 0);
    // default clamped, a double choice, bad key, unknown type, no choices, declared twice,
    // a default of the wrong type.
    CHECK(read->warnings.size() == 7);
}

TEST_CASE("mod config: files that are not settings fail or warn, and never crash") {
    CHECK_FALSE(read_mod_config("[[setting]\n", "m"));
    CHECK_FALSE(read_mod_config(std::string(300 * 1024, ' '), "m"));
    CHECK_FALSE(read_mod_config("when = 1979-05-27\n", "m"));
    for (const char* text : {"setting = 4\n", "setting = [1, 2]\n", "[setting]\nkey = \"a\"\n",
                             "[[setting]]\nkey = 5\n", "[[setting]]\nkey = \"a\"\n",
                             "[[setting]]\nkey = \"a\"\ntype = \"int\"\nmin = \"no\"\nmax = nan\nstep = -1\n",
                             "[[setting]]\nkey = \"a\"\ntype = \"float\"\nmin = 1e300\nmax = -1e300\n"}) {
        const auto read = read_mod_config(text, "m");
        REQUIRE_MESSAGE(read, text);
        CHECK(read->settings.size() <= 1);
    }
    CHECK(read_mod_config("", "")->settings.empty());
}

TEST_CASE("mod config: saved values are applied, and what does not fit falls back") {
    auto read = read_mod_config(kFile, "folder");
    REQUIRE(read);
    auto& s = read->settings;
    const auto warnings = apply_config_values(
        "[values]\n\"m.on\" = false\n\"m.count\" = 99\n\"m.speed\" = \"fast\"\n\"m.level\" = \"z\"\n"
        "\"m.name\" = \"saved\"\n\"other\" = 1\n",
        pointers(s));
    REQUIRE(warnings);
    CHECK(s[0].value.integer == 0);
    CHECK(s[1].value.integer == 12);
    CHECK(s[2].value.number == 1.0f);
    CHECK(s[3].value.integer == 1);
    CHECK(s[4].value.text == "saved");
    CHECK(warnings->size() == 3);
    CHECK_FALSE(apply_config_values("[values", pointers(s)));
    CHECK(apply_config_values("x = 1\n", pointers(s))->size() == 1);
}

TEST_CASE("mod config: only changed values are written, and unknown ones are kept") {
    auto read = read_mod_config(kFile, "folder");
    REQUIRE(read);
    auto& s = read->settings;
    s[0].value.integer = 0;
    s[2].value.number = 0.7f;
    s[3].value.integer = 0;
    const std::string text = write_config_values("[values]\n\"old.key\" = 3\n\"m.count\" = 5\n", views(s));
    CHECK(text.find("\"old.key\" = 3") != std::string::npos);
    CHECK(text.find("\"m.on\" = false") != std::string::npos);
    CHECK(text.find("\"m.speed\" = 0.7\n") != std::string::npos);
    CHECK(text.find("\"m.level\" = \"a\"") != std::string::npos);
    CHECK(text.find("m.count") == std::string::npos); // back at its default
    CHECK(text.find("m.name") == std::string::npos);
    auto again = read_mod_config(kFile, "folder");
    REQUIRE(apply_config_values(text, pointers(again->settings)));
    CHECK(again->settings == s);
}
