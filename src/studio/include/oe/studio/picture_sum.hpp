#pragma once
// The mean of many pictures of one film frame (docs/studio-plan.md "Best quality"): in linear light, so
// that a highlight spread by blur keeps its brightness.

#include "oe/model/image.hpp"

#include <cstdint>
#include <vector>

namespace oe::studio {

class PictureSum {
  public:
    // At most 65536 pictures, all of the first one's size. False: this one has another.
    bool add(const model::Image& picture);
    std::uint32_t count() const { return count_; }
    // The mean, opaque, and starts anew.
    model::Image take();
    void clear() { count_ = 0; }

  private:
    std::uint32_t width_ = 0, height_ = 0, count_ = 0;
    std::vector<std::uint32_t> sums_; // red, green and blue of every pixel
};

} // namespace oe::studio
