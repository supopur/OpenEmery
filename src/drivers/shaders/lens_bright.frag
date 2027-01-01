#version 450
#extension GL_GOOGLE_include_directive : require
// Lens flares: the bright parts of the picture at a quarter of its size, exposed.

#include "lens_common.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D picture;
layout(set = 2, binding = 1) uniform sampler2D coronas;

vec3 tap(vec2 uv) {
    vec3 c = textureLod(picture, uv, 0.0).rgb;
    if (lens_tilt.w > 0.5) {
        c += textureLod(coronas, uv, 0.0).rgb * (CORONA_GAIN / max(lens_coc.w, 0.0001));
    }
    c = lens_clean(c) * lens_coc.w;
    float lum = dot(c, vec3(0.2126, 0.7152, 0.0722));
    return c * (max(lum - 1.2, 0.0) / max(lum, 0.0001));
}

void main() {
    vec2 px = 1.0 / lens_size.xy;
    vec3 sum = tap(in_uv + vec2(-px.x, -px.y)) + tap(in_uv + vec2(px.x, -px.y)) +
               tap(in_uv + vec2(-px.x, px.y)) + tap(in_uv + vec2(px.x, px.y));
    out_color = vec4(min(sum * 0.25, vec3(32.0)), 1.0);
}
