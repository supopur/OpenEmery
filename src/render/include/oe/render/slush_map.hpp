#pragma once
// Client-only tyre impressions over the weather grid rectangle. Only touched tiles own pixels.
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace oe::render {

class SlushMap {
  public:
    static constexpr unsigned side = 64;
    using Pixels = std::array<std::uint8_t, side * side>;
    struct Tile {
        std::unique_ptr<Pixels> pixels;
        std::uint64_t revision = 0;
    };

    void init(float x, float y, float width, float height);
    bool matches(float x, float y, float width, float height) const;
    // Sweep one wheel between consecutive world-space hub positions.
    void track(float ax, float ay, float bx, float by, float radius);
    void fade(float seconds);
    std::uint8_t at(float x, float y) const;
    bool any() const { return !active_.empty(); }
    unsigned width() const { return width_; }
    unsigned height() const { return height_; }
    const auto& tiles() const { return tiles_; }
    std::uint64_t generation() const { return generation_; }
    std::uint64_t revision() const { return revision_; }

  private:
    float x_ = 0, y_ = 0, span_x_ = 0, span_y_ = 0, dx_ = 0, dy_ = 0;
    unsigned width_ = 0, height_ = 0;
    std::vector<Tile> tiles_;
    std::vector<unsigned> active_;
    std::uint64_t generation_ = 0, revision_ = 0;
    float elapsed_ = 0;
    unsigned phase_ = 0;
};

} // namespace oe::render
