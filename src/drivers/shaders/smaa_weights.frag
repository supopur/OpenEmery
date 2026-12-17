#version 450
#extension GL_GOOGLE_include_directive : require
// SMAA pass 2: blending weight calculation (SMAABlendingWeightCalculationPS, SMAA 1x: the
// subsample indices are zero). For every pixel with an edge it searches along the edge for the
// ends of the line (also along diagonals when they are on), looks up the covered area in the
// area texture, and writes the weights of the blend with the neighbours, packed as the reference
// does: r and g from the horizontal (or diagonal) search, b and a from the vertical one. The
// target is cleared to zero.
// Based on SMAA (Enhanced Subpixel Morphological Antialiasing), reference implementation of
// Jorge Jimenez, Jose I. Echevarria, Belen Masia, Fernando Navarro and Diego Gutierrez
// (https://github.com/iryoku/smaa, Copyright (C) 2013, MIT licence, third_party/smaa/LICENSE.txt):
// the algorithm and its constants are theirs; this is a port to Vulkan GLSL with the settings as
// uniforms. The above copyright notice and the permission notice of that licence apply to it.

#include "smaa_common.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_weights;

layout(set = 2, binding = 0) uniform sampler2D edges_tex;  // bilinear sampler (pseudo gather)
layout(set = 2, binding = 1) uniform sampler2D area_tex;   // bilinear sampler
layout(set = 2, binding = 2) uniform sampler2D search_tex; // bilinear sampler, read at texel centres

const float kAreaMaxDistance = 16.0;
const float kAreaMaxDistanceDiag = 20.0;
const vec2 kAreaPixelSize = vec2(1.0 / 160.0, 1.0 / 560.0);
const float kAreaSubtexSize = 1.0 / 7.0;
const vec2 kSearchSize = vec2(66.0, 33.0);
const vec2 kSearchPackedSize = vec2(64.0, 16.0);

// ---- Diagonal search ----

// Decodes two binary values from a bilinear fetch (see the reference's comments).
vec2 decode_diag_bilinear(vec2 e) {
    e.r = e.r * abs(5.0 * e.r - 5.0 * 0.75);
    return round(e);
}

vec4 decode_diag_bilinear(vec4 e) {
    e.rb = e.rb * abs(5.0 * e.rb - 5.0 * 0.75);
    return round(e);
}

vec2 search_diag1(vec2 texcoord, vec2 dir, out vec2 e) {
    vec4 coord = vec4(texcoord, -1.0, 1.0);
    vec3 t = vec3(rt_metrics.xy, 1.0);
    e = vec2(0.0);
    while (coord.z < smaa_params.w - 1.0 && coord.w > 0.9) {
        coord.xyz = t * vec3(dir, 1.0) + coord.xyz;
        e = textureLod(edges_tex, coord.xy, 0.0).rg;
        coord.w = dot(e, vec2(0.5));
    }
    return coord.zw;
}

vec2 search_diag2(vec2 texcoord, vec2 dir, out vec2 e) {
    vec4 coord = vec4(texcoord, -1.0, 1.0);
    coord.x += 0.25 * rt_metrics.x; // the reference's @SearchDiag2Optimization
    vec3 t = vec3(rt_metrics.xy, 1.0);
    e = vec2(0.0);
    while (coord.z < smaa_params.w - 1.0 && coord.w > 0.9) {
        coord.xyz = t * vec3(dir, 1.0) + coord.xyz;
        // Both edges at once through bilinear filtering.
        e = textureLod(edges_tex, coord.xy, 0.0).rg;
        e = decode_diag_bilinear(e);
        coord.w = dot(e, vec2(0.5));
    }
    return coord.zw;
}

// The area that a diagonal distance and the crossing edges 'e' cover.
vec2 area_diag(vec2 dist, vec2 e, float offset) {
    vec2 texcoord = kAreaMaxDistanceDiag * e + dist;
    texcoord = kAreaPixelSize * texcoord + 0.5 * kAreaPixelSize;
    texcoord.x += 0.5; // diagonal areas are in the second half
    texcoord.y += kAreaSubtexSize * offset;
    return textureLod(area_tex, texcoord, 0.0).rg;
}

vec2 calculate_diag_weights(vec2 texcoord, vec2 e) {
    vec2 weights = vec2(0.0);

    // Subsample indices are zero (SMAA 1x).
    vec4 d;
    vec2 end;
    if (e.r > 0.0) {
        d.xz = search_diag1(texcoord, vec2(-1.0, 1.0), end);
        d.x += float(end.y > 0.9);
    } else {
        d.xz = vec2(0.0);
    }
    d.yw = search_diag1(texcoord, vec2(1.0, -1.0), end);

    if (d.x + d.y > 2.0) { // d.x + d.y + 1 > 3
        vec4 coords = vec4(-d.x + 0.25, d.x, d.y, -d.y - 0.25) * rt_metrics.xyxy + texcoord.xyxy;
        vec4 c;
        c.xy = textureLodOffset(edges_tex, coords.xy, 0.0, ivec2(-1, 0)).rg;
        c.zw = textureLodOffset(edges_tex, coords.zw, 0.0, ivec2(1, 0)).rg;
        c = decode_diag_bilinear(c).yxwz;

        vec2 cc = vec2(2.0) * c.xz + c.yw;
        // Without the end of the line the crossing edge does not count.
        if (d.z >= 0.9) {
            cc.x = 0.0;
        }
        if (d.w >= 0.9) {
            cc.y = 0.0;
        }
        weights += area_diag(d.xy, cc, 0.0);
    }

    d.xz = search_diag2(texcoord, vec2(-1.0, -1.0), end);
    if (textureLodOffset(edges_tex, texcoord, 0.0, ivec2(1, 0)).r > 0.0) {
        d.yw = search_diag2(texcoord, vec2(1.0, 1.0), end);
        d.y += float(end.y > 0.9);
    } else {
        d.yw = vec2(0.0);
    }

    if (d.x + d.y > 2.0) { // d.x + d.y + 1 > 3
        vec4 coords = vec4(-d.x, -d.x, d.y, d.y) * rt_metrics.xyxy + texcoord.xyxy;
        vec4 c;
        c.x = textureLodOffset(edges_tex, coords.xy, 0.0, ivec2(-1, 0)).g;
        c.y = textureLodOffset(edges_tex, coords.xy, 0.0, ivec2(0, -1)).r;
        c.zw = textureLodOffset(edges_tex, coords.zw, 0.0, ivec2(1, 0)).gr;
        vec2 cc = vec2(2.0) * c.xz + c.yw;
        if (d.z >= 0.9) {
            cc.x = 0.0;
        }
        if (d.w >= 0.9) {
            cc.y = 0.0;
        }
        weights += area_diag(d.xy, cc, 0.0).gr;
    }

    return weights;
}

// ---- Horizontal and vertical search ----

// How much length to add in the last step of a search, from the bilinearly interpolated edge
// (the reference's @PSEUDO_GATHER4): 0, 1 or 2 depending on which edges are active.
float search_length(vec2 e, float offset) {
    // The texture is flipped vertically, with the left and right cases taking half of the space
    // horizontally.
    vec2 scale = kSearchSize * vec2(0.5, -1.0);
    vec2 bias = kSearchSize * vec2(offset, 1.0);
    // Scale and bias to texel centres.
    scale += vec2(-1.0, 1.0);
    bias += vec2(0.5, -0.5);
    // To texture coordinates (the texture is cropped to kSearchPackedSize).
    scale *= 1.0 / kSearchPackedSize;
    bias *= 1.0 / kSearchPackedSize;
    return textureLod(search_tex, scale * e + bias, 0.0).r;
}

float search_x_left(vec2 texcoord, float end) {
    vec2 e = vec2(0.0, 1.0);
    while (texcoord.x > end &&
           e.g > 0.8281 && // is there some edge not activated?
           e.r == 0.0) {   // or a crossing edge that breaks the line?
        e = textureLod(edges_tex, texcoord, 0.0).rg;
        texcoord = -vec2(2.0, 0.0) * rt_metrics.xy + texcoord;
    }
    float offset = -(255.0 / 127.0) * search_length(e, 0.0) + 3.25;
    return rt_metrics.x * offset + texcoord.x;
}

float search_x_right(vec2 texcoord, float end) {
    vec2 e = vec2(0.0, 1.0);
    while (texcoord.x < end && e.g > 0.8281 && e.r == 0.0) {
        e = textureLod(edges_tex, texcoord, 0.0).rg;
        texcoord = vec2(2.0, 0.0) * rt_metrics.xy + texcoord;
    }
    float offset = -(255.0 / 127.0) * search_length(e, 0.5) + 3.25;
    return -rt_metrics.x * offset + texcoord.x;
}

float search_y_up(vec2 texcoord, float end) {
    vec2 e = vec2(1.0, 0.0);
    while (texcoord.y > end && e.r > 0.8281 && e.g == 0.0) {
        e = textureLod(edges_tex, texcoord, 0.0).rg;
        texcoord = -vec2(0.0, 2.0) * rt_metrics.xy + texcoord;
    }
    float offset = -(255.0 / 127.0) * search_length(e.gr, 0.0) + 3.25;
    return rt_metrics.y * offset + texcoord.y;
}

float search_y_down(vec2 texcoord, float end) {
    vec2 e = vec2(1.0, 0.0);
    while (texcoord.y < end && e.r > 0.8281 && e.g == 0.0) {
        e = textureLod(edges_tex, texcoord, 0.0).rg;
        texcoord = vec2(0.0, 2.0) * rt_metrics.xy + texcoord;
    }
    float offset = -(255.0 / 127.0) * search_length(e.gr, 0.5) + 3.25;
    return -rt_metrics.y * offset + texcoord.y;
}

// The areas at each side of the current edge, from the distance and both crossing edges.
vec2 area(vec2 dist, float e1, float e2, float offset) {
    // Rounding prevents precision errors of bilinear filtering.
    vec2 texcoord = kAreaMaxDistance * round(4.0 * vec2(e1, e2)) + dist;
    texcoord = kAreaPixelSize * texcoord + 0.5 * kAreaPixelSize;
    texcoord.y = kAreaSubtexSize * offset + texcoord.y;
    return textureLod(area_tex, texcoord, 0.0).rg;
}

// ---- Corners ----

void detect_horizontal_corner_pattern(inout vec2 weights, vec4 texcoord, vec2 d) {
    if (smaa_extra.x >= 100.0) {
        return;
    }
    vec2 left_right = step(d.xy, d.yx);
    vec2 rounding = (1.0 - smaa_extra.x / 100.0) * left_right;
    rounding /= left_right.x + left_right.y; // less blending for pixels in the middle of a line

    vec2 factor = vec2(1.0);
    factor.x -= rounding.x * textureLodOffset(edges_tex, texcoord.xy, 0.0, ivec2(0, 1)).r;
    factor.x -= rounding.y * textureLodOffset(edges_tex, texcoord.zw, 0.0, ivec2(1, 1)).r;
    factor.y -= rounding.x * textureLodOffset(edges_tex, texcoord.xy, 0.0, ivec2(0, -2)).r;
    factor.y -= rounding.y * textureLodOffset(edges_tex, texcoord.zw, 0.0, ivec2(1, -2)).r;

    weights *= clamp(factor, 0.0, 1.0);
}

void detect_vertical_corner_pattern(inout vec2 weights, vec4 texcoord, vec2 d) {
    if (smaa_extra.x >= 100.0) {
        return;
    }
    vec2 left_right = step(d.xy, d.yx);
    vec2 rounding = (1.0 - smaa_extra.x / 100.0) * left_right;
    rounding /= left_right.x + left_right.y;

    vec2 factor = vec2(1.0);
    factor.x -= rounding.x * textureLodOffset(edges_tex, texcoord.xy, 0.0, ivec2(1, 0)).g;
    factor.x -= rounding.y * textureLodOffset(edges_tex, texcoord.zw, 0.0, ivec2(1, 1)).g;
    factor.y -= rounding.x * textureLodOffset(edges_tex, texcoord.xy, 0.0, ivec2(-2, 0)).g;
    factor.y -= rounding.y * textureLodOffset(edges_tex, texcoord.zw, 0.0, ivec2(-2, 1)).g;

    weights *= clamp(factor, 0.0, 1.0);
}

void main() {
    vec2 texcoord = in_uv;
    vec2 pixcoord = texcoord * rt_metrics.zw;
    // The reference's vertex shader: where the searches start (-0.25, -0.125 and so on, to fetch
    // four edges in a row with one bilinear sample) and where they end.
    vec4 offset0 = rt_metrics.xyxy * vec4(-0.25, -0.125, 1.25, -0.125) + texcoord.xyxy;
    vec4 offset1 = rt_metrics.xyxy * vec4(-0.125, -0.25, -0.125, 1.25) + texcoord.xyxy;
    vec4 offset2 = rt_metrics.xxyy * (vec4(-2.0, 2.0, -2.0, 2.0) * smaa_params.z) +
                   vec4(offset0.xz, offset1.yw);

    vec4 weights = vec4(0.0);
    vec2 e = textureLod(edges_tex, texcoord, 0.0).rg;

    if (e.g > 0.0) { // an edge at the north
        bool horizontal = true;
        if (smaa_params.w > 0.0) {
            // Diagonals have both a north and a west edge, so one side is enough to look for them.
            // A diagonal found has priority over horizontal and vertical processing.
            weights.rg = calculate_diag_weights(texcoord, e);
            horizontal = weights.r == -weights.g; // both zero
        }
        if (horizontal) {
            vec2 d;

            // The distance to the left.
            vec3 coords;
            coords.x = search_x_left(offset0.xy, offset2.x);
            coords.y = offset1.y; // texcoord.y - 0.25 * rt_metrics.y (the reference's @CROSSING_OFFSET)
            d.x = coords.x;

            // The left crossing edge; sampling at -0.25 tells the two edges apart.
            float e1 = textureLod(edges_tex, coords.xy, 0.0).r;

            // The distance to the right.
            coords.z = search_x_right(offset0.zw, offset2.y);
            d.y = coords.z;

            // Distances in pixels.
            d = abs(round(rt_metrics.zz * d - pixcoord.xx));

            // The area texture is compressed quadratically.
            vec2 sqrt_d = sqrt(d);

            // The right crossing edge.
            float e2 = textureLodOffset(edges_tex, coords.zy, 0.0, ivec2(1, 0)).r;

            weights.rg = area(sqrt_d, e1, e2, 0.0);

            coords.y = texcoord.y;
            detect_horizontal_corner_pattern(weights.rg, coords.xyzy, d);
        } else {
            e.r = 0.0; // skip the vertical processing
        }
    }

    if (e.r > 0.0) { // an edge at the west
        vec2 d;

        // The distance to the top.
        vec3 coords;
        coords.y = search_y_up(offset1.xy, offset2.z);
        coords.x = offset0.x; // texcoord.x - 0.25 * rt_metrics.x
        d.x = coords.y;

        float e1 = textureLod(edges_tex, coords.xy, 0.0).g;

        // The distance to the bottom.
        coords.z = search_y_down(offset1.zw, offset2.w);
        d.y = coords.z;

        d = abs(round(rt_metrics.ww * d - pixcoord.yy));
        vec2 sqrt_d = sqrt(d);

        float e2 = textureLodOffset(edges_tex, coords.xz, 0.0, ivec2(0, 1)).g;

        weights.ba = area(sqrt_d, e1, e2, 0.0);

        coords.x = texcoord.x;
        detect_vertical_corner_pattern(weights.ba, coords.xyxz, d);
    }

    out_weights = weights;
}
