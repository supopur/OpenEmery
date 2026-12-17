#version 450
#extension GL_GOOGLE_include_directive : require
// The reflection buffer's history (docs/presentation.md "Reflections", D-128; High only, D-129): the
// trace takes one pixel of each block per frame, so the new trace is blurred a little and mixed with
// last frame's result, moved to where its surface was then. Only this buffer has a history; the shown
// picture never does (D-120). A history that does not fit is rejected: off the frame, a surface that
// moved fast on screen, or colours outside what the trace's neighbours show now.

#include "ssr_common.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D trace_map;
layout(set = 2, binding = 1) uniform sampler2D history_map;
layout(set = 2, binding = 2) uniform sampler2D distance_map;

void main() {
    ivec2 size = ivec2(sizes.zw);
    ivec2 t = min(ivec2(in_uv * sizes.zw), size - 1);
    vec2 uv = (vec2(t) + 0.5) / sizes.zw;

    // The centre counts twice, its four neighbours once; and their colour range.
    vec3 c = texelFetch(trace_map, t, 0).rgb;
    vec3 l = texelFetch(trace_map, clamp(t + ivec2(-1, 0), ivec2(0), size - 1), 0).rgb;
    vec3 r = texelFetch(trace_map, clamp(t + ivec2(1, 0), ivec2(0), size - 1), 0).rgb;
    vec3 u = texelFetch(trace_map, clamp(t + ivec2(0, -1), ivec2(0), size - 1), 0).rgb;
    vec3 d = texelFetch(trace_map, clamp(t + ivec2(0, 1), ivec2(0), size - 1), 0).rgb;
    vec3 now = (2.0 * c + l + r + u + d) * (1.0 / 6.0);
    out_color = vec4(now, 1.0);
    if (shade.x <= 0.0) {
        return;
    }
    vec3 lo = min(min(min(l, r), min(u, d)), c);
    vec3 hi = max(max(max(l, r), max(u, d)), c);

    // Where this surface was in the last frame.
    float dist = texelFetch(distance_map, min(ivec2(uv * sizes.xy), ivec2(sizes.xy) - 1), 0).r;
    if (dist >= kSkyDistance) {
        return;
    }
    vec3 before = project_before(eye.xyz + normalize(ray_of(uv)) * dist);
    if (before.z <= 0.0 || before.x < 0.0 || before.x >= 1.0 || before.y < 0.0 || before.y >= 1.0) {
        return;
    }
    vec3 old = textureLod(history_map, before.xy, 0.0).rgb;
    float moved = length((before.xy - uv) * sizes.zw); // in texels
    float keep = shade.x * (1.0 - smoothstep(1.0, 8.0, moved));
    vec3 margin = 0.05 * hi + 0.01;
    out_color = vec4(mix(now, clamp(old, lo - margin, hi + margin), keep), 1.0);
}
