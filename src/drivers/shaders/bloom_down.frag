#version 450
// Bloom, downwards: half the source's size, with 13 taps (five overlapping boxes) so that small
// bright things do not shimmer as they move. The first level takes from the lit HDR frame only
// what is brighter than the threshold, its boxes weighted against single very bright texels.

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D source;

layout(set = 3, binding = 0) uniform Bloom {
    vec4 bloom_params; // xy: a texel of the source; z: exposure, 0: not the first level; w: threshold
};

vec3 tap(float x, float y) {
    vec3 c = textureLod(source, in_uv + vec2(x, y) * bloom_params.xy, 0.0).rgb;
    return clamp(c, vec3(0.0), vec3(64.0));
}

void main() {
    vec3 a = tap(-2.0, -2.0), b = tap(0.0, -2.0), c = tap(2.0, -2.0);
    vec3 d = tap(-2.0, 0.0), e = tap(0.0, 0.0), f = tap(2.0, 0.0);
    vec3 g = tap(-2.0, 2.0), h = tap(0.0, 2.0), i = tap(2.0, 2.0);
    vec3 j = tap(-1.0, -1.0), k = tap(1.0, -1.0), l = tap(-1.0, 1.0), m = tap(1.0, 1.0);
    vec3 boxes[5] = vec3[](j + k + l + m, a + b + d + e, b + c + e + f, d + e + g + h, e + f + h + i);
    bool first = bloom_params.z > 0.0;
    vec3 sum = vec3(0.0);
    float weights = 0.0;
    for (int n = 0; n < 5; ++n) {
        vec3 box = boxes[n] * 0.25;
        float w = n == 0 ? 0.5 : 0.125;
        if (first) {
            box *= bloom_params.z;
            w /= 1.0 + max(box.r, max(box.g, box.b));
        }
        sum += box * w;
        weights += w;
    }
    sum /= weights;
    if (first) {
        // Soft knee: nothing well below the threshold, all of the excess well above it.
        float brightness = max(sum.r, max(sum.g, sum.b));
        float knee = 0.5 * bloom_params.w;
        float soft = clamp(brightness - bloom_params.w + knee, 0.0, 2.0 * knee);
        soft = soft * soft / (4.0 * knee + 1e-4);
        sum *= max(soft, brightness - bloom_params.w) / max(brightness, 1e-4);
    }
    out_color = vec4(sum, 1.0);
}
