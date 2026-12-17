#pragma once
// Slush: where traffic drove in snow (docs/presentation.md "Weather", surfaces). A coarse map over
// the weather grid's rectangle that fills where vehicles drive and fades back as the minutes go
// by; the ground shader turns snow grey where it is high, so roads show tracks and the verges stay
// white. Client-only and never replicated: it is only looks (D-093), made from the vehicles'
// positions in the snapshots the client already has.

#include <cstdint>
#include <vector>

namespace oe::render {

struct SlushParams {
    float cell_units = 250.0f;     // size of a texel (4 m); the map is the weather rectangle in these
    std::uint32_t max_side = 512;  // a texel is made larger if the rectangle needs more than this
    float fill_seconds = 1.5f;     // a vehicle driving at full speed fills a texel in this long
    float fade_seconds = 240.0f;   // a full texel is gone after this long
    float least_speed = 40.0f;     // units a second; slower vehicles leave nothing
    float full_speed = 300.0f;     // units a second at which a vehicle fills at the full rate
    float reach = 140.0f;          // units: tracks are about this wide on each side of the vehicle
};

class SlushMap {
  public:
    // Covers (origin_x, origin_y) to + (width, height) world units; clears the map. A rectangle of
    // zero size makes an empty map.
    void init(float origin_x, float origin_y, float width_units, float height_units,
              const SlushParams& params = {});
    // One vehicle driving at `speed` (units a second, sign ignored) over `dt` seconds. Only call it
    // while it snows or snow lies; cheap.
    void drive(float x, float y, float speed, float dt);
    // Fades everything by `dt` seconds.
    void fade(float dt);
    // True if a byte changed since `take_changed()` last returned.
    bool take_changed() {
        const bool c = changed_;
        changed_ = false;
        return c;
    }
    void clear();

    std::uint32_t width() const { return width_; }
    std::uint32_t height() const { return height_; }
    float cell() const { return cell_; }
    float origin_x() const { return origin_x_; }
    float origin_y() const { return origin_y_; }
    const std::uint8_t* data() const { return bytes_.data(); }
    // 0..1 at a world point (the texel under it).
    float at(float x, float y) const;
    bool empty() const { return width_ == 0; }
    // True while some texel holds slush.
    bool any() const { return any_; }

  private:
    SlushParams params_;
    std::uint32_t width_ = 0, height_ = 0;
    float cell_ = 1, origin_x_ = 0, origin_y_ = 0;
    std::vector<float> values_;       // 0..1
    std::vector<std::uint8_t> bytes_; // the same, as the GPU reads it
    bool changed_ = false;
    bool any_ = false;
    float quantise_clock_ = 0;
    bool dirty_ = false; // values_ changed since bytes_ was made
    void quantise();
};

} // namespace oe::render
