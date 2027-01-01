#include "oe/studio/picture_sum.hpp"

#include <array>
#include <cmath>
#include <cstddef>

namespace oe::studio {
namespace {

constexpr std::size_t kLevels = 65536;

const std::array<std::uint16_t, 256>& to_linear() {
    static const auto table = [] {
        std::array<std::uint16_t, 256> t{};
        for (std::size_t i = 0; i < t.size(); ++i) {
            const double s = static_cast<double>(i) / 255.0;
            const double v = s <= 0.04045 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
            t[i] = static_cast<std::uint16_t>(std::lround(v * 65535.0));
        }
        return t;
    }();
    return table;
}

const std::vector<std::uint8_t>& to_srgb() {
    static const auto table = [] {
        std::vector<std::uint8_t> t(kLevels);
        for (std::size_t i = 0; i < kLevels; ++i) {
            const double v = static_cast<double>(i) / 65535.0;
            const double s = v <= 0.0031308 ? v * 12.92 : 1.055 * std::pow(v, 1 / 2.4) - 0.055;
            t[i] = static_cast<std::uint8_t>(std::lround(s * 255.0));
        }
        return t;
    }();
    return table;
}

} // namespace

bool PictureSum::add(const model::Image& picture) {
    if (!picture.valid() || count_ >= kLevels) return false;
    const std::size_t pixels = std::size_t{picture.width} * picture.height;
    if (count_ == 0) {
        width_ = picture.width;
        height_ = picture.height;
        sums_.assign(pixels * 3, 0);
    } else if (picture.width != width_ || picture.height != height_) {
        return false;
    }
    const auto& linear = to_linear();
    for (std::size_t i = 0; i < pixels; ++i) {
        for (std::size_t c = 0; c < 3; ++c) sums_[i * 3 + c] += linear[picture.rgba[i * 4 + c]];
    }
    ++count_;
    return true;
}

model::Image PictureSum::take() {
    model::Image out;
    if (count_ == 0) return out;
    out.width = width_;
    out.height = height_;
    const std::size_t pixels = std::size_t{width_} * height_;
    out.rgba.resize(pixels * 4);
    const auto& srgb = to_srgb();
    for (std::size_t i = 0; i < pixels; ++i) {
        for (std::size_t c = 0; c < 3; ++c) {
            out.rgba[i * 4 + c] = srgb[(std::uint64_t{sums_[i * 3 + c]} + count_ / 2) / count_];
        }
        out.rgba[i * 4 + 3] = 255;
    }
    count_ = 0;
    return out;
}

} // namespace oe::studio
