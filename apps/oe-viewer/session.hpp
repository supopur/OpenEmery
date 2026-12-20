#pragma once

#include "oe/audio/engine.hpp"
#include "oe/drivers/renderer.hpp"
#include "oe/net/client.hpp"
#include "oe/net/lan.hpp"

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
    std::function<bool(drivers::Renderer&, net::GameClient&, net::Lan&)> lobby;
    bool quit = false;
    std::string error;
    float master = 1;
    std::array<float, audio::kBusCount> volume{1, 1, 1, 1, 1};
    float doppler = 1;
};

int run(std::span<const std::string> arguments, Session& session);

} // namespace oe::viewer
