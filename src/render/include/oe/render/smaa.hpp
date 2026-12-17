#pragma once
// SMAA 1x (Jimenez et al., MIT, D-121): the settings of the pass and its lookup textures.
// The pass itself is in src/drivers (gpu_smaa.cpp, shaders smaa_*.frag); it runs on the
// tone-mapped image, after the scene's MSAA resolve (docs/graphics-plan.md stage 1, D-120).

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace oe::render {

// The user's choice (render::AntiAliasingSettings::smaa).
enum class SmaaQuality : std::uint8_t { Off, Low, High };

const char* to_string(SmaaQuality quality);
std::optional<SmaaQuality> parse_smaa_quality(std::string_view text); // "off", "low", "high"

// What the shaders read each frame. Changing it needs no new pipeline.
struct SmaaParams {
    bool enabled = false;
    float threshold = 0.1f;              // luma difference that makes an edge
    float local_contrast_adaptation = 2; // an edge must be this much stronger than its neighbours'
    std::uint32_t max_search_steps = 8;  // pixels (times two) searched along a horizontal or vertical edge
    std::uint32_t max_search_steps_diag = 0; // along a diagonal one; 0: diagonals are not searched
    float corner_rounding = 100;         // 0..100: how much of a corner stays sharp; 100: corners untouched
};

// Low is the reference's "medium" preset (no diagonals, no corners), High its "high" preset.
SmaaParams smaa_params(SmaaQuality quality);

// The lookup textures, row-major, rows top to bottom (the first row is the top of the texture).
inline constexpr std::uint32_t kSmaaAreaWidth = 160, kSmaaAreaHeight = 560; // RG8
inline constexpr std::uint32_t kSmaaSearchWidth = 64, kSmaaSearchHeight = 16; // R8
std::span<const std::uint8_t> smaa_area_texture();   // kSmaaAreaWidth * kSmaaAreaHeight * 2 bytes
std::span<const std::uint8_t> smaa_search_texture(); // kSmaaSearchWidth * kSmaaSearchHeight bytes

} // namespace oe::render
