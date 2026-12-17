#version 450
#extension GL_GOOGLE_include_directive : require
// SMAA pass 1: luma edge detection (SMAALumaEdgeDetectionPS). Writes (edge to the left, edge to
// the top) of every pixel that has one; the target is cleared to zero, so pixels without an edge
// are discarded.
// Based on SMAA (Enhanced Subpixel Morphological Antialiasing), reference implementation of
// Jorge Jimenez, Jose I. Echevarria, Belen Masia, Fernando Navarro and Diego Gutierrez
// (https://github.com/iryoku/smaa, Copyright (C) 2013, MIT licence, third_party/smaa/LICENSE.txt):
// the algorithm and its constants are theirs; this is a port to Vulkan GLSL with the settings as
// uniforms. The above copyright notice and the permission notice of that licence apply to it.

#include "smaa_common.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_edges;

layout(set = 2, binding = 0) uniform sampler2D color_tex; // nearest sampler

void main() {
    vec2 texcoord = in_uv;
    vec4 offset0 = rt_metrics.xyxy * vec4(-1.0, 0.0, 0.0, -1.0) + texcoord.xyxy;
    vec4 offset1 = rt_metrics.xyxy * vec4(1.0, 0.0, 0.0, 1.0) + texcoord.xyxy;
    vec4 offset2 = rt_metrics.xyxy * vec4(-2.0, 0.0, 0.0, -2.0) + texcoord.xyxy;

    vec2 threshold = vec2(smaa_params.x);

    const vec3 weights = vec3(0.2126, 0.7152, 0.0722);
    float L = dot(textureLod(color_tex, texcoord, 0.0).rgb, weights);
    float Lleft = dot(textureLod(color_tex, offset0.xy, 0.0).rgb, weights);
    float Ltop = dot(textureLod(color_tex, offset0.zw, 0.0).rgb, weights);

    vec4 delta;
    delta.xy = abs(L - vec2(Lleft, Ltop));
    vec2 edges = step(threshold, delta.xy);

    if (dot(edges, vec2(1.0)) == 0.0) {
        discard;
    }

    float Lright = dot(textureLod(color_tex, offset1.xy, 0.0).rgb, weights);
    float Lbottom = dot(textureLod(color_tex, offset1.zw, 0.0).rgb, weights);
    delta.zw = abs(L - vec2(Lright, Lbottom));

    vec2 max_delta = max(delta.xy, delta.zw);

    float Lleftleft = dot(textureLod(color_tex, offset2.xy, 0.0).rgb, weights);
    float Ltoptop = dot(textureLod(color_tex, offset2.zw, 0.0).rgb, weights);
    delta.zw = abs(vec2(Lleft, Ltop) - vec2(Lleftleft, Ltoptop));

    max_delta = max(max_delta, delta.zw);
    float final_delta = max(max_delta.x, max_delta.y);

    // Local contrast adaptation: an edge next to a much stronger one is dropped.
    edges *= step(final_delta, smaa_params.y * delta.xy);

    out_edges = vec4(edges, 0.0, 0.0);
}
