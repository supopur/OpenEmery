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
    uvec4 sidecar;     // x: sidecar groups on; y: floatBits of its pattern clock's offset (s); z: ray source
    vec4 beacons[2];   // angle of each beacon's first beam (radians)
    vec4 shadow;       // xyz: where its shadows are cast from; w: slot + 1, 0: none
};

struct LightRecord {
    vec4 position; // xyz: object space; w: corona size
    vec4 facing;   // xyz: outward; w: weight
    vec4 flash;    // x: rate (Hz); y: phase (cycles); z: threshold; w: flags (bits)
    uvec4 corona;  // x: texture layer; y: first rule | count << 20; z: rise | fall << 16; w: tint
};

struct LightRule { // render::LightRuleGpu
    uint what;     // group bit | wig-wag << 8 (5: hidden, a beacon is in its place) | steps << 16
    uint on_low;
    uint on_high;
    float frequency; // of the whole pattern (Hz)
};

// render::kRecord*
#define RECORD_FULL 1u
#define RECORD_OWNED 2u
#define RECORD_BEACON 4u

layout(std430, set = 0, binding = LIGHT_STORAGE) readonly buffer LightObjects {
    LightObject light_objects[];
};
layout(std430, set = 0, binding = LIGHT_STORAGE + 1) readonly buffer LightRecords {
    LightRecord light_records[];
};
layout(std430, set = 0, binding = LIGHT_STORAGE + 2) readonly buffer LightRules {
    LightRule light_rules[];
};

#ifndef LIGHT_VIEW_SET
#define LIGHT_VIEW_SET 1
#endif
layout(set = LIGHT_VIEW_SET, binding = 0) uniform LightView {
    mat4 view_projection;
    vec4 eye;       // xyz
    vec4 cam_right; // xyz
    vec4 cam_up;    // xyz
    vec4 clock;     // x: time (s, modulo 1024); y: seconds per frame; z: night (2: and no random windows); w: flash speed
    vec4 pull;      // x: fraction of the distance, y: least (units): polygons towards the camera;
                    // z: beacons are on
    vec4 fog_range; // x: start, y: end (as lighting.glsl)
    vec4 screen;    // xy: 1 / target size
};

// The record's own flash at time t (render::flash_level).
float flash_at(LightRecord r, uint flags, float t) {
    float rate = r.flash.x;
    if (rate <= 0.0) {
        return 1.0;
    }
    float s = sin(6.28318530718 * fract(rate * t + r.flash.y));
    float threshold = min(r.flash.z, cos(3.14159265359 * rate * clock.y));
    return s <= threshold ? 0.0 : ((flags & RECORD_FULL) != 0u ? 1.0 : s);
}

bool step_on(LightRule rule, uint step) {
    return ((step < 32u ? rule.on_low >> step : rule.on_high >> (step - 32u)) & 1u) != 0u;
}

// A lamp of a step pattern at time t; `smoothing`: a filament's rise and fall.
float step_at(LightRule rule, uint steps, uint smoothing, float t) {
    float at = fract(rule.frequency * t) * float(steps);
    uint step = min(uint(at), steps - 1u);
    bool on = step_on(rule, step);
    // A step shorter than a frame is not to be missed.
    if (!on && rule.frequency * float(steps) * clock.y > 1.0) {
        on = step_on(rule, (step + steps - 1u) % steps);
    }
    if (smoothing == 0u) {
        return on ? 1.0 : 0.0;
    }
    uint back = 1u; // steps ago that it last changed
    while (back < steps && step_on(rule, (step + steps - back) % steps) == on) {
        ++back;
    }
    if (back == steps) {
        return on ? 1.0 : 0.0; // never changes
    }
    float since_change = (at - float(step) + float(back - 1u)) / (rule.frequency * float(steps));
    float rise = float(smoothing & 0xffffu) * (2.0 / 65535.0);
    float fall = float(smoothing >> 16) * (2.0 / 65535.0);
    return on ? clamp(since_change / max(rise, 1e-3), 0.0, 1.0)
              : clamp(1.0 - since_change / max(fall, 1e-3), 0.0, 1.0);
}

// A wig-wag row leaves its lamp to the blinker or the brake while they work.
bool wigwag_paused(uint wigwag, uint groups) {
    uint left = 1u << 8, right = 1u << 9, brake = 1u << 1;
    uint stops = wigwag == 1u ? left : wigwag == 2u ? right : wigwag == 3u ? left | brake : right | brake;
    return (groups & stops) != 0u;
}

// 0: dark; else the level of the light.
float light_level(LightRecord r, LightObject o, uint record) {
    uint flags = floatBitsToUint(r.flash.w);
    uint group = (flags >> 4) & 15u;
    uint schedule = (flags >> 8) & 3u;
    uint local = record - o.info.y;
    if (local < 256u && (o.disabled[local >> 7][(local >> 5) & 3u] & (1u << (local & 31u))) != 0u) {
        return 0.0;
    }
    if ((flags & RECORD_BEACON) != 0u && pull.z == 0.0) {
        return 0.0;
    }
    // A light sidecar's groups, the highest priority first.
    uint count = r.corona.y >> 20;
    uint first = r.corona.y & 0xfffffu;
    for (uint i = 0u; i < count; ++i) {
        LightRule rule = light_rules[first + i];
        if ((o.sidecar.x & (1u << (rule.what & 31u))) == 0u) {
            continue;
        }
        uint wigwag = (rule.what >> 8) & 15u;
        if (wigwag == 5u) {
            if (pull.z != 0.0) {
                return 0.0;
            }
            continue;
        }
        if (wigwag != 0u && wigwag_paused(wigwag, o.info.x)) {
            break;
        }
        // Patterns run on the game's clock, the same for everyone who is watching.
        float t = mod((clock.x + uintBitsToFloat(o.sidecar.y)) * clock.w, 1024.0);
        uint steps = rule.what >> 16;
        return steps == 0u ? flash_at(r, flags, t) : step_at(rule, steps, r.corona.z, t);
    }
    if ((flags & RECORD_OWNED) != 0u) {
        return 0.0;
    }
    if (group == 0u) {
        if (schedule != 0u && clock.z == 0.0) {
            return 0.0;
        }
        if (schedule == 2u) { // at random: half of them, always the same ones
            if (clock.z > 1.5) { // the night windows light the city by their own schedule
                return 0.0;
            }
            uint h = o.info.z ^ ((record - o.info.y) * 2654435761u);
            h = (h ^ (h >> 16)) * 2146121773u;
            if (((h >> 15) & 1u) != 0u) {
                return 0.0;
            }
        }
    } else if ((o.info.x & (1u << group)) == 0u) {
        return 0.0;
    }
    if (r.flash.x <= 0.0) {
        return 1.0;
    }
    return flash_at(r, flags, mod((clock.x - o.since[group >> 2][group & 3u]) * clock.w, 1024.0));
}

// The direction of the beam `beam` of a beacon record, in object space.
float beacon_turn(LightObject o, LightRecord r) {
    uint slot = uint(r.flash.y) & 15u;
    return o.beacons[slot >> 2][slot & 3u];
}

vec3 light_world(LightObject o, vec3 p) {
    return transform_rows(o.rows[0], o.rows[1], o.rows[2], vec4(p, 1.0));
}

// 1 where fog starts, 0 where it is complete.
float light_clarity(float distance_to_eye) {
    float span = max(fog_range.y - fog_range.x, 1e-3);
    return 1.0 - clamp((distance_to_eye - fog_range.x) / span, 0.0, 1.0);
}
