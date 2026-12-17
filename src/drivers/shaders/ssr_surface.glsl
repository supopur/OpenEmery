// What the trace and the composite both ask of a pixel (docs/presentation.md "Reflections"): whether it
// reflects, its normal, reflectance, roughness and distance, and how much of the picture is the
// reflection. The including shader declares the samplers `distance_map` and `reflect_map` first, and
// includes ssr_common.glsl and ssr_normal.glsl before this.

vec3 position_at(ivec2 q) {
    q = clamp(q, ivec2(0), ivec2(sizes.xy) - 1);
    vec2 uv = (vec2(q) + 0.5) / sizes.xy;
    return eye.xyz + normalize(ray_of(uv)) * texelFetch(distance_map, q, 0).r;
}

// Without a reflection target (debug): the surface's normal from the distances around it.
vec3 normal_from_distance(ivec2 p) {
    vec3 c = position_at(p);
    vec3 l = position_at(p + ivec2(-1, 0));
    vec3 r = position_at(p + ivec2(1, 0));
    vec3 u = position_at(p + ivec2(0, -1));
    vec3 d = position_at(p + ivec2(0, 1));
    vec3 dx = length(r - c) < length(c - l) ? r - c : c - l;
    vec3 dy = length(d - c) < length(c - u) ? d - c : c - u;
    vec3 n = normalize(cross(dx, dy) + vec3(1e-9));
    return dot(n, eye.xyz - c) < 0.0 ? -n : n;
}

// False where nothing reflects (the sky, a surface with no reflectance, a rough one).
bool surface_at(ivec2 p, out vec3 normal, out float f0, out float roughness, out float dist) {
    normal = vec3(0.0, 0.0, 1.0);
    f0 = 0.0;
    roughness = 1.0;
    if (mode.y > 0.5) {
        dist = texelFetch(distance_map, p, 0).r;
        if (dist >= kSkyDistance) {
            return false;
        }
        normal = normal_from_distance(p);
        f0 = 0.1 * clamp(mode.z, 0.0, 1.0) * smoothstep(0.8, 0.95, normal.z); // z is up
        roughness = 0.1;
    } else {
        vec4 r = texelFetch(reflect_map, p, 0);
        f0 = r.z;
        roughness = r.w;
        dist = 0.0;
        if (f0 <= 0.0005 || roughness >= shade.z) {
            return false; // the common case on the ground's far side: nothing else is fetched
        }
        dist = texelFetch(distance_map, p, 0).r;
        if (dist >= kSkyDistance) {
            return false;
        }
        normal = decode_reflect_normal(r.xy);
    }
    return f0 > 0.0005 && roughness < shade.z;
}

// The share of the pixel that is the reflection: Schlick's Fresnel from the reflectance, weakened by
// roughness. `view` is the unit vector from the eye to the surface.
float reflect_weight(vec3 normal, vec3 view, float f0, float roughness) {
    float facing = clamp(dot(normal, -view), 0.0, 1.0);
    float m = 1.0 - facing;
    float m2 = m * m;
    float fresnel = f0 + (1.0 - f0) * (m2 * m2 * m);
    return clamp(fresnel * sky.w, 0.0, 1.0) * (1.0 - smoothstep(0.4 * shade.z, shade.z, roughness));
}
