// The light that falls on drops and spray in the air (render::PrecipFrame::detailed): every lamp of the
// map and every vehicle's lights, not only the few nearest to the focus. The includer defines
// PRECIP_LAMPS and PRECIP_GRID, the vertex shader's slots of the lamp map and of the light grid's three
// buffers, and has `detail` and `lamp_map` in its uniform block.
#include "cluster_common.glsl"
#include "light_shapes.glsl"

layout(set = 0, binding = PRECIP_LAMPS) uniform sampler2DArray lamp_maps;
layout(std430, set = 0, binding = PRECIP_GRID) readonly buffer LiveLights { LiveLight live_lights[]; };
layout(std430, set = 0, binding = PRECIP_GRID + 1) readonly buffer GroundCounts { uint ground_counts[]; };
layout(std430, set = 0, binding = PRECIP_GRID + 2) readonly buffer GroundIndices { uint ground_indices[]; };

const uint kDropLights = 24u; // of a cell: a drop is not worth more

// Water bends light forward: a drop between the eye and a lamp lights up, one beside or in front of
// it only glimmers. `c`: the cosine between the line of sight and the way on to the lamp.
float drop_phase(float c) {
    float f = max(c, 0.0);
    f *= f;
    return 0.35 + 2.2 * f * f;
}

// `ray`: unit, from the eye to the point.
vec3 light_in_air(vec3 p, vec3 ray) {
    vec3 sum = vec3(0.0);
    if (detail.y > 0.5) {
        uint c = ground_cell(p.xy, uint(detail.w));
        uint count = min(ground_counts[c], kDropLights);
        for (uint i = 0u; i < count; ++i) {
            uint index = ground_indices[c * (GROUND_CAPACITY / 2u) + (i >> 1)] >> ((i & 1u) << 4) & 0xffffu;
            LiveLight l = live_lights[index];
            if ((int(l.color.a) & 7) == 4) {
                continue; // a radiation quad lights surfaces only
            }
            vec3 d = l.position.xyz - p;
            float range2 = l.position.w * l.position.w;
            float dist2 = dot(d, d);
            if (dist2 >= range2) {
                continue;
            }
            vec3 to_light = d * inversesqrt(max(dist2, 1e-4));
            int shape = int(l.color.a) & 7;
            float beam = 1.0;
            if (l.direction.w > -1.5 || shape != 0) {
                beam = shape == 1   ? wide_gain(-to_light, l.direction.xyz)
                       : shape == 2 ? linear_gain(-to_light, l.direction.xyz)
                       : shape == 3 ? head_gain(-to_light, l.direction.xyz, l.direction.w)
                                    : smoothstep(l.direction.w, mix(l.direction.w, 1.0, 0.75),
                                                 dot(-to_light, l.direction.xyz));
            }
            float q = dist2 / range2;
            float window = clamp(1.0 - q * q, 0.0, 1.0);
            sum += l.color.rgb * (window * window * beam * drop_phase(dot(ray, to_light)) /
                                  (dist2 + fract(l.color.a) * range2));
        }
    }
    if (detail.z > 0.0) { // the street lamps, baked over the map
        vec2 uv = (p.xy - lamp_map.xy) * lamp_map.zw;
        vec4 toward = textureLod(lamp_maps, vec3(uv, 1.0), 0.0);
        if (toward.w > 0.0) {
            vec3 to = toward.xyz / toward.w;
            to.z -= p.z;
            float below = clamp(1.0 + to.z / 64.0, 0.0, 1.0); // dark above the lamps
            sum += textureLod(lamp_maps, vec3(uv, 0.0), 0.0).rgb *
                   (detail.z * below * drop_phase(dot(ray, normalize(to + vec3(0.0, 0.0, 1e-3)))));
        }
    }
    return sum;
}
