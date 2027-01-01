#version 450
#extension GL_GOOGLE_include_directive : require
// Lens: camera motion blur, along where each pixel's surface was when the shutter opened.

#include "lens_common.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D picture;
layout(set = 2, binding = 1) uniform sampler2D scene_distance;

#define SAMPLES 24

void main() {
    vec4 centre = textureLod(picture, in_uv, 0.0);
    float dist = textureLod(scene_distance, in_uv, 0.0).r;
    // Reversed depth without a far plane: near / depth along the view; the sky is at infinity.
    float depth = dist >= LENS_SKY ? 0.0 : lens_proj.z / max(lens_view_depth(in_uv, dist), 0.001);
    vec4 before = lens_reproject * vec4(in_uv.x * 2.0 - 1.0, 1.0 - in_uv.y * 2.0, depth, 1.0);
    out_color = centre;
    if (before.w <= 0.000001) return;
    vec2 was = before.xy / before.w * vec2(0.5, -0.5) + 0.5;
    vec2 trail = (was - in_uv) * lens_extra.x;
    float pixels = length(trail * lens_size.xy);
    if (!(pixels >= 0.5)) return;
    float longest = 0.06 * lens_size.y;
    if (pixels > longest) {
        trail *= longest / pixels;
        pixels = longest;
    }
    int count = int(clamp(ceil(pixels * 0.5), 1.0, float(SAMPLES)));
    vec3 sum = centre.rgb;
    for (int i = 0; i < count; ++i) {
        sum += textureLod(picture, in_uv + trail * ((float(i) + 0.5) / float(count)), 0.0).rgb;
    }
    out_color = vec4(sum / float(count + 1), centre.a * (1.0 - smoothstep(2.0, 8.0, pixels)));
}
