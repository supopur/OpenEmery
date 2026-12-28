#version 450
#extension GL_GOOGLE_include_directive : require
// Light scattered towards the eye by fog and rain (docs/presentation.md "Lights", extras), at an
// eighth of the frame's size: halos around lamps, cones from headlights, glowing air under the
// street lamps. The view ray goes through the light grid's depth slices up to what it hits; a
// cluster's lights are added with the closed integral of 1 / distance^2 over the ray's piece in
// the slice, so there are no steps to see. The fixed lamps come from the lamp map, sampled along
// the last stretch of the ray.

#include "cluster_common.glsl"
#include "common.glsl"
#include "light_shapes.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D scene_distance; // from the eye
layout(set = 2, binding = 1) uniform sampler2DArray lamp_maps; // as in lighting.glsl

layout(std430, set = 2, binding = 2) readonly buffer LiveLights {
    LiveLight live_lights[];
};
layout(std430, set = 2, binding = 3) readonly buffer ClusterCounts {
    uint cluster_counts[];
};
layout(std430, set = 2, binding = 4) readonly buffer ClusterIndices {
    uint cluster_indices[];
};

layout(set = 3, binding = 0) uniform Fog {
    vec4 eye;           // xyz; w: scattering per world unit
    vec4 forward;       // xyz: the camera's; w: 1 when the light grid is filled
    vec4 right;         // xyz: from the middle of the view to its right edge, at depth 1;
                        // w: scattering of a beacon's beam per world unit (clear air too)
    vec4 up;            // the same, to its top edge
    uvec4 cluster_grid; // x, y: tiles; z: tile size (pixels)
    vec4 cluster_depth; // x: near, y: scale
    vec4 screen;        // xy: size of the frame
    vec4 lamp_map;      // as in lighting.glsl
    vec4 lamp_params;   // x: how much it shows, 0: none
};

const float HEAD_IN_AIR = 0.7; // the hot spot is above 1: a headlight's cone as bright as before

void main() {
    vec2 ndc = vec2(in_uv.x * 2.0 - 1.0, 1.0 - in_uv.y * 2.0);
    vec3 dir = normalize(forward.xyz + right.xyz * ndc.x + up.xyz * ndc.y);
    float per_depth = max(dot(dir, forward.xyz), 1e-3); // view depth per unit along the ray
    // The sky: as far as the fog reaches.
    float hit = min(textureLod(scene_distance, in_uv, 0.0).r, 20000.0);
    vec3 sum = vec3(0.0);
    vec3 beams = vec3(0.0);

    if (forward.w > 0.0) {
        uvec2 tile = min(uvec2(in_uv * screen.xy) / cluster_grid.z, cluster_grid.xy - 1u);
        float from = 0.0;
        for (uint s = 0u; s < uint(CLUSTER_SLICES) && from < hit; ++s) {
            float to = min(cluster_depth.x * exp2(float(s + 1u) / cluster_depth.y) / per_depth, hit);
            if (s == uint(CLUSTER_SLICES) - 1u) {
                to = hit;
            }
            uint c = (s * cluster_grid.y + tile.y) * cluster_grid.x + tile.x;
            uint count = min(cluster_counts[c], uint(CLUSTER_CAPACITY));
            for (uint i = 0u; i < count; ++i) {
                LiveLight l = live_lights[cluster_indices[c * uint(CLUSTER_CAPACITY) + i]];
                if ((int(l.color.a) & 7) == 4) {
                    continue; // a radiation quad lights surfaces only
                }
                vec3 d = l.position.xyz - eye.xyz;
                float along = dot(d, dir);
                // The point of the ray's piece nearest to the lamp.
                vec3 near = d - dir * clamp(along, from, to);
                float range2 = l.position.w * l.position.w;
                int code = int(l.color.a);
                if (eye.w <= 0.0 && code < 8) {
                    continue; // clear air: only the beacons' beams show
                }
                if (code >= 8 && right.w > 0.0) {
                    // A beacon's beam is narrow: look where the ray passes closest to its axis,
                    // and count that once, in the slice where it is.
                    vec3 axis = l.direction.xyz;
                    float b = dot(dir, axis), e = -dot(d, axis);
                    float denom = max(1.0 - b * b, 0.02);
                    float t = (b * e + along) / denom;
                    if (t >= from && t < to) {
                        vec3 p = eye.xyz + dir * t - l.position.xyz;
                        float out_along = max(dot(p, axis), 0.0);
                        float off = length(p - axis * out_along);
                        float radius = out_along * sqrt(max(1.0 - l.direction.w * l.direction.w, 0.0)) /
                                           max(l.direction.w, 0.2) +
                                       12.0;
                        float spread = off / radius;
                        float q = out_along * out_along / range2;
                        if (spread < 2.0 && q < 1.0) {
                            float crossed = min(2.0 * radius / sqrt(denom), 0.5 * l.position.w);
                            float window = 1.0 - q * q;
                            beams += l.color.rgb * (exp(-2.0 * spread * spread) * window * window * crossed /
                                                    (out_along * out_along + 0.01 * range2));
                        }
                    }
                }
                float q = dot(near, near) / range2;
                if (q >= 1.0) {
                    continue;
                }
                float beam = 1.0;
                if ((code & 7) == 1) {
                    beam = wide_gain(-normalize(near), l.direction.xyz);
                } else if ((code & 7) == 2) {
                    beam = linear_gain(-normalize(near), l.direction.xyz);
                } else if ((code & 7) == 3) {
                    // A headlight's shape has a sharp edge, so it is taken where the ray passes
                    // closest to the beam (a line just under the cut-off), not closest to the lamp:
                    // from the side the glow ends flat on top, from above it has the beam's spread.
                    vec3 axis = normalize(l.direction.xyz - vec3(0.0, 0.0, 0.07));
                    float b = dot(dir, axis);
                    float t = (along - b * dot(d, axis)) / max(1.0 - b * b, 0.02);
                    vec3 out_of = dir * clamp(t, from, to) - d; // from the lamp
                    beam = HEAD_IN_AIR * head_gain(normalize(out_of), l.direction.xyz, l.direction.w);
                } else if (l.direction.w > -1.5) {
                    beam = smoothstep(l.direction.w, mix(l.direction.w, 1.0, 0.75),
                                      dot(-normalize(near), l.direction.xyz));
                }
                float h2 = max(dot(d, d) - along * along, 0.0) + 0.002 * range2;
                float inv_h = inversesqrt(h2);
                float integral = (atan((to - along) * inv_h) - atan((from - along) * inv_h)) * inv_h;
                float window = 1.0 - q;
                sum += l.color.rgb * (window * window * beam * integral);
            }
            from = to;
        }
    }

    if (lamp_params.x > 0.0) {
        // The last stretch of the ray, up to about a lamp's height above what it hits.
        const int kSteps = 16;
        float top = 600.0;
        float length_in = min(top / max(-dir.z, 0.15), hit);
        float step_length = length_in / float(kSteps);
        float dither = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
        vec3 lamps = vec3(0.0);
        for (int i = 0; i < kSteps; ++i) {
            vec3 p = eye.xyz + dir * (hit - (float(i) + dither) * step_length);
            vec2 uv = (p.xy - lamp_map.xy) * lamp_map.zw;
            vec4 toward = textureLod(lamp_maps, vec3(uv, 1.0), 0.0);
            if (toward.w <= 0.0) {
                continue;
            }
            float below = toward.z / toward.w - p.z; // under the lamps here
            lamps += textureLod(lamp_maps, vec3(uv, 0.0), 0.0).rgb * clamp(below / 64.0, 0.0, 1.0);
        }
        // An irradiance, so without the lamp's distance: about as much as the lamps' own term.
        sum += lamps * (lamp_params.x * step_length * 1.5);
    }

    out_color = vec4(sum * eye.w + beams * right.w, 1.0);
}
