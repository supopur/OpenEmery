// The screen grid of lights of the better look (docs/presentation.md "Lights"): the view is cut
// into tiles of CLUSTER_TILE pixels times CLUSTER_SLICES depth slices, and each cluster lists the
// lights that reach into it. The constants are repeated in gpu_lights.hpp.

#define CLUSTER_TILE 64
#define CLUSTER_SLICES 24
#define CLUSTER_CAPACITY 64

// Where on the grid a light reaches: cluster_expand.comp writes it, cluster_bin.comp reads it.
struct LightBounds {
    uint across; // first tile | last tile << 16; a dark light has first > last
    uint down;
    uint deep;   // first slice | last slice << 16
    uint pad;
    vec4 sphere; // xy: pixels from the screen's middle times depth; z: view depth; w: reach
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
