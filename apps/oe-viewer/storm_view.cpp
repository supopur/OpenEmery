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

void StormView::placed(std::span<const studio::Bolt> bolts, Vec3 eye, ViewerAudio* audio) {
    constexpr double kJustStruck = 0.2;
    std::erase_if(heard_, [&](std::uint32_t seed) {
        return std::none_of(bolts.begin(), bolts.end(),
                            [seed](const studio::Bolt& b) { return b.seed == seed; });
    });
    for (const studio::Bolt& bolt : bolts) {
        const render::Strike strike = render::placed_strike(bolt.position, eye, bolt.seed, lightning_.settings());
        // At its brightest from the first moment: a film stands on single pictures.
        const float seconds = static_cast<float>(bolt.time) + lightning_.settings().pulse_rise_seconds;
        const render::Flash flash = render::strike_flash(strike, seconds, lightning_.settings());
        if (flash.amount > flash_.amount) {
            flash_ = flash;
        }
        if (audio && bolt.time < kJustStruck && std::find(heard_.begin(), heard_.end(), bolt.seed) == heard_.end()) {
            heard_.push_back(bolt.seed);
            audio->thunder(strike.position, strike.distance, strike.strength, strike.seed, 0);
        }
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
