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
