// OpenEmery/rules.toml (oe/codec/native/rules.hpp).
#include "oe/codec/native/rules.hpp"

#include <doctest/doctest.h>

#include <string>
#include <vector>

using namespace oe::codec::native;

TEST_CASE("codec: rules.toml tables become dotted names, lowest layer first") {
    const std::vector<RulesLayer> layers = {
        {"low", "[combat]\nreturn_fire = false\nzone_damage.head = 6\n"
                "[combat.weapon.pistol]\neffective_range = 1800.5\n"},
        {"high", "[combat]\nreturn_fire = 1\n"},
    };
    const RulesFile read = read_rules(layers);
    CHECK(read.warnings.empty());
    REQUIRE(read.settings.size() == 4);
    CHECK(read.settings[0].name == "combat.return_fire");
    CHECK(read.settings[0].boolean);
    CHECK(read.settings[0].value == 0.0);
    CHECK(read.settings[1].name == "combat.zone_damage.head");
    CHECK(read.settings[2].name == "combat.weapon.pistol.effective_range");
    CHECK(read.settings[2].value == 1800.5);
    CHECK(read.settings[3].where == "high");
    CHECK_FALSE(read.settings[3].boolean);
}

TEST_CASE("codec: a bad rules.toml only warns") {
    const std::string big(300 * 1024, '#');
    const std::vector<RulesLayer> layers = {
        {"broken", "[combat\n"},
        {"big", big},
        {"types", "[combat]\npower = \"much\"\nrange = [1, 2]\nsight_range = 5\n"},
    };
    const RulesFile read = read_rules(layers);
    CHECK(read.warnings.size() == 4);
    REQUIRE(read.settings.size() == 1);
    CHECK(read.settings[0].name == "combat.sight_range");
}
