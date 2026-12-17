// `oe-tool scripts`: the campaign's missions, each started on its map as the game would and
// run for a while, so that Start(), Update() and the timers run against a real simulation.

#include "missions.hpp"

#include "oe/codec/legacy/campaign.hpp"
#include "oe/server/server.hpp"

#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>
#include <vector>

int run_campaign_missions(const oe::vfs::Vfs& vfs) {
    const auto bytes = vfs.read("Specs/campaign.xml");
    if (!bytes) {
        return 0;
    }
    const auto campaign = oe::codec::legacy::read_campaign(*bytes);
    if (!campaign) {
        std::printf("campaign: %s\n", campaign.error().message.c_str());
        return 1;
    }
    constexpr int kSeconds = 60;
    const char* filter = std::getenv("OE_SCRIPTS_FILTER");
    std::printf("campaign missions, %d game seconds each:\n", kSeconds);
    int failed = 0;
    for (const oe::model::CampaignMission& mission : campaign->missions) {
        if (filter != nullptr && mission.script.find(filter) == std::string::npos) {
            continue;
        }
        if (!vfs.read(mission.map)) { // campaign.xml also lists add-on missions
            std::printf("  %-10s %s: not in this install\n", mission.name.c_str(), mission.map.c_str());
            continue;
        }
        oe::server::ServerOptions options;
        options.map = mission.map;
        std::vector<std::string> errors;
        std::set<std::string> seen;
        std::size_t repeated = 0;
        options.log = [&](const std::string& line) {
            if (!line.starts_with("script error")) {
                return;
            }
            if (seen.insert(line).second) {
                errors.push_back(line);
            } else {
                ++repeated;
            }
        };
        auto server = oe::server::GameServer::create(vfs, std::move(options));
        if (!server) {
            std::printf("  %-10s %s: %s\n", mission.name.c_str(), mission.map.c_str(),
                        server.error().message.c_str());
            ++failed;
            continue;
        }
        const oe::sim::Simulation& sim = (*server)->simulation();
        const int ticks = static_cast<int>(kSeconds / sim.dt());
        for (int i = 0; i < ticks; ++i) {
            (*server)->step();
        }
        const auto& status = sim.mission_status();
        if (!status.active) {
            ++failed;
        }
        using Kind = oe::sim::MissionCall::Kind;
        std::printf("  %-10s %s: %s, %u updates, %u timers fired, %u triggers, %u actions done, "
                    "%zu objectives, %zu script errors (+%zu repeats)\n",
                    mission.name.c_str(), mission.script.c_str(),
                    !status.active                                          ? "not started"
                    : status.result == oe::sim::MissionResult::Running      ? "running"
                    : status.result == oe::sim::MissionResult::Succeeded    ? "succeeded"
                                                                            : "failed",
                    sim.mission_calls_made(Kind::Update), sim.mission_calls_made(Kind::Timer),
                    sim.mission_calls_made(Kind::Trigger), sim.mission_calls_made(Kind::PostAction),
                    sim.mission_objectives().size(), errors.size(), repeated);
        if (!status.active) {
            for (const std::string& note : (*server)->notes()) {
                if (note.starts_with("mission")) std::printf("      %s\n", note.c_str());
            }
        }
        for (std::size_t i = 0; i < errors.size() && i < 3; ++i) {
            std::printf("      %s\n", errors[i].c_str());
        }
    }
    return failed;
}
