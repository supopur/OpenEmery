#version 450
#extension GL_GOOGLE_include_directive : require
// Lens: depth of field at half size, gathered as if scattered, in two layers. Far: a sample counts
// if its own circle and this pixel's both reach it, so a sharp subject does not bleed into the
// background. Near: each sample spreads over its circle and covers what is behind.
// The sample pattern is fixed: nothing flickers.

#include "lens_common.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_near; // premultiplied, alpha: how much of the pixel it covers
layout(location = 1) out vec4 out_far;  // alpha: 1 where there is one

layout(set = 2, binding = 0) uniform sampler2D half_frame;
layout(set = 2, binding = 1) uniform sampler2D tiles;

#define TAU 6.28318530718

// A point of the aperture (in the unit circle) and, in z, whether the lens barrel lets it through.
vec3 aperture(int i, int count, vec2 shift) {
    float r = sqrt((float(i) + 0.5) / float(count));
    float angle = float(i) * 2.39996323;
    if (lens_aperture.x >= 5.0) {
        float side = TAU / lens_aperture.x;
        r *= cos(side * 0.5) / cos(mod(angle - lens_aperture.y, side) - side * 0.5);
    }
    vec2 a = r * vec2(cos(angle), sin(angle));
    return vec3(a, length(a + shift) <= 1.0 ? 1.0 : 0.0);
}

void main() {
    vec2 uv = gl_FragCoord.xy / lens_size.zw;
    vec2 texel = 1.0 / lens_size.zw;
    vec2 stretch = vec2(1.0 / lens_aperture.z, 1.0);
    vec2 wide = vec2(lens_size.x / lens_size.y, 1.0);
    vec2 shift = (uv - 0.5) * wide / (0.5 * length(wide)) * (0.9 * lens_aperture.w);
    vec4 centre = textureLod(half_frame, uv, 0.0);

    out_far = vec4(0.0);
    float own = centre.a * 0.5;
    if (own > 0.35) {
        int count = lens_samples(own);
        vec3 sum = vec3(0.0);
        float weights = 0.0;
        for (int i = 0; i < count; ++i) {
            vec3 a = aperture(i, count, shift);
            if (a.z < 0.5) continue;
            vec4 s = textureLod(half_frame, uv - a.xy * stretch * own * texel, 0.0);
            float reach = min(max(s.a * 0.5, 0.0), own);
            float w = clamp(reach - length(a.xy) * own + 1.0, 0.0, 1.0) * step(0.25, reach);
            sum += s.rgb * w;
            weights += w;
        }
        out_far = weights > 0.001 ? vec4(sum / weights, 1.0) : vec4(centre.rgb, 1.0);
    }

    out_near = vec4(0.0);
    ivec2 tile = ivec2(gl_FragCoord.xy) / int(lens_extra.z);
    ivec2 last = textureSize(tiles, 0) - 1;
    float most = 0.0;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            most = max(most, texelFetch(tiles, clamp(tile + ivec2(x, y), ivec2(0), last), 0).r);
        }
    }
    if (most > 0.35) {
        int count = lens_samples(most);
        vec3 sum = vec3(0.0);
        float cover = 0.0;
        float taken = 0.0;
        for (int i = 0; i < count; ++i) {
            vec3 a = aperture(i, count, shift);
            if (a.z < 0.5) continue;
            taken += 1.0;
            vec4 s = textureLod(half_frame, uv + a.xy * stretch * most * texel, 0.0);
            float r = -s.a * 0.5;
            if (r < 0.25) continue;
            float inside = clamp(r - length(a.xy) * most + 1.0, 0.0, 1.0);
            float spread = most / max(r, 1.0);
            float w = inside * spread * spread;
            sum += s.rgb * w;
            cover += w;
        }
        if (cover > 0.0) {
            float alpha = min(cover / max(taken, 1.0), 1.0);
            out_near = vec4(sum / cover * alpha, alpha);
        }
    }
}
