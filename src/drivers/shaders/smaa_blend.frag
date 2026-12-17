#version 450
#extension GL_GOOGLE_include_directive : require
// SMAA pass 3: neighbourhood blending (SMAANeighborhoodBlendingPS). Each pixel is mixed with the
// neighbour its blending weights point to, using the bilinear sampler to do the mixing; pixels
// without a weight are copied.
// Based on SMAA (Enhanced Subpixel Morphological Antialiasing), reference implementation of
// Jorge Jimenez, Jose I. Echevarria, Belen Masia, Fernando Navarro and Diego Gutierrez
// (https://github.com/iryoku/smaa, Copyright (C) 2013, MIT licence, third_party/smaa/LICENSE.txt):
// the algorithm and its constants are theirs; this is a port to Vulkan GLSL with the settings as
// uniforms. The above copyright notice and the permission notice of that licence apply to it.

#include "smaa_common.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D color_tex; // bilinear sampler
layout(set = 2, binding = 1) uniform sampler2D blend_tex; // bilinear sampler, read at texel centres

void main() {
    vec2 texcoord = in_uv;
    vec4 offset = rt_metrics.xyxy * vec4(1.0, 0.0, 0.0, 1.0) + texcoord.xyxy;

    // The blending weights of this pixel: right, top, left and bottom.
    vec4 a;
    a.x = textureLod(blend_tex, offset.xy, 0.0).a;
    a.y = textureLod(blend_tex, offset.zw, 0.0).g;
    a.wz = textureLod(blend_tex, texcoord, 0.0).xz;

    if (dot(a, vec4(1.0)) < 1e-5) {
        out_color = textureLod(color_tex, texcoord, 0.0);
        return;
    }

    bool h = max(a.x, a.z) > max(a.y, a.w); // horizontal weights win over vertical ones

    vec4 blending_offset = vec4(0.0, a.y, 0.0, a.w);
    vec2 blending_weight = a.yw;
    if (h) {
        blending_offset = vec4(a.x, 0.0, a.z, 0.0);
        blending_weight = a.xz;
    }
    blending_weight /= dot(blending_weight, vec2(1.0));

    vec4 blending_coord = blending_offset * vec4(rt_metrics.xy, -rt_metrics.xy) + texcoord.xyxy;

    vec4 color = blending_weight.x * textureLod(color_tex, blending_coord.xy, 0.0);
    color += blending_weight.y * textureLod(color_tex, blending_coord.zw, 0.0);
    out_color = color;
}
