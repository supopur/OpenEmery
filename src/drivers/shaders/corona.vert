#version 450
#extension GL_GOOGLE_include_directive : require
// Coronas: one instance per light slot, six vertices each. Instances come in blocks of 16
// (render::kLightBlock), each naming an object and its first corona record. A corona is a sprite
// sized in the world, drawn over everything; the whole sprite fades with how much of its centre
// the scene hides, and lamps seen from behind fade out.

#define LIGHT_STORAGE 1
#include "light_common.glsl"

layout(set = 0, binding = 0) uniform sampler2D scene_distance;

struct LightBlock {
    uint object;
    uint first_record;
    uint count;
    uint pad;
};
layout(std430, set = 0, binding = LIGHT_STORAGE + 3) readonly buffer LightBlocks {
    LightBlock blocks[];
};

layout(location = 0) out vec3 out_uv; // z: layer
layout(location = 1) flat out float out_strength;
layout(location = 2) flat out vec3 out_tint;

void hide() {
    gl_Position = vec4(-2.0, -2.0, 0.0, 1.0);
    out_uv = vec3(0.0);
    out_strength = 0.0;
    out_tint = vec3(1.0);
}

void main() {
    uint instance = uint(gl_InstanceIndex);
    LightBlock b = blocks[instance >> 4];
    uint slot = instance & 15u;
    if (slot >= b.count) {
        hide();
        return;
    }
    uint record = b.first_record + slot;
    LightObject o = light_objects[b.object];
    LightRecord r = light_records[record];
    float level = light_level(r, o, record);
    if (level <= 0.0) {
        hide();
        return;
    }
    vec3 position = light_world(o, r.position.xyz);
    vec3 to_eye = eye.xyz - position;
    float d = max(length(to_eye), 1.0);
    float strength = level * light_clarity(d);
    if (r.facing.w > 0.0) {
        vec3 out_of_body = vec3(dot(o.rows[0].xyz, r.facing.xyz), dot(o.rows[1].xyz, r.facing.xyz),
                                dot(o.rows[2].xyz, r.facing.xyz));
        strength *= mix(1.0, smoothstep(-0.35, 0.0, dot(out_of_body, to_eye / d)), r.facing.w);
    }
    float size = r.position.w;
    uint flags = floatBitsToUint(r.flash.w);
    if ((flags & RECORD_BEACON) != 0u) {
        // Dim from the side, flaring as a beam sweeps past the camera.
        float angle = beacon_turn(o, r);
        uint beams = max(uint(r.flash.y) >> 4, 1u);
        float flare = 0.0;
        for (uint beam = 0u; beam < beams; ++beam) {
            float a = angle + 6.28318530718 * float(beam) / float(beams);
            vec3 local = vec3(cos(a), sin(a), 0.0);
            vec2 aim = vec2(dot(o.rows[0].xyz, local), dot(o.rows[1].xyz, local));
            float facing = dot(aim, to_eye.xy) / max(length(aim) * length(to_eye.xy), 1e-3);
            flare = max(flare, pow(max(facing, 0.0), 12.0));
        }
        strength *= 0.3 + 1.7 * flare;
        size *= 1.0 + 1.4 * flare;
    }
    vec4 centre = view_projection * vec4(position, 1.0);
    if (centre.w <= 0.0 || strength <= 0.0) {
        hide();
        return;
    }
    // Visibility of the lamp: taps of the scene's distance at its centre and a little around it.
    // Lamps sit on or just inside the body, hence the tolerance.
    vec4 reach = view_projection * vec4(position + cam_right.xyz * (size * 0.2), 1.0);
    vec2 uv = centre.xy / centre.w * vec2(0.5, -0.5) + 0.5;
    float radius = max(abs(reach.x / reach.w - centre.x / centre.w) * 0.5, screen.x);
    vec2 aspect = vec2(1.0, screen.y / screen.x);
    float tolerance = 12.0 + 0.25 * size;
    const vec2 taps[5] = vec2[](vec2(0.0), vec2(-0.7, -0.7), vec2(0.7, -0.7), vec2(-0.7, 0.7), vec2(0.7, 0.7));
    float seen = 0.0;
    for (int i = 0; i < 5; ++i) {
        float scene = textureLod(scene_distance, uv + taps[i] * radius * aspect, 0.0).r;
        seen += scene + tolerance >= d ? 0.2 : 0.0;
    }
    strength *= seen;
    if (strength <= 0.0) {
        hide();
        return;
    }
    const vec2 corners[6] = vec2[](vec2(-1, -1), vec2(1, -1), vec2(1, 1), vec2(-1, -1), vec2(1, 1), vec2(-1, 1));
    vec2 c = corners[gl_VertexIndex];
    vec3 world = position + (cam_right.xyz * c.x + cam_up.xyz * c.y) * (size * 0.5);
    gl_Position = view_projection * vec4(world, 1.0);
    out_uv = vec3(c.x * 0.5 + 0.5, 0.5 - c.y * 0.5, float(r.corona.x));
    out_strength = strength;
    out_tint = unpackUnorm4x8(r.corona.w).rgb;
}
