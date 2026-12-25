#pragma once
// What the tone-mapping pass needs of a look (shaders/look.glsl, the same layout).

#include <array>
#include <cstdint>

namespace oe::render {

inline constexpr std::uint32_t kLookVectors = 17;

struct LookFrame {
    bool enabled = false;
    // See look.glsl for what each component is.
    std::array<std::array<float, 4>, kLookVectors> block{};
    // Lookup table strips (renderer textures of linear data); 0xffffffff: none.
    std::uint32_t lut_from = 0xffffffff, lut_to = 0xffffffff;
};

} // namespace oe::render
