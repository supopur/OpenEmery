// All lighting lives here: the light list, ambient light, the sky, fog, the one
// function that lights a surface and its glossy variant for water. Features plug in at the marked places: sun
// shadows (shadows.glsl) in light_visibility(), baked sky visibility in
// ray_visibility(), clustered lights by replacing the light loop's source.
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
    vec4 sky_ambient;    // rgb: ambient light from above, w: inverse ray grid spacing
    vec4 ground_ambient; // rgb: ambient light from below
    vec4 fog_color;      // rgb; w: overcast, 0 clear .. 1 grey (rain), see sky_radiance
    vec4 fog_range;      // x: distance where fog starts, y: where it is complete
    uvec4 light_count;   // x; y: 1 when `daylight` lights the surfaces
    Light lights[MAX_LIGHTS];
    uvec4 char_count;    // x: fire char patches (render::CharSource)
    vec4 fire_params;    // x: vents (render::FireVent); y: time (s); z: water_z_min; w: water_z_span
    vec4 daylight[8];    // rgb: the time-of-day light from away from the sun to towards it
    vec4 view_x;         // the camera's right, up and backward axes (xyz)
    vec4 view_y;
    vec4 view_z;
    uvec4 cluster_grid;   // x: shape of the ground grid; w: 1 when the light grid is filled
    vec4 cluster_depth;   // w: 1 at night
    vec4 cluster_forward; // xyz: the camera's forward
    vec4 lamp_map;        // xy: world origin of the lamp map, zw: 1 / its size
    vec4 lamp_params;     // x: how much it shows (0: none), y: size of a texel
    vec4 hero_count;      // x: lights with real shadows; y: brightness of the sky map (0: none)
    vec4 ground_grid;     // xy: world origin of the weather grid, zw: 1 / its size (zw 0: no grid)
    vec4 ground_params;   // x: wetness everywhere (< 0: read the grid), y: snow cover everywhere (< 0: the grid), z: rain now
    uvec4 ground_flags;   // x: wet quality 0..2, y: 1 puddles, 2 detailed rain, z: snow on the ground, w: slush
    vec4 ground_water;    // xy: world origin of the water mask, zw: 1 / its size (zw 0: no mask)
    uvec4 reflect_flags;  // x: SsrSurface bits (render/ssr.hpp) that write a reflectance: 1 wet ground,
                          //    2 water, 4 glass, 8 car paint; y: ray grid side (0 off), zw: origin bits
    HeroLight hero[4];
    vec4 ray_projection[4]; // rows of the captured view-projection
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
// Separate reflective tape. Its return peaks toward the source, independently of mirror direction.
float retro_mask = 0.0;
vec3 retro_view = vec3(0.0);

float tape_return(vec3 toward, float incidence) {
    // 1 - cos(observation angle). A tight central lobe and a softer shoulder for a camera
    // slightly above a pair of headlights. Fade out at grazing incidence and well off axis.
    float offset = max(1.0 - dot(toward, retro_view), 0.0);
    vec2 lobe = 1.0 / (1.0 + vec2(240.0, 20.0) * offset);
    float gain = dot(lobe * lobe, vec2(0.9, 0.1));
    return gain * smoothstep(0.0, 0.6, incidence) * (1.0 - smoothstep(0.08, 0.25, offset));
}

// Weather on this surface, set before it is lit (see "Ground weather" below): the instance's snow
// (below 0: ground, road (-1) or big scenery (-2), which take the weather grid's snow where they stand; 0..1 its
// own snow on the surfaces that face up, a vehicle's roof; 0 none) and how burnt or hot it is
// (such surfaces keep no snow).
float surface_snow = -1.0;
// 0 on alpha-tested surfaces (foliage): they may be wet but hold no puddle.
float surface_puddles = 1.0;
float material_height = 0.5;
float material_roughness = -1.0; // below 0: not mapped
// The material's ambient occlusion: takes from the ambient light only, never from the sun or the lamps.
float material_occlusion = 1.0;
// How much of the water a material takes up: rain darkens soil and brick, not tiles and metal.
float material_absorbs = 0.5;
// How much of the sun its relief lets through (material_maps.glsl).
float material_sunlit = 1.0;
// Editor materials on the ground: how well they hold puddles (below 0: not one of them, the colour and the
// roughness say it), the mesh's own normal, which standing water takes, and how much of it lies here.
float material_holds = -1.0;
vec3 material_up = vec3(0.0, 0.0, 1.0);
float material_flooded = 0.0;
// The highlights of the lamps on a mapped material, without its reflectance (mesh_fragment.glsl adds it).
vec3 material_glints = vec3(0.0);

// The GGX highlight, D * V * n.l, times pi: the engine's lights are not divided by pi for diffuse
// surfaces (albedo * irradiance), so the highlight must not be either.
float ggx_glint(vec3 n, vec3 v, vec3 l, float roughness) {
    // GGX distribution and height-correlated Smith visibility.
    float nl = max(dot(n, l), 0.0);
    float nv = max(dot(n, v), 0.001);
    vec3 h = (l + v) * inversesqrt(max(dot(l + v, l + v), 0.0001));
    float nh = clamp(dot(n, h), 0.0, 1.0);
    float a = roughness * roughness;
    float a2 = a * a;
    float d = nh * nh * (a2 - 1.0) + 1.0;
    float vis = nl * sqrt(nv * nv * (1.0 - a2) + a2) +
                nv * sqrt(nl * nl * (1.0 - a2) + a2);
    return nl * a2 / max(2.0 * d * d * vis, 0.00001);
}

// A lamp's highlight on a mapped material. Lamps are points here: a floor on the roughness keeps a
// polished surface from showing them as single pixels.
void add_glint(Surface s, vec3 to_light, vec3 light) {
#if !defined(OE_PLAIN) || defined(OE_MATERIALS)
    if (material_roughness >= 0.0) {
        float rough = max(material_roughness, 0.12);
        material_glints += light * min(ggx_glint(s.normal, normalize(eye.xyz - s.position), to_light, rough), 12.0);
    }
#endif
}
// Set by evaluate_lighting for the mesh shaders: the irradiance that lit the surface, and whether wet
// ground already reflects the scene here (a material's own reflection must not repeat it).
vec3 surface_irradiance = vec3(0.0);
bool surface_wet_mirror = false;
// The dry ground's brightness (set by ground_weather), for wet_reflectance.
float surface_grain = 0.1;
float surface_hot = 0.0;
float snow_layer = 0.0;
float photo_sun = 0.0;
// OE_PLAIN (tools/compile_shaders.py) builds the variants used while nothing needs ray tracing or
// material maps: those paths are compiled out, a uniform branch is not enough. With OE_PHOTO it is the
// photographic style, without it the classic one.
#if defined(OE_PHOTO)
bool photographic() { return true; }
#elif defined(OE_PLAIN)
bool photographic() { return false; }
#else
bool photographic() { return fog_range.z > 0.5; }
#endif
// OE_DRY builds the variant of the plain one for frames without rain, wet ground and snow (also none on a
// vehicle or a person): the weather on surfaces is compiled out.
#ifdef OE_DRY
const bool kDry = true;
#else
const bool kDry = false;
#endif
// How wide the lamps' images in wet ground are here, 0.7..1.3 (ground_weather sets it from the noise).
float surface_streak = 1.0;
// How far the rings on the water tilt what it mirrors (xy of the normal), 0: still.
vec2 surface_ripple = vec2(0.0);

// What the reflection pass needs to know about this surface (docs/presentation.md "Reflections"),
// set by evaluate_lighting for wet ground and read by the mesh shaders: the reflectance at normal
// incidence (0: does not reflect), the roughness, and the normal the ground mirrors in (ripples).
float surface_reflectance = 0.0;
float surface_roughness = 1.0;
vec3 surface_mirror = vec3(0.0, 0.0, 1.0);

// How much of light `index` reaches the surface (1 = all): sun shadows for the
// shadowed light; later shadow maps of local lights.
float traced_shadow = 0.0;
float light_visibility(int index, Surface s, float n_dot_l) {
    float visibility = index == int(shadow_params2.w) ? sun_shadow(s, n_dot_l) : 1.0;
    return index == 0 ? min(visibility, 1.0 - traced_shadow) * material_sunlit : visibility;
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
    if (photographic()) {
        // Separate diffuse skylight from the sun, so a partially shadowed
        // fragment blends in irradiance rather than sliding along the palette.
        photo_sun = n_dot_l > 0.0 ? light_visibility(0, s, n_dot_l) : 0.0;
        float day = smoothstep(0.08, 0.65, daylight[7].g);
        vec3 cool = mix(vec3(1.0), vec3(0.95, 0.99, 1.07), day);
        vec3 warm = mix(vec3(1.0), vec3(1.055, 1.01, 0.935), day);
        vec3 sky = mix(daylight[1].rgb, daylight[3].rgb, 0.45 + 0.35 * s.normal.z) * cool;
        // Preserve the mod's night palette with a little diffuse sky fill on
        // upward-facing surfaces. No light is added to a completely black sky.
        sky *= mix(1.48, 1.08, day);
        sky += (1.0 - day) * min(daylight[7].rgb, vec3(0.045, 0.057, 0.080)) *
               (0.32 + 0.20 * s.normal.z);
        vec3 direct = max(daylight[7].rgb - daylight[2].rgb, vec3(0.0));
        return sky + direct * warm * (photo_sun * max(n_dot_l, 0.0));
    }
    float facing = n_dot_l * 0.5 + 0.5;
    if (n_dot_l > 0.0) {
        photo_sun = light_visibility(0, s, n_dot_l);
        facing *= photo_sun;
    }
    float at = clamp(facing, 0.0, 1.0) * 7.0;
    int i = min(int(at), 6);
    return mix(daylight[i].rgb, daylight[i + 1].rgb, at - float(i));
}

#ifdef LAMP_MAP
// The fixed lamps (street lamps, windows), baked into a map seen from above (render/lamps.hpp).
// Layer 0: the lamps' light, layer 1: towards them (gpu_lamps.cpp).
layout(set = 2, binding = LAMP_MAP) uniform sampler2DArray lamp_maps;
layout(set = 2, binding = LAMP_MAP + 1) uniform sampler2DShadow hero_atlas;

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

// The hero lights, in one loop because every pixel runs it. The searchlights are not in the lamp map:
// their light is the result. The hero lamps are in it whole: `lost` is what moving things take of it.
vec3 hero_lighting(Surface s, inout vec3 retro, out vec3 lost) {
    vec3 light = vec3(0.0);
    lost = vec3(0.0);
    for (uint i = 0u; i < uint(hero_count.x); ++i) {
        vec4 place = hero[i].position;
        vec3 to = place.xyz - s.position;
        float across2 = dot(to.xy, to.xy);
        float range2 = place.w * place.w;
        if (across2 >= range2) {
            continue; // out of reach of either kind
        }
        float d2 = across2 + to.z * to.z;
        vec3 toward = to * inversesqrt(d2);
        float n_dot_l = dot(s.normal, toward);
        if (n_dot_l <= 0.0) {
            continue;
        }
        vec4 colour = hero[i].color;
        bool lamp = colour.w < -1.5;
        float gain;
        if (lamp) { // as lamp_bake.frag
            float q = across2 / range2;
            float window = clamp(1.0 - q * q, 0.0, 1.0);
            gain = to.z > 0.0 ? window * window / (d2 + 0.04 * range2) : 0.0;
            if (max(colour.r, max(colour.g, colour.b)) * gain * sqrt(n_dot_l) <= 0.003) {
                continue;
            }
        } else {
            float cone = smoothstep(colour.w, mix(colour.w, 1.0, 0.5), dot(-toward, hero[i].direction.xyz));
            float q = d2 / range2;
            float window = clamp(1.0 - q * q, 0.0, 1.0);
            gain = cone * window * window / (d2 + 1.0);
            if (gain <= 0.0) {
                continue;
            }
        }
        vec3 c = colour.rgb * (gain * hero[i].direction.w);
        float visible = hero_visibility(i, s.position, s.normal, toward);
        if (lamp) {
            lost += c * (sqrt(n_dot_l) * (1.0 - visible));
        } else {
            c *= visible;
            if (retro_mask > 0.0) {
                retro += c * tape_return(toward, n_dot_l);
            } else if (surface_shine > 0.0) {
                retro += min(c * 2.0, vec3(1.0)) * smoothstep(0.0, 0.35, n_dot_l);
            }
            light += c * sqrt(n_dot_l);
            add_glint(s, toward, c);
        }
    }
    return light;
}

// `lost`: from hero_lighting.
vec3 lamp_lighting(Surface s, vec3 lost, inout vec3 retro) {
    if (lamp_params.x <= 0.0) {
        return vec3(0.0);
    }
    // A step out along the normal, so that a wall reads the light in front of it.
    vec2 uv = (s.position.xy + s.normal.xy * lamp_params.y - lamp_map.xy) * lamp_map.zw;
    vec3 light = textureLod(lamp_maps, vec3(uv, 0.0), 0.0).rgb;
    vec4 toward = textureLod(lamp_maps, vec3(uv, 1.0), 0.0);
    if (toward.w <= 0.0) {
        return vec3(0.0);
    }
    vec3 to = vec3(toward.xy, toward.z) / toward.w;
    to.z -= s.position.z;
    light *= lamp_params.x * clamp(1.0 + to.z / 64.0, 0.0, 1.0); // dark above the lamps
    to.z = max(to.z, 1.0);
    float n_dot_l = max(dot(s.normal, normalize(to)), 0.0);
    if (retro_mask > 0.0) {
        retro += max(light * sqrt(n_dot_l) - lost, vec3(0.0)) * tape_return(normalize(to), n_dot_l);
    } else if (surface_shine > 0.0) {
        retro += min(light * 2.0, vec3(1.0)) * smoothstep(0.0, 0.35, n_dot_l);
    }
    add_glint(s, normalize(to), light);
    return max(light * sqrt(n_dot_l) - lost, vec3(0.0));
}
#endif

// What a reflective material sends back of the lamps' light that reaches it: its own colour,
// with some white so that yellow stripes answer a blue lamp too; much weaker by day.
vec3 shine_back(Surface s, vec3 retro) {
    if (retro_mask > 0.0) {
        // A soft knee keeps a close lamp from bleaching the colour of the marking.
        float peak = max(retro.r, max(retro.g, retro.b));
        float gain = mix(1.2, 8.0, cluster_depth.w) / (1.0 + 1.5 * peak);
        return retro * (gain * retro_mask * (1.0 - snow_layer)) * mix(s.albedo, vec3(1.0), 0.12);
    }
    if (surface_shine <= 0.0) {
        return vec3(0.0);
    }
    retro *= min(1.0, 2.5 / max(max(retro.r, max(retro.g, retro.b)), 1e-4));
    float gain = 3.0 * mix(0.25, 1.0, cluster_depth.w);
    return retro * surface_shine * gain * mix(s.albedo, vec3(1.0), 0.3);
}

#ifdef CLUSTER_STORAGE
#include "ray_light.glsl"
#include "cluster_common.glsl"
#include "light_shapes.glsl"

#ifdef LAMP_MAP
// The shadows of vehicles' emergency lamps (render/emergency_shadows.hpp): per vehicle a tile of
// four faces around one point above its lamps, +x, -x, +y, -y, each from 65 degrees below the
// level to 20 above it.
layout(set = 2, binding = LAMP_MAP + 2) uniform sampler2DShadow vehicle_atlas;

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

layout(std430, set = 2, binding = CLUSTER_STORAGE + 3) readonly buffer RayOcclusion {
    vec2 ray_cells[];
};

// Bilinear world-space reconstruction. Fade out above the ground so roofs stay bright.
float ray_visibility(Surface s) {
#ifdef OE_PLAIN
    return 1.0;
#else
    int n = int(reflect_flags.y);
    if (n == 0) return 1.0;
    vec2 at = (s.position.xy - uintBitsToFloat(reflect_flags.zw)) * sky_ambient.w;
    if (!all(greaterThanEqual(at, vec2(0))) || !all(lessThan(at, vec2(n - 1)))) return 1.0;
    int i = int(at.y) * n + int(at.x);
    vec2 f = fract(at);
    vec2 sample_z_ao = mix(mix(ray_cells[i], ray_cells[i + 1], f.x),
                           mix(ray_cells[i + n], ray_cells[i + n + 1], f.x), f.y);
    float ground = 1.0 - smoothstep(float(OE_RAY_AO_FADE_LOW), float(OE_RAY_AO_FADE_HIGH),
                                    abs(s.position.z - sample_z_ao.x));
    return 1.0 - float(OE_RAY_AO_STRENGTH) * ground * sample_z_ao.y;
#endif
}

#define QUAD_TEXELS 32 // gpu_lights.cpp kQuadTexels
#define QUAD_GAIN 1.3  // irradiance of a light map's full white
layout(std430, set = 2, binding = CLUSTER_STORAGE + 4) readonly buffer LightmapTexels {
    uint lightmap_texels[];
};

vec3 lightmap_texel(uint layer, ivec2 at) {
    ivec2 c = clamp(at, ivec2(0), ivec2(QUAD_TEXELS - 1));
    return unpackUnorm4x8(lightmap_texels[(layer * uint(QUAD_TEXELS) + uint(c.y)) * uint(QUAD_TEXELS) + uint(c.x)]).rgb;
}

// A radiation quad as a light (render::kQuadShape): what its light map puts on the surface at `s`,
// which counts when it lies under the quad. direction: the two half axes; shadow.x: the layer.
vec3 quad_light(LiveLight l, Surface s) {
    float under = 1.0 - smoothstep(16.0, 64.0, s.position.z - l.position.z);
    vec2 u = l.direction.xy, v = l.direction.zw;
    float det = u.x * v.y - u.y * v.x;
    if (under <= 0.0 || abs(det) < 1.0) {
        return vec3(0.0);
    }
    vec2 d = s.position.xy - l.position.xy;
    vec2 q = vec2(d.x * v.y - d.y * v.x, u.x * d.y - u.y * d.x) / det;
    if (any(greaterThan(abs(q), vec2(1.0)))) {
        return vec3(0.0);
    }
    vec2 at = (q * 0.5 + 0.5) * float(QUAD_TEXELS) - 0.5;
    ivec2 i = ivec2(floor(at));
    vec2 f = at - vec2(i);
    uint layer = uint(l.shadow.x);
    vec3 t = mix(mix(lightmap_texel(layer, i), lightmap_texel(layer, i + ivec2(1, 0)), f.x),
                 mix(lightmap_texel(layer, i + ivec2(0, 1)), lightmap_texel(layer, i + ivec2(1, 1)), f.x), f.y);
    // Walls under the quad are lit too, less than what faces up.
    return t * l.color.rgb * (under * clamp(0.6 + 0.4 * s.normal.z, 0.0, 1.0) * QUAD_GAIN);
}

layout(std430, set = 2, binding = CLUSTER_STORAGE) readonly buffer LiveLights {
    LiveLight live_lights[];
};
layout(std430, set = 2, binding = CLUSTER_STORAGE + 1) readonly buffer ClusterCounts {
    uint cluster_counts[];
};
layout(std430, set = 2, binding = CLUSTER_STORAGE + 2) readonly buffer ClusterIndices {
    uint cluster_indices[];
};

// The lamps of this pixel's cell of the ground grid: the light they put on the surface, in `retro` what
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
        mirrored.xy += surface_ripple * (2.0 * view.z); // a lamp's image breaks up on the rings
        side = normalize(vec2(-mirrored.y, mirrored.x) + vec2(0.0, 1e-5));
        across_width = mix(0.11, 0.04, puddle) * surface_streak;
    }
    uint c = ground_cell(s.position.xy, cluster_grid.x);
    uint count = min(cluster_counts[c], GROUND_CAPACITY);
    vec3 diffuse = vec3(0.0);
    for (uint i = 0u; i < count; ++i) {
        uint index = cluster_indices[c * (GROUND_CAPACITY / 2u) + (i >> 1)] >> ((i & 1u) << 4) & 0xffffu;
        // Most lights of a cluster do not reach the pixel or face away from it: read only where the
        // light is until that is known.
        vec4 place = live_lights[index].position;
        vec3 d = place.xyz - s.position;
        float range2 = place.w * place.w;
        float dist2 = dot(d, d);
        vec4 transfer = vec4(0.0);
#ifdef OE_PLAIN
        if (dist2 >= range2) continue;
#endif
        LiveLight l = live_lights[index];
        if ((int(l.color.a) & 7) == 4) { // a radiation quad
            if (dist2 < range2) {
                vec3 light = quad_light(l, s);
                diffuse += light;
                if (surface_shine > 0.0) {
                    retro += light;
                }
            }
            continue;
        }
        if (ray_weight > 0.0) {
            uint tile_code;
            float fade;
            unpack_ray_link(l.shadow.w, tile_code, fade);
            if (tile_code != 0u) {
                transfer = ray_transfer(int(tile_code) - 1) * (ray_weight * fade);
                // The wall albedo and both path cosines are already in the transfer.
                // Undo the light's range scaling and apply its actual colour and flash level.
                diffuse += transfer.rgb * l.color.rgb * (RAY_RETURN_GAIN / max(0.1025 * range2, 1.0));
            }
        }
        if (dist2 >= range2) continue;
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
                   : shape == 3 ? head_gain(-to_light, l.direction.xyz, l.direction.w)
                                : smoothstep(l.direction.w, mix(l.direction.w, 1.0, 0.75),
                                             dot(-to_light, l.direction.xyz));
            // Lamps sit low and meet the road at a grazing angle, where rough ground answers more
            // than a smooth surface would.
            lambert = sqrt(n_dot_l);
            if (beam <= 0.0 && wet <= 0.0) {
                continue; // outside the beam: only its image in wet ground could show
            }
        }
        vec3 light = l.color.rgb * (window * window * beam);
        float open = 1.0 - transfer.a; // the traced shadow
#ifdef LAMP_MAP
        if (l.shadow.w >= 1.0 && beam > 0.0) {
            light *= min(vehicle_visibility(s.position, s.normal, l.shadow), open);
        } else {
            light *= open;
        }
#else
        light *= open;
#endif
        diffuse += light * (lambert / (dist2 + softening * range2));
        add_glint(s, to_light, light / (dist2 + softening * range2));
        if (wet > 0.0 && dot(mirrored.xy, to_light.xy) > 0.0) {
            float across = dot(side, to_light.xy) / across_width;
            float along = (mirrored.z - to_light.z) / 0.3;
            float image = exp(-across * across - along * along);
            // A lamp's beam shapes its image only in part: the glass is seen from off the beam too.
            streak += l.color.rgb * (open * (1.0 - q) * max(beam, 0.15) * image / (0.1025 * range2));
        }
        // Tape follows the actual attenuated beam. Only legacy shine is uniform across its reach.
        if (retro_mask > 0.0) {
            retro += light * (tape_return(to_light, n_dot_l) / (dist2 + softening * range2));
        } else if (surface_shine > 0.0) {
            retro += light * (smoothstep(0.0, 0.35, n_dot_l) / (0.1025 * range2));
        }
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
// SKY_MAP is the binding of the sky's map (sky_map.frag); a rough surface sees it blurred.
#ifdef SKY_MAP
layout(set = 2, binding = SKY_MAP) uniform sampler2D sky_map;
#endif
vec3 sky_radiance(vec3 dir, float roughness) {
#ifdef SKY_MAP
    if (hero_count.y > 0.0) return sky_mirror(sky_map, dir, roughness) * hero_count.y;
#endif
    return sky_gradient(dir, fog_color.rgb, fog_color.w);
}
vec3 sky_radiance(vec3 dir) {
    return sky_radiance(dir, 0.0);
}

#ifdef GROUND_MAP
layout(set = 2, binding = GROUND_MAP) uniform sampler2D ground_grid_map; // r: wetness, g: snow cover
layout(set = 2, binding = GROUND_MAP + 1) uniform sampler2D slush_map;   // r: where traffic drove
layout(set = 2, binding = GROUND_MAP + 2) uniform sampler2D water_mask;  // r: water, g: water height, b: building shelter
// Tiling noise and rain rings made on the CPU (render/weather_textures.hpp); one fetch each replaces
// what used to be five value noises and two procedural ripple layers.
layout(set = 2, binding = GROUND_MAP + 3) uniform sampler2DArray weather_maps;
// Layer 0: the noise, twice a side; 1: the rings.
vec4 weather_noise_uv(vec2 uv) {
    return textureLod(weather_maps, vec3(uv * 0.5, 0.0), 0.0);
}
#endif

// The weather noise at a world position (xy; repeats every 2560 units = kWeatherNoisePeriod):
// r patchy drying (~100 units), g puddle shape (233 + 50), b snow edge (40 + 25), a lamp image width.
vec4 weather_noise_at(vec2 p) {
#ifdef GROUND_MAP
    return weather_noise_uv(p * (1.0 / 2560.0));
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
    // Water gets neither (terrain under a river is seen through the water, while bridges above it
    // stay exposed); sheltered ground under a building roof gets neither either.
    if (ground_water.z > 0.0 && (cover.x > 0.0 || cover.y > 0.0)) {
        vec3 m = textureLod(water_mask, (p.xy - ground_water.xy) * ground_water.zw, 0.0).rgb;
        float submerged = 1.0;
        if (fire_params.w > 0.0) {
            float water_z = fire_params.z + m.g * fire_params.w;
            submerged = 1.0 - smoothstep(water_z + 15.0, water_z + 45.0, p.z);
        }
        float blocked = smoothstep(0.15, 0.85, m.r) * submerged;
        if (surface_snow > -1.5) {
            blocked = max(blocked, smoothstep(0.35, 0.75, m.b));
        }
        cover *= 1.0 - blocked;
    }
#endif
    return cover;
}

// Compaction under tyres, 0..1.
float ground_slush(vec3 p) {
#ifdef GROUND_MAP
    if (ground_grid.z > 0.0) {
        return textureLod(slush_map, (p.xy - ground_grid.xy) * ground_grid.zw, 0.0).r;
    }
#endif
    return 0.0;
}

// Rain ripples: the slope that rings spreading on standing water add. The texture holds discs of
// 10 to 20 cm (render/weather_textures.hpp), one drop each: how far in (r), which way out (gb) and when in
// the cycle (a). A ring runs from the middle of its disc to the edge with two smaller waves behind it,
// smooth at any frame rate; which discs a drop hits changes every cycle and follows the rain.
// `layers` of different scale and speed, so that the repeat does not show: a fetch and a sine each.
vec2 ripple_slope(vec3 at, float t, float rain, int layers) {
    vec2 slope = vec2(0.0);
#ifdef GROUND_MAP
    // Rings are a pixel or less from about 100 m away: only noise there.
    float seen = 1.0 - smoothstep(2600.0, 6500.0, distance(eye.xyz, at));
    vec2 p = at.xy;
    if (seen <= 0.0) {
        return slope;
    }
    float chance = 0.2 + 0.75 * rain;
    const vec4 kLayer[4] = vec4[](vec4(0.0, 0.0, 1.5, 1.35), vec4(0.37, 0.61, 2.1, 1.1),
                                  vec4(0.71, 0.13, 1.05, 1.8), vec4(0.19, 0.83, 1.3, 1.6)); // offset, scale, speed
    for (int i = 0; i < layers; ++i) {
        vec4 k = kLayer[i];
        vec4 r = textureLod(weather_maps, vec3(p / (160.0 * k.z) + k.xy, 1.0), 0.0);
        float clock = r.a + t * k.w;
        float phase = fract(clock);
        float hit = step(fract(r.a * 7.31 + floor(clock) * 0.61803), chance);
        float behind = phase - (1.0 - r.r); // the ring is here at 0, its waves follow
        slope += (r.gb * 2.0 - 1.0) * (hit * r.r * (1.0 - phase) * sin(clamp(behind * 10.0, 0.0, 3.0) * 3.14159));
    }
    slope *= 0.55 * seen;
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
    float level_z = material_holds >= 0.0 ? material_up.z : s.normal.z; // stones may lean, their ground is flat
    bool wet_on = ground_flags.x != 0u && level_z > 0.9;
    bool snow_on = (own ? surface_snow > 0.0 : ground_flags.z != 0u) && s.normal.z > (own ? 0.78 : 0.55);
    if (!wet_on && !snow_on) {
        // Walls and leaves in the rain, detailed: darker, with darker runs where water comes down.
        if ((ground_flags.y & 2u) != 0u && ground_flags.x != 0u && !own && s.normal.z > -0.2) {
            float soaked = ground_cover(s.position).x;
            if (soaked > 0.0) {
                vec2 along = vec2(dot(s.position.xy, vec2(-s.normal.y, s.normal.x)), s.position.z * 0.09);
                float runs = smoothstep(0.42, 0.72, weather_noise_at(along).a);
                s.albedo *= 1.0 - soaked * (0.10 + 0.09 * runs * (1.0 - clamp(s.normal.z, 0.0, 1.0)));
            }
        }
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
        if (photographic() && !own && material_roughness < 0.0) {
            // Leeward patches vary at two scales. Dark neutral paved areas
            // accumulate later than roofs, sidewalks and vegetation.
            float y = dot(s.albedo, vec3(0.2126, 0.7152, 0.0722));
            float chroma = max(s.albedo.r, max(s.albedo.g, s.albedo.b)) -
                           min(s.albedo.r, min(s.albedo.g, s.albedo.b));
            float road = (1.0 - smoothstep(0.15, 0.30, chroma / max(y, 0.02))) *
                         (1.0 - smoothstep(0.20, 0.40, y));
            if (surface_snow < -1.5) road = 0.0;
            float drift = nz.b * 0.65 + nz.r * 0.35;
            float deposit = amount - road * 0.50 * (1.0 - smoothstep(0.70, 1.0, amount));
            snow = smoothstep(0.0, 0.38, deposit * 1.2 - drift * 0.60) * facing;
        }
        snow *= 1.0 - smoothstep(0.0, 0.15, surface_hot); // burning: it melts
    }

    if (wet_on) {
        bool detailed = (ground_flags.y & 2u) != 0u;
        // Asphalt and concrete are grey or black: low saturation, low to mid brightness, in the
        // surface's own colour before the weather touches it, with soft edges so that the texture's
        // pixels do not show in the mask. Grass, dirt, sand and everything coloured is not.
        float high = max(s.albedo.r, max(s.albedo.g, s.albedo.b));
        float chroma = high - min(s.albedo.r, min(s.albedo.g, s.albedo.b));
        float luma = dot(s.albedo, vec3(0.2126, 0.7152, 0.0722));
        float grey = (1.0 - smoothstep(0.14, 0.30, chroma / max(high, 0.03))) *
                     (1.0 - smoothstep(0.30, 0.50, luma));

        if (material_roughness >= 0.0) grey = 1.0 - material_roughness;
        if (material_holds >= 0.0) grey = material_holds;
        // Wet: flat surfaces, patchy while it dries, and not under snow.
        float flat_up = smoothstep(0.9, 0.98, level_z);
        float patchy = nz.r;
        wet = smoothstep(0.5 * patchy, 0.5 * patchy + 0.35, cover.x) * flat_up * (1.0 - snow);
        surface_streak = 0.7 + 0.6 * nz.a;
        // Puddles fill the low spots as the ground gets wetter: noise stands for the lows. They lie
        // only on grey or black surfaces (the mask above) of the terrain and roads, and on flat roofs
        // (normal.z over ~0.97, about 14 degrees; scenery, surface_snow below -1.5): never on grass,
        // pitched roofs, foliage (alpha-tested), props, people or vehicles (own).
        float level = clamp((cover.x - 0.45) / 0.55, 0.0, 1.0);
        float flat_roof = surface_snow <= -1.5 ? smoothstep(0.965, 0.985, s.normal.z) : 1.0;
        if (wet > 0.0 && (ground_flags.y & 1u) != 0u && !own && level > 0.0 && surface_puddles > 0.5 &&
            grey * flat_roof > 0.0) {
            float edge = 0.9 - 0.25 * level;
            puddle = smoothstep(edge, edge + (detailed ? 0.16 : 0.08), nz.g + 0.5 - material_height) * wet * grey * flat_roof;
            if (material_holds >= 0.0) {
                // The water rises out of the joints: what is under it is seen through a flat surface.
                puddle = min(puddle * 1.5, 1.0);
                material_flooded = puddle;
                s.normal = normalize(mix(s.normal, material_up, puddle));
                mirror_normal = s.normal;
                material_occlusion = mix(material_occlusion, 1.0, 0.7 * puddle);
                material_sunlit = mix(material_sunlit, 1.0, 0.7 * puddle);
            }
        }
        // Rings on standing water; detailed, also faint ones in the film of water on hard ground.
        float film = detailed && !own ? max(puddle, 0.22 * wet * grey) : puddle;
        if (film > 0.02 && ground_flags.x >= 2u && ground_params.z > 0.02) {
            vec2 slope = ripple_slope(s.position, fire_params.y, ground_params.z,
                                      detailed && puddle > 0.0 ? 4 : 2);
            mirror_normal = normalize(s.normal - vec3(slope, 0.0) * film);
            surface_ripple = detailed ? mirror_normal.xy - s.normal.xy : vec2(0.0);
        }
        surface_grain = luma;
        s.albedo *= 1.0 - 0.6 * material_absorbs * wet - (detailed ? 0.4 : 0.25) * puddle;
        // The sky shows in wet grey ground; coloured ground (grass) only darkens, a little shine, and
        // leaves lying flat hardly that: they would look like scraps of glass.
        shine = wet * mix(surface_puddles > 0.5 ? 0.15 : 0.03, 1.0, surface_puddles > 0.5 ? grey : 0.0);
    }
    snow_layer = snow;
    if (snow > 0.0) {
        // Where traffic drove the snow is trodden grey; on a roof or the verge it stays white.
        float slush = own || surface_snow < -1.5 || ground_flags.w == 0u ? 0.0 : ground_slush(s.position);
        // Compressed edges stay pale. The centre shows some of the underlying road.
        float rut = smoothstep(0.06, 0.95, slush);
        vec3 colour = mix(vec3(0.80, 0.82, 0.86), vec3(0.26, 0.28, 0.32), rut);
        snow *= 1.0 - 0.55 * rut * rut;
        if (photographic()) {
            float grain = weather_noise_at(s.position.xy * 5.7).b;
            float detail = dot(s.albedo, vec3(0.2126, 0.7152, 0.0722));
            colour *= 0.67 + 0.16 * nz.r + 0.075 * grain + 0.18 * min(detail, 0.7);
#ifdef ALPHA_TEST
            // Preserve the dark gaps, veins and branch detail in leaf cards.
            float mask = smoothstep(0.09, 0.55, detail);
            colour *= 0.35 + mask * 0.52;
            snow *= 0.32 + 0.48 * mask;
#endif

        }
        s.albedo = mix(s.albedo, colour, snow);
    }
}

float stored(float x) {
    return floor(x * 255.0 + 0.5) / 255.0;
}

// Reflectance and roughness of wet ground. Water mirrors 2 % seen from above and all of it at a grazing
// angle; a puddle has more here, or the usual high camera would hardly show it. The film on a road is
// torn by the stones: a wide, weak shine, strongest where the texture is dark (the pits hold the water).
// Both are rounded as the reflection target stores them: the composite must take back what was added here.
float wet_reflectance(float shine, float puddle, float grain) {
    return stored(shine * mix(0.04 * mix(1.5, 0.5, smoothstep(0.01, 0.16, grain)), 0.11, puddle));
}

// What hardly shines counts as rough: it has no glare at grazing angles either.
float wet_roughness(float shine, float puddle) {
    float rough = material_roughness < 0.0 ? 0.55 : material_roughness;
    return stored(1.0 - shine * (1.0 - mix(rough, min(rough, 0.12), puddle)));
}

// Small waves the wind draws on standing water: the tilt of its normal. No puddle is a flat mirror.
vec2 puddle_waves(vec2 p, float t) {
#ifdef GROUND_MAP
    float seen = 1.0 - smoothstep(1500.0, 5000.0, distance(eye.xyz.xy, p));
    if (seen <= 0.0) return vec2(0.0);
    vec2 a = weather_noise_uv(p / 310.0 + vec2(0.021, 0.013) * t).ba;
    vec2 b = weather_noise_uv(p.yx / 190.0 - vec2(0.017, 0.026) * t).ab;
    return (a + b - 1.0) * (seen * (0.03 + 0.04 * ground_params.z));
#else
    return vec2(0.0);
#endif
}

// Sky mirrored in wet ground. The lamps' mirror images are the streaks of cluster_lighting; what else
// stands around comes from the reflection pass, which takes this sky back where it finds something.
// `share` is how much of what is there shows.
vec3 wet_gloss(Surface s, float shine, float puddle, vec3 mirror_normal, out float share) {
    vec3 v = normalize(eye.xyz - s.position);
    bool detailed = (ground_flags.y & 2u) != 0u;
    vec3 n = mirror_normal;
    if (detailed && puddle > 0.05) {
        n = normalize(n + vec3(puddle_waves(s.position.xy, fire_params.y) * puddle, 0.0));
    }
    float rough = wet_roughness(shine, puddle);
    share = water_fresnel(wet_reflectance(shine, puddle, surface_grain), rough, dot(n, v));
    // An overcast sky is one grey, so a tilted bit of water would show nothing: what draws the rings is
    // that the side leaning away mirrors more and the brighter sky low down, the other side less.
    float lean = detailed ? dot(mirror_normal.xy - s.normal.xy, -v.xy) : 0.0;
    return sky_radiance(reflect(-v, n), rough) * (share * clamp(1.0 + 30.0 * lean, 0.1, 7.0));
}

// Light leaving the surface towards the eye.
vec3 evaluate_lighting(Surface s) {
    bool by_time = light_count.y != 0u;
    // Weather: wet ground is darker and glossy, puddles mirror, snow whitens what faces up.
    float wet, puddle;
    vec3 mirror_normal;
    float shine;
#ifdef OE_DRY
    wet = puddle = shine = 0.0;
    mirror_normal = s.normal;
#else
    ground_weather(s, wet, puddle, shine, mirror_normal);
#endif
    if ((reflect_flags.x & 1u) != 0u && shine > 0.0) {
        // Wet asphalt reflects weakly and roughly, a puddle strongly and sharply; wet grass hardly at
        // all (shine is low there). Dry ground reflects nothing.
        surface_reflectance = wet_reflectance(shine, puddle, surface_grain);
        surface_roughness = wet_roughness(shine, puddle);
        if (material_roughness >= 0.0) surface_streak *= 0.5 + material_roughness;
        surface_mirror = mirror_normal;
        surface_wet_mirror = true;
    }
    float streaks = !kDry && ground_flags.x >= 2u ? wet : 0.0; // the lamps' images in wet ground
    vec3 streak = vec3(0.0);
    ray_sample(s, (mirror_normal.xy - s.normal.xy) * 0.025);
    if (light_count.z != 0u && ray_weight > 0.1) {
        surface_reflectance = 0.0;
        return ray_debug_colour();
    }
    surface_reflectance *= 1.0 - ray_mirror;
    vec3 irradiance = by_time ? time_of_day_light(s) : ambient_light(s);
    vec3 retro = vec3(0.0);
    if (retro_mask > 0.0) retro_view = normalize(eye.xyz - s.position);
    float open_sky = material_occlusion;
#ifdef CLUSTER_STORAGE
    open_sky *= ray_visibility(s);
#endif
    // Daylight includes the sun. Attenuate only the diffuse floor, keeping direct light intact.
    if (open_sky < 1.0) {
        irradiance -= (1.0 - open_sky) * (by_time ? min(irradiance, sky_ambient.rgb) : irradiance);
    }
#ifdef CLUSTER_STORAGE
    bool clustered = cluster_grid.w != 0u;
    if (clustered) {
        irradiance += cluster_lighting(s, streaks, puddle, retro, streak);
    }
#else
    bool clustered = false;
#endif
#ifdef LAMP_MAP
    vec3 lost;
    vec3 searchlights = hero_lighting(s, retro, lost);
    irradiance += lamp_lighting(s, lost, retro) + searchlights;
#endif
    for (int i = by_time ? 1 : 0; i < int(light_count.x) && i < MAX_LIGHTS; ++i) {
        if (clustered && lights[i].position.w != 0.0) {
            continue; // fire: in the grid
        }
        vec3 to_light;
        float attenuation = light_incidence(lights[i], s.position, to_light);
        float n_dot_l = dot(s.normal, to_light);
        if (n_dot_l > 0.0) {
            float lit = light_visibility(i, s, n_dot_l);
            if (i == 0) photo_sun = lit;
            irradiance += lights[i].color.rgb * (n_dot_l * attenuation * lit);
            if (retro_mask > 0.0 && lights[i].position.w != 0.0) {
                retro += lights[i].color.rgb * (attenuation * lit * tape_return(to_light, n_dot_l));
            }
        }
    }
    surface_irradiance = irradiance + ray_indirect;
    float share = 0.0;
    vec3 gloss = shine > 0.0 ? wet_gloss(s, shine, puddle, mirror_normal, share) : vec3(0.0);
    gloss = mix(gloss, ray_image * share, ray_mirror);
    return s.albedo * surface_irradiance + shine_back(s, retro) + streak * (0.35 * streaks + 0.65 * puddle) +
           gloss;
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
            float fresnel = schlick(f0, dot(h, to_eye));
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
