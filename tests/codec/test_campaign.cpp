#include "oe/codec/campaign.hpp"
#include "oe/codec/legacy/campaign.hpp"

#include <doctest/doctest.h>

#include <string_view>

using namespace oe;

namespace {

ByteView bytes(std::string_view s) {
    return ByteView{reinterpret_cast<const std::uint8_t*>(s.data()), s.size()};
}

} // namespace

TEST_CASE("campaign: missions, their maps, scripts and budgets") {
    const auto campaign = codec::legacy::read_campaign(bytes(R"(<campaign>
      <mission name="MISSION02" index="2" order="1" budget="10000" map="mod:Maps/m02.e4m" script="mod:Scripts/Game/Mission/2.script"/>
      <tutorial name="TUTORIAL" map="mod:Maps/tutorial.e4m" script="mod:Scripts/Game/Mission/tutorial.script"/>
      <mission name="BROKEN" map="mod:Maps/x.e4m"/>
    </campaign>)"));
    REQUIRE(campaign);
    REQUIRE(campaign->missions.size() == 2);
    const model::CampaignMission* m = campaign->find_by_map("Maps\\M02.e4m");
    REQUIRE(m);
    CHECK(m->name == "MISSION02");
    CHECK(m->script == "mod:Scripts/Game/Mission/2.script");
    CHECK(m->budget == 10000);
    REQUIRE(campaign->find_by_map("mod:maps/tutorial.e4m"));
    CHECK(campaign->find_by_map("mod:maps/tutorial.e4m")->tutorial);
    CHECK_FALSE(campaign->find_by_map("mod:Maps/freeplay.e4m"));
    CHECK_FALSE(codec::legacy::read_campaign(bytes("<campaign/>")));
}

TEST_CASE("campaign: mounted data distinguishes unavailable, malformed and playable campaigns") {
    const auto absent = codec::load_campaign([](std::string_view) -> Result<Bytes> {
        return make_error("missing");
    });
    REQUIRE(absent);
    CHECK_FALSE(absent->has_value());
    CHECK_FALSE(codec::load_campaign([](std::string_view) { return Bytes{}; }));

    const auto loaded = codec::load_campaign([](std::string_view path) {
        CHECK(path == "Specs/campaign.xml");
        const auto data = bytes(R"(<campaign><mission map="m" script="s"/></campaign>)");
        return Bytes(data.begin(), data.end());
    });
    REQUIRE(loaded);
    REQUIRE(loaded->has_value());
    REQUIRE((*loaded)->missions.size() == 1);
    CHECK((*loaded)->missions.front().script == "s");
}

TEST_CASE("campaign: briefing and deployment flags follow the selected map") {
    const auto campaign = codec::legacy::read_campaign(bytes(R"(<campaign>
      <mission map="ice" script="a" video="base:Video/ice.mpg" budget="0" transevac="1" transevacBudget="25000"/>
      <mission map="city" script="b" final="1" budget="3000" transevac="1" transevacBudget="12000"/>
      <mission map="training" script="c" tutorial="1" transevacBudget="5000"/>
    </campaign>)"));
    REQUIRE(campaign);
    REQUIRE(campaign->missions.size() == 3);
    const auto& missions = campaign->missions;
    CHECK(missions[0].briefing_video == "base:Video/ice.mpg");
    CHECK(missions[0].budget == 0);
    CHECK(missions[0].dispatch_budget() == 25000);
    CHECK_FALSE(missions[0].tutorial);
    CHECK(missions[1].finale);
    CHECK(missions[1].dispatch_budget() == 3000);
    CHECK(missions[2].tutorial);
    CHECK(missions[2].dispatch_budget() == 0);
}
