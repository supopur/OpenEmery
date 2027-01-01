#pragma once

#include "oe/audio/engine.hpp"
#include "oe/drivers/renderer.hpp"
#include "oe/model/key_settings.hpp"
#include "oe/model/ui.hpp"
#include "oe/net/lan.hpp"
#include "oe/net/lobby.hpp"
#include "oe/sim/mission.hpp"

#include <array>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace oe::viewer {

struct SetupProgress {
    std::string status;
    std::string detail;
    float fraction = -1.f; // 0..1 progress, negative for indeterminate
};

struct DeploymentOrder {
    std::string unit;
    model::Service service;
    std::int32_t cost;
};

struct CampaignReport {
    sim::MissionStatus status;
    std::vector<sim::MissionObjective> objectives;
    std::int32_t funds = 0;
};

class LoadingHost; // loading_host.hpp
class GameMenu;    // game_menu.hpp

// A standalone run owns its window. A front end can lend one for a single session.
// The server, client, renderer, script host and workers all die before run returns.
struct Session {
    // Set only by the single-player campaign menu. Copy the terminal snapshot
    // before tearing down the client and the integrated server.
    CampaignReport* campaign = nullptr;
    std::vector<DeploymentOrder> deployment;
    std::shared_ptr<drivers::Window> window;
    const vfs::Vfs* mounts = nullptr; // menu's read-only index, alive until run returns
    std::function<bool(drivers::Renderer&, net::Lobby&, net::Lan&)> lobby;
    // Runs a native loading screen while poll(progress) returns true. Returns false on cancel/quit.
    std::function<bool(drivers::Renderer&, const std::function<bool(SetupProgress&)>&)> wait_setup;
    // Shows a native confirmation dialog when gameplay files differ from the host.
    // Returns true if the player accepts the risk and wants to proceed anyway.
    std::function<bool(drivers::Renderer&, const std::string&)> confirm_mismatch;
    // The front end's loading screen, alive until run returns; null: the window waits as it is.
    LoadingHost* loading = nullptr;
    // The front end's Esc menu, alive until run returns; null: the original's.
    GameMenu* menu = nullptr;
    net::OnlineBridge bridge;
    std::function<Result<void>(std::uint16_t, const std::string&, const std::string&)> publish;
    bool quit = false;
    std::string program; // this executable, to draw pictures of units in the background; empty: none are drawn
    std::string error;
    float master = 1;
    std::array<float, audio::kBusCount> volume{1, 1, 1, 1, 1};
    float doppler = 1;
    model::KeyChoices keys; // the player's own
};

int run(std::span<const std::string> arguments, Session& session);

} // namespace oe::viewer
