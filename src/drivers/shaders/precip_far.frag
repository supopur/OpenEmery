#version 450
#extension GL_GOOGLE_include_directive : require
// Far rain and snow (render::PrecipFrame::far_layers, docs/presentation.md "Weather"): the rain over
// the whole view, beyond the near particles' box, for the cost of one full-screen pass. No particle
// is stored or drawn: for each pixel and each of up to eight depth bands (30 m to about 500 m from the
// eye), the point of the pixel's ray at the band's distance picks the world cells around it; each cell
// may hold one drop (from a hash of the cell), stacked every few metres in height and moved by the
// wind and the fall like the near particles. The pixel is lit where its ray passes within about a
// pixel of that drop's streak, in front of what the scene shows there. A drop is a world thing, so
// moving the camera never moves the rain; a band only decides which drops are looked at, and fades a
// drop out as the band's point leaves its cell, so drops never pop.
// Cell sizes divide 8 m and stack heights divide 24 m, so the near particles' wrapped phase (modulo
// 8 m and 24 m) moves these drops too, with no jump.
//
// Detailed rain (PrecipFrame::detailed) has finer and more drops, two nearer bands while the camera is
// far from the box of the near particles, and the air itself: a grey veil that thickens with the
// distance and drifts with the wind in sheets, and the spray that stands over hard wet ground.

#include "common.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D scene_distance;
layout(set = 2, binding = 1) uniform sampler2D reflect_map; // ssr_normal.glsl: b is the reflectance

layout(set = 3, binding = 0) uniform PrecipFar {
    vec4 eye;       // xyz; w: kind (0 rain, 1 snow)
    vec4 forward;   // xyz; w: how much falls (0..1)
    vec4 right;     // xyz; w: tan of half the horizontal field of view
    vec4 up;        // xyz; w: tan of half the vertical field of view
    vec4 screen;    // xy: size in pixels; z: pixel size per unit of distance; w: bands
    vec4 phase;     // xyz: how far wind and fall have moved the drops (wrapped at 8, 8, 24 m); w: opacity
    vec4 velocity;  // xyz: units per second; w: streak seconds
    vec4 colour;    // rgb: lit colour of a drop; w: share of the background a drop covers
    vec4 detail;    // x: detailed rain; y: share of the two nearer bands; z: the reflection target tells
                    // the ground; w: time (s)
};

const float kM = 65.0; // units per metre

float rnd(uint h, uint k) {
    return hash01(h ^ (k * 0x9E3779B9u));
}

float wrap(float x, float s) {
    return x - s * floor(x / s);
}

void main() {
    // Drawn at half the picture's width and height (precip_far_composite.frag lays it over): the
    // scene's distance is read at the matching full-size pixel.
    vec2 px = gl_FragCoord.xy;
    vec2 scale = vec2(textureSize(scene_distance, 0)) / screen.xy;
    float scene = texelFetch(scene_distance, ivec2(px * scale), 0).r;
    vec2 ndc = vec2(px.x / screen.x * 2.0 - 1.0, 1.0 - px.y / screen.y * 2.0);
    vec3 ray = normalize(forward.xyz + right.xyz * (ndc.x * right.w) + up.xyz * (ndc.y * up.w));

    bool snow = eye.w > 0.5;
    float level = forward.w;
    vec3 vel = velocity.xyz;
    float speed = max(length(vel), 1e-3);
    vec3 dir = vel / speed;
    // Half the streak: as long as the streak seconds say (rain), a flake's size (snow); at least a
    // few pixels so a far drop is still a short line.
    float half_len = snow ? 0.03 * kM : 0.5 * speed * velocity.w;
    float chance = clamp(level * (snow ? 0.9 : 0.75), 0.0, 1.0);

    float cover = 0.0; // 1 - product of (1 - each drop's opacity)
    int bands = int(screen.w);
    bool detailed = detail.x > 0.5;
    bool nearer = detailed && detail.y > 0.01;
    // Nearer than 30 m the near particles' box does the work, if the camera is close to it.
    float distance_band = (nearer ? 30.0 / 2.25 : 30.0) * kM;
    for (int i = nearer ? -2 : 0; i < bands; ++i, distance_band *= 1.5) {
        if (distance_band > scene + 8.0 * kM) {
            break; // the band is behind what the pixel shows: so are all the farther ones
        }
        float cell = (i < 2 ? 1.0 : i < 4 ? 2.0 : i < 6 ? 4.0 : 8.0) * kM;
        float stack = (i < 2 ? 3.0 : i < 4 ? 6.0 : i < 6 ? 12.0 : 24.0) * kM;
        if (detailed) { // finer: still parts of 8 m and 24 m
            cell *= 0.5;
            stack *= 0.5;
        }
        float weight = i < 0 ? detail.y : 1.0;
        vec3 at = eye.xyz + ray * distance_band;
        // Two cells a band: the one the band's point is in and its nearest neighbour across the
        // nearer side (a drop in the diagonal cell is already faded out by `keep` below).
        vec2 f = at.xy / cell;
        ivec2 c0 = ivec2(floor(f));
        vec2 g = fract(f) - 0.5;
        ivec2 step_to = abs(g.x) > abs(g.y) ? ivec2(g.x > 0.0 ? 1 : -1, 0) : ivec2(0, g.y > 0.0 ? 1 : -1);
        float pixel = screen.z;
        for (int k = 0; k < 2; ++k) {
            ivec2 c = k == 0 ? c0 : c0 + step_to;
            uint h = hash_u32(uint(c.x) * 73856093u ^ uint(c.y) * 19349663u ^ uint(i + 1) * 0x27d4eb2fu ^
                              (snow ? 0x85ebca6bu : 0x165667b1u));
            if (rnd(h, 1u) >= chance) {
                continue;
            }
            vec2 xy = vec2(c) * cell + vec2(wrap(rnd(h, 2u) * cell + phase.x, cell),
                                            wrap(rnd(h, 3u) * cell + phase.y, cell));
            float z0 = rnd(h, 4u) * stack + phase.z;
            float zc = z0 + stack * floor((at.z - z0) / stack + 0.5);
            vec3 a = vec3(xy, zc);
            // Closest approach of the ray and the drop's streak (a segment along its velocity).
            vec3 w0 = eye.xyz - a;
            float b = dot(ray, dir);
            float d = dot(ray, w0);
            float e = dot(dir, w0);
            float den = max(1.0 - b * b, 1e-4);
            float s_ray = (b * e - d) / den;
            float min_len = pixel * max(s_ray, 1.0) * 3.0;
            float hl = max(half_len, min_len);
            float t = clamp((e - b * d) / den, -hl, hl);
            vec3 q = a + dir * t;
            float s = dot(q - eye.xyz, ray);
            if (s <= 0.0 || s > scene) {
                continue;
            }
            float miss = length(eye.xyz + ray * s - q);
            float width = pixel * s; // a pixel at that distance
            // Thin: at half size a full line would be two pixels wide on the picture.
            float line = 1.0 - smoothstep(0.1 * width, 0.55 * width, miss);
            // Fade as the band's point leaves the drop's cell, so it never pops.
            vec2 off = abs(at.xy - q.xy) / cell;
            float keep = 1.0 - smoothstep(0.6, 1.0, max(off.x, off.y));
            // Taper the streak's ends.
            float ends = 1.0 - smoothstep(0.6, 1.0, abs(t) / hl);
            float alpha = phase.w * line * keep * ends * weight;
            if (detailed) {
                alpha *= 0.35 + 0.9 * rnd(h, 5u); // big and small drops
            }
            cover = 1.0 - (1.0 - cover) * (1.0 - alpha);
        }
    }
    if (detailed) {
        // The veil: rain dims and greys what is behind it, 1 - exp(-distance / 450 m) in heavy rain,
        // in sheets some 15 m wide that the wind drives past.
        float depth = min(scene, 400.0 * kM);
        vec2 drift = vel.xy * detail.w;
        vec3 mid = eye.xyz + ray * (0.6 * depth);
        float sheets = value_noise3(vec3((mid.xy - drift) / (15.0 * kM), detail.w * 0.12));
        float veil = 1.0 - exp(-depth * level * (0.5 + sheets) / (450.0 * kM));
        // The spray: a hand high over hard ground, more of it seen the flatter the view, in puffs.
        if (detail.z > 0.5 && scene < 200.0 * kM) {
            vec3 ground = eye.xyz + ray * scene;
            float hard = smoothstep(0.014, 0.034, texelFetch(reflect_map, ivec2(px * scale), 0).b);
            if (hard > 0.0) {
                float puff = value_noise3(vec3((ground.xy - 0.5 * drift) / (1.6 * kM), detail.w * 0.9));
                puff = smoothstep(0.35, 0.95, puff) * (0.4 + sheets);
                float path = min(0.3 / max(abs(ray.z), 0.08), 2.5);
                veil = 1.0 - (1.0 - veil) * (1.0 - min(0.16 * level * level * hard * puff * path, 0.4));
            }
        }
        // Drops over the veil.
        float a = cover * colour.w;
        out_color = vec4(colour.rgb * (cover + 0.8 * veil * (1.0 - a)), a + veil * (1.0 - a));
        return;
    }
    if (cover <= 1e-4) {
        discard;
    }
    // Premultiplied, as the near particles: mostly added light for rain, a little cover for snow.
    out_color = vec4(colour.rgb * cover, cover * colour.w);
}
