// Legacy Specs/fp_params_*.xml loader (codec/legacy/freeplay.hpp).
#include "oe/codec/legacy/freeplay.hpp"

#include <doctest/doctest.h>

#include <cstddef>
#include <string_view>

using namespace oe;
using namespace oe::codec::legacy;

namespace {

ByteView bytes_of(std::string_view sv) {
    return ByteView{reinterpret_cast<const std::uint8_t*>(sv.data()), sv.size()};
}

} // namespace

TEST_CASE("codec: read_freeplay_params parses scalars, rating, cleanup, events and nested comments") {
    constexpr std::string_view kXml = R"(<?xml version="1.0" encoding="utf-8"?>
<freeplayparameters>
    <MinDurationBetweenEvents value="30.0" />
    <MaxIdleDuration value="5.0" />
    <Seed value="42" />
    <GlobalEventFrequencyFactor value="2.5" />
    <StartBudget value="80000" />
    <InitialEventWaitDuration value="10.0" />
    <starttime value="14:15" />
    <Rating>
        <UpperLimitHard value="75.0" />
        <Factor name="Burning Houses" value="15.0" />
        <Factor name="Injured Persons" value="8.0" />
    </Rating>
    <cleanup>
        <wait min="300.0" max="600.0" />
        <deletewreck safetyradius="25.0" />
    </cleanup>
    <climate initial="cloudy" />
    <events>
        <!--<EFPBomber>
            <!-- Nested comment inside commented-out event (BFERF/KH quirk) -->
            <Enabled value="1" />
        </EFPBomber>-->
        <EFPRandomFire>
            <Enabled value="1" />
            <AverageFrequency value="1.5" />
            <Worth value="100" />
            <SupervisorStart value="ID_SUPERV_EVENT33" />
            <MinDurationBetweenEventsOffset value="15.0" />
        </EFPRandomFire>
        <EFPEventCarAccident>
            <Enabled value="0" />
            <AverageFrequency value="0.8" />
            <ResolveValue value="50" />
            <SafetyRadius value="12.0" />
        </EFPEventCarAccident>
    </events>
</freeplayparameters>
)";

    const auto res = read_freeplay_params(bytes_of(kXml));
    REQUIRE_MESSAGE(res, res.error().message);
    const model::FreeplayParams& p = *res;

    CHECK(p.min_duration_between_events == doctest::Approx(30.0f));
    CHECK(p.max_idle_duration == doctest::Approx(5.0f));
    CHECK(p.seed == 42u);
    CHECK(p.global_event_frequency_factor == doctest::Approx(2.5f));
    CHECK(p.start_budget == 80000);
    CHECK(p.initial_event_wait_duration == doctest::Approx(10.0f));
    CHECK(p.start_time_seconds == doctest::Approx(14 * 3600 + 15 * 60));
    CHECK(p.initial_weather == "cloudy");

    CHECK(p.rating.upper_limit_hard == doctest::Approx(75.0f));
    CHECK(p.rating.weights.burning_houses == doctest::Approx(15.0f));
    CHECK(p.rating.weights.injured_persons == doctest::Approx(8.0f));
    CHECK(p.cleanup.wait_min == doctest::Approx(300.0f));
    CHECK(p.cleanup.delete_wreck_radius == doctest::Approx(25.0f));

    REQUIRE(p.events.size() == 2);
    CHECK(p.events[0].name == "EFPRandomFire");
    CHECK(p.events[0].enabled);
    CHECK(p.events[0].average_frequency == doctest::Approx(1.5f));
    CHECK(p.events[0].worth == 100);
    CHECK(p.events[0].supervisor_start == "ID_SUPERV_EVENT33");
    CHECK(p.events[0].min_duration_offset == doctest::Approx(15.0f));

    CHECK(p.events[1].name == "EFPEventCarAccident");
    CHECK(!p.events[1].enabled);
    CHECK(p.events[1].worth == 50); // ResolveValue fallback
    CHECK(p.events[1].param_float("SafetyRadius", 0.0f) == doctest::Approx(12.0f));
}
