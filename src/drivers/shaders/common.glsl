// Shared helpers for all shaders.

// sRGB-encoded color component to linear (exact sRGB transfer function).
vec3 srgb_to_linear(vec3 c) {
    return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c));
}

vec3 linear_to_srgb(vec3 c) {
    c = max(c, vec3(0.0));
    return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c));
}

// Point transformed by an affine transform given as its three rows.
vec3 transform_rows(vec4 r0, vec4 r1, vec4 r2, vec4 p) {
    return vec3(dot(r0, p), dot(r1, p), dot(r2, p));
}
