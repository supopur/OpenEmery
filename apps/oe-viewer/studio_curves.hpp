#pragma once
// Studio's curve editor (docs/studio-plan.md "Curves"): one value over time in place of the timeline's rows.
// Keys drag in time and height, and each side of the picked key has a handle that bends the way.

#include "oe/studio/curve.hpp"
#include "oe/studio/project.hpp"
#include "oe/ui/modern/kit.hpp"
#include "studio_state.hpp"

#include <cstddef>
#include <vector>

namespace oe::viewer {

class StudioCurves {
  public:
    struct View {
        ui::modern::UiRect area; // layout units
        float left = 0;          // where film time `scroll` is
        double scroll = 0, per_second = 40;
        double start = 0, length = 0; // of the track's owner, film seconds
        bool apart = false;           // a handle moves without the one across its key
    };
    void draw(ui::modern::Kit& kit, StudioState& state, const studio::TrackRef& ref, const View& view, bool locked);

  private:
    enum class Held : unsigned char { None, Key, Out, In };
    Held held_ = Held::None;
    studio::TrackRef ref_; // of what is held
    std::size_t key_ = 0;
    std::vector<studio::Key> before_; // the keys at the press
    float press_x_ = 0, press_y_ = 0;
    bool moved_x_ = false, moved_y_ = false;
    double low_ = 0, high_ = 1; // the heights shown; they stand while something is held
    double clicked_at_ = -1;
    float clicked_x_ = 0, clicked_y_ = 0;
};

} // namespace oe::viewer
