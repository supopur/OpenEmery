// All lighting lives here: the light list, ambient light, fog and the one
// function that lights a surface. Features plug in at the marked places: sun
// shadows (shadows.glsl) in light_visibility(), later ambient occlusion in
// ambient_light(), clustered lights by replacing the light loop's source.
//
// Values are linear (not sRGB) and unbounded: the frame is tone-mapped at the end.
// Fragment uniform buffer 0 (SDL_GPU: set 3, binding 0).

#define MAX_LIGHTS 8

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
    uvec4 light_count;   // x
    Light lights[MAX_LIGHTS];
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

// Light leaving the surface towards the eye.
vec3 evaluate_lighting(Surface s) {
    vec3 irradiance = ambient_light(s);
    for (int i = 0; i < int(light_count.x) && i < MAX_LIGHTS; ++i) {
        Light l = lights[i];
        vec3 to_light;
        float attenuation = 1.0;
        if (l.position.w == 0.0) {
            to_light = -l.position.xyz;
        } else {
            vec3 d = l.position.xyz - s.position;
            float dist2 = max(dot(d, d), 1e-4);
            to_light = d * inversesqrt(dist2);
            // Inverse square, windowed to reach zero at the range.
            float r = dist2 / max(l.color.a * l.color.a, 1e-4);
            float window = clamp(1.0 - r * r, 0.0, 1.0);
            attenuation = window * window / dist2;
            if (l.spot.w > -1.5) {
                attenuation *= smoothstep(l.spot.w, mix(l.spot.w, 1.0, 0.2), dot(-to_light, l.spot.xyz));
            }
        }
        float n_dot_l = dot(s.normal, to_light);
        if (n_dot_l > 0.0) {
            irradiance += l.color.rgb * (n_dot_l * attenuation * light_visibility(i, s, n_dot_l));
        }
    }
    return s.albedo * irradiance;
}

// Distance fog towards the fog color.
vec3 apply_fog(vec3 color, vec3 position) {
    float span = max(fog_range.y - fog_range.x, 1e-3);
    float f = clamp((distance(eye.xyz, position) - fog_range.x) / span, 0.0, 1.0);
    return mix(color, fog_color.rgb, f);
}
