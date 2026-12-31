#version 450
#extension GL_GOOGLE_include_directive : require
// Lens: the largest foreground blur radius (half pixels) of each tile. A tile is at least as wide as
// the largest radius, so its neighbours are all that can reach a pixel.

#include "lens_common.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D half_frame;

void main() {
    int side = int(lens_extra.z);
    ivec2 base = ivec2(gl_FragCoord.xy) * side;
    ivec2 last = ivec2(lens_size.zw) - 1;
    float most = 0.0;
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
            most = max(most, -texelFetch(half_frame, min(base + ivec2(x, y), last), 0).a);
        }
    }
    out_color = vec4(most * 0.5, 0.0, 0.0, 1.0);
}
