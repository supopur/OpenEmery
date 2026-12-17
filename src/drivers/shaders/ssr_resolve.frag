#version 450
#extension GL_GOOGLE_include_directive : require
// The reflection buffer's history (docs/presentation.md "Reflections", D-125): the trace is noisy (one
// pixel of each block per frame), so the new trace is blurred a little and mixed with last frame's
// result, moved to where its surface was then. Only this buffer has a history; the shown picture never
// does (D-120). A history that does not fit is rejected: off the frame, a surface that moved fast
// on screen, or colours outside what the trace's neighbourhood shows now.

#include "ssr_common.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D trace_map;
layout(set = 2, binding = 1) uniform sampler2D history_map;
layout(set = 2, binding = 2) uniform sampler2D hiz0;

void main() {
    ivec2 size = ivec2(sizes.zw);
    ivec2 t = min(ivec2(in_uv * sizes.zw), size - 1);
    vec2 uv = (vec2(t) + 0.5) / sizes.zw;

    // A light blur (the centre counts four times, the four neighbours once), weighted by how much each
    // reflects, and the colour range of the 3x3 around.
    vec3 sum = vec3(0.0);
    float weight = 0.0;
    float amount = 0.0;
    float kernel = 0.0;
    vec3 lo = vec3(1e9);
    vec3 hi = vec3(-1e9);
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            vec4 s = texelFetch(trace_map, clamp(t + ivec2(x, y), ivec2(0), size - 1), 0);
            float k = (x == 0 && y == 0) ? 4.0 : ((x == 0 || y == 0) ? 1.0 : 0.0);
            sum += s.rgb * s.a * k;
            weight += s.a * k;
            amount += s.a * k;
            kernel += k;
            if (s.a > 0.0) {
                lo = min(lo, s.rgb);
                hi = max(hi, s.rgb);
            }
        }
    }
    vec4 now = vec4(weight > 0.0 ? sum / weight : vec3(0.0), amount / kernel);
    out_color = now;
    if (now.a <= 0.0 || shade.x <= 0.0) {
        return;
    }

    // Where this surface was in the last frame.
    float depth = texelFetch(hiz0, t, 0).r;
    vec3 before = project_before(world_of_depth(uv, depth));
    if (depth >= kSkyDistance || before.z <= 0.0 || before.x < 0.0 || before.x >= 1.0 || before.y < 0.0 ||
        before.y >= 1.0) {
        return;
    }
    vec4 old = textureLod(history_map, before.xy, 0.0);
    float moved = length((before.xy - uv) * sizes.zw); // in texels
    float keep = shade.x * (1.0 - smoothstep(1.0, 8.0, moved)) * step(0.0005, old.a);
    if (keep <= 0.0) {
        return;
    }
    vec3 margin = 0.05 * hi + 0.01;
    vec3 old_color = clamp(old.rgb, lo - margin, hi + margin);
    out_color = vec4(mix(now.rgb, old_color, keep), mix(now.a, old.a, keep));
}
