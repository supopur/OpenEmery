#version 450
// Enlarges the finished small picture (render scale below 1, gpu_upscale.cpp): a Catmull-Rom filter
// (five bilinear fetches, the corners left out), a little sharper than the picture was, kept within the
// four texels around the point so that hard edges get no halo.

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D picture;

layout(set = 3, binding = 0) uniform Upscale {
    vec4 source; // xy: size of the small picture, zw: 1 / size
};

#define SHARPEN 0.25

void main() {
    vec2 at = in_uv * source.xy;
    vec2 middle = floor(at - 0.5) + 0.5;
    vec2 f = at - middle;
    vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    vec2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    vec2 w3 = f * f * (-0.5 + 0.5 * f);
    vec2 w12 = w1 + w2;
    vec2 p0 = (middle - 1.0) * source.zw;
    vec2 p12 = (middle + w2 / w12) * source.zw;
    vec2 p3 = (middle + 2.0) * source.zw;

    vec3 centre = textureLod(picture, p12, 0.0).rgb;
    vec4 sum = vec4(centre, 1.0) * (w12.x * w12.y);
    sum += vec4(textureLod(picture, vec2(p12.x, p0.y), 0.0).rgb, 1.0) * (w12.x * w0.y);
    sum += vec4(textureLod(picture, vec2(p0.x, p12.y), 0.0).rgb, 1.0) * (w0.x * w12.y);
    sum += vec4(textureLod(picture, vec2(p3.x, p12.y), 0.0).rgb, 1.0) * (w3.x * w12.y);
    sum += vec4(textureLod(picture, vec2(p12.x, p3.y), 0.0).rgb, 1.0) * (w12.x * w3.y);
    vec3 c = sum.rgb / sum.a;

    ivec2 last = ivec2(source.xy) - 1;
    ivec2 t = ivec2(middle);
    vec3 a = texelFetch(picture, clamp(t, ivec2(0), last), 0).rgb;
    vec3 b = texelFetch(picture, clamp(t + ivec2(1, 0), ivec2(0), last), 0).rgb;
    vec3 d = texelFetch(picture, clamp(t + ivec2(0, 1), ivec2(0), last), 0).rgb;
    vec3 e = texelFetch(picture, clamp(t + ivec2(1, 1), ivec2(0), last), 0).rgb;
    vec3 plain = mix(mix(a, b, f.x), mix(d, e, f.x), f.y);
    c += (c - plain) * (4.0 * SHARPEN);
    out_color = vec4(clamp(c, min(min(a, b), min(d, e)), max(max(a, b), max(d, e))), 1.0);
}
