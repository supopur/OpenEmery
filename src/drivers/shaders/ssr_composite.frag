#version 450
#extension GL_GOOGLE_include_directive : require
// Adds the reflection to the lit scene before tone mapping (docs/presentation.md "Reflections", D-128,
// D-129). At full size it takes the surface's own normal, reflectance and roughness (so edges stay
// sharp: only the colour comes from the small, smoothly upsampled trace) and weighs the reflection
// with Fresnel. The pipeline blends with the source factor 1 and the destination factor 1 - alpha:
// a pixel becomes scene * (1 - weight) + reflection * weight, so the analytic reflections already in the
// scene colour stay in the part that is left, and where the trace missed the reflection is the sky.
// Pixels that do not reflect, and the sky, are left alone.

#include "ssr_common.glsl"
#include "ssr_normal.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D radiance_map; // the trace or its history, smooth
layout(set = 2, binding = 1) uniform sampler2D reflect_map;
layout(set = 2, binding = 2) uniform sampler2D distance_map;

#include "ssr_surface.glsl"

void main() {
    ivec2 p = min(ivec2(in_uv * sizes.xy), ivec2(sizes.xy) - 1);
    vec3 normal;
    float f0;
    float roughness;
    float dist;
    if (!surface_at(p, normal, f0, roughness, dist)) {
        discard;
    }
    float weight = reflect_weight(normal, normalize(ray_of(in_uv)), f0, roughness);
    out_color = vec4(textureLod(radiance_map, in_uv, 0.0).rgb * weight, weight);
}
