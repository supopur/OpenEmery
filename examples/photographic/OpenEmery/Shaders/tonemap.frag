#version 450
#extension GL_GOOGLE_include_directive : require
// Example of a mod's tone mapping: exposure, an ACES-like filmic curve (the Narkowicz fit), a
// slight desaturation and a depth-dependent warm-to-cool tint, then sRGB. It keeps the engine's
// switches: heat haze, fog light, bloom, the dark values of the original's time-of-day light
// (tonemap_params.y >= 2) and the photographic style (bloom_params.z).
//
// It is not the engine's curve. Build it with
//   python3 -I tools/compile_mod_shaders.py examples/photographic

#include "common.glsl"
#include "look.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D hdr_frame;
layout(set = 2, binding = 1) uniform sampler2D haze_offsets; // particles.frag: heat haze, in pixels
layout(set = 2, binding = 2) uniform sampler2D bloom_frame;  // bloom_*.frag, already exposed
layout(set = 2, binding = 3) uniform sampler2D fog_frame;    // fog_light.frag, linear light

layout(set = 2, binding = 4) uniform sampler2D scene_distance;
layout(set = 2, binding = 5) uniform sampler2D lut_from; // look.glsl: lookup table strips, linear data
layout(set = 2, binding = 6) uniform sampler2D lut_to;

layout(set = 3, binding = 0) uniform Tonemap {
    // x: exposure; y: bit 0 haze offsets are to be applied, bit 1 keep the dark values (the
    // original's time-of-day light); zw: 1 / frame size
    vec4 tonemap_params;
    vec4 bloom_params; // x: what the bloom is multiplied by, 0: none; y: fog, z: photographic, w: focal pixels
    vec4 look[LOOK_VECTORS]; // look.glsl; read only while y has bit 2
    vec4 detail; // x: pixels that count as one for grain and sharpening
};

// A mod-owned rendering curve. Keep the engine bindings and replace the math freely.
vec3 film(vec3 hdr) {
    vec3 x = max(hdr, vec3(0.0));
    vec3 mapped = (x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14);
    float y = dot(mapped, vec3(0.2126, 0.7152, 0.0722));
    float keep = bloom_params.z > 0.5 ? 0.94 : 0.98; // colour kept
    mapped = clamp(mix(vec3(y), mapped, keep), 0.0, 1.0);
    // The curve's toe would crush the original's night, whose values are very small.
    if (mod(tonemap_params.y, 4.0) >= 2.0) {
        mapped = mix(x, mapped, smoothstep(0.0, 0.25, dot(x, vec3(0.2126, 0.7152, 0.0722))));
    }
    return mapped;
}

void main() {
    vec2 uv = in_uv;
    if (mod(tonemap_params.y, 2.0) >= 1.0) {
        uv += texture(haze_offsets, in_uv).rg * tonemap_params.zw;
    }
    vec3 radiance = texture(hdr_frame, uv).rgb;
    if (bloom_params.y > 0.0) radiance += texture(fog_frame, in_uv).rgb;
    radiance *= tonemap_params.x;
    if (bloom_params.x > 0.0) radiance += texture(bloom_frame, in_uv).rgb * bloom_params.x;
    float depth = texture(scene_distance, in_uv).r;
    vec3 tint = mix(vec3(1.025, 1.0, 0.97), vec3(0.97, 1.0, 1.02), smoothstep(800.0, 4000.0, depth));
    vec3 exposed = radiance * tint;
    bool looked = tonemap_params.y >= 4.0; // the look files' haze, clouds and grading (look.glsl)
    if (looked) {
        float glows = smoothstep(0.6, 1.4, max(exposed.r, max(exposed.g, exposed.b)));
        exposed = look_atmosphere(look, exposed, uv, depth, tonemap_params.x, glows);
    }
    vec3 encoded = linear_to_srgb(film(exposed));
    if (looked) encoded = look_grade(look, lut_from, lut_to, encoded, in_uv);
    out_color = vec4(encoded, 1.0);
}
