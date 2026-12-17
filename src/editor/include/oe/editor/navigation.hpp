#pragma once
// What a scroll does in the viewport: a mouse wheel zooms, two fingers on a touchpad orbit (Shift:
// pan, Ctrl: zoom), as in Blender.

#include <cmath>
#include <cstdint>

namespace oe::editor {

// Which of the two the viewport takes the scroll for: told apart by the scroll, or set by the user.
enum class Navigation : std::uint8_t { Auto, Touchpad, Mouse };

// Tells a touchpad's two-finger scroll from a mouse wheel: a wheel turns in whole notches up and
// down, a touchpad also reports fractions and sideways movement. Once seen, the rest of that
// gesture is a touchpad's, whole numbers too.
class ScrollSource {
  public:
    // For a scroll of (x, y) at `time` seconds.
    bool touchpad(float x, float y, double time) {
        if (time - last_ > kGap) {
            touchpad_ = false;
        }
        last_ = time;
        touchpad_ = touchpad_ || x != 0 || y != std::round(y);
        return touchpad_;
    }

  private:
    static constexpr double kGap = 0.4; // seconds without a scroll end a gesture
    double last_ = -1e9;
    bool touchpad_ = false;
};

} // namespace oe::editor
