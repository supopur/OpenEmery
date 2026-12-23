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
    std::string briefing_video;
    bool tutorial = false;
    bool finale = false;
    std::int32_t deployment_budget = 0;

    // Until the separate transport screen is available, allow spending the deployment
    // allowance on dispatch when the mission has no regular operations budget.
    std::int32_t dispatch_budget() const {
        return budget == 0 && deployment_budget > 0 ? deployment_budget : budget;
    }
};

struct Campaign {
    std::vector<CampaignMission> missions;

    // The mission played on this map, null if none: paths compare without their mount
    // ("mod:", "base:"), without case and with either slash.
    const CampaignMission* find_by_map(const std::string& map) const;
};

} // namespace oe::model
