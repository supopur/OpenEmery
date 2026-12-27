#version 450
#extension GL_GOOGLE_include_directive : require
// Adds the reflection to the lit scene before tone mapping (docs/presentation.md "Reflections", D-128,
// D-129, D-160). At full size it takes the surface's own normal, reflectance and roughness (so edges stay
// sharp: only the colour comes from the small trace) and weighs the reflection with Fresnel. The pipeline
// blends with the source factor 1 and the destination factor 1 - alpha.
// Ground and water (what faces up) hold their mirrored sky in the lit colour already: here it is only
// taken back where the trace hit something, which is put in its place. Glass and paint get both.
// Pixels that do not reflect, and the sky, are left alone.

#include "ssr_common.glsl"
#include "ssr_normal.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D radiance_map; // the trace or its history, smooth
layout(set = 2, binding = 1) uniform sampler2D reflect_map;
layout(set = 2, binding = 2) uniform sampler2D distance_map;
layout(set = 2, binding = 3) uniform sampler2D sky_map;

#include "ssr_surface.glsl"

void main() {
    ivec2 p = min(ivec2(in_uv * sizes.xy), ivec2(sizes.xy) - 1);
    vec3 normal;
    float f0;
    float roughness;
    float dist;
    if (!surface_at(p, normal, f0, roughness, dist)) {
        discard;
    }
    vec3 view = normalize(ray_of(in_uv));
    vec3 mirrored = reflect(view, normal);
    vec3 behind = mode.w > 0.0 ? sky_mirror(sky_map, mirrored, roughness) * mode.w
                               : sky_gradient(mirrored, sky.rgb, mode.x);
    if (normal.z > 0.7) {
        // Roughness smears an image, mostly along the line of sight: up and down the screen.
        vec2 reach = vec2(0.2 * sizes.y / sizes.x, 1.0) * (0.004 + 0.06 * roughness * roughness);
        vec4 seen = 0.28 * textureLod(radiance_map, in_uv, 0.0);
        for (int i = 0; i < 3; ++i) {
            float at = (float(i) + 0.6) / 2.6;
            vec2 off = reach * vec2(i == 1 ? -at : at, at);
            seen += (0.16 - 0.04 * float(i)) * (textureLod(radiance_map, in_uv + off, 0.0) +
                                                textureLod(radiance_map, in_uv - off, 0.0));
        }
        float share = water_fresnel(f0, roughness, dot(normal, -view)) * sky.w;
        out_color = vec4((seen.rgb - 0.85 * behind * seen.a) * share, 0.0);
        return;
    }
    vec4 seen = textureLod(radiance_map, in_uv, 0.0);
    float weight = reflect_weight(normal, view, f0, roughness);
    out_color = vec4((seen.rgb + behind * (1.0 - seen.a)) * weight, weight);
}
