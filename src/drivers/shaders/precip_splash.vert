#version 450
#extension GL_GOOGLE_include_directive : require
// Rain splashes (render::PrecipFrame::splash_*, docs/presentation.md "Weather"). A splash is a
// ring on a surface that faces up: ground and roofs alike, wherever the scene is seen. Each
// instance picks a random pixel every cycle, reads the scene's distance there (and at two
// neighbours, for the surface's slope), rebuilds the world point from the camera's rays and lays
// a small horizontal quad on it. No terrain heights or roof heights are needed: whatever the
// camera sees under the rain gets its splashes. Stateless: pixel, phase and age follow from the
// instance, the cycle and the time.

#include "common.glsl"

layout(set = 0, binding = 0) uniform sampler2D scene_distance;

layout(set = 1, binding = 0) uniform SplashCamera {
    mat4 view_projection;
    vec4 eye;     // xyz; w: time (s), wrapped at 600
    vec4 forward; // xyz; w: count (instance i shows min(1, count - i))
    vec4 right;   // xyz; w: tan of half the horizontal field of view
    vec4 up;      // xyz; w: tan of half the vertical field of view
    vec4 screen;  // xy: size in pixels; z: life (s; divides 600); w: size of a splash (units)
    vec4 focus;   // xyz; w: half extent of the box
    vec4 sun_dir;
    vec4 sun_color;
    vec4 ambient; // rgb; w: light count
    vec4 pixel;   // x: pixel size per unit of distance; y: opacity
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

// The world point seen at pixel p (distance d from the eye).
vec3 point_at(vec2 p, float d) {
    vec2 ndc = vec2((p.x + 0.5) / screen.x * 2.0 - 1.0, 1.0 - (p.y + 0.5) / screen.y * 2.0);
    vec3 ray = normalize(forward.xyz + right.xyz * (ndc.x * right.w) + up.xyz * (ndc.y * up.w));
    return eye.xyz + ray * d;
}

void main() {
    uint instance = uint(gl_InstanceIndex);
    uint corner = uint(gl_VertexIndex);
    float share = clamp(forward.w - float(instance), 0.0, 1.0);
    if (share <= 0.0) {
        hide();
        return;
    }
    uint inst_hash = hash_u32(instance * 0x9E3779B9u + 0x165667b1u);
    float life = screen.z;
    float cycle = eye.w / life + rnd(inst_hash, 1u);
    float k = floor(cycle);
    float age = cycle - k;
    uint h = hash_u32(inst_hash ^ (uint(k) * 0x85ebca6bu));

    vec2 size_px = screen.xy;
    vec2 px = floor(vec2(rnd(h, 2u), rnd(h, 3u)) * size_px);
    px = min(px, size_px - 1.0);
    float d0 = texelFetch(scene_distance, ivec2(px), 0).r;
    if (d0 > 40000.0) { // sky
        hide();
        return;
    }
    vec2 px1 = min(px + vec2(3.0, 0.0), size_px - 1.0);
    vec2 px2 = min(px + vec2(0.0, 3.0), size_px - 1.0);
    float d1 = texelFetch(scene_distance, ivec2(px1), 0).r;
    float d2 = texelFetch(scene_distance, ivec2(px2), 0).r;
    // An edge or a steep slope: the neighbours are not on the same surface.
    if (abs(d1 - d0) > 0.2 * d0 || abs(d2 - d0) > 0.2 * d0) {
        hide();
        return;
    }
    vec3 p0 = point_at(px, d0);
    vec3 p1 = point_at(px1, d1);
    vec3 p2 = point_at(px2, d2);
    vec3 n = cross(p1 - p0, p2 - p0);
    float nl = length(n);
    if (nl < 1e-6) {
        hide();
        return;
    }
    n /= nl;
    if (dot(n, eye.xyz - p0) < 0.0) {
        n = -n;
    }
    if (n.z < 0.8) { // only what faces up gets rain splashes
        hide();
        return;
    }
    float edge = distance(p0.xy, focus.xy) / focus.w;
    float fade = share * (1.0 - smoothstep(0.65, 1.0, edge)) * smoothstep(pixel.z, pixel.w, d0);
    if (fade <= 0.002) {
        hide();
        return;
    }

    float radius = max(screen.w * (0.25 + 0.75 * sqrt(age)), pixel.x * d0 * 1.2);
    vec2 corners[6] = vec2[](vec2(-1, -1), vec2(1, -1), vec2(1, 1), vec2(-1, -1), vec2(1, 1), vec2(-1, 1));
    vec2 c = corners[corner];
    vec3 world = p0 + vec3(c * radius, 2.0);

    float sun_up = clamp(-sun_dir.z * 2.0, 0.0, 1.0);
    vec3 glow = vec3(0.0);
    int count = int(ambient.w);
    for (int i = 0; i < count; ++i) {
        float a = clamp(1.0 - distance(p0, light_pos[i].xyz) / light_pos[i].w, 0.0, 1.0);
        glow += light_color[i].rgb * (a * a);
    }
    vec3 lit = ambient.rgb * 1.2 + sun_color.rgb * (sun_up * 0.5) + min(glow, vec3(8.0)) + vec3(0.012);
    float opacity = pixel.y * fade * (1.0 - age) * (1.0 - age);

    out_color = vec4(lit, opacity);
    out_uv = c;
    out_info = vec4(age, 0.0, 0.0, 0.0);
    gl_Position = view_projection * vec4(world, 1.0);
}
