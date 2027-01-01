#version 450
#extension GL_GOOGLE_include_directive : require
// Lens: the picture at half size, with the signed blur radius (full-size pixels) in alpha. Of four
// texels the nearest radius is kept, and the colours that share it.

#include "lens_common.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D picture;
layout(set = 2, binding = 1) uniform sampler2D scene_distance;
layout(set = 2, binding = 2) uniform sampler2D coronas;

void main() {
    ivec2 base = ivec2(gl_FragCoord.xy) * 2;
    ivec2 last = ivec2(lens_size.xy) - 1;
    vec3 colour[4];
    float radius[4];
    float nearest = 1e9;
    for (int i = 0; i < 4; ++i) {
        ivec2 p = min(base + ivec2(i & 1, i >> 1), last);
        vec3 c = texelFetch(picture, p, 0).rgb;
        if (lens_tilt.w > 0.5) {
            c += texelFetch(coronas, p, 0).rgb * (CORONA_GAIN / max(lens_coc.w, 0.0001));
        }
        colour[i] = lens_clean(c);
        radius[i] = lens_radius((vec2(p) + 0.5) / lens_size.xy, texelFetch(scene_distance, p, 0).r);
        nearest = min(nearest, radius[i]);
    }
    vec3 sum = vec3(0.0);
    float weights = 0.0;
    for (int i = 0; i < 4; ++i) {
        float w = 1.0 / (1.0 + abs(radius[i] - nearest));
        sum += colour[i] * w;
        weights += w;
    }
    out_color = vec4(sum / weights, nearest);
}
