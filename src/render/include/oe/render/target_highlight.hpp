#pragma once
// The target highlight (D-131, docs/presentation.md "Target highlight"): while the player has
// picked a command that wants a target, every object it could be used on pulses with a soft blue
// tint, stronger at its silhouette. Our addition; the original showed only the cursor.
//
// The renderer draws the targets' instances a second time, last in the scene pass, with the
// scene's own vertex shaders (so the depths match exactly) and a small fragment shader that
// blends towards the colour: no extra full-screen pass, a few draws, and nothing at all while
// no command is picked. The client builds the list here each frame from the targets' instances.

#include "oe/core/math.hpp"
#include "oe/render/culling.hpp"
#include "oe/render/instances.hpp"

#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace oe::render {

inline constexpr float kTargetPulseHz = 1.5f; // pulses a second
// How far the surface is blended towards the colour, at the dim and bright point of a pulse
// (the silhouette takes up to this; a surface facing the eye about 40 % of it).
inline constexpr float kTargetMinStrength = 0.15f;
inline constexpr float kTargetMaxStrength = 0.5f;
// A clear, light blue as seen on screen (linear). The renderer divides it by the exposure, so it
// reads the same by day and at night.
inline constexpr Vec3 kTargetColour{0.12f, 0.42f, 1.0f};

// 0 .. 1 .. 0 once every 1/hz seconds: a raised cosine, 0 at `seconds` 0 and 1 halfway through.
float target_pulse(double seconds, float hz = kTargetPulseHz);
// How strongly the targets are tinted at `seconds`: between kTargetMinStrength and
// kTargetMaxStrength, times `scale` (the settings' strength, 0 .. 2), at most 1.
float target_strength(double seconds, float scale = 1.0f);

// What the renderer draws (FrameParams::targets).
struct TargetHighlightFrame {
    DrawList list;              // the targets' visible instances, grouped by mesh
    Vec3 colour = kTargetColour; // linear, as shown on screen
    float strength = 0;         // 0 .. 1 this frame
    bool empty() const { return list.instances.empty() || strength <= 0; }
};

// Builds the frame from the targets' instances; reuses its memory, so it does not allocate once
// the lists have grown.
class TargetHighlight {
  public:
    // `parts`: the instances of every target (several to an object); unknown, hidden and
    // duplicate ones are skipped, and those whose bounding sphere is outside `view`. Null when
    // there is nothing to draw.
    const TargetHighlightFrame* build(const InstanceSet& set, std::span<const InstanceSet::Id> parts,
                                      const Frustum& view, double seconds, float scale = 1.0f);

  private:
    TargetHighlightFrame frame_;
    std::vector<std::pair<std::uint32_t, InstanceSet::Id>> order_; // (mesh, instance), sorted
};

} // namespace oe::render
