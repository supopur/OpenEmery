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
    CHECK_FALSE(w.snow.has_value());
    CHECK(w.sound.empty());
    CHECK(w.sound2.empty());
    CHECK(w.storm_speed == doctest::Approx(0.4f));
    CHECK(w.flash == doctest::Approx(1.0f));
    CHECK(w.max_seconds == doctest::Approx(180.0f));
    REQUIRE(w.next.size() == 1);
    CHECK(w.next[0].state == "misty");
}

TEST_CASE("codec: read_freeplay_params preserves weather intensities, sound paths and duration ranges") {
    constexpr std::string_view kXml = R"(<freeplayparameters>
    <climate initial="flurries">
        <weather name="flurries" minduration="86400">
            <snow intensity="1.25"/>
            <sound name="mod:Audio/Weather/Cold Wind.wav"/>
            <sound2 name="base:Audio/Weather/Gust.ogg"/>
        </weather>
        <weather name="thaw" minduration="90" maxduration="30">
            <snow intensity="0"/>
        </weather>
        <weather name="overcast">
            <snow/>
        </weather>
    </climate>
</freeplayparameters>)";
    const auto parsed = read_freeplay_params(bytes_of(kXml));
    REQUIRE(parsed.ok());
    REQUIRE(parsed->climate.size() == 3);
    const auto& flurries = parsed->climate[0];
    REQUIRE(flurries.snow.has_value());
    CHECK(*flurries.snow == doctest::Approx(1.25f));
    CHECK(flurries.sound == "mod:Audio/Weather/Cold Wind.wav");
    CHECK(flurries.sound2 == "base:Audio/Weather/Gust.ogg");
    CHECK(flurries.min_seconds == doctest::Approx(86400.0f));
    CHECK(flurries.max_seconds == doctest::Approx(86400.0f));

    const auto& thaw = parsed->climate[1];
    CHECK(thaw.snow == 0.0f);
    CHECK(thaw.max_seconds == doctest::Approx(90.0f));
    CHECK_FALSE(parsed->climate[2].snow.has_value());
    CHECK(parsed->climate[2].max_seconds == doctest::Approx(180.0f));
}

TEST_CASE("codec: read_freeplay_params reads the rescue reward and the events' scores") {
    constexpr std::string_view kMaster = R"(<freeplayparameters>
    <InjuredSavedReward value = "100" />
    <ScoreHeartAttack value="1000"/>
    <ScoreFall value="250"/>
    <InitialScorePerMinute value="500.0"/>
    <Rating><ScoreUpperLimitBonus value = "0.0" /></Rating>
</freeplayparameters>
)";
    const auto params = read_freeplay_params(bytes_of(kMaster));
    REQUIRE(params);
    CHECK(params->injured_saved_reward == 100);
    CHECK(params->event_scores.size() == 2);
    CHECK(params->event_scores.at("HeartAttack") == 1000);
    CHECK(params->event_scores.at("Fall") == 250);

    const auto mode = read_freeplay_params(bytes_of("<freeplayparameters><Seed value=\"1\"/></freeplayparameters>"));
    REQUIRE(mode);
    CHECK_FALSE(mode->injured_saved_reward);
    CHECK(mode->event_scores.empty());
}

TEST_CASE("codec: read_freeplay_params reads BFERF's line-by-line commented-out bomber event") {
    // BFERF's Specs/fp_params_endless.xml comments out <EFPBomber> by opening a comment on every
    // line; each ends at the first "-->", so nothing is nested and the file is well-formed. A
    // reader that counted "<!--" as nesting lost the rest of the file (and the start money).
    constexpr std::string_view kXml = R"(<freeplayparameters>
    <StartBudget value = "4000000" />
    <events>
        <EFPBecomingMurderer><Enabled value = "1" /></EFPBecomingMurderer>
        <!--<EFPBomber> <!-- a bomber -->
            <!--<Enabled value = "0" />
            <AverageFrequency value = "0.1" />
            <!-- MaxDistance: in meter -->
            <!--<MaxDistance value = "50.0" />
            <!-- Armed: probability in percent -->
            <!--<Armed value = "100.0" />
            <Worth value = "1.0" />
        </EFPBomber>-->
        <EFPPickpocketing><Enabled value = "1" /></EFPPickpocketing>
    </events>
</freeplayparameters>
)";
    const auto res = read_freeplay_params(bytes_of(kXml));
    REQUIRE_MESSAGE(res, res.error().message);
    CHECK(res->start_budget == 4000000);
    REQUIRE(res->events.size() == 2);
    CHECK(res->events[0].name == "EFPBecomingMurderer");
    CHECK(res->events[1].name == "EFPPickpocketing");
    CHECK(res->events[1].enabled);
}

TEST_CASE("codec: read_freeplay_base lists the starting fleet in file order") {
    constexpr std::string_view kXml = R"(<?xml version="1.0" encoding="utf-8"?>
<freeplaybase>
    <vehicle prototype="Units\Fire\RW.e4p" count="3" />
    <!-- a comment -->
    <vehicle prototype="Units\Fire\LPF.e4p" count="-2" />
    <vehicle count="1" />
    <other prototype="x.e4p" count="1" />
</freeplaybase>)";
    auto base = read_freeplay_base(bytes_of(kXml));
    REQUIRE(base.ok());
    REQUIRE(base->size() == 2);
    CHECK((*base)[0] == model::FreeplayBaseVehicle{"Units\\Fire\\RW.e4p", 3});
    CHECK((*base)[1] == model::FreeplayBaseVehicle{"Units\\Fire\\LPF.e4p", 0}); // never negative
    CHECK_FALSE(read_freeplay_base(bytes_of("<freeplayparameters/>")).ok());
}
