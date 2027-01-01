// Body of the mesh fragment shaders: a textured surface lit by lighting.glsl.
// mesh.frag is the opaque variant, mesh_alpha.frag defines ALPHA_TEST and
// mesh_overlay.frag defines BLEND (output alpha for blending).

// The lamp map (one array of its two layers), the hero lights' shadow atlas and the vehicles' follow the
// other samplers (0..4), the ground weather's five textures (grid, slush, water, noise, ripples) follow
// them, then the burn damage, the material's surface map and the traced light. The light grid's storage
// buffers follow all of them. These are SDL_GPU's 16 samplers: all in use.
#define LAMP_MAP 5
#define GROUND_MAP 8
#define SKY_MAP 12
layout(set = 2, binding = 13) uniform sampler2D burn_map;
layout(set = 2, binding = 14) uniform sampler2D surface_map;
layout(set = 2, binding = 15) uniform sampler2D traced_light;
#define CLUSTER_STORAGE 16
#include "common.glsl"
#include "ssr_normal.glsl"
#include "lighting.glsl"
#include "photographic.glsl"

layout(location = 0) in vec3 in_world;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;
layout(location = 3) in vec4 in_color; // linear
layout(location = 4) flat in vec4 in_burn; // x: 2 * stage + char 0..1; y: heat of the embers 0..1, or -1 - heat for
                                           // a person (skinned.vert); z: snow (instances.hpp), w: vehicle

layout(location = 0) out vec4 out_color;
// The distance from the eye, for soft particles and projected scorch marks
// (particles.frag). Written by the depth pre-pass and the surfaces it does not cover.
layout(location = 1) out float out_distance;
// What the reflection pass needs (ssr_normal.glsl): the normal, the reflectance at normal incidence
// and the roughness. Written by the shading pass; masked in the pre-pass, overlays and details.
layout(location = 2) out vec4 out_reflect;

// Albedo texture, sampled as sRGB (decoded to linear by the GPU).
layout(set = 2, binding = 0) uniform sampler2D albedo_map;
// What shiny materials reflect (display values). A material with a response map has that here instead:
// its response replaces the legacy shine (slots 1..3 are the shadow maps).
layout(set = 2, binding = 4) uniform sampler2D response_map;

#define MAX_CHAR 32
#define MAX_VENTS 64

// Fragment uniform buffer 3: where the fire shows and leaves soot (`char_count` and
// `fire_params` in lighting.glsl say how much of it is used). Exactly 4096 bytes.
layout(set = 3, binding = 3) uniform FireShapes {
    vec4 char_src[2 * MAX_CHAR];    // per patch: xyz position, w radius; x amount, y heat
    vec4 fire_vents[3 * MAX_VENTS]; // per vent: centre, half width; normal, half height; x glow, y soot
};

#include "material_maps.glsl"

void main() {
    vec3 facing = normalize(in_normal);
    if (dot(facing, eye.xyz - in_world) < 0.0) facing = -facing;
    bool mapped = material_mapped();
    bool own_response = response_mapped() || editor_material();
    MapSample maps = unmapped_material(in_uv, facing);
    vec4 texel;
    if (mapped) {
        maps = sample_material(in_uv, in_world, facing, eye.xyz);
        texel = material_albedo(maps, dFdx(in_uv), dFdy(in_uv));
    } else {
        texel = texture(albedo_map, in_uv);
    }
    // Reflective tape returns lamp light, but gets neither the legacy sphere map nor a glossy coat.
    if (material_params.z > 1.5) {
        retro_mask = texture(surface_map, in_uv).r;
    } else if (material_params.z > 0.5) {
        surface_shine = texel.a;
    }
    vec4 c = texel * material_color * in_color;
#ifdef BLEND
    if (editor_material() && map_look.z > 0.0) {
        // Where the polygon fades out, its high points stay longest: stones reach into the grass.
        float by_height = clamp((in_color.a * 1.15 - (1.0 - maps.height)) / 0.15, 0.0, 1.0);
        c.a *= mix(1.0, by_height / max(in_color.a, 0.01), map_look.z);
        c.a = min(c.a, 1.0);
    }
#endif
#if defined(ALPHA_TEST) || defined(BLEND)
    if (c.a < material_params.x) {
        discard;
    }
#endif
    vec3 n = maps.normal;
    // Fire (docs/presentation.md "Fire"), on instances that are switched on (`burn` above 0; below
    // 0.75: metal, which burns to bare grey and rust instead of black):
    //   - the openings of burning rooms (the frame's fire vents): their glass glows and flickers with
    //     the fire inside, brightest where the glass is dark; flames came out of them, so the facade
    //     above takes a plume-shaped soot stain that widens upwards, and the opening itself goes black;
    //   - soft patches of soot around other places that burnt (the char sources): trees, vehicles.
    vec3 glow = vec3(0.0);
    float stage = floor(0.5 * in_burn.x);
    float local_char = in_burn.x - 2.0 * stage;
    if (local_char > 0.0) {
        float soot = 0.0;
        float irregular = 1.0 + (value_noise3(in_world * 0.015) - 0.5) * 0.45;
        for (uint i = 0u; i < char_count.x && i < uint(MAX_CHAR); ++i) {
            vec4 a = char_src[2u * i];
            vec4 b = char_src[2u * i + 1u];
            vec3 d = in_world - a.xyz;
            d.z *= d.z > 0.0 ? 0.5 : 1.3;
            float w = (1.0 - smoothstep(0.3 * a.w, a.w, length(d) * irregular)) * b.x;
            soot = 1.0 - (1.0 - soot) * (1.0 - w);
        }
        float pane = 0.0;  // how much fire shows through here
        float pane_v = 0.0; // height in that opening, -1 bottom .. 1 top
        uint vents = uint(fire_params.x);
        for (uint i = 0u; i < vents && i < uint(MAX_VENTS); ++i) {
            vec4 a = fire_vents[3u * i];
            vec4 b = fire_vents[3u * i + 1u];
            vec4 g = fire_vents[3u * i + 2u];
            vec3 d = in_world - a.xyz;
            if (abs(dot(d, b.xyz)) > 70.0) {
                continue; // another facade, or the far side of the building
            }
            vec3 t = vec3(-b.y, b.x, 0.0);
            float u = dot(d, t) / max(a.w, 1.0);    // -1 .. 1 across the opening
            float v = d.z / max(b.w, 1.0);          // -1 .. 1 from sill to lintel
            float inside = (1.0 - smoothstep(0.9, 1.08, abs(u))) * (1.0 - smoothstep(0.9, 1.08, abs(v)));
            if (inside * g.x > pane) {
                pane = inside * g.x;
                pane_v = v;
            }
            float above = v - 1.0; // 0 at the lintel, in half heights of the opening
            float spread = 1.0 + 0.3 * max(above, 0.0);
            float across = 1.0 - smoothstep(0.55 * spread, 1.2 * spread, abs(u) * irregular);
            float rise = smoothstep(-0.5, 0.1, above) * (1.0 - smoothstep(1.2, 5.5, above * irregular));
            float streak = 0.8 + 0.2 * value_noise3(vec3(u * 5.0, above * 0.6, float(i) * 7.0));
            float w = max(across * rise * streak, inside * 0.9) * g.y;
            soot = 1.0 - (1.0 - soot) * (1.0 - w);
        }
        float lum = dot(c.rgb, vec3(0.2126, 0.7152, 0.0722));
        soot = smoothstep(0.0, 1.0, soot);
        if (local_char < 0.75) {
            // Metal: the paint burns off to pale grey, rust-brown towards the edge of the burnt part.
            float edge = smoothstep(0.08, 0.35, soot) * (1.0 - smoothstep(0.45, 0.85, soot));
            vec3 bare = mix(vec3(0.34, 0.33, 0.31), vec3(0.16, 0.06, 0.02), edge);
            c.rgb = mix(c.rgb, bare * (0.8 + 0.4 * value_noise3(in_world * 0.05)), smoothstep(0.05, 0.6, soot));
        } else {
            c.rgb = mix(c.rgb, c.rgb * 0.05 + vec3(0.010, 0.009, 0.008), soot);
        }
        if (pane > 0.0) {
            // Fire behind the glass: rolling, brighter under the lintel (the hot layer), most on the
            // dark glass, less on the frames.
            float time = fire_params.y;
            float n1 = value_noise3(vec3((in_world.x + in_world.y) * 0.013, in_world.z * 0.022 - time * 1.7, time * 0.35));
            float n2 = value_noise3(vec3((in_world.x - in_world.y) * 0.031, in_world.z * 0.05 - time * 3.1, time * 0.8));
            float flames = clamp(0.25 + 0.9 * n1 + 0.45 * (n2 - 0.5), 0.0, 1.4);
            float glass = 1.0 - smoothstep(0.035, 0.16, lum);
            float layer = 0.55 + 0.45 * smoothstep(-0.6, 0.9, pane_v);
            vec3 fire = mix(vec3(1.0, 0.13, 0.015), vec3(1.0, 0.42, 0.08), clamp(n1 * 1.3 - 0.15, 0.0, 1.0));
            glow = fire * (2.3 * pane * flames * layer * (0.35 + 0.65 * glass));
            c.rgb *= 1.0 - 0.8 * pane * glass; // the glass shows the fire, not the sky
        }
    }
    // Permanent damage follows the object's UVs even without an active fire or a local soot patch.
    if (stage > 0.0) {
        vec3 damage = max(texture(burn_map, in_uv).rgb, vec3(0.08));
        c.rgb *= mix(vec3(1.0), damage, stage * 0.5);
        surface_shine *= 1.0 - stage * 0.5;
        retro_mask *= 1.0 - stage * 0.5;
    }
    // Weather on the surface (lighting.glsl "Ground weather"): the instance's snow, and fire melts it.
    surface_snow = in_burn.z;
#ifdef ALPHA_TEST
    const bool matte = true;
#elif defined(BLEND)
    const bool matte = false; // x is the cutoff there
#else
    bool matte = material_params.x > 1.0; // tested in the pre-pass, or marked so in the data
#endif
    if (matte) {
        surface_puddles = 0.0; // foliage: wet, but no puddle on a canopy
    }
    // Only what burns now is hot: a cold, charred surface collects snow again.
    surface_hot = in_burn.y < 0.0 ? -1.0 - in_burn.y : in_burn.y;
    // A linked lens shares this instance word with ember heat. Keep the low 0..1 for fire.
    float lens = floor(surface_hot * 0.5);
    surface_hot -= 2.0 * lens;
    // A response map owns the material's response, including on legacy meshes.
    if (own_response) {
        surface_shine = 0.0;
        retro_mask = 0.0;
    }
    if (mapped) {
        material_roughness = maps.roughness;
        material_height = maps.height;
        material_occlusion = maps.response.g;
        if (editor_material()) {
            material_absorbs = map_look.x;
#ifndef ALPHA_TEST
            if (map_look.w > 0.5) { // laid on the ground
                material_holds = 1.0 - 0.5 * map_look.x;
                material_up = facing;
                material_height = clamp(0.5 + maps.height - map_shape.y, 0.0, 1.0); // from the mesh's surface
            }
#endif
        }
        material_sunlit = maps.sunlit;
    }
    Surface s = Surface(in_world, n, c.rgb);
    vec3 rgb = material_params.y > 0.5 ? c.rgb : shadow_debug_view(evaluate_lighting(s), s);
    // A skinned person can be seen in another surface but has no coat of glossy paint.
    float traced_coat = 0.0;
    // How much of the surface is bare: not under snow, not charred.
    float exposed = (1.0 - snow_layer) * (1.0 - clamp(stage * 0.5, 0.0, 1.0));
    if (mapped && material_params.y < 0.5 && light_count.z == 0u) {
        vec3 view = normalize(eye.xyz - in_world);
        float n_dot_v = dot(view, n);
        vec3 f0 = mix(vec3(maps.response.a), c.rgb, maps.response.r);
        // Reflectance rising at grazing angles, less so for rough surfaces; what reflects is not
        // scattered, so the two never add up to more than the light that arrived.
        vec3 f = schlick(f0, max(vec3(1.0 - maps.roughness), f0), n_dot_v);
        // Wet ground already shows the traced scene (evaluate_lighting): once only.
        float mirror = surface_wet_mirror ? 0.0 : ray_mirror * (1.0 - maps.roughness);
        vec3 sharp = mix(sky_radiance(reflect(-view, n), maps.roughness), ray_image, mirror);
        // A rough surface sees a wide part of the world: towards the light it receives.
        vec3 reflected = mix(sharp, surface_irradiance, maps.roughness);
        vec3 spec = reflected * f * material_occlusion;
        if (light_count.x > 0u && lights[0].position.w == 0.0) {
            float glint = sun_glint(n, view, -lights[0].position.xyz, max(maps.roughness, 0.06));
            if (map_coat.z > 0.0) {
                // Metal flakes: small mirrors, each tilted its own way, seen up close.
                vec3 cell = floor(in_world * 2.5);
                vec3 tilt = fract(sin(vec3(dot(cell, vec3(127.1, 311.7, 74.7)), dot(cell, vec3(269.5, 183.3, 246.1)),
                                           dot(cell, vec3(113.5, 271.9, 124.6)))) * 43758.5453) - 0.5;
                float close = 1.0 - smoothstep(400.0, 1600.0, distance(eye.xyz, in_world));
                glint += map_coat.z * close * min(sun_glint(normalize(n + tilt * 0.5), view, -lights[0].position.xyz, 0.18), 6.0);
            }
            spec += lights[0].color.rgb * photo_sun * min(glint, GLINT_LIMIT) * f;
        }
        spec += material_glints * f;
        spec *= 1.0 - material_flooded; // under water: that mirrors, not the stone
        f *= 1.0 - material_flooded;
        vec3 diffuse = rgb * (1.0 - maps.response.r) * (1.0 - f);
        vec3 glowing = (editor_material() ? map_glow.rgb : c.rgb) * maps.response.b;
        vec3 shaded = diffuse + spec;
        if (map_coat.w > 0.0 && light_count.x > 0u && lights[0].position.w == 0.0) {
            // A leaf with the sun behind it.
            float behind = max(-dot(n, -lights[0].position.xyz), 0.0);
            shaded += c.rgb * lights[0].color.rgb * (map_coat.w * 0.5 * behind);
        }
        if (map_coat.x > 0.0) {
            // Clear coat: a smooth layer over it all, in the mesh's own normal.
            float cf = map_coat.x * schlick(0.04, dot(view, facing));
            vec3 above = mix(sky_radiance(reflect(-view, facing), map_coat.y), ray_image, mirror);
            shaded = shaded * (1.0 - cf) + above * cf * material_occlusion;
            if (light_count.x > 0u && lights[0].position.w == 0.0) {
                shaded += lights[0].color.rgb * (photo_sun * cf *
                          min(sun_glint(facing, view, -lights[0].position.xyz, max(map_coat.y, 0.06)), GLINT_LIMIT));
            }
        }
#ifdef BLEND
        // What a pane mirrors does not let the light behind it through.
        if (editor_material() && material_params.w > 0.5) c.a = mix(c.a, 1.0, clamp(photo_luma(f), 0.0, 1.0));
#endif
        rgb = mix(rgb, shaded + glowing, exposed);
        traced_coat = mirror;
    } else if (!mapped && photographic() && material_params.y < 0.5 && in_burn.y >= 0.0) {
        rgb = photo_coat(rgb, s, in_burn.w > 0.5, material_params.w > 0.5, in_burn.x, traced_coat);
    } else if (!mapped && ray_mirror > 0.0 && material_params.y < 0.5 && in_burn.y >= 0.0 && light_count.z == 0u) {
        float upright = 1.0 - smoothstep(0.15, 0.3, abs(n.z));
        float luma = photo_luma(c.rgb);
        bool window = surface_snow <= -2.5 && upright > 0.5 && luma < 0.06;
        bool pane = material_params.w > 0.5 || window;
        float paint = surface_snow >= 0.0 ? max(surface_shine, smoothstep(0.35, 0.9, ground_params.z)) : 0.0;
        traced_coat = ray_mirror * (pane ? 1.0 : paint);
        rgb = mix(rgb, ray_image, schlick(COAT_F0, dot(n, normalize(eye.xyz - in_world))) * traced_coat);
    }
    rgb += glow + c.rgb * (lens / 1024.0);
    // The original's shine (docs/legacy/vehicle-lights.md "Reflective materials"): a picture of
    // highlights, sphere-mapped, added in display values times the mask. It ignores the lights.
    if (!own_response && material_params.z > 0.5 && material_params.z < 1.5) {
        vec3 r = reflect(normalize(in_world - eye.xyz), n);
        vec3 v = vec3(dot(r, view_x.xyz), dot(r, view_y.xyz), dot(r, view_z.xyz));
        float m = 2.0 * sqrt(v.x * v.x + v.y * v.y + (v.z + 1.0) * (v.z + 1.0));
        vec2 at = v.xy / max(m, 1e-4) * vec2(1.0, -1.0) + 0.5;
        vec3 shine = texture(response_map, at).rgb * surface_shine;
        if (photographic()) shine *= 0.24 * (1.0 - traced_coat) * (1.0 - snow_layer);
        rgb = srgb_to_linear(linear_to_srgb(rgb) + shine);
    }
#ifdef BLEND
    out_color = vec4(apply_fog(rgb, in_world), c.a);
#else
    out_color = vec4(apply_fog(rgb, in_world), 1.0);
#endif
    out_distance = distance(eye.xyz, in_world);

    // Reflections (docs/presentation.md "Reflections"). Wet ground and puddles come from the lighting
    // (lighting.glsl, the weather grid's wetness and the puddle mask). Nothing in the data says which
    // materials are glass or paint, so they are guessed: glass is very dark and not facing up (windows,
    // windscreens), paint is any other surface of a vehicle or prop (an instance with its own snow, which
    // people share). Foliage, unlit and burning surfaces do not reflect. People never do (decided
    // 2026-12-17: their dark clothes passed for glass and mirrored); a vehicle's or prop's glass and paint
    // only in heavy rain, when they are wet; buildings' windows always. A mapped material says its own
    // reflectance, under the same switches, and loses it where snow, soot or embers cover it.
    vec3 reflect_normal = n;
    float reflectance = 0.0;
    float roughness = 1.0;
#if !defined(ALPHA_TEST) && !defined(BLEND) && !defined(GROUND)
    const bool person = in_burn.y < 0.0;
    if (material_params.y < 0.5 && reflect_flags.x != 0u && !person && !matte) {
        reflectance = surface_reflectance;
        roughness = surface_roughness;
        if (reflectance > 0.0) {
            reflect_normal = surface_mirror;
        } else if (in_burn.x < 0.05) {
            if (mapped) {
                uint wanted = material_params.w > 0.5 ? 4u : 8u;
                if ((reflect_flags.x & wanted) != 0u && surface_hot <= 0.0) {
                    reflectance = mix(maps.response.a, photo_luma(c.rgb), maps.response.r) * exposed;
                    roughness = maps.roughness;
                }
            } else {
                float paint_luma = photo_luma(c.rgb);
                float glass = (1.0 - smoothstep(0.03, 0.07, paint_luma)) * (1.0 - smoothstep(0.85, 0.95, n.z));
                bool movable = surface_snow >= 0.0; // a vehicle or prop: its own snow
                float heavy_rain = kDry ? 0.0 : smoothstep(0.5, 0.9, ground_params.z);
                if ((reflect_flags.x & 4u) != 0u && glass > 0.5 && (!movable || heavy_rain > 0.0)) {
                    reflectance = 0.06 * (movable ? heavy_rain : 1.0);
                    roughness = 0.04;
                } else if ((reflect_flags.x & 8u) != 0u && movable && heavy_rain > 0.0) {
                    reflectance = 0.05 * heavy_rain;
                    roughness = 0.3;
                }
            }
        }
    }
#elif defined(BLEND) || defined(GROUND)
    // Ground of an editor material covers what is under it, with its puddles (material_pipeline writes this).
    if (material_holds >= 0.0 && reflect_flags.x != 0u && c.a > 0.5 && surface_reflectance > 0.0) {
        reflectance = surface_reflectance * (1.0 - maps.response.r * (1.0 - material_flooded));
        roughness = surface_roughness;
        reflect_normal = surface_mirror;
    }
#endif
    out_reflect = vec4(encode_reflect_normal(reflect_normal), reflectance * (1.0 - traced_coat), roughness);
}
