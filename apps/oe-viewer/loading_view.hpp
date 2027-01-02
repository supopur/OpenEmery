#pragma once
// One vehicle of the mounted game on a dark, wet ground, turning slowly: the loading screen of oe-game
// (docs/presentation.md "Loading screen"). Drawn by the session's own renderer.

#include "scene.hpp"
#include "view_lights.hpp"

#include <memory>
#include <string>

namespace oe::viewer {

// The vehicle as it drives: without what mods hang on it for scripts to show later.
std::shared_ptr<const Prototype> as_driven(const std::shared_ptr<const Prototype>& p, Aabb* bounds = nullptr);

class LoadingView {
  public:
    // A vehicle with emergency lights, another one each time (`pick`); empty: the game has none.
    static std::string choose(AssetLoader& loader, std::uint32_t pick);

    Result<void> open(AssetLoader& loader, GpuAssets& gpu, drivers::Renderer& renderer,
                      const std::string& prototype);
    // The frame at `seconds` since the start; `emergency`: the blue lights are on. Valid until the next.
    render::FrameParams frame(double seconds, double dt, bool emergency, std::uint32_t width,
                              std::uint32_t height);
    const render::DrawList& list() const { return *list_; }
    const render::ShadowFrame* shadows() const { return shadows_; }

  private:
    AssetLoader* loader_ = nullptr;
    Scene scene_;
    std::shared_ptr<const Prototype> vehicle_;
    ViewLights lights_;
    float radius_ = 100;
    const render::DrawList* list_ = nullptr;
    render::ShadowFrame own_shadows_;
    const render::ShadowFrame* shadows_ = nullptr;
};

} // namespace oe::viewer
