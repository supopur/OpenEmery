#version 450
#extension GL_GOOGLE_include_directive : require
// Detail polygons (D-031): a grey detail texture multiplied onto the surface under
// it, as the original's "modulate 2x" (twice the texture's color, so mid grey
// changes nothing) or "modulate" (once: white changes nothing, all else darkens),
// faded out by the vertex alpha at the polygon's edges. The
// base is already lit. A surface map adds only the change in sunlight from its normal.
// Blend: destination times (2 x output): src DST_COLOR, dst SRC_COLOR.

#include "common.glsl"

// The start of lighting.glsl's Lighting block (fragment uniform buffer 0): the camera, fog and the sun.
struct Light {
    vec4 position; // for w = 0 (directional) the direction the light travels
    vec4 color;
    vec4 spot;
};
layout(set = 3, binding = 0) uniform Lighting {
    vec4 eye;
    vec4 sky_ambient;
    vec4 ground_ambient;
    vec4 fog_color;
    vec4 fog_range;
    uvec4 light_count;
    Light lights[1];
};

// The sun's shadows, for the relief of a surface map: its change in light must stay out of the shade.
struct Surface {
    vec3 position;
    vec3 normal;
    vec3 albedo;
};
#include "shadows.glsl"

layout(location = 0) in vec3 in_world;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;
layout(location = 3) in vec4 in_color; // linear

layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D albedo_map; // sRGB
layout(set = 2, binding = 4) uniform sampler2D surface_map;
layout(set = 2, binding = 5) uniform sampler2D response_map;
#include "material_maps.glsl"

// The original multiplied in gamma space; in linear terms the factor is (2 t)^2.2 for the gamma-space
// texture value t, about 4.6 times the linear one.
#define MODULATE2X_LINEAR 4.59

void main() {
    // Modulate once in gamma space is the linear texture value itself.
    float strength = material_params.w > 0.5 ? 1.0 : MODULATE2X_LINEAR;
    vec3 factor;
    if (material_mapped()) {
        vec3 n = normalize(in_normal);
        MapSample maps = sample_material(in_uv, in_world, n, eye.xyz);
        factor = min(textureGrad(albedo_map, maps.uv, dFdx(in_uv), dFdy(in_uv)).rgb * strength,
                     vec3(4.0));
        if (map_flags.x > 0.5 && light_count.x > 0u && lights[0].position.w == 0.0) {
            vec3 to_sun = -lights[0].position.xyz;
            float sun_share = sun_shadow(Surface(in_world, n, vec3(0.0)), max(dot(n, to_sun), 0.0));
            float change = dot(maps.normal - n, to_sun) * sun_share;
            vec3 sun = lights[0].color.rgb / (1.0 + lights[0].color.rgb);
            factor *= max(vec3(0.0), 1.0 + change * sun);
            vec3 half_vector = normalize(normalize(eye.xyz - in_world) + to_sun);
            float nh = max(dot(maps.normal, half_vector), 0.0);
            float a = max(maps.roughness * maps.roughness, 0.01);
            float d = nh * nh * (a * a - 1.0) + 1.0;
            vec3 f0 = mix(vec3(maps.response.a), min(factor, vec3(1.0)), maps.response.r);
            factor += sun * f0 * (sun_share * min(a * a / (d * d), 8.0) * (1.0 - maps.roughness));
        }
        factor *= maps.response.g + maps.response.b;
    } else {
        factor = min(texture(albedo_map, in_uv).rgb * strength, vec3(4.0));
    }
    float span = max(fog_range.y - fog_range.x, 1e-3);
    float fog = clamp((distance(eye.xyz, in_world) - fog_range.x) / span, 0.0, 1.0);
    float weight = in_color.a * (1.0 - fog);
    if (weight < 0.004) {
        discard;
    }
    out_color = vec4(mix(vec3(1.0), factor, weight) * 0.5, 1.0);
}
