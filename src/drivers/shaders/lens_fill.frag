#version 450
#extension GL_GOOGLE_include_directive : require
// Lens: a 3 x 3 tent as wide as the gaps between the gather's samples, so discs are filled.

#include "lens_common.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_near;
layout(location = 1) out vec4 out_far;

layout(set = 2, binding = 0) uniform sampler2D half_frame;
layout(set = 2, binding = 1) uniform sampler2D tiles;
layout(set = 2, binding = 2) uniform sampler2D near_frame;
layout(set = 2, binding = 3) uniform sampler2D far_frame;

float gap(float radius) {
    return max(radius * sqrt(3.14159265 / float(lens_samples(radius))) * 0.6, 0.5);
}

vec4 tent(sampler2D source, vec2 uv, float spacing) {
    vec2 step_uv = spacing / lens_size.zw;
    vec4 sum = vec4(0.0);
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            float w = float((2 - abs(x)) * (2 - abs(y)));
            sum += textureLod(source, uv + vec2(x, y) * step_uv, 0.0) * w;
        }
    }
    return sum / 16.0;
}

void main() {
    vec2 uv = gl_FragCoord.xy / lens_size.zw;
    float own = max(textureLod(half_frame, uv, 0.0).a, 0.0) * 0.5;
    ivec2 tile = min(ivec2(gl_FragCoord.xy) / int(lens_extra.z), textureSize(tiles, 0) - 1);
    float most = texelFetch(tiles, tile, 0).r;
    out_near = tent(near_frame, uv, gap(most));
    out_far = vec4(0.0);
    if (textureLod(far_frame, uv, 0.0).a > 0.0) {
        vec4 far = tent(far_frame, uv, gap(own));
        out_far = vec4(far.rgb / max(far.a, 0.001), 1.0);
    }
}
