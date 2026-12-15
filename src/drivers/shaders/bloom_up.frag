#version 450
// Bloom, upwards: the smaller level, spread with a 3 x 3 tent, added to the larger one.

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D source;

layout(set = 3, binding = 0) uniform Bloom {
    vec4 bloom_params; // xy: a texel of the source
};

vec3 tap(float x, float y) {
    return textureLod(source, in_uv + vec2(x, y) * bloom_params.xy, 0.0).rgb;
}

void main() {
    vec3 sum = tap(0.0, 0.0) * 4.0;
    sum += (tap(-1.0, 0.0) + tap(1.0, 0.0) + tap(0.0, -1.0) + tap(0.0, 1.0)) * 2.0;
    sum += tap(-1.0, -1.0) + tap(1.0, -1.0) + tap(-1.0, 1.0) + tap(1.0, 1.0);
    out_color = vec4(sum / 16.0, 1.0);
}
