#version 450
#extension GL_GOOGLE_include_directive : require
// Lens flares: starburst streaks along the aperture's blades, ghosts mirrored through the middle and
// the wide blue streak of an anamorphic lens. From lens_bright.frag, exposed.

#include "lens_common.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D bright;

#define TAPS 16

vec3 light(vec2 uv) {
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return vec3(0.0);
    return textureLod(bright, uv, 0.0).rgb;
}

vec3 streak(vec2 along) { // `along`: the whole length, in uv
    vec3 sum = vec3(0.0);
    for (int i = 1; i <= TAPS; ++i) {
        float t = float(i) / float(TAPS);
        float fall = (1.0 - t * 0.9) * (1.0 - t * 0.9);
        sum += light(in_uv + along * (t * sqrt(t))) * fall;
    }
    return sum * (2.0 / float(TAPS));
}

void main() {
    float aspect = lens_size.x / lens_size.y;
    int blades = int(lens_aperture.x + 0.5);
    int spikes = blades >= 5 ? (blades % 2 == 0 ? blades : blades * 2) : 6;
    float start = lens_aperture.y + (blades >= 5 ? 3.14159265 / float(blades) : 0.0);
    float strength = blades >= 5 ? 0.35 : 0.15;
    vec3 sum = vec3(0.0);
    for (int i = 0; i < spikes; ++i) {
        float angle = start + 6.28318530718 * float(i) / float(spikes);
        sum += streak(vec2(cos(angle) / aspect, sin(angle)) * 0.1) * strength;
    }
    if (lens_aperture.z > 1.05) {
        float amount = clamp(lens_aperture.z - 1.0, 0.0, 1.0);
        sum += (streak(vec2(0.45, 0.0)) + streak(vec2(-0.45, 0.0))) * vec3(0.25, 0.45, 1.0) * amount;
    }
    const float scales[4] = float[](0.35, 0.75, 1.25, 1.7);
    const vec3 tints[4] = vec3[](vec3(1.0, 0.75, 0.5), vec3(0.5, 0.8, 1.0), vec3(0.7, 1.0, 0.7),
                                 vec3(0.9, 0.6, 1.0));
    vec2 mirrored = 1.0 - in_uv;
    vec2 to_middle = 0.5 - mirrored;
    float fade = 1.0 - smoothstep(0.2, 0.7, length((in_uv - 0.5) * vec2(aspect, 1.0)) / aspect);
    vec2 spread = vec2(0.008 / aspect, 0.008);
    for (int i = 0; i < 4; ++i) {
        vec2 at = mirrored + to_middle * scales[i];
        vec3 ghost = light(at) + light(at + spread) + light(at - spread) +
                     light(at + vec2(spread.x, -spread.y)) + light(at + vec2(-spread.x, spread.y));
        sum += ghost * tints[i] * (0.015 * fade);
    }
    out_color = vec4(sum * lens_extra.y, 1.0);
}
