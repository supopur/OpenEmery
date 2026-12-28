// Rules by name (rules.hpp, cmd::SetRule; docs/modding/rules.md).
#include "oe/sim/rules.hpp"

#include "oe/sim/simulation.hpp"

#include <doctest/doctest.h>

#include <cstdlib>
#include <fstream>
#include <limits>
#include <set>
#include <sstream>
#include <string>

using namespace oe;
using namespace oe::sim;

TEST_CASE("rules: every rule has a unique name, a doc and a default in its range") {
    const SimSetup setup;
    const auto& table = rule_table();
    REQUIRE_FALSE(table.empty());
    std::set<std::string> names;
    for (std::size_t i = 0; i < table.size(); ++i) {
        CAPTURE(table[i].name);
        CHECK(names.insert(table[i].name).second);
        CHECK_FALSE(table[i].unit.empty());
        CHECK_FALSE(table[i].doc.empty());
        CHECK(table[i].min <= table[i].max);
        CHECK(find_rule(table[i].name) == i);
        CHECK(valid_rule_value(i, rule_value(setup, i)));
    }
    CHECK_FALSE(find_rule("combat.no_such_rule"));
    CHECK_FALSE(find_rule(""));
}

TEST_CASE("rules: a command changes a rule, refuses bad values and can go back") {
    Simulation sim{SimSetup{}};
    CHECK(sim.rule("combat.return_fire") == 1.0f);
    CHECK(sim.changed_rules().empty());

    sim.execute(cmd::SetRule{"combat.return_fire", 0});
    sim.execute(cmd::SetRule{"combat.weapon.pistol.effective_range", 1800});
    sim.execute(cmd::SetRule{"combat.zone_damage.head", 7});
    CHECK_FALSE(sim.combat_rules().return_fire);
    CHECK(sim.combat_rules().weapons[0].effective_range == 1800.0f);
    CHECK(sim.combat_rules().zone_damage[1] == 7.0f);
    CHECK(sim.changed_rules().size() == 3);
    CHECK(sim.rule_default("combat.zone_damage.head") == 4.0f);

    // Refused: out of range, not whole, not finite, unknown, sent by a player.
    sim.execute(cmd::SetRule{"combat.zone_damage.head", -1});
    sim.execute(cmd::SetRule{"combat.weapon.pistol.burst", 1.5f});
    sim.execute(cmd::SetRule{"combat.return_fire", 2});
    sim.execute(cmd::SetRule{"combat.power", std::numeric_limits<float>::quiet_NaN()});
    sim.execute(cmd::SetRule{"no.such.rule", 1});
    sim.execute(CommandMessage{kHostPlayer, cmd::SetRule{"combat.power", 5}});
    CHECK(sim.combat_rules().zone_damage[1] == 7.0f);
    CHECK(sim.combat_rules().weapons[0].burst == 2);
    CHECK_FALSE(sim.combat_rules().return_fire);
    CHECK(sim.combat_rules().power == 100.0f);
    CHECK_FALSE(sim.rule("no.such.rule"));

    sim.execute(cmd::SetRule{"combat.zone_damage.head", *sim.rule_default("combat.zone_damage.head")});
    CHECK(sim.combat_rules().zone_damage[1] == 4.0f);
    CHECK(sim.changed_rules().size() == 2);
}

TEST_CASE("rules: the default is what the game was set up with") {
    SimSetup setup;
    setup.behaviour.police_respond_range = 500;
    setup.combat.max_bleeding = 12;
    Simulation sim{setup};
    CHECK(sim.rule_default("behaviour.police_respond_range") == 500.0f);
    sim.execute(cmd::SetRule{"behaviour.police_respond_range", 900});
    CHECK(sim.rule("behaviour.police_respond_range") == 900.0f);
    CHECK(sim.rule_default("behaviour.police_respond_range") == 500.0f);
    CHECK(sim.rule("combat.max_bleeding") == 12.0f);
}

#ifdef OE_DOCS_DIR
TEST_CASE("rules: docs/modding/rules.md lists every rule with its default") {
    std::ifstream file(std::string(OE_DOCS_DIR) + "/modding/rules.md");
    REQUIRE(file);
    std::stringstream buffer;
    buffer << file.rdbuf();
    const std::string doc = buffer.str();
    const SimSetup setup;
    const auto& table = rule_table();
    for (std::size_t i = 0; i < table.size(); ++i) {
        CAPTURE(table[i].name);
        const std::string row = "| `" + table[i].name + "` | ";
        const auto at = doc.find(row);
        REQUIRE(at != std::string::npos);
        const float listed = std::strtof(doc.c_str() + at + row.size(), nullptr);
        CHECK(listed == doctest::Approx(rule_value(setup, i)));
    }
}
#endif
