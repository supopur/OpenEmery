#version 450
#extension GL_GOOGLE_include_directive : require
// Water surfaces (decision D-030, docs/presentation.md).
//
// The liquid's own texture (the original's, scrolled in two layers as the original
// scrolls it) gives the water's color. On top: waves from a tileable normal map in
// multiple layers that drift with the flow, Fresnel between the water's body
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
    vec4 water_params;   // x: time in seconds; y: quality (1 low, 2 high); z: terrain bound; w: ripple grid active
    vec4 water_terrain;  // xy: world XY of height sample (0, 0); z: 1 / sample spacing
    vec4 water_terrain2; // xy: 1 / texture size; z: height scale; w: height offset
    vec4 ripple_grid;    // origin and world-to-tile scale (render::RippleGrid)
    uvec4 ripple_masks[64]; // 16 x 16 tile masks, four per vector for std140
    vec4 ripple_waves[64]; // centre and shape for each set bit
};

// Slope of a compact crest and its trough, with a smaller crest following.
// Zero at both ends. Two polynomial lobes keep even overlapping wakes cheap.
float wave_train(float x) {
    vec2 d = clamp(vec2(x - 1.0, x - 2.8), -1.0, 1.0);
    vec2 e = 1.0 - d * d;
    return dot(d * e * e, vec2(3.5, 1.65));
}

// A moving hull leaves a strip between successive bow positions. Project
// onto the course at emission time. Adjacent strip windows add to one on a
// straight run, while waves from different headings can cross on a turn.
vec4 trail_wave(vec2 d, vec4 c, vec4 s, vec2 chop) {
    float len = length(s.xy);
    vec2 dir = s.xy / len;
    float along = dot(d, dir);
    if (along < -48.0 || along > len + 48.0) return vec4(0);
    float speed = len / max(0.001, s.z - c.w);
    float age = s.z - along / speed;
    float beam = -s.w;
    vec2 side = vec2(-dir.y, dir.x);
    float lateral = dot(d, side);
    float y = abs(lateral);
    if (age <= 0.0 || age >= 4.5 || y > beam + 45.0 + 145.0 * s.z) return vec4(0);
    float window = smoothstep(-48.0, 48.0, along) - smoothstep(-48.0, 48.0, along - len);
    float power = window * smoothstep(25.0, 330.0, speed) * (1.0 - smoothstep(0.6, 4.5, age));
    side *= sign(lateral);

    // Diverging waves. Longer waves run ahead of the shorter trailing
    // crests. Compress the phase toward the inside of the packet.
    float spread = min(130.0, speed * 0.35);
    float front = beam * 0.59 + spread * age;
    // As the packet fans out the crests bend and break into wavelets.
    float curl = sin(11.0 * age + 0.028 * lateral + 0.9 * chop.y);
    float inside = front - y + chop.x * 12.0 + curl * min(6.5, 3.8 * age);
    float u = inside / (38.0 + 15.0 * age);
    float phase = u * (5.0 + 0.85 * max(u, 0.0)) + 0.7;
    float packet = smoothstep(-0.45, 0.05, u) * (1.0 - smoothstep(0.12, 2.85, u))
                 * smoothstep(0.0, 0.18, age) * smoothstep(0.0, beam, y);
    float ridge = cos(phase);
    vec2 slope = -(side + dir * (spread / speed)) * packet * sin(phase) * (1.1 + 0.42 * ridge);

    // Arched transverse waves in the hollow between the arms. The wash
    // broadens aft of the transom and decays faster than the swell.
    float inner = 1.0 - smoothstep(0.3, 0.98, y / front);
    float curve = 2.4 * y / front;
    float cross_phase = 16.0 * age + 1.3 * curve * curve + chop.y * 1.6;
    float cross_wave = inner * smoothstep(0.18, 0.62, age);
    slope -= (dir - side * curve * 0.55) * (sin(cross_phase) * cross_wave * 1.12);
    float wash = (1.0 - smoothstep(0.25, 1.0, y / (beam * 0.62 + age * 29.0)))
               * smoothstep(beam * 2.6, beam * 4.2, speed * age) * exp2(-age * 0.82);
    float breaking = packet * smoothstep(0.54, 1.0, ridge) * exp2(-age)
                   * clamp(0.64 + 0.38 * curl + chop.y, 0.0, 1.0);
    return power * vec4(slope + chop * wash * 2.0, breaking + wash * 1.42,
                        packet * ridge + cross_wave * cos(cross_phase) * 0.95);
}

// Only the tile beneath this fragment is visited. A negative amplitude
// denotes the two diverging bow waves and the broken foam between them.
vec4 local_waves(vec3 at, float noise, vec2 chop, bool high) {
    vec2 tile = (at.xy - ripple_grid.xy) * ripple_grid.zw;
    if (any(lessThan(tile, vec2(0))) || any(greaterThanEqual(tile, vec2(16)))) return vec4(0);
    int index = int(tile.y) * 16 + int(tile.x);
    uint bits = ripple_masks[index >> 2][index & 3];
    vec4 result = vec4(0);
    while (bits != 0u) {
        int i = findLSB(bits) * 2;
        bits &= bits - 1u;
        vec4 c = ripple_waves[i];
        if (abs(c.z - at.z) > 40.0) continue; // a pool at a different elevation
        vec4 s = ripple_waves[i + 1];
        vec2 d = at.xy - c.xy;
        float along = dot(d, s.xy);
        if (s.w < 0.0) {
            if (high) {
                result += trail_wave(d, c, s, chop);
                continue;
            }
            float aft = -along;
            if (aft <= 0.0 || aft >= c.w) continue;
            vec2 side = vec2(-s.y, s.x);
            float across = dot(d, side);
            float distance_in = s.z * 0.5 + 0.32 * aft - abs(across);
            float crest = distance_in / (10.0 + 0.018 * aft) + noise * 0.82;
            float power = -s.w * smoothstep(0.0, s.z, aft) * (1.0 - smoothstep(0.2, 1.0, aft / c.w));
            result.xy += (side * sign(across) + s.xy * 0.32) * (wave_train(crest) * power);
            vec2 arms = max(vec2(0), 1.0 - abs(crest - vec2(1.0, 2.8)));
            float wash = max(0.0, 1.0 - abs(across) / (s.z * 0.55 + aft * 0.06));
            result.z += power * (dot(arms, vec2(0.82, 0.26)) + wash * 0.72);
        } else {
            // A point impact or a capsule following a moored hull's waterline.
            d -= s.xy * clamp(along, -s.z, s.z);
            float r2 = dot(d, d);
            if (r2 >= c.w * c.w) continue;
            float r = sqrt(max(r2, 0.01));
            float x = (c.w - r) / 9.0 + 0.38 * noise;
            float strength = s.w * min(r * 0.12, 1.0);
            if (high) {
                float phase = x * (1.85 + 0.14 * x);
                float envelope = strength * smoothstep(0.0, 0.85, x) * (1.0 - smoothstep(1.0, 7.0, x));
                result.xy -= (d / r) * sin(phase) * envelope * 1.6;
                result.w += cos(phase) * envelope;
                result.z += max(0.0, cos(phase)) * envelope * 0.22;
            } else {
                result.xy += d * (strength * wave_train(x) / r);
                result.z += strength * max(0.0, 1.0 - abs(x - 1.0)) * 0.55;
            }
        }
    }
    return result;
}

// One impact per cell at most. Keep even the outermost crest inside its
// cell so no neighbour searches, noise textures or splash particles are needed.
vec3 rain_waves(vec2 p, float t, float rain) {
    vec2 cell = p / 56.0;
    vec3 h = fract(floor(cell).xyx * vec3(0.1031, 0.11369, 0.13787));
    h += dot(h, h.yzx + 33.33);
    vec3 seed = fract((h.xxy + h.yzz) * h.zyx);
    float clock = t * 1.25 + seed.z;
    float phase = fract(clock);
    float hit = step(fract(seed.z * 13.73 + floor(clock) * 0.61803), rain);
    vec2 d = fract(cell) - (0.32 + seed.xy * 0.36);
    float r = sqrt(max(dot(d, d), 0.00001));
    float x = (phase * 0.32 - r) * 21.0;
    float glint = max(0.0, 1.0 - abs(x - 1.0));
    return vec3(d * (wave_train(x) / max(r, 0.05)), glint) * (hit * (1.0 - phase));
}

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
    float rough = surface_mapped() ? maps.roughness : 0.1;
    float f0 = response_mapped() ? maps.response.a : 0.02;
    vec3 tex = 0.5 * (texture(albedo_map, maps.uv).rgb +
                      texture(albedo_map, in_uv * 1.37 + vec2(0.31, 0.17) + flow2 * t).rgb);
    vec3 body = tex * material_color.rgb;

    // Waves: layers of different size and direction, drifting with the flow and the wind.
    const mat2 turn1 = mat2(0.8, -0.6, 0.6, 0.8);
    const mat2 turn2 = mat2(0.28, 0.96, -0.96, 0.28);
    vec2 pixel = fwidth(p);
    float span = max(pixel.x, pixel.y);
    float resolve = 1.0 - smoothstep(3.0, 12.0, span);
    vec2 swell = wave_slope(p / 1400.0 + (flow1 * 0.6 + vec2(0.009, 0.006)) * t);
    vec2 wind = wave_slope(turn1 * p / 560.0 + (flow2 * 1.2 + vec2(-0.016, 0.012)) * t);
    vec2 slope = swell + 0.7 * wind;
    float broken = 0.0, lift = 0.0;
    vec2 detail = wave_slope(turn2 * p / 190.0 + vec2(0.034, -0.026) * t);
    float crest = texture(wave_map, p / 300.0 + vec2(0.02, 0.013) * t).a;
    if (high) {
        // Short wind waves ride the long swell. Stretch the wave field
        // along the crests and bring its gradients back into world space.
        vec2 uv = turn1 * p * vec2(0.0026, 0.009) + 0.10 * swell;
        vec2 capillary = wave_slope(uv + vec2(0.023, -0.112) * t);
        slope = swell * 1.15 + transpose(turn1) * (wind + capillary * vec2(0.42, 1.2) * resolve)
                + transpose(turn2) * detail * (0.62 * resolve);
        // Two crossing trains with distinct phase speeds. The broad wave
        // map bends their fronts so they form short, uneven streaks.
        vec2 phase = vec2(dot(p, vec2(-0.094, 0.142)), dot(p, vec2(-0.039, 0.224)))
                   - t * vec2(8.95, 10.42) + vec2(crest * 6.0, wind.y * 3.2);
        vec2 ripple = sin(phase) * vec2(0.22, 0.13) * resolve;
        slope += mat2(-0.55, 0.83, -0.17, 0.98) * ripple;
        if (!surface_mapped()) rough = mix(0.24, 0.17, resolve);
    } else {
        slope += 0.45 * detail;
    }
    if (water_params.w > 0.5) {
        vec4 local = local_waves(in_world, crest - 0.5 + detail.y, wind + detail * 0.5, high);
        slope += local.xy * resolve;
        lift = local.w * resolve;
        if (high) {
            // Tear the aerated crests into filaments and bubbles with
            // two scales of advected turbulence in the existing map.
            vec2 churn = (p + wind * 23.0 + detail * 8.0) / 91.0 + vec2(-0.08, 0.06) * t;
            vec4 foam = texture(wave_map, churn);
            float lace = abs(foam.a + detail.x * 0.38 - 0.52);
            broken = local.z * (0.16 + 0.68 * (1.0 - smoothstep(0.01, 0.21, lace))
                               + (foam.r - 0.5) * 0.8);
        } else {
            broken = local.z * clamp(0.27 + crest * 0.72 + detail.x * 1.35, 0.0, 1.0);
        }
    }
    if (ground_params.z > 0.0 && span < 4.0) {
        vec3 drop = rain_waves(p, t, ground_params.z);
        if (high) {
            vec3 small = rain_waves(turn1 * p * 1.53, t * 1.28, ground_params.z);
            drop += vec3(transpose(turn1) * small.xy, small.z) * (0.7 * (1.0 - smoothstep(1.0, 2.6, span)));
        }
        drop *= 1.0 - smoothstep(1.0, 4.0, span);
        slope += drop.xy * 0.85;
        broken += drop.z * 0.17;
    }
    vec3 flat_normal = normalize(in_normal);
    vec3 to_eye = normalize(eye.xyz - in_world);
    if (dot(flat_normal, to_eye) < 0.0) {
        flat_normal = -flat_normal;
    }
    // Waves calm down with distance, where they would only shimmer.
    float calm = 1.0 / (1.0 + distance(eye.xyz, in_world) / 12000.0);
    vec3 waves = normalize(flat_normal + vec3(slope * ((high ? 0.25 : 0.16) * calm), 0.0));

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

    if (high) {
        lift = clamp(lift, -1.6, 1.6);
        // The glancing sides of waves reflect the bright horizon. Shorter
        // optical paths through raised crests scatter light back toward the eye.
        float grazing = 1.0 - clamp(r.z, 0.0, 1.0);
        float horizon = grazing * grazing * (1.0 - ray_mirror);
        vec3 scatter = irradiance * vec3(0.37, 0.73, 0.78);
        rgb += sky * (0.16 * horizon) + scatter * max(lift, 0.0) * 0.12;
        rgb *= 1.0 + min(lift, 0.0) * 0.28;
        alpha = mix(alpha, 1.0, 0.16 * horizon + 0.15 * abs(lift));
    }

    // Foam where the water is very shallow, broken up by the wave crests.
    {
        float band = (1.0 - smoothstep(3.0, 16.0, depth)) * smoothstep(0.0, 2.0, depth);
        float shore = high ? crest + 0.34 * detail.x : crest;
        float foam = band * smoothstep(0.45, 0.75, shore + band * 0.25) * (high ? 0.37 : 0.55);
        foam = max(foam, min(broken, 0.76));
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
    float fog_span = max(fog_range.y - fog_range.x, 1e-3);
    float f = clamp((distance(eye.xyz, in_world) - fog_range.x) / fog_span, 0.0, 1.0);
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
