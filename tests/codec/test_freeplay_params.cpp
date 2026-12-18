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

TEST_CASE("codec: read_freeplay_params reads time zones and the climate") {
    constexpr std::string_view kXml = R"(<?xml version="1.0" encoding="utf-8"?>
<freeplayparameters>
    <timezones>
        <timezone starttime="21:00">
            <VehicleTraffic factor="0.5"/>
        </timezone>
        <timezone starttime="06:00">
            <arsonist factor="2.0"/>
        </timezone>
    </timezones>
    <climate initial="fair">
        <weather name="fair" changeduration="15.0" minduration="60" maxduration="180">
            <fog intensity="0.3" color="7F7F7F"/>
            <rain intensity="0.2"/>
            <storm intensity="0.1" speed="0.4"/>
            <flash frequencyfactor="1.0"/>
            <transition state="misty" weight="0.7"/>
        </weather>
    </climate>
</freeplayparameters>
)";
    const auto parsed = read_freeplay_params(bytes_of(kXml));
    REQUIRE(parsed.ok());
    REQUIRE(parsed->timezones.size() == 2);
    CHECK(parsed->timezones[0].start_seconds == doctest::Approx(6 * 3600.0f));
    CHECK(parsed->timezones[0].factors.at("arsonist") == doctest::Approx(2.0f));
    CHECK(parsed->timezones[1].factors.at("vehicletraffic") == doctest::Approx(0.5f));
    REQUIRE(parsed->climate.size() == 1);
    const model::FreeplayWeather& w = parsed->climate.front();
    CHECK(w.name == "fair");
    CHECK(w.fog == doctest::Approx(0.3f));
    CHECK(w.fog_green == doctest::Approx(127.0f / 255.0f));
    CHECK(w.rain == doctest::Approx(0.2f));
    CHECK(w.storm_speed == doctest::Approx(0.4f));
    CHECK(w.flash == doctest::Approx(1.0f));
    CHECK(w.max_seconds == doctest::Approx(180.0f));
    REQUIRE(w.next.size() == 1);
    CHECK(w.next[0].state == "misty");
}

// BFERF's and KH's fp_params_endless.xml comment out `<EFPBomber>` as several comments in a row,
// each ending at its first "-->" (as every XML reader sees it). Counting "<!--" inside a comment as
// nesting never got back to zero: the loader lost every event after it, the time zones and the
// closing tags, failed, and a free play had no calls at all.
TEST_CASE("codec: read_freeplay_params reads a file whose commented-out event has comments in it") {
    constexpr std::string_view kXml = R"(<freeplayparameters>
    <GlobalEventFrequencyFactor value="2.0"/>
    <events>
        <EFPBecomingMurderer>
            <Enabled value = "1" />
            <AverageFrequency value = "0.5" />
        </EFPBecomingMurderer>

        <!--<EFPBomber> <!-- Gangster zuendet eine Bombe -->
            <!--<Enabled value = "0" />
            <AverageFrequency value = "0.1" />
            <!-- MaxDistance: in meter (max. way between bomb and bomber) -->
            <!--<MaxDistance value = "50.0" />
            <!-- MinBombTime: minimum seconds till bomb explodes -->
            <!--<MinBombTime value = "120.0" />
            <Worth value = "1.0" />
            <SupervisorStart value = "ID_SUPERV_EVENT14" />
        </EFPBomber>-->

        <EFPPickpocketing> <!-- note -->
            <Enabled value = "1" />
            <AverageFrequency value = "0.8" />
        </EFPPickpocketing>
    </events>
    <cleanup>
        <wait min="340.0" max="580.0"/>
    </cleanup>
    <timezones>
        <timezone starttime="06:00">
            <pickpocketing factor="1.5"/>
        </timezone>
    </timezones>
</freeplayparameters>
)";
    const auto parsed = read_freeplay_params(bytes_of(kXml));
    REQUIRE_MESSAGE(parsed, parsed.error().message);
    CHECK(parsed->global_event_frequency_factor == doctest::Approx(2.0f));
    REQUIRE(parsed->events.size() == 2);
    CHECK(parsed->events[0].name == "EFPBecomingMurderer");
    CHECK(parsed->events[1].name == "EFPPickpocketing"); // after the commented-out block
    CHECK(parsed->events[1].average_frequency == doctest::Approx(0.8f));
    CHECK(parsed->cleanup.wait_min == doctest::Approx(340.0f));
    REQUIRE(parsed->timezones.size() == 1);
    CHECK(parsed->timezones[0].factors.at("pickpocketing") == doctest::Approx(1.5f));
}
