#pragma once

#include "oe/audio/engine.hpp"
#include "oe/drivers/renderer.hpp"
#include "oe/net/lan.hpp"
#include "oe/net/lobby.hpp"

#include <array>
#include <functional>
#include <memory>
#include <span>
#include <string>

namespace oe::viewer {

// A standalone run owns its window. A front end can lend one for a single session.
// The server, client, renderer, script host and workers all die before run returns.
struct Session {
    std::shared_ptr<drivers::Window> window;
    const vfs::Vfs* mounts = nullptr; // menu's read-only index, alive until run returns
    std::function<bool(drivers::Renderer&, net::Lobby&, net::Lan&)> lobby;
    net::OnlineBridge bridge;
    std::function<Result<void>(std::uint16_t, const std::string&, const std::string&)> publish;
    bool quit = false;
    std::string error;
    float master = 1;
    std::array<float, audio::kBusCount> volume{1, 1, 1, 1, 1};
    float doppler = 1;
};

int run(std::span<const std::string> arguments, Session& session);

} // namespace oe::viewer
