// All lighting lives here: the light list, ambient light, the sky, fog, the one
// function that lights a surface and its glossy variant for water. Features plug in at the marked places: sun
// shadows (shadows.glsl) in light_visibility(), later ambient occlusion in
// ambient_light(), clustered lights by replacing the light loop's source.
//
// Values are linear (not sRGB) and unbounded: the frame is tone-mapped at the end.
// Fragment uniform buffer 0 (SDL_GPU: set 3, binding 0).

#define MAX_LIGHTS 16
#define MAX_CHAR 32
#define MAX_VENTS 64

struct Light {
    vec4 position;  // xyz: position; for w = 0 (directional) the direction the light travels
    vec4 color;     // rgb: color times intensity; a: range (point and spot lights)
    vec4 spot;      // xyz: spot direction; w: cosine of the cone angle (-2 for no cone)
};

layout(set = 3, binding = 0) uniform Lighting {
    vec4 eye;            // xyz: camera position
    vec4 sky_ambient;    // rgb: ambient light from above
    vec4 ground_ambient; // rgb: ambient light from below
    vec4 fog_color;      // rgb
    vec4 fog_range;      // x: distance where fog starts, y: where it is complete
    uvec4 light_count;   // x; y: 1 when `daylight` lights the surfaces
    Light lights[MAX_LIGHTS];
    uvec4 char_count;                // x: fire char patches (render::CharSource)
    vec4 char_src[2 * MAX_CHAR];     // per patch: xyz position, w radius; x amount, y heat
    vec4 fire_params;                // x: vents (render::FireVent); y: time (s)
    vec4 fire_vents[3 * MAX_VENTS];  // per vent: centre, half width; normal, half height; x glow, y soot
    vec4 daylight[8];    // rgb: the time-of-day light from away from the sun to towards it
    vec4 view_x;         // the camera's right, up and backward axes (xyz)
    vec4 view_y;
    vec4 view_z;
};

struct Surface {
    vec3 position; // world space
    vec3 normal;   // unit length, facing the viewer
    vec3 albedo;   // linear
};

#include "shadows.glsl"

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

// Light leaving the surface towards the eye.
vec3 evaluate_lighting(Surface s) {
    bool by_time = light_count.y != 0u;
    vec3 irradiance = by_time ? time_of_day_light(s) : ambient_light(s);
    for (int i = by_time ? 1 : 0; i < int(light_count.x) && i < MAX_LIGHTS; ++i) {
        vec3 to_light;
        float attenuation = light_incidence(lights[i], s.position, to_light);
        float n_dot_l = dot(s.normal, to_light);
        if (n_dot_l > 0.0) {
            irradiance += lights[i].color.rgb * (n_dot_l * attenuation * light_visibility(i, s, n_dot_l));
        }
    }
    return s.albedo * irradiance;
}

// Light from the sky arriving from direction `dir` (unit length, pointing away from
// the surface): a gradient from the horizon (the fog color) to a deeper zenith.
// The hook for a time-of-day sky (the maps' time-gradient textures) later.
vec3 sky_radiance(vec3 dir) {
    float up = clamp(dir.z, 0.0, 1.0);
    vec3 horizon = fog_color.rgb * 1.2;
    vec3 zenith = fog_color.rgb * vec3(0.5, 0.68, 1.0);
    return mix(horizon, zenith, sqrt(up));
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
