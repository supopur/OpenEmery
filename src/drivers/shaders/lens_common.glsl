// Shared by the lens passes (gpu_lens.cpp, LensUniforms).

layout(set = 3, binding = 0) uniform Lens {
    vec4 lens_coc;      // x: blur scale (pixels), y: 1 / focus, z: largest radius (pixels), w: exposure
    vec4 lens_proj;     // x: 1 / P00, y: 1 / P11, z: near plane
    vec4 lens_size;     // xy: the picture, zw: the half-size picture, pixels
    vec4 lens_aperture; // x: blades (0: round), y: turn, z: squeeze, w: cat-eye
    vec4 lens_tilt;     // x: strength, y: band centre from the top, z: band width, w: coronas are bound
    vec4 lens_extra;    // x: motion, y: flare, z: tile side (half pixels), w: peaking
    vec4 lens_optics;   // x: aberration, y: distortion, z: depth of field or tilt-shift is on
    mat4 lens_reproject;
};

#define LENS_SKY 64000.0 // the distance target holds 65000 where nothing was drawn
#define CORONA_GAIN 0.5  // corona_bloom.frag counts a sprite four times

// The distance target holds the distance from the eye; focus is measured along the view.
float lens_view_depth(vec2 uv, float dist) {
    vec2 ray = vec2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0) * lens_proj.xy;
    return dist * inversesqrt(1.0 + dot(ray, ray));
}

// Signed radius of the blur circle in pixels of the picture; negative in front of the focus.
float lens_radius(vec2 uv, float dist) {
    if (lens_tilt.x > 0.0) {
        float away = abs(uv.y - lens_tilt.y) - lens_tilt.z * 0.5;
        return lens_coc.z * lens_tilt.x * smoothstep(0.0, 0.35, away);
    }
    float inverse_depth = dist >= LENS_SKY ? 0.0 : 1.0 / max(lens_view_depth(uv, dist), 0.001);
    return clamp(lens_coc.x * (lens_coc.y - inverse_depth), -lens_coc.z, lens_coc.z);
}

// Without NaN and without the worst fireflies. Tested on the bits: fast math may drop isnan.
vec3 lens_clean(vec3 c) {
    c = mix(c, vec3(0.0), greaterThan(floatBitsToUint(c) & 0x7fffffffu, uvec3(0x7f800000u)));
    return clamp(c, vec3(0.0), vec3(256.0 / max(lens_coc.w, 0.0001)));
}

// Samples of a disc of this radius (half pixels).
int lens_samples(float radius) {
    return int(clamp(radius * radius * 0.7 + 16.0, 16.0, 128.0));
}
