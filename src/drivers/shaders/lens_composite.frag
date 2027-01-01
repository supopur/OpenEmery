#version 450
#extension GL_GOOGLE_include_directive : require
// Lens: the sharp picture, the two blurred layers and the flares, linear light. Alpha: how sharp a
// pixel is, which tonemap.frag fades its contact shading with.

#include "lens_common.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D picture;
layout(set = 2, binding = 1) uniform sampler2D scene_distance;
layout(set = 2, binding = 2) uniform sampler2D coronas;
layout(set = 2, binding = 3) uniform sampler2D near_frame;
layout(set = 2, binding = 4) uniform sampler2D far_frame;
layout(set = 2, binding = 5) uniform sampler2D flare_frame;

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec3 colour = texelFetch(picture, p, 0).rgb;
    if (lens_tilt.w > 0.5) {
        colour += texelFetch(coronas, p, 0).rgb * (CORONA_GAIN / max(lens_coc.w, 0.0001));
    }
    colour = lens_clean(colour);
    float sharp = 1.0;
    if (lens_optics.z > 0.5) {
        vec2 uv = gl_FragCoord.xy / lens_size.xy;
        float radius = lens_radius(uv, texelFetch(scene_distance, p, 0).r);
        vec2 half_uv = gl_FragCoord.xy * 0.5 / lens_size.zw;
        vec4 far = textureLod(far_frame, half_uv, 0.0);
        if (far.a > 0.001) {
            colour = mix(colour, far.rgb / far.a, smoothstep(0.7, 2.5, radius));
        }
        vec4 near = textureLod(near_frame, half_uv, 0.0);
        float cover = near.a;
        if (near.a > 0.001) {
            cover = max(near.a, smoothstep(0.7, 2.5, -radius));
            colour = mix(colour, near.rgb / near.a, cover);
        }
        sharp = 1.0 - max(smoothstep(1.0, 4.0, abs(radius)), cover);
    }
    if (lens_extra.y > 0.0) {
        colour += textureLod(flare_frame, in_uv, 0.0).rgb / max(lens_coc.w, 0.0001);
    }
    out_color = vec4(colour, sharp);
}
