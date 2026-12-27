#pragma once
// Water surfaces of maps, without a GPU: the surface mesh of a liquid area, the
// tileable wave normal map the water shader animates, and the terrain heights the
// shader reads to know how deep the water is (docs/presentation.md, D-030).
//
// A map's liquid is a polygon whose points carry their own heights (a flowing
// stream descends along its length), so the surface is that polygon, triangulated,
// at the heights of its points; see docs/formats/e4m.md.

#include "oe/core/math.hpp"
#include "oe/model/image.hpp"
#include "oe/model/map.hpp"
#include "oe/render/mesh.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace oe::render {

// How much the water shader does (oe-viewer --water). Off draws no water.
enum class WaterQuality : std::uint8_t { Off, Low, High };
const char* to_string(WaterQuality quality);

// Triangulates a simple polygon by ear clipping in the XY plane (Z is ignored).
// Either winding; repeated consecutive points and collinear points are handled.
// Returns indices into `points`, three per triangle, counter-clockwise seen from
// above. A self-intersecting polygon gives as many triangles as can be clipped;
// fewer than three distinct points give none.
std::vector<std::uint32_t> triangulate_polygon(std::span<const Vec3> points);

// The surface of a liquid polygon as a mesh with one material: the polygon's area
// at the heights of its points, normals up, uv = world XY / `texture_size` (the
// world size one repeat of the liquid's texture covers). An outline that crosses
// itself is filled by the even-odd rule. Empty if the polygon has no area.
RenderMesh build_water_mesh(std::span<const Vec3> points, float texture_size);

// A tileable normal map of small waves, `size` x `size` (a power of two), RGBA8:
// rgb = the normal (x, y, z mapped from -1..1 to 0..255), alpha = the wave height
// (0..255). Fractal noise from a fixed seed: the same image every time. Data, not
// color: upload it without sRGB decoding.
model::Image build_wave_normal_map(std::uint32_t size, std::uint32_t seed = 1);

// The terrain's heights for the water shader: 16-bit values over [min, max] of the
// field, one per sample, rows from the field's row 0 (its -Y edge). `scale` and
// `offset` turn a value back into a height: height = value / 65535 * scale + offset.
struct HeightTexture {
    std::uint32_t width = 0, height = 0;
    std::vector<std::uint16_t> values;
    float scale = 0, offset = 0;
    Vec2 origin;       // world XY of sample (0, 0)
    float spacing = 0; // world distance between samples
};
HeightTexture build_height_texture(const model::Heightfield& field);

} // namespace oe::render
