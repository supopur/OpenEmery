#version 450
#extension GL_GOOGLE_include_directive : require
// Rain splashes (render::PrecipFrame::splash_*, docs/presentation.md "Weather"): faint specks where
// the rain hits whatever faces up, ground, roofs and car roofs alike. World-stable: the world is
// tiled in cells of `sun_dir.w` units; a square of `sun_color.w` cells each side around the focus
// is drawn, a few slots each. A slot's splash in a cycle sits at a point of its cell picked from a
// hash of (cell, slot, cycle), so a splash stays where it is when the camera moves. Its height is
// found in the scene's distance: walking down a vertical line through the point until it goes
// behind what the camera sees, then halving the step. A point that ends hidden behind something
// else (a wall in front) or on a slope shows nothing. Stateless: nothing is stored between frames.

#include "common.glsl"

layout(set = 0, binding = 0) uniform sampler2D scene_distance;

layout(set = 1, binding = 0) uniform SplashCamera {
    mat4 view_projection;
    vec4 eye;     // xyz; w: time (s), wrapped at 600
    vec4 forward; // xyz; w: a slot's chance of a splash in a cycle
    vec4 right;   // xyz; w: tan of half the horizontal field of view
    vec4 up;      // xyz; w: tan of half the vertical field of view
    vec4 screen;  // xy: size in pixels; z: life (s; divides 600); w: size of a splash (units)
    vec4 focus;   // xyz; w: fade distance (unused here)
    vec4 sun_dir;   // xyz; w: splash cell size (units)
    vec4 sun_color; // rgb; w: cells each side
    vec4 ambient; // rgb; w: light count
    vec4 pixel;   // x: pixel size per unit of distance; y: opacity; z, w: near fade (units)
    vec4 light_pos[8];
    vec4 light_color[8];
};

layout(location = 0) out vec2 out_uv;
layout(location = 1) out vec4 out_color; // rgb: lit colour; a: opacity
layout(location = 2) flat out vec4 out_info; // x: age 0..1

void hide() {
    gl_Position = vec4(-2.0, -2.0, 0.0, 1.0);
    out_uv = vec2(0.0);
    out_color = vec4(0.0);
    out_info = vec4(0.0);
}

float rnd(uint h, uint k) {
    return hash01(h ^ (k * 0x9E3779B9u));
}

const float kUnitsPerMetre = 65.0;

// The world point seen at pixel p (distance d from the eye).
vec3 point_at(vec2 p, float d) {
    vec2 ndc = vec2((p.x + 0.5) / screen.x * 2.0 - 1.0, 1.0 - (p.y + 0.5) / screen.y * 2.0);
    vec3 ray = normalize(forward.xyz + right.xyz * (ndc.x * right.w) + up.xyz * (ndc.y * up.w));
    return eye.xyz + ray * d;
}

// Where q is against the scene: 0 off screen or behind the eye, 1 in front of what is seen there
// (in the air), 2 at or behind it. `px` and `seen` are the pixel and the scene's distance there.
int probe(vec3 q, out vec2 px, out float seen) {
    px = vec2(0.0);
    seen = 0.0;
    vec4 clip = view_projection * vec4(q, 1.0);
    if (clip.w <= 1.0) {
        return 0;
    }
    vec2 ndc = clip.xy / clip.w;
    if (abs(ndc.x) > 1.0 || abs(ndc.y) > 1.0) {
        return 0;
    }
    px = min(floor(vec2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5) * screen.xy), screen.xy - 1.0);
    seen = texelFetch(scene_distance, ivec2(px), 0).r;
    return distance(q, eye.xyz) < seen ? 1 : 2;
}

void main() {
    uint instance = uint(gl_InstanceIndex);
    uint corner = uint(gl_VertexIndex);
    float cell_size = sun_dir.w;
    uint side = uint(sun_color.w);
    uint cells = side * side;
    if (cell_size <= 0.0 || cells == 0u) {
        hide();
        return;
    }
    // The instance's cell and slot: the cell is a world cell, so its splashes do not follow the camera.
    uint slot = instance / cells;
    uint index = instance - slot * cells;
    ivec2 origin = ivec2(floor(focus.xy / cell_size)) - ivec2(int(side) / 2);
    ivec2 c2 = origin + ivec2(int(index % side), int(index / side));
    uint cell_hash = hash_u32(uint(c2.x) * 73856093u ^ uint(c2.y) * 19349663u ^ (slot + 1u) * 0x9E3779B9u);

    float life = screen.z;
    float cycle = eye.w / life + rnd(cell_hash, 1u);
    float k = floor(cycle);
    float age = cycle - k;
    uint h = hash_u32(cell_hash ^ (uint(k) * 0x85ebca6bu));
    if (rnd(h, 4u) >= forward.w) { // this slot has no splash in this cycle
        hide();
        return;
    }
    vec2 xy = (vec2(c2) + vec2(rnd(h, 2u), rnd(h, 3u))) * cell_size;
    // Thinner towards the square's edge, so its border never shows.
    vec2 off = abs(xy - focus.xy) / (0.5 * float(side) * cell_size);
    float fade = 1.0 - smoothstep(0.6, 1.0, max(off.x, off.y));
    if (fade <= 0.002) {
        hide();
        return;
    }

    // The height: down a vertical line from 30 m above the focus to 30 m under it, 2 m a step,
    // until the point goes behind what is seen; then seven halvings of the last step.
    float top = focus.z + 30.0 * kUnitsPerMetre;
    float step = 2.0 * kUnitsPerMetre;
    float z_front = top, z_behind = top;
    bool front = false, found = false;
    vec2 px;
    float seen;
    for (int i = 0; i < 31; ++i) {
        float z = top - step * float(i);
        int s = probe(vec3(xy, z), px, seen);
        if (s == 1) {
            z_front = z;
            front = true;
        } else if (s == 2 && front) {
            z_behind = z;
            found = true;
            break;
        }
    }
    if (!found) {
        hide();
        return;
    }
    for (int i = 0; i < 7; ++i) {
        float z = 0.5 * (z_front + z_behind);
        if (probe(vec3(xy, z), px, seen) == 1) {
            z_front = z;
        } else {
            z_behind = z;
        }
    }
    vec3 p0 = vec3(xy, z_behind);
    int s0 = probe(p0, px, seen);
    float d0 = distance(p0, eye.xyz);
    // Hidden: what is seen there is much nearer than the point (a wall or a roof edge in front).
    if (s0 == 0 || seen > 40000.0 || abs(seen - d0) > max(0.03 * d0, 8.0)) {
        hide();
        return;
    }
    // Only what faces up: the surface's slope from the distances of two neighbouring pixels.
    vec2 size_px = screen.xy;
    vec2 px1 = min(px + vec2(3.0, 0.0), size_px - 1.0);
    vec2 px2 = min(px + vec2(0.0, 3.0), size_px - 1.0);
    float s_0 = texelFetch(scene_distance, ivec2(px), 0).r;
    float d1 = texelFetch(scene_distance, ivec2(px1), 0).r;
    float d2 = texelFetch(scene_distance, ivec2(px2), 0).r;
    if (abs(d1 - s_0) > 0.2 * s_0 || abs(d2 - s_0) > 0.2 * s_0) {
        hide();
        return;
    }
    vec3 n = cross(point_at(px1, d1) - point_at(px, s_0), point_at(px2, d2) - point_at(px, s_0));
    float nl = length(n);
    if (nl < 1e-6) {
        hide();
        return;
    }
    n /= nl;
    if (dot(n, eye.xyz - p0) < 0.0) {
        n = -n;
    }
    if (n.z < 0.8) {
        hide();
        return;
    }
    fade *= smoothstep(pixel.z, pixel.w, d0);
    if (fade <= 0.002) {
        hide();
        return;
    }

    float radius = max(screen.w * (0.25 + 0.75 * sqrt(age)), pixel.x * d0 * 1.2);
    vec2 corners[4] = vec2[](vec2(-1, -1), vec2(1, -1), vec2(-1, 1), vec2(1, 1));
    vec2 c = corners[corner];
    vec3 world = p0 + vec3(c * radius, 2.0);

    float sun_up = clamp(-sun_dir.z * 2.0, 0.0, 1.0);
    vec3 glow = vec3(0.0);
    int count = int(ambient.w);
    for (int i = 0; i < count; ++i) {
        float a = clamp(1.0 - distance(p0, light_pos[i].xyz) / light_pos[i].w, 0.0, 1.0);
        glow += light_color[i].rgb * (a * a);
    }
    // Spray catches the light: brighter than the ground it lands on, so it reads as white specks.
    vec3 lit = 2.2 * (ambient.rgb * 1.2 + sun_color.rgb * (sun_up * 0.5)) + min(glow, vec3(2.0)) + vec3(0.02);
    float opacity = pixel.y * fade * (1.0 - age);

    out_color = vec4(lit, opacity);
    out_uv = c;
    out_info = vec4(age, 0.0, 0.0, 0.0);
    gl_Position = view_projection * vec4(world, 1.0);
}
