#version 450
#extension GL_GOOGLE_include_directive : require
// Falling rain and snow (render::PrecipFrame, docs/presentation.md "Weather"). Stateless like the
// fire particles: every drop or flake is computed from its cell, its index and the time, nothing is
// spawned or stored. One instance is one drop (a streak stretched along its velocity) or one flake
// (a camera-facing disc); six vertices make its quad.
// World-stable: the world is tiled in cells of a constant size, and a cell's particles come from a
// hash of (cell x, cell y, index). The camera only decides which cells around the focus are drawn
// and how far out they fade, never where a particle is. Wind and fall move a particle inside its own
// cell (it wraps at the cell's sides and in z). Below the ground a drop is simply hidden by the
// scene (precip.frag compares with the scene's distance), so it "stops" at ground and roofs.
// Lit by the sun and sky, and by the few lights nearest to the focus (lamps, fires). A flake is a
// small diffuse white thing, not a light: its colour stays well under the bloom threshold, except
// for a rare, tiny glint.

#include "common.glsl"

layout(set = 1, binding = 0) uniform PrecipCamera {
    mat4 view_projection;
    vec4 eye;        // xyz; w: time (s), wrapped at 600
    vec4 cam_right;  // xyz
    vec4 cam_up;     // xyz
    vec4 cell;       // x: cell size; y: box height; z: box bottom; w: kind (0 rain, 1 snow)
    vec4 grid;       // x, y: first cell (whole numbers); z: cells per side; w: particles per cell (slots)
    vec4 focus;      // xyz; w: particles per cell (fractional: particle j shows with min(1, w - j))
    vec4 phase;      // xyz: how far the wind has moved the particles in a cell; w: pixel size per unit of distance
    vec4 velocity;   // xyz: units per second; w: pixel size constant (orthographic)
    vec4 look;       // x: streak seconds; y: half width (rain) or radius (snow); z: opacity; w: colour cap
    vec4 limits;     // x: fade start; y: fade end (from the focus); z: near start; w: near end (from the eye)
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
float wrap(float x, float s) {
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
    return min(glow * gain, vec3(1.0));
}

void main() {
    uint instance = uint(gl_InstanceIndex);
    uint corner = uint(gl_VertexIndex);
    bool snow = cell.w > 0.5;
    uint slots = uint(grid.w);
    uint side = uint(grid.z);
    uint cell_i = instance / slots;
    uint j = instance - cell_i * slots;
    float share = clamp(focus.w - float(j), 0.0, 1.0);
    if (share <= 0.0) {
        hide();
        return;
    }
    // The particle's own numbers: its cell and its index in it, nothing of the camera.
    ivec2 c2 = ivec2(int(grid.x) + int(cell_i % side), int(grid.y) + int(cell_i / side));
    uint h = hash_u32(uint(c2.x) * 73856093u ^ uint(c2.y) * 19349663u ^ (j + 1u) * 0x9E3779B9u ^
                      (snow ? 0x85ebca6bu : 0x27d4eb2fu));
    vec3 r0 = vec3(rnd(h, 1u), rnd(h, 2u), rnd(h, 3u));
    vec3 pos = vec3(vec2(c2) * cell.x + vec2(wrap(r0.x * cell.x + phase.x, cell.x),
                                              wrap(r0.y * cell.x + phase.y, cell.x)),
                    cell.z + wrap(r0.z * cell.y + phase.z, cell.y));
    float away = distance(pos.xy, focus.xy);
    float vz = (pos.z - cell.z) / cell.y;
    float fade = share * (1.0 - smoothstep(limits.x, limits.y, away)) * (1.0 - smoothstep(0.82, 0.92, vz));
    if (fade <= 0.002) {
        hide();
        return;
    }

    float w = eye.w * (kTwoPi / 600.0);
    float glint = 0.0;
    if (snow) {
        // A little sway; whole-number turns per 600 s so the wrap of the clock does not jump.
        float n1 = float(150u + uint(rnd(h, 4u) * 150.0)), n2 = float(150u + uint(rnd(h, 5u) * 150.0));
        float p1 = rnd(h, 6u) * kTwoPi, p2 = rnd(h, 7u) * kTwoPi;
        pos += vec3(sin(w * n1 + p1), sin(w * n2 + p2), 0.25 * sin(w * n2 + p1)) * (0.3 * 65.0);
        // A rare, short glint: one flake in thirty, for a fraction of a second each few seconds.
        if (rnd(h, 8u) > 0.967) {
            float n3 = float(100u + uint(rnd(h, 9u) * 200.0));
            glint = pow(max(sin(w * n3 + rnd(h, 12u) * kTwoPi), 0.0), 48.0);
        }
    }

    float dist = distance(pos, eye.xyz);
    // Nothing in front of the lens: gone within the near start, fully there from the near end.
    fade *= smoothstep(limits.z, limits.w, dist);
    if (fade <= 0.002) {
        hide();
        return;
    }
    float pixel = phase.w * dist + velocity.w;
    // A flake is 1 to 2 cm across; on screen it is at least a pixel and at most a few. A particle
    // thinner than a pixel is widened and made fainter (it keeps its energy, roughly).
    float base = look.y * (snow ? (0.7 + 0.6 * rnd(h, 10u)) : 1.0);
    float width = snow ? clamp(base, pixel * 0.7, pixel * 2.0) : max(base, pixel * 0.6);
    float opacity = look.z * fade * pow(clamp(base / width, 0.0, 1.0), snow ? 0.35 : 0.6);

    vec2 corners[6] = vec2[](vec2(-1, -1), vec2(1, -1), vec2(1, 1), vec2(-1, -1), vec2(1, 1), vec2(-1, 1));
    vec2 c = corners[corner];
    vec3 world;
    vec2 uv;
    if (snow) {
        world = pos + cam_right.xyz * (c.x * width) + cam_up.xyz * (c.y * width);
        uv = c * 0.5 + 0.5;
    } else {
        // The streak: its head at the drop, its tail up along the velocity; as long as the
        // streak seconds say, at least a few pixels, at most a fraction of the distance.
        vec3 vel = velocity.xyz;
        float speed = length(vel);
        vec3 vv = vel / max(speed, 1e-3);
        float len = min(max(speed * look.x, pixel * 5.0), dist * 0.08);
        vec3 view_dir = normalize(pos - eye.xyz);
        vec3 side_dir = cross(vv, view_dir);
        float sl = length(side_dir);
        side_dir = sl > 1e-3 ? side_dir / sl : cam_right.xyz;
        float t = c.y * 0.5 + 0.5; // 0: head, 1: tail
        world = pos - vv * (len * t) + side_dir * (c.x * width);
        uv = vec2(c.x * 0.5 + 0.5, t);
    }

    // Light. Rain is thin and clear: sky, sun while it is up, and the nearby lamps. A flake is a
    // white diffuse bit of ice (albedo 0.8) lit by the same, never a light of its own: the lamp term
    // has a small gain, the sum is capped under the bloom threshold, and only a glint goes past it.
    float sun_up = clamp(-sun_dir.z * 2.0, 0.0, 1.0);
    vec3 color;
    if (snow) {
        vec3 lit = ambient.rgb + sun_color.rgb * (sun_up * 0.75) + lamp_glow(pos, 0.4);
        color = min(0.8 * lit + vec3(0.006), vec3(look.w)) + vec3(1.0, 1.0, 1.1) * (glint * 0.9);
        color = min(color, vec3(1.5));
    } else {
        vec3 lit = ambient.rgb * 1.1 + sun_color.rgb * (sun_up * 0.45) + lamp_glow(pos, 0.5) + vec3(0.012);
        color = min(lit, vec3(look.w));
    }

    out_color = vec4(color, opacity);
    out_uv = uv;
    out_info = vec4(snow ? 1.0 : 0.0, 0.0, 0.0, 0.0);
    out_world = world;
    gl_Position = view_projection * vec4(world, 1.0);
}
