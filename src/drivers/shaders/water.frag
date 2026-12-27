#version 450
#extension GL_GOOGLE_include_directive : require
// Water surfaces (decision D-030, docs/presentation.md).
//
// The liquid's own texture (the original's, scrolled in two layers as the original
// scrolls it) gives the water's color. On top: waves from a tileable normal map in
// two or three layers that drift with the flow, Fresnel between the water's body
// and the reflected sky, the sun's highlight, and the depth of the water read from
// the terrain's heights: shallow water is clear and shows the ground under it,
// deep water takes the liquid's color, and the edge fades out instead of cutting
// the terrain in a hard line. Light inside the water and the highlight are
// shadowed by the sun shadows.
//
// Output is premultiplied (blend ONE, ONE_MINUS_SRC_ALPHA): the reflection adds
// light whatever the water's transparency.

#include "common.glsl"
layout(set = 2, binding = 6) uniform sampler2D traced_light;
layout(set = 2, binding = 7) uniform sampler2D surface_map;
layout(set = 2, binding = 8) uniform sampler2D response_map;
#define SKY_MAP 9
#define CLUSTER_STORAGE 10
#include "ssr_normal.glsl"
#include "lighting.glsl"

layout(location = 0) in vec3 in_world;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;
layout(location = 3) in vec4 in_color; // linear

layout(location = 0) out vec4 out_color;
// The water is the surface at its pixels: it writes its own distance from the eye (so that a reflection
// starts at the water, not at the bed) and its reflection data (ssr_normal.glsl), replacing what is
// there (the pipeline does not blend these two targets).
layout(location = 1) out float out_distance;
layout(location = 2) out vec4 out_reflect;

layout(set = 2, binding = 0) uniform sampler2D albedo_map;      // the liquid's texture, sRGB
layout(set = 2, binding = 4) uniform sampler2D wave_map;        // rgb: wave normal; a: wave height
layout(set = 2, binding = 5) uniform sampler2D terrain_heights; // render::HeightTexture

#include "material_maps.glsl"

// Fragment uniform buffer 3.
layout(set = 3, binding = 3) uniform Water {
    vec4 water_params;   // x: time in seconds; y: quality (1 low, 2 high); z: 1 if terrain heights are bound
    vec4 water_terrain;  // xy: world XY of height sample (0, 0); z: 1 / sample spacing
    vec4 water_terrain2; // xy: 1 / texture size; z: height scale; w: height offset
};

float terrain_at(vec2 xy) {
    vec2 sample_pos = (xy - water_terrain.xy) * water_terrain.z + 0.5;
    return texture(terrain_heights, sample_pos * water_terrain2.xy).r * water_terrain2.z + water_terrain2.w;
}

// Slope (dz/dx, dz/dy) of the wave map at uv.
vec2 wave_slope(vec2 uv) {
    vec3 n = texture(wave_map, uv).xyz * 2.0 - 1.0;
    return n.xy / max(n.z, 0.25);
}

void main() {
    float t = water_params.x;
    bool high = water_params.y > 1.5;
    vec2 p = in_world.xy;
    vec2 flow1 = material_extra.xy;
    vec2 flow2 = material_extra.zw;

    // The water's color: the liquid texture in two scrolled layers, as the original.
    bool mapped = material_mapped();
    MapSample maps = unmapped_material(in_uv + flow1 * t, normalize(in_normal));
    if (mapped) {
        maps = sample_material(maps.uv, in_world, maps.normal, eye.xyz);
    }
    float rough = surface_mapped() ? maps.roughness : (high ? 0.07 : 0.1);
    float f0 = response_mapped() ? maps.response.a : 0.02;
    vec3 tex = 0.5 * (texture(albedo_map, maps.uv).rgb +
                      texture(albedo_map, in_uv * 1.37 + vec2(0.31, 0.17) + flow2 * t).rgb);
    vec3 body = tex * material_color.rgb;

    // Waves: layers of different size and direction, drifting with the flow and the wind.
    const mat2 turn1 = mat2(0.8, -0.6, 0.6, 0.8);
    const mat2 turn2 = mat2(0.28, 0.96, -0.96, 0.28);
    vec2 slope = wave_slope(p / 1400.0 + (flow1 * 0.6 + vec2(0.009, 0.006)) * t);
    slope += 0.7 * wave_slope(turn1 * p / 560.0 + (flow2 * 1.2 + vec2(-0.016, 0.012)) * t);
    if (high) {
        slope += 0.45 * wave_slope(turn2 * p / 190.0 + vec2(0.034, -0.026) * t);
    }
    vec3 flat_normal = normalize(in_normal);
    vec3 to_eye = normalize(eye.xyz - in_world);
    if (dot(flat_normal, to_eye) < 0.0) {
        flat_normal = -flat_normal;
    }
    // Waves calm down with distance, where they would only shimmer.
    float calm = 1.0 / (1.0 + distance(eye.xyz, in_world) / 12000.0);
    vec3 waves = normalize(flat_normal + vec3(slope * (0.16 * calm), 0.0));

    // A surface map adds its detail on the moving waves; alone it would stand still where nothing flows.
    if (surface_mapped()) {
        waves = normalize(waves + maps.normal - normalize(in_normal));
    }

    // How deep the water is here, and how far light travels through it to the eye.
    float depth = water_params.z > 0.5 ? max(in_world.z - terrain_at(p), 0.0) : 400.0;
    float path = depth / max(dot(flat_normal, to_eye), 0.2);

    // Lighting: what the water's body scatters back, and the lights' highlights.
    vec3 specular;
    Surface s = Surface(in_world, flat_normal, body);
    ray_sample(s, slope * (0.015 * calm));
    vec3 irradiance = evaluate_water_lighting(s, waves, to_eye, rough, f0, specular);

    // Sky occlusion takes from the ambient light, not from the sun.
    irradiance -= (0.35 * (1.0 - ray_visibility(s))) * ambient_light(s);
    irradiance += ray_indirect;

    // Absorption: the channels the liquid's color lacks fade first, then the water
    // turns opaque (suspended matter).
    vec3 hue = body / max(max(body.r, max(body.g, body.b)), 1e-4);
    vec3 transmit = exp(-path * ((1.0 - 0.85 * hue) / 160.0 + 1.0 / 420.0));
    vec3 inscatter = body * irradiance * (1.0 - transmit);
    float body_alpha = 1.0 - dot(transmit, vec3(1.0 / 3.0));

    // Fresnel between the water's body and the reflected sky.
    float n_dot_v = max(dot(waves, to_eye), 0.0);
    float fresnel = schlick(f0, n_dot_v);
    vec3 r = reflect(-to_eye, waves);
    r.z = abs(r.z);
    vec3 sky = mix(sky_radiance(r, rough), ray_image, ray_mirror);

    vec3 rgb = (1.0 - fresnel) * inscatter + fresnel * sky + min(specular, vec3(60.0));
    float alpha = (1.0 - fresnel) * body_alpha + fresnel;

    // Foam where the water is very shallow, broken up by the wave crests.
    if (high) {
        float crest = texture(wave_map, p / 300.0 + vec2(0.02, 0.013) * t).a;
        float band = smoothstep(16.0, 3.0, depth) * smoothstep(0.0, 2.0, depth);
        float foam = band * smoothstep(0.45, 0.75, crest + band * 0.25) * 0.55;
        rgb = mix(rgb, irradiance * 0.8, foam);
        alpha = mix(alpha, 1.0, foam);
    }

    // The edge: everything fades out over the last units of depth.
    float edge = smoothstep(0.0, 10.0, depth);
    if (mapped) {
        rgb = rgb * maps.response.g + body * maps.response.b;
    }
    rgb *= edge * material_color.a;
    alpha *= edge * material_color.a;

    // Fog, on premultiplied color.
    float span = max(fog_range.y - fog_range.x, 1e-3);
    float f = clamp((distance(eye.xyz, in_world) - fog_range.x) / span, 0.0, 1.0);
    rgb = mix(rgb, fog_color.rgb * alpha, f);
    if (light_count.z != 0u && ray_weight > 0.1) {
        rgb = ray_debug_colour();
        alpha = 1.0;
    }
    out_color = vec4(rgb, alpha);
    out_distance = distance(eye.xyz, in_world);
    float reflectance = (reflect_flags.x & 2u) != 0u ? (response_mapped() ? f0 : 0.05) * edge * material_color.a
                                                     : 0.0;
    out_reflect = vec4(encode_reflect_normal(waves), reflectance * (1.0 - ray_mirror), surface_mapped() ? rough : 0.05);
}
