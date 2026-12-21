#include "storm_view.hpp"

#include <algorithm>

namespace oe::viewer {

void StormView::configure(std::string_view seed_text, std::optional<float> forced, bool hold_flash) {
    lightning_ = render::Lightning(render::Lightning::seed_from(seed_text));
    forced_ = forced;
    hold_flash_ = hold_flash;
}

void StormView::update(double clock, const sim::WeatherValues* weather, Vec3 centre, ViewerAudio* audio,
                       bool instant) {
    if (forced_) {
        storm_ = std::clamp(*forced_, 0.0f, 1.0f);
        rain_ = 0.8f * storm_;
    } else if (weather) {
        storm_ = std::clamp(weather->storm, 0.0f, 1.0f);
        rain_ = std::clamp(weather->rain, 0.0f, 1.0f);
    } else {
        storm_ = rain_ = 0;
    }
    fresh_.clear();
    lightning_.update(clock, storm_, centre, &fresh_);
    for (const render::Strike& s : fresh_) {
        if (audio) {
            // The listener is near `centre`; a bolt that begins ahead of the clock thunders that much later.
            const float ahead = static_cast<float>(std::max(s.start - clock, 0.0));
            audio->thunder(s.position, s.distance, s.strength, s.seed, ahead);
        }
    }
    flash_ = lightning_.flash(clock);
    if (hold_flash_ || instant) {
        flash_.amount = 1.0f;
        flash_.to_strike = {0.7071f, 0.7071f, 0.0f};
    }
}

void StormView::apply(render::FrameParams& frame, const render::StormSettings& settings) const {
    if (!active()) {
        return;
    }
    render::apply_storm_sky(frame, storm_, rain_);
    render::apply_flash(frame, flash_, settings);
}

} // namespace oe::viewer
