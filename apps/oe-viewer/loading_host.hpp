#pragma once
// A front end's loading screen (oe-game). The viewer opens it once the renderer is there, asks for a
// picture between the steps of a start, and closes it before the first frame of the game.

#include "assets.hpp"
#include "session.hpp"

#include <functional>

namespace oe::viewer {

class LoadingHost {
  public:
    virtual ~LoadingHost() = default;
    virtual void open(drivers::Renderer& renderer, AssetLoader& loader, GpuAssets& gpu) = 0;
    virtual void draw(const SetupProgress& progress) = 0; // one frame; paced by the display
    // Gives back what it holds of the renderer. Not called when a start fails: the renderer goes then.
    virtual void close() = 0;
    virtual bool quit() const = 0; // the window was closed meanwhile
};

// Runs `job` to its end. With a host it runs on a thread of its own, with a stack deep enough for
// mods' scripts, while the screen goes on moving; `job` must not touch the renderer.
void run_loading(LoadingHost* host, const SetupProgress& progress, const std::function<void()>& job);

} // namespace oe::viewer
