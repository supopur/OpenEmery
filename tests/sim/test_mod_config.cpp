// Mod settings in the sim (oe/sim/mod_config.hpp): declared at load, read by views.
#include "oe/sim/simulation.hpp"

#include <doctest/doctest.h>

#include <vector>

using namespace oe;
using namespace oe::sim;

namespace {

model::ConfigSetting setting(const char* key, model::ConfigType type) {
    model::ConfigSetting s;
    s.key = key;
    s.type = type;
    return s;
}

std::vector<model::ConfigSetting> settings() {
    auto on = setting("m.on", model::ConfigType::Bool);
    auto count = setting("m.count", model::ConfigType::Int);
    count.min_int = 1;
    count.max_int = 12;
    count.value.integer = count.def.integer = 4;
    auto speed = setting("m.speed", model::ConfigType::Float);
    speed.min_float = 0.5f;
    speed.max_float = 2.0f;
    speed.value.number = speed.def.number = 1.0f;
    auto level = setting("m.level", model::ConfigType::Choice);
    level.choices = {"a", "b"};
    auto name = setting("m.name", model::ConfigType::String);
    return {on, count, speed, level, name, on}; // the last is double
}

} // namespace

TEST_CASE("sim config: the settings are declared once, the first of a key") {
    Simulation sim(SimSetup{});
    sim.declare_config(settings());
    const ConfigTable& config = sim.world().config();
    CHECK(config.list().settings.size() == 5);
    REQUIRE(config.find("m.count"));
    CHECK(config.find("m.count")->value.integer == 4);
    CHECK(!config.find("m.none"));
    const auto view = config.view();
    sim.tick();
    CHECK(config.view() == view);
    Snapshot snapshot;
    sim.write_snapshot(snapshot);
    CHECK(snapshot.config->settings.size() == 5);
}
