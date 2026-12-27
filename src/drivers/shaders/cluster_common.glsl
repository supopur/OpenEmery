// The grids of lights of the better look (docs/presentation.md "Lights"). The constants are repeated
// in gpu_lights.hpp.
//   - The ground grid, for surfaces: square cells of the map seen from above, each listing the lights
//     whose reach touches the column over it. It wraps around (cell = world cell modulo the sides),
//     so it needs no bounds; a light from beyond a period only costs its test. Its shape ("shape"
//     below) follows how far apart the lights in view are (render::ground_grid_shape): two lit
//     places must not share a cell. As tight at any
//     zoom as the lights are small, where a screen tile seen from far up holds a whole street.
//   - The screen grid, for the fog's view rays: screen tiles times CLUSTER_SLICES depth slices.

#define CLUSTER_SLICES 24
#define CLUSTER_CAPACITY 64
#define GROUND_CAPACITY 64u    // lights of a cell, 16 bits each, two to a word
#define GROUND_BLOCK 8u        // a work group of ground_bin.comp fills 8 x 8 cells

// shape: powers of two, log2 of the cells across | of the cells down << 8 | of a cell's side << 16.
uvec2 ground_sides(uint shape) { return uvec2(1u << (shape & 255u), 1u << (shape >> 8 & 255u)); }
float ground_cell_size(uint shape) { return float(1u << (shape >> 16)); }

uint ground_cell(vec2 p, uint shape) {
    uvec2 c = uvec2(ivec2(floor(p)) >> int(shape >> 16)) & (ground_sides(shape) - 1u);
    return c.y << (shape & 255u) | c.x;
}

// Where on the grids a light reaches: cluster_expand.comp writes it, the binning shaders read it.
struct LightBounds {
    uint across; // first tile | last tile << 16; a dark light has first > last
    uint down;
    uint deep;   // first slice | last slice << 16
    uint pad;
    vec4 sphere; // xy: pixels from the screen's middle times depth; z: view depth; w: reach
    vec4 ground; // xy: world, z: reach (below 0: dark or out of view)
};

struct LiveLight {
    vec4 position;  // xyz: world; w: range (0: dark)
    vec4 direction; // xyz: unit; w: cosine of the half angle (-2: all round)
    vec4 color;     // rgb: linear times intensity; a: softening of the falloff (part of range^2)
                    // + the shape (1 wide, 2 linear; 0: by the cone) + 8 for a beacon
    vec4 shadow;    // xyz: where the vehicle's shadows are cast from; w: pack_shadow_slot
};

// Vehicles with a traced light transfer, render::kRayVehicles (checked in gpu_lights.cpp).
#include "oe/render/ray_shared.h"
#define RAY_VEHICLES OE_RAY_VEHICLES
// Brightness of the light a traced wall sends back, against the lamp's own falloff.
#define RAY_RETURN_GAIN 0.65

// LiveLight.shadow.w holds two things. The integer part is the raster shadow slot + 1 (0: none). The
// fraction, in sixteenths, is the traced transfer tile + 1 (0: none), with the motion fade 0..1 in the
// lower half of the sixteenth.
float pack_shadow_slot(float slot, uint tile_code, float fade) {
    return max(slot, 0.0) + (float(tile_code) + 0.5 * clamp(fade, 0.0, 1.0)) / 16.0;
}

void unpack_ray_link(float w, out uint tile_code, out float fade) {
    float code = fract(w) * 16.0;
    tile_code = uint(code);
    fade = clamp(2.0 * fract(code), 0.0, 1.0);
}

// near: the depth where the slices start; scale: CLUSTER_SLICES / log2(far / near).
uint cluster_slice(float depth, float near, float scale) {
    return uint(clamp(log2(max(depth, near) / near) * scale, 0.0, float(CLUSTER_SLICES - 1)));
}
