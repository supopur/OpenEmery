// Lights of vehicles and objects (render/lights.hpp, docs/presentation.md "Lights"): the light
// table, the object records and the flash curve. Vertex shaders only.
//
// A shader defines LIGHT_STORAGE, the binding of the first storage buffer (after its samplers),
// and a compute shader LIGHT_VIEW_SET, the set of its uniform buffers.

#include "common.glsl"

struct LightObject {
    vec4 rows[3];      // object to world
    uvec4 info;        // x: groups switched on (bit per model::LightGroup); y: first record of the set;
                       // z: seed of the object; w: its fixed lamps are in the lamp map
    vec4 since[3];     // per group: when it was switched on (s, modulo 1024)
    uvec4 disabled[2]; // bit per record of the set
};

struct LightRecord {
    vec4 position; // xyz: object space; w: corona size
    vec4 facing;   // xyz: outward; w: weight
    vec4 flash;    // x: rate (Hz); y: phase (cycles); z: threshold; w: flags (bits)
    uvec4 corona;  // x: texture layer
};

layout(std430, set = 0, binding = LIGHT_STORAGE) readonly buffer LightObjects {
    LightObject light_objects[];
};
layout(std430, set = 0, binding = LIGHT_STORAGE + 1) readonly buffer LightRecords {
    LightRecord light_records[];
};

#ifndef LIGHT_VIEW_SET
#define LIGHT_VIEW_SET 1
#endif
layout(set = LIGHT_VIEW_SET, binding = 0) uniform LightView {
    mat4 view_projection;
    vec4 eye;       // xyz
    vec4 cam_right; // xyz
    vec4 cam_up;    // xyz
    vec4 clock;     // x: time (s, modulo 1024); y: seconds per frame; z: night; w: flash speed
    vec4 pull;      // x: fraction of the distance, y: least (units): polygons towards the camera
    vec4 fog_range; // x: start, y: end (as lighting.glsl)
    vec4 screen;    // xy: 1 / target size
};

// 0: dark; else the level of the light (render::flash_level).
float light_level(LightRecord r, LightObject o, uint record) {
    uint flags = floatBitsToUint(r.flash.w);
    uint group = (flags >> 4) & 15u;
    uint schedule = (flags >> 8) & 3u;
    if (group == 0u) {
        if (schedule != 0u && clock.z == 0.0) {
            return 0.0;
        }
        if (schedule == 2u) { // at random: half of them, always the same ones
            uint h = o.info.z ^ ((record - o.info.y) * 2654435761u);
            h = (h ^ (h >> 16)) * 2146121773u;
            if (((h >> 15) & 1u) != 0u) {
                return 0.0;
            }
        }
    } else if ((o.info.x & (1u << group)) == 0u) {
        return 0.0;
    }
    uint local = record - o.info.y;
    if (local < 256u && (o.disabled[local >> 7][(local >> 5) & 3u] & (1u << (local & 31u))) != 0u) {
        return 0.0;
    }
    float rate = r.flash.x;
    if (rate <= 0.0) {
        return 1.0;
    }
    float t = mod((clock.x - o.since[group >> 2][group & 3u]) * clock.w, 1024.0);
    float s = sin(6.28318530718 * fract(rate * t + r.flash.y));
    float threshold = min(r.flash.z, cos(3.14159265359 * rate * clock.y));
    return s <= threshold ? 0.0 : ((flags & 1u) != 0u ? 1.0 : s);
}

vec3 light_world(LightObject o, vec3 p) {
    return transform_rows(o.rows[0], o.rows[1], o.rows[2], vec4(p, 1.0));
}

// 1 where fog starts, 0 where it is complete.
float light_clarity(float distance_to_eye) {
    float span = max(fog_range.y - fog_range.x, 1e-3);
    return 1.0 - clamp((distance_to_eye - fog_range.x) / span, 0.0, 1.0);
}
