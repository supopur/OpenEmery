// All lighting lives here: the light list, ambient light, the sky, fog, the one
// function that lights a surface and its glossy variant for water. Features plug in at the marked places: sun
// shadows (shadows.glsl) in light_visibility(), later ambient occlusion in
// ambient_light(), clustered lights by replacing the light loop's source.
//
// Values are linear (not sRGB) and unbounded: the frame is tone-mapped at the end.
// Fragment uniform buffer 0 (SDL_GPU: set 3, binding 0). No block may exceed 4096 bytes
// (docs/presentation.md "Uniform blocks"), so the fire's arrays are in mesh_fragment.glsl.

#define MAX_LIGHTS 16

struct Light {
    vec4 position;  // xyz: position; for w = 0 (directional) the direction the light travels
    vec4 color;     // rgb: color times intensity; a: range (point and spot lights)
    vec4 spot;      // xyz: spot direction; w: cosine of the cone angle (-2 for no cone)
};

// A light with real shadows (render::HeroLightGpu): a searchlight, or a fixed lamp.
struct HeroLight {
    vec4 position;  // w: range
    vec4 color;     // w: the cone's cosine, -2 for a lamp
    vec4 direction; // of a searchlight; w: how much it shows
    vec4 rows[4];   // world to the atlas: u, v, depth, w
};

layout(set = 3, binding = 0) uniform Lighting {
    vec4 eye;            // xyz: camera position
    vec4 sky_ambient;    // rgb: ambient light from above
    vec4 ground_ambient; // rgb: ambient light from below
    vec4 fog_color;      // rgb; w: overcast, 0 clear .. 1 grey (rain), see sky_radiance
    vec4 fog_range;      // x: distance where fog starts, y: where it is complete
    uvec4 light_count;   // x; y: 1 when `daylight` lights the surfaces
    Light lights[MAX_LIGHTS];
    uvec4 char_count;    // x: fire char patches (render::CharSource)
    vec4 fire_params;    // x: vents (render::FireVent); y: time (s)
    vec4 daylight[8];    // rgb: the time-of-day light from away from the sun to towards it
    vec4 view_x;         // the camera's right, up and backward axes (xyz)
    vec4 view_y;
    vec4 view_z;
    uvec4 cluster_grid;   // x, y: tiles; z: tile size (pixels); w: 1 when the light grid is filled
    vec4 cluster_depth;   // x: near, y: scale (cluster_slice); w: 1 at night
    vec4 cluster_forward; // xyz: the camera's forward
    vec4 lamp_map;        // xy: world origin of the lamp map, zw: 1 / its size
    vec4 lamp_params;     // x: how much it shows (0: none), y: size of a texel
    vec4 hero_count;      // x: lights with real shadows
    vec4 ground_grid;     // xy: world origin of the weather grid, zw: 1 / its size (zw 0: no grid)
    vec4 ground_params;   // x: wetness everywhere (< 0: read the grid), y: snow cover everywhere (< 0: the grid), z: rain now
    uvec4 ground_flags;   // x: wet quality 0..2, y: puddles, z: snow on the ground, w: slush
    vec4 ground_water;    // xy: world origin of the water mask, zw: 1 / its size (zw 0: no mask)
    uvec4 reflect_flags;  // x: SsrSurface bits (render/ssr.hpp) that write a reflectance: 1 wet ground,
                          //    2 water, 4 glass, 8 car paint; 0: none (reflections off)
    HeroLight hero[4];
};

struct Surface {
    vec3 position; // world space
    vec3 normal;   // unit length, facing the viewer
    vec3 albedo;   // linear
};

#include "shadows.glsl"

// How much of a reflective material this pixel is (the alpha of an AlphaReflection texture):
// it sends the lamps' light back, whatever way it faces.
float surface_shine = 0.0;

// Weather on this surface, set before it is lit (see "Ground weather" below): the instance's snow
// (below 0: ground, road (-1) or big scenery (-2), which take the weather grid's snow where they stand; 0..1 its
// own snow on the surfaces that face up, a vehicle's roof; 0 none) and how burnt or hot it is
// (such surfaces keep no snow).
float surface_snow = -1.0;
// 0 on alpha-tested surfaces (foliage): they may be wet but hold no puddle.
float surface_puddles = 1.0;
float surface_hot = 0.0;
// How wide the lamps' images in wet ground are here, 0.7..1.3 (ground_weather sets it from the noise).
float surface_streak = 1.0;

// What the reflection pass needs to know about this surface (docs/presentation.md "Reflections"),
// set by evaluate_lighting for wet ground and read by the mesh shaders: the reflectance at normal
// incidence (0: does not reflect), the roughness, and the normal the ground mirrors in (ripples).
float surface_reflectance = 0.0;
float surface_roughness = 1.0;
vec3 surface_mirror = vec3(0.0, 0.0, 1.0);

// How much of light `index` reaches the surface (1 = all): sun shadows for the
// shadowed light; later shadow maps of local lights.
float light_visibility(int index, Surface s, float n_dot_l) {
    return index == int(shadow_params2.w) ? sun_shadow(s, n_dot_l) : 1.0;
}

// Ambient light: a sky/ground hemisphere. Hook for ambient occlusion.
vec3 ambient_light(Surface s) {
    return mix(ground_ambient.rgb, sky_ambient.rgb, s.normal.z * 0.5 + 0.5);
}

// Direction from p towards light l and the light's falloff there (1 for the sun).
float light_incidence(Light l, vec3 p, out vec3 to_light) {
    if (l.position.w == 0.0) {
        to_light = -l.position.xyz;
        return 1.0;
    }
    vec3 d = l.position.xyz - p;
    float dist2 = max(dot(d, d), 1e-4);
    if (dist2 >= l.color.a * l.color.a) {
        to_light = vec3(0.0, 0.0, 1.0);
        return 0.0;
    }
    to_light = d * inversesqrt(dist2);
    // Inverse square, windowed to reach zero at the range.
    float r = dist2 / max(l.color.a * l.color.a, 1e-4);
    float window = clamp(1.0 - r * r, 0.0, 1.0);
    // Inverse square from a source of some size (a tenth of the range): no hot spot
    // where a light nearly touches a surface.
    float attenuation = window * window / (dist2 + 0.01 * l.color.a * l.color.a);
    if (l.spot.w > -1.5) {
        attenuation *= smoothstep(l.spot.w, mix(l.spot.w, 1.0, 0.2), dot(-to_light, l.spot.xyz));
    }
    return attenuation;
}

// The original's time-of-day light: by how much the surface faces the sun (light 0). A surface in
// the sun's shadow reads as one facing away.
vec3 time_of_day_light(Surface s) {
    vec3 to_sun = -lights[0].position.xyz;
    float n_dot_l = dot(s.normal, to_sun);
    float facing = n_dot_l * 0.5 + 0.5;
    if (n_dot_l > 0.0) {
        facing *= light_visibility(0, s, n_dot_l);
    }
    float at = clamp(facing, 0.0, 1.0) * 7.0;
    int i = min(int(at), 6);
    return mix(daylight[i].rgb, daylight[i + 1].rgb, at - float(i));
}

#ifdef LAMP_MAP
// The fixed lamps (street lamps, windows), baked into a map seen from above (render/lamps.hpp).
layout(set = 2, binding = LAMP_MAP) uniform sampler2D lamp_light;
layout(set = 2, binding = LAMP_MAP + 1) uniform sampler2D lamp_toward;
layout(set = 2, binding = LAMP_MAP + 2) uniform sampler2DShadow hero_atlas;

// How much of hero light i reaches a point from which `toward` leads to it: 1 outside its tile.
float hero_visibility(uint i, vec3 p, vec3 normal, vec3 toward) {
    // A step off the surface, so that it does not shadow itself.
    vec4 h = vec4(p + normal * 4.0 + toward * 8.0, 1.0);
    float w = dot(hero[i].rows[3], h);
    if (w <= 0.0) {
        return 1.0;
    }
    vec3 q = vec3(dot(hero[i].rows[0], h), dot(hero[i].rows[1], h), dot(hero[i].rows[2], h)) / w;
    vec2 corner = vec2(float(i & 1u), float(i >> 1u)) * 0.5;
    const float t = 1.0 / 1024.0; // a texel of the atlas
    if (any(lessThan(q.xy, corner + 1.5 * t)) || any(greaterThan(q.xy, corner + 0.5 - 1.5 * t))) {
        return 1.0;
    }
    float v = texture(hero_atlas, vec3(q.xy + vec2(-0.75, -0.75) * t, q.z));
    v += texture(hero_atlas, vec3(q.xy + vec2(0.75, -0.75) * t, q.z));
    v += texture(hero_atlas, vec3(q.xy + vec2(-0.75, 0.75) * t, q.z));
    v += texture(hero_atlas, vec3(q.xy + vec2(0.75, 0.75) * t, q.z));
    return v * 0.25;
}

// What moving things take away of the hero lamps' light, which is in the lamp map whole.
vec3 hero_shadowed(Surface s) {
    vec3 lost = vec3(0.0);
    for (uint i = 0u; i < uint(hero_count.x); ++i) {
        if (hero[i].color.w >= -1.5) {
            continue;
        }
        vec3 to = hero[i].position.xyz - s.position;
        float across2 = dot(to.xy, to.xy);
        float range2 = hero[i].position.w * hero[i].position.w;
        if (across2 >= range2 || to.z <= 0.0) {
            continue;
        }
        // As lamp_bake.frag.
        float q = across2 / range2;
        float window = clamp(1.0 - q * q, 0.0, 1.0);
        vec3 toward = normalize(to);
        float n_dot_l = max(dot(s.normal, toward), 0.0);
        vec3 c = hero[i].color.rgb *
                 (window * window * sqrt(n_dot_l) / (across2 + to.z * to.z + 0.04 * range2));
        if (max(c.r, max(c.g, c.b)) > 0.003) {
            lost += c * hero[i].direction.w * (1.0 - hero_visibility(i, s.position, s.normal, toward));
        }
    }
    return lost;
}

// The searchlights: not in the lamp map, their light is all here.
vec3 search_lighting(Surface s, inout vec3 retro) {
    vec3 light = vec3(0.0);
    for (uint i = 0u; i < uint(hero_count.x); ++i) {
        if (hero[i].color.w < -1.5) {
            continue;
        }
        vec3 to = hero[i].position.xyz - s.position;
        float d2 = dot(to, to);
        float range2 = hero[i].position.w * hero[i].position.w;
        if (d2 >= range2) {
            continue;
        }
        vec3 toward = to * inversesqrt(d2);
        float cone = smoothstep(hero[i].color.w, mix(hero[i].color.w, 1.0, 0.5),
                                dot(-toward, hero[i].direction.xyz));
        float n_dot_l = max(dot(s.normal, toward), 0.0);
        if (cone <= 0.0 || n_dot_l <= 0.0) {
            continue;
        }
        float q = d2 / range2;
        float window = clamp(1.0 - q * q, 0.0, 1.0);
        vec3 c = hero[i].color.rgb * (cone * window * window / (d2 + 1.0)) * hero[i].direction.w *
                 hero_visibility(i, s.position, s.normal, toward);
        retro += min(c * 2.0, vec3(1.0)) * smoothstep(0.0, 0.35, n_dot_l);
        light += c * sqrt(n_dot_l);
    }
    return light;
}

vec3 lamp_lighting(Surface s, inout vec3 retro) {
    if (lamp_params.x <= 0.0) {
        return vec3(0.0);
    }
    // A step out along the normal, so that a wall reads the light in front of it.
    vec2 uv = (s.position.xy + s.normal.xy * lamp_params.y - lamp_map.xy) * lamp_map.zw;
    vec3 light = textureLod(lamp_light, uv, 0.0).rgb;
    vec4 toward = textureLod(lamp_toward, uv, 0.0);
    if (toward.w <= 0.0) {
        return vec3(0.0);
    }
    vec3 to = vec3(toward.xy, toward.z) / toward.w;
    to.z -= s.position.z;
    light *= lamp_params.x * clamp(1.0 + to.z / 64.0, 0.0, 1.0); // dark above the lamps
    to.z = max(to.z, 1.0);
    float n_dot_l = max(dot(s.normal, normalize(to)), 0.0);
    retro += min(light * 2.0, vec3(1.0)) * smoothstep(0.0, 0.35, n_dot_l);
    return max(light * sqrt(n_dot_l) - hero_shadowed(s), vec3(0.0));
}
#endif

// What a reflective material sends back of the lamps' light that reaches it: its own colour,
// with some white so that yellow stripes answer a blue lamp too; much weaker by day.
vec3 shine_back(Surface s, vec3 retro) {
    if (surface_shine <= 0.0) {
        return vec3(0.0);
    }
    retro *= min(1.0, 2.5 / max(max(retro.r, max(retro.g, retro.b)), 1e-4));
    float gain = 3.0 * mix(0.25, 1.0, cluster_depth.w);
    return retro * surface_shine * gain * mix(s.albedo, vec3(1.0), 0.3);
}

#ifdef CLUSTER_STORAGE
#include "cluster_common.glsl"
#include "light_shapes.glsl"

#ifdef LAMP_MAP
// The shadows of vehicles' emergency lamps (render/emergency_shadows.hpp): per vehicle a tile of
// four faces around one point above its lamps, +x, -x, +y, -y, each from 65 degrees below the
// level to 20 above it.
layout(set = 2, binding = LAMP_MAP + 3) uniform sampler2DShadow vehicle_atlas;

// How much of a vehicle's lamps reaches the point: 1 outside what the tile covers.
float vehicle_visibility(vec3 p, vec3 normal, vec4 shadow) {
    const float kNear = 40.0, kFar = 2000.0, kLow = -2.1445069, kHigh = 0.3639702;
    vec3 d = p + normal * 4.0 - shadow.xyz;
    d *= max(1.0 - 8.0 / max(length(d), 1.0), 0.0); // a step towards the light
    vec2 a = abs(d.xy);
    bool along_x = a.x >= a.y;
    float depth = along_x ? a.x : a.y;
    if (depth <= kNear || depth >= kFar) {
        return 1.0;
    }
    int face = along_x ? (d.x > 0.0 ? 0 : 1) : (d.y > 0.0 ? 2 : 3);
    float across = (along_x ? (d.x > 0.0 ? -d.y : d.y) : (d.y > 0.0 ? d.x : -d.x)) / depth;
    float down = (kHigh - d.z / depth) / (kHigh - kLow);
    if (down <= 0.0 || down >= 1.0) {
        return 1.0;
    }
    float z = kFar / (kFar - kNear) * (1.0 - kNear / depth);
    int slot = int(shadow.w) - 1;
    vec2 corner = vec2(float(slot & 7), float(slot >> 3)) * 256.0 +
                  vec2(float(face & 1), float(face >> 1)) * 128.0;
    vec2 at = corner + clamp(vec2(across * 0.5 + 0.5, down) * 128.0, vec2(1.5), vec2(126.5));
    const float t = 1.0 / 2048.0; // a texel of the atlas
    float v = texture(vehicle_atlas, vec3((at + vec2(-0.75, -0.75)) * t, z));
    v += texture(vehicle_atlas, vec3((at + vec2(0.75, -0.75)) * t, z));
    v += texture(vehicle_atlas, vec3((at + vec2(-0.75, 0.75)) * t, z));
    v += texture(vehicle_atlas, vec3((at + vec2(0.75, 0.75)) * t, z));
    return v * 0.25;
}
#endif

layout(std430, set = 2, binding = CLUSTER_STORAGE) readonly buffer LiveLights {
    LiveLight live_lights[];
};
layout(std430, set = 2, binding = CLUSTER_STORAGE + 1) readonly buffer ClusterCounts {
    uint cluster_counts[];
};
layout(std430, set = 2, binding = CLUSTER_STORAGE + 2) readonly buffer ClusterIndices {
    uint cluster_indices[];
};

// The lamps of this pixel's cluster: the light they put on the surface, in `retro` what
// reaches its reflective material (shine_back), and in `streak` their mirror image in a wet
// surface (`wet` 0: dry; `puddle` 0..1 of it is standing water: sharper and stronger).
vec3 cluster_lighting(Surface s, float wet, float puddle, out vec3 retro, out vec3 streak) {
    retro = vec3(0.0);
    streak = vec3(0.0);
    // A wet road mirrors a lamp narrow across the line of sight and long along it. The water
    // stands in patches (puddles), where the image is sharper and stronger.
    vec3 mirrored = vec3(0.0);
    vec2 side = vec2(0.0);
    float across_width = 0.0;
    if (wet > 0.0) {
        vec3 view = normalize(eye.xyz - s.position);
        mirrored = vec3(-view.x, -view.y, view.z);
        side = normalize(vec2(-mirrored.y, mirrored.x) + vec2(0.0, 1e-5));
        across_width = mix(0.11, 0.04, puddle) * surface_streak;
    }
    uvec2 tile = min(uvec2(gl_FragCoord.xy) / cluster_grid.z, cluster_grid.xy - 1u);
    float depth = dot(s.position - eye.xyz, cluster_forward.xyz);
    uint slice = cluster_slice(depth, cluster_depth.x, cluster_depth.y);
    uint c = (slice * cluster_grid.y + tile.y) * cluster_grid.x + tile.x;
    uint count = min(cluster_counts[c], uint(CLUSTER_CAPACITY));
    vec3 diffuse = vec3(0.0);
    for (uint i = 0u; i < count; ++i) {
        LiveLight l = live_lights[cluster_indices[c * uint(CLUSTER_CAPACITY) + i]];
        vec3 d = l.position.xyz - s.position;
        float range2 = l.position.w * l.position.w;
        float dist2 = dot(d, d);
        if (dist2 >= range2) {
            continue;
        }
        vec3 to_light = d * inversesqrt(max(dist2, 1e-4));
        float n_dot_l = dot(s.normal, to_light);
        if (n_dot_l <= 0.0) {
            continue;
        }
        float q = dist2 / range2;
        float window = clamp(1.0 - q * q, 0.0, 1.0);
        float beam = 1.0;
        float lambert = n_dot_l;
        int shape = int(l.color.a) & 7;
        float softening = fract(l.color.a);
        if (l.direction.w > -1.5 || shape != 0) {
            beam = shape == 1   ? wide_gain(-to_light, l.direction.xyz)
                   : shape == 2 ? linear_gain(-to_light, l.direction.xyz)
                                : smoothstep(l.direction.w, mix(l.direction.w, 1.0, 0.75),
                                             dot(-to_light, l.direction.xyz));
            // Lamps sit low and meet the road at a grazing angle, where rough ground answers more
            // than a smooth surface would.
            lambert = sqrt(n_dot_l);
        }
        vec3 light = l.color.rgb * (window * window * beam);
#ifdef LAMP_MAP
        if (l.shadow.w > 0.0 && beam > 0.0) {
            light *= vehicle_visibility(s.position, s.normal, l.shadow);
        }
#endif
        diffuse += light * (lambert / (dist2 + softening * range2));
        if (wet > 0.0 && dot(mirrored.xy, to_light.xy) > 0.0) {
            float across = dot(side, to_light.xy) / across_width;
            float along = (mirrored.z - to_light.z) / 0.3;
            float image = exp(-across * across - along * along);
            // A lamp's beam shapes its image only in part: the glass is seen from off the beam too.
            streak += l.color.rgb * ((1.0 - q) * max(beam, 0.15) * image / (0.1025 * range2));
        }
        // Reflective material looks about as bright anywhere in the lamp's reach.
        retro += light * (smoothstep(0.0, 0.35, n_dot_l) / (0.1025 * range2));
    }
    return diffuse;
}
#endif

// ---- Ground weather (docs/presentation.md "Weather", surfaces) -------------------------------
// Wet ground, puddles, the snow overlay and slush, from the sim's wetness and snow grids (a small
// texture the renderer renews when they change) and the viewer's slush map. Nothing is done while
// no flag is set, so a dry clear day costs a few uniform reads.

// Light from the sky arriving from direction `dir` (unit length, pointing away from
// the surface): a gradient from the horizon (the fog color) to a deeper zenith.
// The hook for a time-of-day sky (the maps' time-gradient textures) later.
vec3 sky_radiance(vec3 dir) {
    float up = clamp(dir.z, 0.0, 1.0);
    // Under rain clouds the sky is grey from horizon to zenith: no blue zenith in the puddles.
    float grey = dot(fog_color.rgb, vec3(0.3, 0.59, 0.11));
    vec3 base = mix(fog_color.rgb, vec3(grey), fog_color.w);
    vec3 horizon = base * 1.2;
    vec3 zenith = base * mix(vec3(0.5, 0.68, 1.0), vec3(0.8), fog_color.w);
    return mix(horizon, zenith, sqrt(up));
}

#ifdef GROUND_MAP
layout(set = 2, binding = GROUND_MAP) uniform sampler2D ground_grid_map; // r: wetness, g: snow cover
layout(set = 2, binding = GROUND_MAP + 1) uniform sampler2D slush_map;   // r: where traffic drove
layout(set = 2, binding = GROUND_MAP + 2) uniform sampler2D water_mask;  // r: 1 on the map's water
// Tiling noise and rain rings made on the CPU (render/weather_textures.hpp); one fetch each replaces
// what used to be five value noises and two procedural ripple layers.
layout(set = 2, binding = GROUND_MAP + 3) uniform sampler2D weather_noise;
layout(set = 2, binding = GROUND_MAP + 4) uniform sampler2D ripple_atlas;
#endif

// The weather noise at a world position (xy; repeats every 2560 units = kWeatherNoisePeriod):
// r patchy drying (~100 units), g puddle shape (233 + 50), b snow edge (40 + 25), a lamp image width.
vec4 weather_noise_at(vec2 p) {
#ifdef GROUND_MAP
    return textureLod(weather_noise, p * (1.0 / 2560.0), 0.0);
#else
    return vec4(0.5);
#endif
}

// Wetness and snow cover under a point (0..1). The water mask is read only where there is some, so
// dry and bare ground is one fetch.
vec2 ground_cover(vec3 p) {
    vec2 cover = vec2(max(ground_params.x, 0.0), max(ground_params.y, 0.0));
#ifdef GROUND_MAP
    vec2 uv = (p.xy - ground_grid.xy) * ground_grid.zw;
    if (ground_grid.z > 0.0 && (ground_params.x < 0.0 || ground_params.y < 0.0)) {
        vec2 g = textureLod(ground_grid_map, uv, 0.0).rg;
        cover = vec2(ground_params.x < 0.0 ? g.x : cover.x, ground_params.y < 0.0 ? g.y : cover.y);
    }
    // Water gets neither: the terrain under a river is seen through the water surface.
    if (ground_water.z > 0.0 && (cover.x > 0.0 || cover.y > 0.0)) {
        float water = textureLod(water_mask, (p.xy - ground_water.xy) * ground_water.zw, 0.0).r;
        cover *= 1.0 - smoothstep(0.15, 0.85, water);
    }
#endif
    return cover;
}

// How much traffic drove over the ground at a point (the viewer's slush map), 0..1.
float ground_slush(vec3 p) {
#ifdef GROUND_MAP
    if (ground_grid.z > 0.0) {
        return smoothstep(0.05, 0.7, textureLod(slush_map, (p.xy - ground_grid.xy) * ground_grid.zw, 0.0).r);
    }
#endif
    return 0.0;
}

// Rain ripples: the slope that rings spreading on standing water add, from the flipbook (16 frames
// of 4 x 4 cells of 40 units, a frame covers 160 units). Two layers of different scale, speed and
// frame so that the repeat does not show; a cell shows its drop while its threshold is below the
// chance rain gives. No tests of hashes, no sin or exp: two fetches.
vec2 ripple_slope(vec2 p, float t, float rain) {
    vec2 slope = vec2(0.0);
#ifdef GROUND_MAP
    float cycles = t * mix(0.4, 1.1, rain);
    float chance = 0.25 + 0.7 * rain;
    for (int layer = 0; layer < 2; ++layer) {
        float period = layer == 0 ? 160.0 : 230.0;
        vec2 w = fract(p / period + (layer == 0 ? vec2(0.0) : vec2(0.37, 0.61)));
        float frame = floor(fract(cycles * (layer == 0 ? 1.0 : 0.83) + (layer == 0 ? 0.0 : 0.31)) * 16.0);
        vec2 cell = vec2(mod(frame, 4.0), floor(frame * 0.25));
        vec4 r = textureLod(ripple_atlas, (cell + w) * 0.25, 0.0);
        slope += (r.rg * 2.0 - 1.0) * smoothstep(r.b, r.b + 0.1, chance);
    }
    slope *= 0.6;
#endif
    return slope;
}

// What weather does to the surface: darkens it and whitens it (in `s.albedo`), and returns how wet it
// is, how much of that is puddle, and the normal wet ground and puddles mirror the sky in.
// Cheap by construction (D-120 cost follow-up): what faces away from the sky leaves at once, bare
// and dry ground after one fetch, and every noise is one fetch of the weather noise.
void ground_weather(inout Surface s, out float wet, out float puddle, out float shine,
                    out vec3 mirror_normal) {
    wet = 0.0;
    puddle = 0.0;
    shine = 0.0;
    mirror_normal = s.normal;
    bool own = surface_snow >= 0.0; // a vehicle, a prop or a person: not the ground
    // Wet lies on what is nearly flat (normal.z over 0.9), snow on what faces up (0.55 on the ground,
    // 0.78 on a vehicle).
    bool wet_on = ground_flags.x != 0u && s.normal.z > 0.9;
    bool snow_on = (own ? surface_snow > 0.0 : ground_flags.z != 0u) && s.normal.z > (own ? 0.78 : 0.55);
    if (!wet_on && !snow_on) {
        return;
    }
    vec2 cover = ground_cover(s.position);
    wet_on = wet_on && cover.x > 0.0;
    snow_on = snow_on && (own ? true : cover.y > 0.0);
    if (!wet_on && !snow_on) {
        return;
    }
    vec4 nz = weather_noise_at(s.position.xy);

    // Snow lies on what faces up (a vehicle: its roof and bonnet only), with a ragged edge.
    float snow = 0.0;
    if (snow_on) {
        float amount = own ? surface_snow : cover.y;
        float facing = own ? smoothstep(0.78, 0.93, s.normal.z) : smoothstep(0.55, 0.85, s.normal.z);
        snow = smoothstep(0.0, 0.25, amount * 1.25 - nz.b * 0.9) * facing;
        snow *= 1.0 - smoothstep(0.0, 0.15, surface_hot); // burnt or burning: it melts
    }

    if (wet_on) {
        // Asphalt and concrete are grey or black: low saturation, low to mid brightness, in the
        // surface's own colour before the weather touches it, with soft edges so that the texture's
        // pixels do not show in the mask. Grass, dirt, sand and everything coloured is not.
        float high = max(s.albedo.r, max(s.albedo.g, s.albedo.b));
        float chroma = high - min(s.albedo.r, min(s.albedo.g, s.albedo.b));
        float luma = dot(s.albedo, vec3(0.2126, 0.7152, 0.0722));
        float grey = (1.0 - smoothstep(0.14, 0.30, chroma / max(high, 0.03))) *
                     (1.0 - smoothstep(0.30, 0.50, luma));

        // Wet: flat surfaces, patchy while it dries, and not under snow.
        float flat_up = smoothstep(0.9, 0.98, s.normal.z);
        float patchy = nz.r;
        wet = smoothstep(0.5 * patchy, 0.5 * patchy + 0.35, cover.x) * flat_up * (1.0 - snow);
        surface_streak = 0.7 + 0.6 * nz.a;
        // Puddles fill the low spots as the ground gets wetter: noise stands for the lows. They lie
        // only on grey or black surfaces (the mask above) of the terrain and roads, and on flat roofs
        // (normal.z over ~0.97, about 14 degrees; scenery, surface_snow below -1.5): never on grass,
        // pitched roofs, foliage (alpha-tested), props, people or vehicles (own).
        float level = clamp((cover.x - 0.45) / 0.55, 0.0, 1.0);
        float flat_roof = surface_snow <= -1.5 ? smoothstep(0.965, 0.985, s.normal.z) : 1.0;
        if (wet > 0.0 && ground_flags.y != 0u && !own && level > 0.0 && surface_puddles > 0.5 &&
            grey * flat_roof > 0.0) {
            float edge = 0.9 - 0.25 * level;
            puddle = smoothstep(edge, edge + 0.08, nz.g) * wet * grey * flat_roof;
            if (puddle > 0.0 && ground_flags.x >= 2u && ground_params.z > 0.02) {
                vec2 slope = ripple_slope(s.position.xy, fire_params.y, ground_params.z);
                mirror_normal = normalize(s.normal - vec3(slope, 0.0) * puddle);
            }
        }
        s.albedo *= 1.0 - 0.3 * wet - 0.25 * puddle;
        // The sky shows in wet grey ground; coloured ground (grass) only darkens, a little shine.
        shine = wet * mix(0.25, 1.0, grey);
    }
    if (snow > 0.0) {
        // Where traffic drove the snow is trodden grey; on a roof or the verge it stays white.
        float slush = own || ground_flags.w == 0u ? 0.0 : ground_slush(s.position);
        vec3 colour = mix(vec3(0.80, 0.82, 0.86), vec3(0.16, 0.16, 0.17), 0.85 * slush);
        s.albedo = mix(s.albedo, colour, snow);
    }
}

// Sky mirrored in wet ground: weak on a wet road (rough), a mirror in a puddle; stronger at grazing
// angles (Fresnel). The lamps' mirror images are the streaks of cluster_lighting. Screen-space
// reflections replace the sky later (docs/graphics-plan.md stage 5).
vec3 wet_gloss(Surface s, float wet, float puddle, vec3 mirror_normal) {
    vec3 v = normalize(eye.xyz - s.position);
    float n_dot_v = clamp(dot(mirror_normal, v), 0.0, 1.0);
    float inv = 1.0 - n_dot_v;
    float inv2 = inv * inv;
    float fresnel = inv2 * inv2 * inv;
    float f = mix(0.02 + 0.3 * fresnel, 0.2 + 0.7 * fresnel, puddle);
    return sky_radiance(reflect(-v, mirror_normal)) * (f * wet);
}

// Light leaving the surface towards the eye.
vec3 evaluate_lighting(Surface s) {
    bool by_time = light_count.y != 0u;
    // Weather: wet ground is darker and glossy, puddles mirror, snow whitens what faces up.
    float wet, puddle;
    vec3 mirror_normal;
    float shine;
    ground_weather(s, wet, puddle, shine, mirror_normal);
    if ((reflect_flags.x & 1u) != 0u && shine > 0.0) {
        // Wet asphalt reflects weakly and roughly, a puddle strongly and sharply; wet grass hardly at
        // all (shine is low there). Dry ground reflects nothing.
        surface_reflectance = shine * mix(0.05, 0.14, puddle);
        surface_roughness = mix(0.55, 0.04, puddle);
        surface_mirror = mirror_normal;
    }
    float streaks = ground_flags.x >= 2u ? wet : 0.0; // the lamps' images in wet ground
    vec3 streak = vec3(0.0);
    vec3 irradiance = by_time ? time_of_day_light(s) : ambient_light(s);
    vec3 retro = vec3(0.0);
#ifdef CLUSTER_STORAGE
    bool clustered = cluster_grid.w != 0u;
    if (clustered) {
        irradiance += cluster_lighting(s, streaks, puddle, retro, streak);
    }
#else
    bool clustered = false;
#endif
#ifdef LAMP_MAP
    irradiance += lamp_lighting(s, retro) + search_lighting(s, retro);
#endif
    for (int i = by_time ? 1 : 0; i < int(light_count.x) && i < MAX_LIGHTS; ++i) {
        if (clustered && lights[i].position.w != 0.0) {
            continue; // fire: in the grid
        }
        vec3 to_light;
        float attenuation = light_incidence(lights[i], s.position, to_light);
        float n_dot_l = dot(s.normal, to_light);
        if (n_dot_l > 0.0) {
            irradiance += lights[i].color.rgb * (n_dot_l * attenuation * light_visibility(i, s, n_dot_l));
        }
    }
    vec3 gloss = shine > 0.0 ? wet_gloss(s, shine, puddle, mirror_normal) : vec3(0.0);
    return s.albedo * irradiance + shine_back(s, retro) + streak * (0.35 * streaks + 0.65 * puddle) + gloss;
}

// GGX normal distribution for a roughness `a` (alpha = roughness squared).
float ggx_distribution(float n_dot_h, float a) {
    float a2 = a * a;
    float d = n_dot_h * n_dot_h * (a2 - 1.0) + 1.0;
    return a2 / (3.14159265 * d * d);
}

// A water surface lit by the light list. `s` is the flat surface (its normal is
// used for shadows and for light scattered inside the water), `waves` the normal
// of the waves (used for reflections). Returns the irradiance that the water's
// body scatters back and, in `specular`, the lights' reflections (GGX with
// Schlick's Fresnel for reflectance `f0` at normal incidence), shadows included.
vec3 evaluate_water_lighting(Surface s, vec3 waves, vec3 to_eye, float roughness, float f0,
                             out vec3 specular) {
    vec3 irradiance = ambient_light(s);
    specular = vec3(0.0);
    float a = roughness * roughness;
    float n_dot_v = max(dot(waves, to_eye), 1e-3);
    for (int i = 0; i < int(light_count.x) && i < MAX_LIGHTS; ++i) {
        vec3 to_light;
        float attenuation = light_incidence(lights[i], s.position, to_light);
        float flat_n_dot_l = dot(s.normal, to_light);
        if (flat_n_dot_l <= 0.0 || attenuation <= 0.0) {
            continue;
        }
        vec3 light = lights[i].color.rgb * (attenuation * light_visibility(i, s, flat_n_dot_l));
        irradiance += light * flat_n_dot_l;
        float n_dot_l = dot(waves, to_light);
        if (n_dot_l > 0.0) {
            vec3 h = normalize(to_light + to_eye);
            float n_dot_h = max(dot(waves, h), 0.0);
            float fresnel = f0 + (1.0 - f0) * pow(1.0 - max(dot(h, to_eye), 0.0), 5.0);
            // Smith-GGX visibility, the separable approximation.
            float k = a * 0.5;
            float vis = 0.25 / ((n_dot_l * (1.0 - k) + k) * (n_dot_v * (1.0 - k) + k));
            specular += light * (ggx_distribution(n_dot_h, a) * vis * fresnel * n_dot_l);
        }
    }
    return irradiance;
}

// Distance fog towards the fog color.
vec3 apply_fog(vec3 color, vec3 position) {
    float span = max(fog_range.y - fog_range.x, 1e-3);
    float f = clamp((distance(eye.xyz, position) - fog_range.x) / span, 0.0, 1.0);
    return mix(color, fog_color.rgb, f);
}
