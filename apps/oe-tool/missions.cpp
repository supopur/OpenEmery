// `oe-tool missions` and `oe-tool scripts`: the campaign's missions, each started on its map as the game would and
// run for a while, so that Start(), Update() and the timers run against a real simulation.

#include "missions.hpp"

#include "oe/codec/campaign.hpp"
#include "oe/server/server.hpp"

#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>
#include <string_view>
#include <vector>

int run_campaign_missions(const oe::vfs::Vfs& vfs, bool standalone) {
    const auto campaign = oe::codec::load_campaign([&](std::string_view path) { return vfs.read(path); });
    if (!campaign) {
        std::printf("campaign: %s\n", campaign.error().message.c_str());
        return 1;
    }
    if (!*campaign) {
        if (!standalone && !std::getenv("OE_CAMPAIGN_REQUIRE_SUCCESS")) return 0;
        std::fprintf(stderr, "campaign: cannot read campaign data\n");
        return 1;
    }
    int seconds = 60;
    const char* deadline = std::getenv("OE_CAMPAIGN_REQUIRE_SUCCESS");
    if (deadline) {
        const auto end = deadline + std::string_view(deadline).size();
        const auto result = std::from_chars(deadline, end, seconds);
        if (result.ec != std::errc{} || result.ptr != end || seconds < 1 || seconds > 86400) {
            std::fprintf(stderr, "OE_CAMPAIGN_REQUIRE_SUCCESS needs a timeout in seconds (1..86400)\n");
            return 1;
        }
    }
    int played = 0, succeeded = 0;
    const char* filter = std::getenv("OE_SCRIPTS_FILTER");
    std::printf("campaign missions, %d game seconds each:\n", seconds);
    int failed = 0;
    for (const oe::model::CampaignMission& mission : (*campaign)->missions) {
        if (filter != nullptr && mission.script.find(filter) == std::string::npos) {
            continue;
        }
        if (!vfs.read(mission.map)) { // campaign.xml also lists add-on missions
            std::printf("  %-10s %s: not in this install\n", mission.name.c_str(), mission.map.c_str());
            if ((standalone || deadline) && !mission.name.starts_with("MISSIOND")) ++failed;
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
        if (!std::isfinite(sim.dt()) || sim.dt() <= 0) {
            std::fprintf(stderr, "Invalid simulation tick interval\n");
            ++failed;
            continue;
        }
        const int ticks = static_cast<int>(std::lround(static_cast<double>(seconds) / sim.dt()));
        for (int i = 0; i < ticks; ++i) {
            if (deadline && sim.mission_status().result != oe::sim::MissionResult::Running) break;
            (*server)->step();
        }
        const auto& status = sim.mission_status();
        ++played;
        const bool won = status.active && status.result == oe::sim::MissionResult::Succeeded && errors.empty();
        if (won) ++succeeded;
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
        if (!status.active || (standalone && !errors.empty()) || (deadline && !won)) {
            if (deadline) {
                for (const auto& objective : sim.mission_objectives()) {
                    if (!objective.accomplished || objective.failed) {
                        std::printf("      %s %s\n", objective.failed ? "failed" : "pending", objective.key.c_str());
                    }
                }
            }
            ++failed;
        }
        if (!status.active) {
            for (const std::string& note : (*server)->notes()) {
                if (note.starts_with("mission")) std::printf("      %s\n", note.c_str());
            }
        }
        for (std::size_t i = 0; i < errors.size() && i < 3; ++i) {
            std::printf("      %s\n", errors[i].c_str());
        }
    }
    std::printf("campaign: %d/%d succeeded without script errors\n", succeeded, played);
    if ((standalone || deadline) && !played) {
        std::fprintf(stderr, "campaign: no missions played\n");
        return 1;
    }
    return failed;
}
