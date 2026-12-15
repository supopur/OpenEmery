#version 450
#extension GL_GOOGLE_include_directive : require
// Tone mapping: the linear HDR frame to the display. Exposure, then the Khronos
// PBR Neutral curve (keeps the colors of the original art up to about 0.8 and
// rolls off highlights without hue shifts), then sRGB encoding into a UNORM
// target. Post effects go before the curve: the light in fog and the bloom are added here.

#include "common.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D hdr_frame;
layout(set = 2, binding = 1) uniform sampler2D haze_offsets; // particles.frag: heat haze, in pixels
layout(set = 2, binding = 2) uniform sampler2D bloom_frame;  // bloom_*.frag, already exposed
layout(set = 2, binding = 3) uniform sampler2D fog_frame;    // fog_light.frag, linear light

layout(set = 3, binding = 0) uniform Tonemap {
    // x: exposure; y: bit 0 haze offsets are to be applied, bit 1 keep the dark values (the
    // original's time-of-day light); zw: 1 / frame size
    vec4 tonemap_params;
    vec4 bloom_params; // x: what the bloom is multiplied by, 0: none; y: 1 to add the fog's light
};

vec3 pbr_neutral(vec3 color) {
    const float start = 0.8 - 0.04;
    const float desaturation = 0.15;
    float x = min(color.r, min(color.g, color.b));
    float offset = x < 0.08 ? x - 6.25 * x * x : 0.04;
    // The toe would crush the original's night, whose values are very small.
    if (tonemap_params.y < 1.5) {
        color -= offset;
    }
    float peak = max(color.r, max(color.g, color.b));
    if (peak < start) {
        return color;
    }
    const float d = 1.0 - start;
    float new_peak = 1.0 - d * d / (peak + d - start);
    color *= new_peak / peak;
    float g = 1.0 - 1.0 / (desaturation * (peak - new_peak) + 1.0);
    return mix(color, vec3(new_peak), g);
}

void main() {
    vec2 uv = in_uv;
    if (mod(tonemap_params.y, 2.0) >= 1.0) {
        uv += texture(haze_offsets, in_uv).rg * tonemap_params.zw;
    }
    vec3 hdr = texture(hdr_frame, uv).rgb * tonemap_params.x;
    if (bloom_params.y > 0.0) {
        hdr += texture(fog_frame, in_uv).rgb * tonemap_params.x;
    }
    if (bloom_params.x > 0.0) {
        hdr += texture(bloom_frame, in_uv).rgb * bloom_params.x;
    }
    out_color = vec4(linear_to_srgb(pbr_neutral(hdr)), 1.0);
}
