#version 450
#extension GL_GOOGLE_include_directive : require
// Lens: distortion and colour fringes on the finished picture, scaled so that no edge is empty, and
// focus peaking.

#include "lens_common.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D picture; // display values
layout(set = 2, binding = 1) uniform sampler2D scene_distance;

float luma(vec2 uv) {
    return dot(textureLod(picture, uv, 0.0).rgb, vec3(0.2126, 0.7152, 0.0722));
}

void main() {
    float fringe = 0.006 * lens_optics.x;
    float bend = 0.15 * lens_optics.y; // above 0: barrel
    float scale = 1.0 / ((1.0 + max(bend, 0.0)) * (1.0 + fringe));
    vec2 wide = vec2(lens_size.x / lens_size.y, 1.0);
    vec2 from_middle = in_uv - 0.5;
    vec2 q = from_middle * wide / (0.5 * length(wide)); // 1 long in the corners
    vec2 at = from_middle * ((1.0 + bend * dot(q, q)) * scale);
    vec2 uv = 0.5 + at;
    vec3 colour = textureLod(picture, uv, 0.0).rgb;
    if (fringe > 0.0) {
        colour.r = textureLod(picture, 0.5 + at * (1.0 + fringe), 0.0).r;
        colour.b = textureLod(picture, 0.5 + at * (1.0 - fringe), 0.0).b;
    }
    if (lens_extra.w > 0.5) {
        float radius = lens_radius(uv, textureLod(scene_distance, uv, 0.0).r);
        if (abs(radius) < 1.0) {
            vec2 px = 1.0 / lens_size.xy;
            float edge = abs(luma(uv + vec2(px.x, 0.0)) - luma(uv - vec2(px.x, 0.0))) +
                         abs(luma(uv + vec2(0.0, px.y)) - luma(uv - vec2(0.0, px.y)));
            colour = mix(colour, vec3(1.0, 0.1, 0.45), smoothstep(0.08, 0.2, edge));
        }
    }
    out_color = vec4(colour, 1.0);
}
