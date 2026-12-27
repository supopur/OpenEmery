#version 450
#extension GL_GOOGLE_include_directive : require
// Falling rain and snow (render::PrecipFrame, docs/presentation.md "Weather"). Stateless like the
// fire particles: every drop or flake is computed from its cell, its index and the time, nothing is
// spawned or stored. One instance is one drop (a streak stretched along its velocity) or one flake
// (a camera-facing quad); four vertices make its quad (a triangle strip).
// World-stable: the world is tiled in cells of a constant size, and a cell's particles come from a
// hash of (cell x, cell y, index). The camera only decides which cells are drawn and how far out
// they fade (the CPU culls the cells against the view and thins the far ones), never where a
// particle is. Wind and fall move a particle inside its own cell (it wraps at the cell's sides and
// in z). The instances are exactly the visible cells' particles, listed in `cells`: a binary search
// finds an instance's cell.
// Hidden behind a surface, a particle is dropped here, with one read of the scene's distance at its
// own pixel (the fragment shader has no scene lookup): it "stops" at ground and roofs.
// Lit by the sun and sky, and by the few lights nearest to the focus. A flake is a small diffuse
// white thing, not a light: its colour stays well under the bloom threshold, except for a rare,
// tiny glint. A flake that would cover enough pixels takes the shape of a snowflake from an atlas
// (rotated, and slowly tumbling); a smaller one stays a soft dot.

#include "common.glsl"

layout(set = 0, binding = 0) uniform sampler2D scene_distance;
#define PRECIP_LAMPS 1
#define PRECIP_GRID 2

layout(set = 1, binding = 0) uniform PrecipCamera {
    mat4 view_projection;
    vec4 eye;        // xyz; w: time (s), wrapped at 600
    vec4 cam_right;  // xyz
    vec4 cam_up;     // xyz
    vec4 cell;       // x: cell size; y: box height; z: box bottom; w: kind (0 rain, 1 snow)
    vec4 counts;     // x: cells in the list; y: particles per cell at full density; zw: screen size (px)
    vec4 focus;      // xyz; w: pixels across from which a flake shows its shape
    vec4 phase;      // xyz: how far the wind has moved the particles in a cell; w: pixel size per unit of distance
    vec4 velocity;   // xyz: units per second; w: pixel size constant (orthographic)
    vec4 look;       // x: streak seconds; y: half width (rain) or radius (snow); z: opacity; w: colour cap
    vec4 limits;     // x: fade start; y: fade end (from the focus); z: near start; w: near end (from the eye)
    vec4 sun_dir;    // xyz: direction the sunlight travels
    vec4 sun_color;  // rgb
    vec4 ambient;    // rgb; w: light count
    vec4 light_pos[8];   // xyz, w: range
    vec4 light_color[8]; // rgb
    vec4 cells[169];  // x, y: the cell; z: its first instance; w: its particles (fractional)
    vec4 detail;      // x: detailed rain; y: light grid; z: strength of the lamp map; w: the grid's shape
    vec4 lamp_map;    // xy: origin; zw: 1 / size
};

#include "precip_light.glsl"

layout(location = 0) out vec2 out_uv;
layout(location = 1) out vec4 out_color; // rgb: lit colour; a: opacity
layout(location = 2) flat out float out_kind; // 0 rain streak, 1 snow dot, 2 snowflake shape, 3 detailed streak

const float kTwoPi = 6.2831853;

void hide() {
    gl_Position = vec4(-2.0, -2.0, 0.0, 1.0);
    out_uv = vec2(0.0);
    out_color = vec4(0.0);
    out_kind = 0.0;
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

    // The instance's cell: the last one whose first instance is not after it (eight steps for up to 256).
    int n = int(counts.x);
    int k = 0;
    for (int stride = 128; stride > 0; stride >>= 1) {
        if (k + stride < n && cells[k + stride].z <= float(instance)) {
            k += stride;
        }
    }
    vec4 cl = cells[k];
    uint j = instance - uint(cl.z);
    float share = clamp(cl.w - float(j), 0.0, 1.0);
    // Thinned cells (far from the eye) keep fewer particles; the rest are a little more opaque.
    float thin_boost = min(counts.y / max(cl.w, 1e-3), 2.0);
    // The particle's own numbers: its cell and its index in it, nothing of the camera.
    ivec2 c2 = ivec2(cl.xy);
    uint h = hash_u32(uint(c2.x) * 73856093u ^ uint(c2.y) * 19349663u ^ (j + 1u) * 0x9E3779B9u ^
                      (snow ? 0x85ebca6bu : 0x27d4eb2fu));
    vec3 r0 = vec3(rnd(h, 1u), rnd(h, 2u), rnd(h, 3u));
    vec3 pos = vec3(vec2(c2) * cell.x + vec2(wrap(r0.x * cell.x + phase.x, cell.x),
                                              wrap(r0.y * cell.x + phase.y, cell.x)),
                    // Height modulo the box, counted from the world's zero, not from the box bottom
                    // (which follows the focus' height in steps): a step of the box moves no particle.
                    cell.z + wrap(r0.z * cell.y + phase.z - cell.z, cell.y));
    float away = distance(pos.xy, focus.xy);
    float vz = (pos.z - cell.z) / cell.y;
    float fade = share * (1.0 - smoothstep(limits.x, limits.y, away)) * (1.0 - smoothstep(0.82, 0.92, vz));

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

    // Behind a surface? One read of the scene's distance at the particle's own pixel.
    vec4 clip = view_projection * vec4(pos, 1.0);
    if (clip.w > 0.0) {
        vec2 ndc = clip.xy / clip.w;
        ivec2 px = clamp(ivec2(vec2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5) * counts.zw), ivec2(0),
                         ivec2(counts.zw) - 1);
        float scene = texelFetch(scene_distance, px, 0).r;
        fade *= clamp((scene - dist) / 30.0 + 0.25, 0.0, 1.0);
    }
    if (fade <= 0.002) {
        hide();
        return;
    }

    float pixel = phase.w * dist + velocity.w;
    // A flake is a 2.5 to 6 cm aggregate; on screen at least 1.4 pixels and at most 12. A particle thinner
    // than a pixel is widened and made fainter (it keeps its energy, roughly).
    float base = look.y * (snow ? (0.6 + 0.8 * rnd(h, 10u)) : 1.0);
    float width = snow ? clamp(base, pixel * 0.7, pixel * 10.0) : max(base, pixel * 0.6);
    float opacity = look.z * fade * thin_boost * pow(clamp(base / width, 0.0, 1.0), snow ? 0.35 : 0.6);
    // Shape only when the flake really covers enough pixels (its true size, before the clamp up).
    // From about 6 pixels across a flake shows its arms (the atlas has mip levels, so they hold up).
    bool shaped = snow && width * 2.0 >= pixel * focus.w;

    vec2 corners[4] = vec2[](vec2(-1, -1), vec2(1, -1), vec2(-1, 1), vec2(1, 1));
    vec2 c = corners[corner];
    vec3 world;
    if (!snow && detail.x > 0.5) {
        // Detailed rain, as a camera sees it: a drop of 1.5 to 5 mm smeared over the time the shutter is
        // open. Most drops are small, slow and hardly seen, a few are big and bright. A streak is thinner
        // than a pixel almost everywhere: it is drawn a pixel wide and as much fainter. Close to the lens
        // drops are out of focus, wide and pale.
        float big = rnd(h, 20u);
        big *= big;
        vec3 vel = velocity.xyz * (0.6 + 0.5 * big);
        vel.xy += (vec2(rnd(h, 21u), rnd(h, 22u)) - 0.5) * (0.05 * abs(vel.z)); // gusts between the drops
        float speed = length(vel);
        vec3 vv = vel / max(speed, 1e-3);
        float len = min(max(speed * look.x, pixel * 4.0), dist * 0.12);
        vec3 ray = (pos - eye.xyz) / max(dist, 1e-3);
        vec3 side_dir = cross(vv, ray);
        float sl = length(side_dir);
        side_dir = sl > 1e-3 ? side_dir / sl : cam_right.xyz;
        float half_width = look.y * (0.45 + 1.1 * big);
        float blur = pixel * 5.0 * clamp(1.0 - dist / (14.0 * 65.0), 0.0, 1.0);
        float wide = max(half_width, pixel * 0.62) + blur;
        float strength = look.z * fade * thin_boost * (0.3 + 0.7 * big) * pow(half_width / wide, 0.55);
        world = pos - vv * (len * (c.y * 0.5 + 0.5)) + side_dir * (c.x * wide);
        // A drop shows the sky and the street upside down: brighter than a dark wall, lost against a
        // bright one. Lamps behind it flash through it.
        float up_sun = clamp(-sun_dir.z * 2.0, 0.0, 1.0);
        vec3 sky = ambient.rgb * 1.45 + sun_color.rgb * (up_sun * 0.35) + vec3(0.005);
        vec3 lit = min(sky, vec3(look.w)) + min(light_in_air(pos, ray) * 1.6, vec3(1.8 * look.w));
        out_color = vec4(lit, strength);
        out_uv = c * 0.5 + 0.5;
        out_kind = 3.0 + 0.9 * rnd(h, 23u);
        gl_Position = view_projection * vec4(world, 1.0);
        return;
    }
    vec2 uv = c * 0.5 + 0.5;
    float kind = 0.0;
    if (snow) {
        vec2 local = c;
        kind = 1.0;
        if (shaped) {
            // A shape from the atlas (8 x 8), turned about the view axis, slowly spinning and
            // tumbling: the quad is squeezed along one axis by |cos| of an angle that turns.
            uint cell_pick = uint(rnd(h, 13u) * 64.0);
            float spin = (float(int(rnd(h, 14u) * 80.0)) - 40.0) * w;
            float angle = rnd(h, 11u) * kTwoPi + spin;
            float tumble = max(0.3, abs(cos(w * float(40u + uint(rnd(h, 15u) * 60.0)) + rnd(h, 16u) * kTwoPi)));
            local = vec2(c.x, c.y * tumble);
            local = vec2(cos(angle) * local.x - sin(angle) * local.y, sin(angle) * local.x + cos(angle) * local.y);
            uv = (vec2(float(cell_pick & 7u), float(cell_pick >> 3u)) + uv) * 0.125;
            kind = 2.0;
        }
        world = pos + cam_right.xyz * (local.x * width) + cam_up.xyz * (local.y * width);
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
    out_kind = kind;
    gl_Position = view_projection * vec4(world, 1.0);
}
