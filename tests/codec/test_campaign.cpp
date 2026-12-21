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
    CHECK(campaign->find_by_map("mod:maps/tutorial.e4m"));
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
