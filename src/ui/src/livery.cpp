#include "oe/ui/livery.hpp"

#include <algorithm>
#include <cstddef>

namespace oe::ui {

std::string service_livery(model::Service service) {
    static constexpr const char* kNames[] = {"fire", "police", "medic", "tec"};
    const auto i = static_cast<std::size_t>(service);
    return i < std::size(kNames) ? std::string("OpenEmery/UI/Hud/livery_") + kNames[i] + ".png" : std::string();
}

bool light_livery(const model::Image& strip) {
    if (!strip.valid() || strip.rgba.empty()) {
        return false;
    }
    // What lies behind the text: the visible width, without the lowest fifth.
    const auto shown = static_cast<std::uint32_t>(static_cast<float>(strip.height) * kLiveryWidth / kLiveryHeight);
    const std::uint32_t w = std::clamp(shown, 1u, strip.width), h = std::max(1u, strip.height * 4 / 5);
    const std::uint32_t dx = std::max(1u, w / 128), dy = std::max(1u, h / 32);
    double sum = 0;
    std::size_t count = 0;
    for (std::uint32_t y = 0; y < h; y += dy) {
        for (std::uint32_t x = 0; x < w; x += dx, ++count) {
            const std::uint8_t* p = strip.rgba.data() + (std::size_t{y} * strip.width + x) * 4;
            const double luma = 0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2];
            sum += luma * p[3] / 255 + 24.0 * (255 - p[3]) / 255; // the band itself is nearly black
        }
    }
    return sum / static_cast<double>(count) > 140;
}

} // namespace oe::ui
