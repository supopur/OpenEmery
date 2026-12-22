// What a lit polygon or a radiation quad does to the pixel under it, in the original's display
// space: d (1 + s), or d s for darkening polygons. In the linear frame that is a multiplication
// by (1 + s)^2.2 (blend DST_COLOR, ONE with output (1 + s)^2.2 - 1) or by s^2.2 (DST_COLOR, ZERO).

layout(location = 0) in vec2 in_uv;
layout(location = 1) in vec3 in_color;
layout(location = 2) in vec3 in_world;
layout(location = 3) flat in float in_level;
layout(location = 4) flat in uint in_layer;

layout(set = 2, binding = 0) uniform sampler2DArray lightmaps; // display space

layout(set = 3, binding = 0) uniform LightPixel {
    vec4 eye;       // xyz
    vec4 fog_range; // x: start, y: end
    vec4 screen;    // xy: 1 / target size; z: 1 for darkening polygons, w: emission strength
};

const uint kNoLayer = 0xffffffffu;

vec3 light_source() {
    vec3 s = in_color;
    if (in_layer != kNoLayer) {
        s *= texture(lightmaps, vec3(in_uv, float(in_layer))).rgb;
    }
    return s;
}

float light_clarity() {
    float span = max(fog_range.y - fog_range.x, 1e-3);
    return 1.0 - clamp((distance(eye.xyz, in_world) - fog_range.x) / span, 0.0, 1.0);
}

vec4 light_multiplier() {
    vec3 s = light_source();
    float clarity = light_clarity();
    if (screen.z > 0.0) {
        return vec4(mix(vec3(1.0), pow(s, vec3(2.2)), in_level * clarity), 1.0);
    }
    return vec4((pow(vec3(1.0) + s * in_level, vec3(2.2)) - 1.0) * clarity, 1.0);
}
