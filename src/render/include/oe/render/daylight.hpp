#pragma once

// The original's time-of-day light (docs/presentation.md "Lights"): a map names a gradient image,
// 64 x 128, whose x is how much a surface faces the sun (left: away) and y the time of day (top:
// midnight). A lit surface is its texture times the gradient times 2, in 8-bit display values.

#include "oe/model/daylight.hpp"
#include "oe/model/image.hpp"
#include "oe/render/frame.hpp"

namespace oe::render {

// The light at `seconds` after midnight for kDaylightColumns sun facings, from away from the sun to
// towards it, as linear irradiance (a multiplier of the linear albedo). `gradient` must be a valid,
// non-empty image.
DaylightColumns daylight_at(const model::Image& gradient, double seconds);

// Night is while the gradient's sunlit column is darker than half.
model::DayCycle day_cycle(const model::Image& gradient);

// When the sun rises (night_to) and sets (night_from) over a map: where its sunlight has come a quarter
// of the way from the darkest to the brightest it gets. day_cycle() asks for a fixed brightness, which
// dim gradients only reach at noon.
model::DayCycle sun_cycle(const model::Image& gradient);

// Lights `frame` by the gradient at `seconds`: surfaces take `daylight` as it is; the sun and ambient
// colors (smoke, water) and the sky follow it. The sun's direction is kept.
void apply_daylight(FrameParams& frame, const model::Image& gradient, double seconds);

} // namespace oe::render
