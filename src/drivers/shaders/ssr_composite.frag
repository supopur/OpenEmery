#version 450
#extension GL_GOOGLE_include_directive : require
// Adds the reflection buffer to the lit scene before tone mapping (docs/presentation.md "Reflections",
// D-125). The pipeline blends with the source factor 1 and the destination factor 1 - alpha, so a
// pixel becomes scene * (1 - weight) + reflection * weight: the analytic reflections already in the
// scene colour stay in the part that is left, and where the trace missed the reflection is the sky.
// Pixels that do not reflect, and the sky, are left alone.

#include "ssr_common.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D resolved_map;
layout(set = 2, binding = 1) uniform sampler2D reflect_map;
layout(set = 2, binding = 2) uniform sampler2D distance_map;

void main() {
    ivec2 p = min(ivec2(in_uv * sizes.xy), ivec2(sizes.xy) - 1);
    if (texelFetch(distance_map, p, 0).r >= kSkyDistance) {
        discard;
    }
    // The half-size buffer is smooth; the full-size target says exactly where a surface reflects.
    if (mode.y < 0.5 && texelFetch(reflect_map, p, 0).z <= 0.0) {
        discard;
    }
    vec4 r = textureLod(resolved_map, in_uv, 0.0);
    float weight = clamp(r.a, 0.0, 1.0);
    out_color = vec4(r.rgb * weight, weight);
}
