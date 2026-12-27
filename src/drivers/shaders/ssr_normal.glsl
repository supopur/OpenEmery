// The reflection target's normal: a unit vector in the world, octahedral, two 8-bit channels. Shared by
// the trace (reads it) and, from phase 2 of stage 5, by the mesh shaders (write it). It has no
// resources of its own, so any shader may include it.
//
// The reflection target (RGBA8, written by the scene pass where a surface is shaded):
//   rg  the surface normal, octahedral (encode_reflect_normal)
//   b   reflectance at normal incidence F0, 0..1 (0: the surface does not reflect; glass about 0.05,
//       water 0.08, wet road 0.04 to 0.1 by wetness, a puddle more); the pass adds the Fresnel term
//   a   roughness, 0 mirror .. 1 rough (the pass fades reflections out towards its cutoff)
// Cleared to zero: nothing there reflects.

vec2 encode_reflect_normal(vec3 n) {
    n /= max(abs(n.x) + abs(n.y) + abs(n.z), 1e-6);
    vec2 e = n.xy;
    if (n.z < 0.0) {
        e = (1.0 - abs(e.yx)) * vec2(e.x >= 0.0 ? 1.0 : -1.0, e.y >= 0.0 ? 1.0 : -1.0);
    }
    return e * 0.5 + 0.5;
}

vec3 decode_reflect_normal(vec2 e) {
    e = e * 2.0 - 1.0;
    vec3 n = vec3(e.x, e.y, 1.0 - abs(e.x) - abs(e.y));
    float t = max(-n.z, 0.0);
    n.xy += vec2(n.x >= 0.0 ? -t : t, n.y >= 0.0 ? -t : t);
    return normalize(n);
}

// What the scene's shaders and the reflection passes must agree on, so that the composite can take back
// exactly the sky that the lit colour holds where something else is reflected.

#include "sky_dome.glsl"

// Without a sky map, the sky seen in `dir`: from the horizon (`base`, the fog colour) to a deeper zenith. Under rain clouds
// (`overcast`) it is grey from horizon to zenith: no blue zenith in the puddles.
vec3 sky_gradient(vec3 dir, vec3 base, float overcast) {
    base = mix(base, vec3(dot(base, vec3(0.3, 0.59, 0.11))), overcast);
    vec3 zenith = base * mix(vec3(0.5, 0.68, 1.0), vec3(0.8), overcast);
    return mix(base * 1.2, zenith, sqrt(clamp(dir.z, 0.0, 1.0)));
}

// How much a wet or watery surface mirrors: Schlick's Fresnel, whose rise at grazing angles a rough
// surface loses. `facing` is the cosine between the normal and the way to the eye.
float water_fresnel(float f0, float roughness, float facing) {
    float m = 1.0 - clamp(facing, 0.0, 1.0);
    float m2 = m * m;
    return f0 + max(1.0 - roughness - f0, 0.0) * m2 * m2 * m;
}
