#version 450
#extension GL_GOOGLE_include_directive : require
// Coronas once more, into the bloom's first level (linear light): a lamp is much brighter than
// the white its sprite can show, so its bloom counts it several times.

#include "common.glsl"

layout(location = 0) in vec3 in_uv;
layout(location = 1) flat in float in_strength;
layout(location = 2) flat in vec3 in_tint;

layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2DArray coronas; // display space

void main() {
    vec4 t = texture(coronas, in_uv);
    if (t.a < 0.01) {
        discard;
    }
    out_color = vec4(srgb_to_linear(t.rgb * in_tint * (t.a * in_strength)) * 4.0, 0.0);
}
