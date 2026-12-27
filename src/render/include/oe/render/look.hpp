#pragma once
// Applies a look (model::Look, docs/modding/look.md) to a frame: what it says at a time of day and
// in a weather changes the frame's light here and what the tone-mapping pass does (LookFrame).

#include "oe/model/look.hpp"
#include "oe/render/look_frame.hpp"

#include <span>

namespace oe::render {

struct FrameParams;

struct LookMoment {
    double seconds = 12 * 3600.0; // after midnight
    float rain = 0, storm = 0, snow = 0; // 0..1
    // What scripts hold, over the files and the weather, and the simulation's time now.
    std::span<const model::LookOverride> overrides{};
    double sim_time = 0;
};

model::LookValues evaluate_look(const model::Look& look, const LookMoment& moment);

// The lookup tables around a time (paths, empty: none) and how far from the first to the second.
struct LookLutMix {
    std::string_view from, to;
    float t = 0;
};
LookLutMix path_mix_at(std::span<const model::LookLut> paths, double seconds);
LookLutMix lut_at(const model::Look& look, double seconds);

// Auto exposure in stops for a frame's light: how far its daylight is from the look's key.
float auto_exposure(const model::LookValues& values, const FrameParams& frame);

// Changes the frame's sun, sky and ground light, background, exposure and bloom, and fills
// frame.look (but not its textures). Default values change nothing and leave frame.look off.
void apply_look(const model::LookValues& values, FrameParams& frame);

} // namespace oe::render
