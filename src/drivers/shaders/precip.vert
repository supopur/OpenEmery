#version 450
#extension GL_GOOGLE_include_directive : require
// Falling rain and snow (render::PrecipFrame, docs/presentation.md "Weather"). Stateless like the
// fire particles: every drop or flake is computed from its index and the time, nothing is
// spawned or stored. One instance is one drop (a streak stretched along its velocity) or one flake
// (a camera-facing disc); six vertices make its quad. The particles live in a box that follows the
// camera's focus, as a periodic lattice in world space: a drop that leaves one side comes back
// on the other and never slides with the camera. Below the ground a drop is simply hidden by the
// scene (precip.frag compares with the scene's distance), so it "stops" at ground and roofs.
// Lit by the sun and sky, and by the few lights nearest to the focus (lamps, fires): a drop
// near a lamp glows, which bloom then spreads.

#include "common.glsl"

layout(set = 1, binding = 0) uniform PrecipCamera {
    mat4 view_projection;
    vec4 eye;        // xyz; w: time (s), wrapped at 600
    vec4 cam_right;  // xyz
    vec4 cam_up;     // xyz
    vec4 box_origin; // xyz: lowest corner; w: kind (0 rain, 1 snow)
    vec4 box_size;   // xyz; w: half extent on the ground
    vec4 focus;      // xyz; w: count (instance i shows min(1, count - i))
    vec4 phase;      // xyz: how far the lattice has moved; w: pixel size per unit of distance
    vec4 velocity;   // xyz: units per second; w: pixel size constant (orthographic)
    vec4 look;       // x: streak seconds; y: half width (rain) or radius (snow); z: opacity
    vec4 sun_dir;    // xyz: direction the sunlight travels
    vec4 sun_color;  // rgb
    vec4 ambient;    // rgb; w: light count
    vec4 light_pos[8];   // xyz, w: range
    vec4 light_color[8]; // rgb
};

layout(location = 0) out vec2 out_uv;
layout(location = 1) out vec4 out_color; // rgb: lit colour; a: opacity
layout(location = 2) flat out vec4 out_info; // x: kind
layout(location = 3) out vec3 out_world;

const float kTwoPi = 6.2831853;

void hide() {
    gl_Position = vec4(-2.0, -2.0, 0.0, 1.0);
    out_uv = vec2(0.0);
    out_color = vec4(0.0);
    out_info = vec4(0.0);
    out_world = vec3(0.0);
}

float rnd(uint h, uint k) {
    return hash01(h ^ (k * 0x9E3779B9u));
}

// x modulo s, always in 0 .. s.
vec3 wrap(vec3 x, vec3 s) {
    return x - s * floor(x / s);
}

// Light of the nearest few lights that reaches a point.
vec3 lamp_glow(vec3 p, float gain) {
    vec3 glow = vec3(0.0);
    int n = int(ambient.w);
    for (int i = 0; i < n; ++i) {
        float range = light_pos[i].w;
        float d = distance(p, light_pos[i].xyz);
        float a = clamp(1.0 - d / range, 0.0, 1.0);
        glow += light_color[i].rgb * (a * a);
    }
    return min(glow * gain, vec3(8.0));
}

void main() {
    uint instance = uint(gl_InstanceIndex);
    uint corner = uint(gl_VertexIndex);
    bool snow = box_origin.w > 0.5;
    float share = clamp(focus.w - float(instance), 0.0, 1.0);
    if (share <= 0.0) {
        hide();
        return;
    }
    uint h = hash_u32(instance * 0x9E3779B9u + (snow ? 0x85ebca6bu : 0x27d4eb2fu));
    vec3 size = box_size.xyz;
    vec3 r0 = vec3(rnd(h, 1u), rnd(h, 2u), rnd(h, 3u));
    vec3 pos = box_origin.xyz + wrap(r0 * size + phase.xyz - box_origin.xyz, size);
    float half_extent = box_size.w;
    float edge = max(abs(pos.x - focus.x), abs(pos.y - focus.y)) / half_extent;
    float vz = (pos.z - box_origin.z) / size.z;
    float fade = share * (1.0 - smoothstep(0.7, 1.0, edge)) * (1.0 - smoothstep(0.82, 0.92, vz));
    if (fade <= 0.002) {
        hide();
        return;
    }

    float w = eye.w * (kTwoPi / 600.0);
    float sparkle = 0.0;
    if (snow) {
        // A little sway; whole-number turns per 600 s so the wrap of the clock does not jump.
        float n1 = float(150u + uint(rnd(h, 4u) * 150.0)), n2 = float(150u + uint(rnd(h, 5u) * 150.0));
        float p1 = rnd(h, 6u) * kTwoPi, p2 = rnd(h, 7u) * kTwoPi;
        pos += vec3(sin(w * n1 + p1), sin(w * n2 + p2), 0.25 * sin(w * n2 + p1)) * (0.3 * 65.0);
        float n3 = float(60u + uint(rnd(h, 8u) * 200.0));
        sparkle = pow(0.5 + 0.5 * sin(w * n3 + rnd(h, 9u) * kTwoPi), 24.0);
    }

    float dist = distance(pos, eye.xyz);
    float pixel = phase.w * dist + velocity.w;
    float base = look.y * (snow ? (0.6 + 0.8 * rnd(h, 10u)) : 1.0);
    float width = max(base, pixel * (snow ? 0.9 : 0.6));
    // A particle thinner than a pixel is widened and made fainter (it keeps its energy, roughly).
    float opacity = look.z * fade * pow(clamp(base / width, 0.0, 1.0), snow ? 0.5 : 0.6);

    vec2 corners[6] = vec2[](vec2(-1, -1), vec2(1, -1), vec2(1, 1), vec2(-1, -1), vec2(1, 1), vec2(-1, 1));
    vec2 c = corners[corner];
    vec3 world;
    vec2 uv;
    if (snow) {
        world = pos + cam_right.xyz * (c.x * width) + cam_up.xyz * (c.y * width);
        uv = c * 0.5 + 0.5;
    } else {
        // The streak: its head at the drop, its tail up along the velocity; as long as the
        // streak seconds say, at least a few pixels.
        vec3 vel = velocity.xyz;
        float speed = length(vel);
        vec3 vv = vel / max(speed, 1e-3);
        float len = max(speed * look.x, pixel * 5.0);
        vec3 view_dir = normalize(pos - eye.xyz);
        vec3 side = cross(vv, view_dir);
        float sl = length(side);
        side = sl > 1e-3 ? side / sl : cam_right.xyz;
        float t = c.y * 0.5 + 0.5; // 0: head, 1: tail
        world = pos - vv * (len * t) + side * (c.x * width);
        uv = vec2(c.x * 0.5 + 0.5, t);
    }

    // Light: sky and sun (while it is up), lamps and fires near the drop.
    float sun_up = clamp(-sun_dir.z * 2.0, 0.0, 1.0);
    vec3 lit = ambient.rgb * (snow ? 1.35 : 1.1) + sun_color.rgb * (sun_up * (snow ? 0.75 : 0.45)) + vec3(0.012);
    vec3 glow = lamp_glow(pos, snow ? 1.4 : 1.0);
    vec3 color = lit + glow;
    if (snow) {
        color += (sun_color.rgb * sun_up + glow) * (5.0 * sparkle);
    }

    out_color = vec4(color, opacity);
    out_uv = uv;
    out_info = vec4(snow ? 1.0 : 0.0, 0.0, 0.0, 0.0);
    out_world = world;
    gl_Position = view_projection * vec4(world, 1.0);
}
