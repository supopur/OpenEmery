#pragma once
// The lights of vehicles and objects in the viewer (docs/presentation.md "Lights"): bakes each
// prototype's lights the first time it is drawn (render::LightLibrary) and builds the frame's
// list of lit objects (render::LightFrameBuilder). What is switched on comes from the
// simulation's snapshot (--sim), and from --lights (a view override, for screenshots and
// measuring; it changes no game state).

#include "assets.hpp"

#include "oe/render/camera.hpp"
#include "oe/render/lights.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>

namespace oe::viewer {

class ViewLights {
  public:
    // Groups switched on whatever the simulation says (bits as sim::ObjectLights::groups).
    std::uint16_t forced_groups = 0;
    std::uint8_t parts = render::kLightAllParts; // --light-parts
    // The better look (lamps shine on the surroundings and reflective stripes answer them), or
    // the original's (--lights legacy, F4 switches).
    bool enhanced = true;

    // The names --lights takes, comma separated: blue, head, brake, special, left, right,
    // hazard (both blinkers), green, yellow, red, and the looks legacy and enhanced. False on a
    // name it does not know.
    static bool parse(const std::string& list, std::uint16_t& groups, bool& enhanced);

    // A new frame. `time` and `frame_time` in seconds of the simulation (or of the viewer).
    void begin(AssetLoader& loader, const render::OrbitCamera& camera, float aspect, std::uint32_t height,
               double time, double frame_time, bool night);
    // A prototype placed at `world`; `switches` as the simulation has them.
    void add(const Prototype& prototype, const Mat4& world, render::LightSwitches switches = {});
    void end();
    // The frame's lights, or null if nothing is lit. Valid until the next begin().
    const render::LightFrame* frame() const;

  private:
    std::optional<std::uint32_t> bake(const Prototype& prototype);
    const model::Image* image(render::LightTextureKind kind, const std::string& name);

    AssetLoader* loader_ = nullptr;
    render::LightLibrary library_;
    render::LightFrameBuilder builder_;
    render::Frustum frustum_;
    std::unordered_map<const Prototype*, std::optional<std::uint32_t>> sets_;
    model::Image decoded_; // the texture being baked
};

} // namespace oe::viewer
