// Shared helpers for all shaders.

// sRGB-encoded color component to linear (exact sRGB transfer function).
vec3 srgb_to_linear(vec3 c) {
    return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c));
}

vec3 linear_to_srgb(vec3 c) {
    c = max(c, vec3(0.0));
    return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c));
}

// Schlick's approximation of the Fresnel reflectance, for `cos_angle` between the view (or half) vector
// and the normal, rising from `f0` to `f90` at grazing angles.
vec3 schlick(vec3 f0, vec3 f90, float cos_angle) {
    float k = 1.0 - clamp(cos_angle, 0.0, 1.0);
    float k2 = k * k;
    return f0 + (f90 - f0) * (k2 * k2 * k);
}

float schlick(float f0, float cos_angle) {
    return schlick(vec3(f0), vec3(1.0), cos_angle).x;
}

// Point transformed by an affine transform given as its three rows.
vec3 transform_rows(vec4 r0, vec4 r1, vec4 r2, vec4 p) {
    return vec3(dot(r0, p), dot(r1, p), dot(r2, p));
}

// 32-bit integer hash (lowbias32), the same as render::particle_hash on the CPU.
uint hash_u32(uint x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

// Uniform random number in [0, 1) from a hash.
float hash01(uint x) {
    return float(hash_u32(x) >> 8) * (1.0 / 16777216.0);
}

// Smooth value noise in 3D, about -0..1, period-free.
float value_noise3(vec3 p) {
    vec3 i = floor(p);
    vec3 f = p - i;
    vec3 s = f * f * (3.0 - 2.0 * f);
    ivec3 c = ivec3(i);
    float v[8];
    for (int k = 0; k < 8; ++k) {
        ivec3 o = c + ivec3(k & 1, (k >> 1) & 1, (k >> 2) & 1);
        v[k] = hash01(uint(o.x) * 73856093u ^ uint(o.y) * 19349663u ^ uint(o.z) * 83492791u);
    }
    float x0 = mix(mix(v[0], v[1], s.x), mix(v[2], v[3], s.x), s.y);
    float x1 = mix(mix(v[4], v[5], s.x), mix(v[6], v[7], s.x), s.y);
    return mix(x0, x1, s.z);
}
