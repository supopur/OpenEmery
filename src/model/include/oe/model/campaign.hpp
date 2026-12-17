#pragma once
// The campaign (Specs/campaign.xml): which map runs which mission script, with what
// budget. Format-free (UTF-8).

#include <cstdint>
#include <string>
#include <vector>

namespace oe::model {

struct CampaignMission {
    std::string name;   // game string key of the mission's title ("MISSION01")
    std::string map;    // "mod:Maps/m01.e4m"
    std::string script; // "mod:Scripts/Game/Mission/1.script"
    std::int32_t index = 0;
    std::int32_t order = 0; // the order it is played in
    std::int32_t budget = 0;
};

struct Campaign {
    std::vector<CampaignMission> missions;

    // The mission played on this map, null if none: paths compare without their mount
    // ("mod:", "base:"), without case and with either slash.
    const CampaignMission* find_by_map(const std::string& map) const;
};

} // namespace oe::model
