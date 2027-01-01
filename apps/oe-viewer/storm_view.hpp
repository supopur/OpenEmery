#pragma once
// The thunderstorm in the viewer (graphics plan stage 3, docs/presentation.md "Weather"): runs the
// client's lightning schedule (render::Lightning) from the sim's storm intensity or `--storm`, tells
// the audio about each bolt (thunder), and puts the storm sky and the flash into a frame's
// parameters. Client-only: nothing here reaches the simulation (D-093).

#include "audio.hpp"
#include "oe/core/math.hpp"
#include "oe/render/frame.hpp"
#include "oe/render/graphics_settings.hpp"
#include "oe/render/storm.hpp"
#include "oe/sim/weather.hpp"
#include "oe/studio/project.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace oe::viewer {

class StormView {
  public:
    // `seed_text`: the map's path, so every client of a map has the same schedule. `forced`:
    // `--storm`, a storm intensity instead of the simulation's (its rain is then 0.8 of it).
    // `hold_flash`: `--storm-flash`, a flash that stays on, for screenshots.
    void configure(std::string_view seed_text, std::optional<float> forced, bool hold_flash);

    // After a jump in a replay: no bolts or flash from before it.
    void restart() {
        lightning_.reset();
        flash_ = {};
    }

    // Once per frame while time runs, after the camera moved. `clock`: the simulation's time (the
    // seconds of the clock all clients share), or the viewer's own without a simulation. `weather`
    // is the simulation's current weather, null without one. `centre`: where the camera looks.
    // New bolts are handed to `audio` (may be null). The delay of a bolt that begins a little
    // ahead of the clock is added to its thunder.
    void update(double clock, const sim::WeatherValues* weather, Vec3 centre, ViewerAudio* audio,
                bool instant = false);

    // Studio's own bolts, after update(); `time` of each is its age. A bolt that has just struck thunders
    // once in `audio` (null: not heard now). The brightest flash shows.
    void placed(std::span<const studio::Bolt> bolts, Vec3 eye, ViewerAudio* audio);

    // The storm sky, then the flash, into a frame made by Scene::frame() and the light extras.
    void apply(render::FrameParams& frame, const render::StormSettings& settings) const;

    float storm() const noexcept { return storm_; }
    float rain() const noexcept { return rain_; }
    const render::Lightning& lightning() const noexcept { return lightning_; }
    // True while the weather darkens the picture or a flash is on (a quick test for the frame).
    bool active() const noexcept { return storm_ > 0 || rain_ > 0 || hold_flash_ || flash_.amount > 0; }

  private:
    render::Lightning lightning_;
    std::optional<float> forced_;
    bool hold_flash_ = false;
    float storm_ = 0, rain_ = 0;
    render::Flash flash_;
    std::vector<render::Strike> fresh_; // reused every frame
    std::vector<std::uint32_t> heard_;  // the placed bolts that have thundered
};

} // namespace oe::viewer
