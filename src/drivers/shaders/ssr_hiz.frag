#version 450
#extension GL_GOOGLE_include_directive : require
// One level of the depth pyramid for the reflections: every texel holds the smallest depth (the
// nearest surface) of the texels it covers. The first level reads the scene's distance target,
// which is the frame's size, and turns distance into depth; the others read the level below.
// R16F: depths up to 65504 units, the sky included.

#include "ssr_common.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out float out_depth;

layout(set = 2, binding = 0) uniform sampler2D source;

void main() {
    ivec2 target_size = ivec2(pass_size.xy);
    ivec2 source_size = ivec2(pass_size.zw);
    ivec2 at = min(ivec2(in_uv * pass_size.xy), target_size - 1);
    // The source texels this one covers (a few when the trace is a quarter of the frame).
    vec2 scale = pass_size.zw / pass_size.xy;
    ivec2 lo = ivec2(floor(vec2(at) * scale));
    ivec2 hi = min(ivec2(ceil(vec2(at + 1) * scale)) - 1, source_size - 1);
    float depth = 60000.0;
    for (int y = lo.y; y <= hi.y && y < lo.y + 6; ++y) {
        for (int x = lo.x; x <= hi.x && x < lo.x + 6; ++x) {
            float v = texelFetch(source, ivec2(x, y), 0).r;
            if (mode.w < 0.5) {
                v = depth_of_distance(v, (vec2(x, y) + 0.5) / pass_size.zw);
            }
            depth = min(depth, v);
        }
    }
    out_depth = depth;
}
