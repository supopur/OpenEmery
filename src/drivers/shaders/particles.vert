#version 450
#extension GL_GOOGLE_include_directive : require
// Fire, smoke and explosion particles (render::FireEffects, D-070). Stateless: each
// particle is computed from its emitter, its index and the time; nothing is stored
// per particle. One instance is one particle, six vertices make its quad. Instances
// come in blocks of 16 (kParticleBlock); `blocks` names each block's emitter.
// Unused slots and dead particles become degenerate triangles.

#include "common.glsl"

struct Emitter {
    vec4 origin;   // xyz: base; w: spawn radius
    vec4 velocity; // xyz: mean start velocity; w: random speed
    vec4 accel;    // xyz: acceleration; w: drag
    vec4 shape;    // x: start size; y: end size; z: lifetime; w: count
    vec4 color0;   // rgb, a: opacity (0: added light)
    vec4 color1;
    vec4 misc;     // x: kind; y: seed (bits); z: first block; w: flags (bits)
    vec4 timing;   // x: newest birth (bits); y: phase / burst age; z: spacing; w: alive share
    vec4 light;    // rgb: light of its fire; w: turbulence
    vec4 extra;    // x: vertical spawn extent; y: spin; z: stretch; w: LOD shift
    vec4 wall;     // xyz: out of the wall the particles leave and hug (zero: none); w: spawn half width along it
};

layout(std430, set = 0, binding = 0) readonly buffer Emitters {
    Emitter emitters[];
};
layout(std430, set = 0, binding = 1) readonly buffer Blocks {
    uint blocks[];
};

layout(set = 1, binding = 0) uniform ParticleCamera {
    mat4 view_projection;
    vec4 eye;       // xyz; w: time (s)
    vec4 cam_right; // xyz: camera right in world space
    vec4 cam_up;    // xyz: camera up in world space
    vec4 sun_dir;   // xyz: direction the sunlight travels
    vec4 sun_color; // rgb
    vec4 ambient;   // rgb
};

layout(location = 0) out vec2 out_uv;
layout(location = 1) out vec4 out_color;     // premultiplied rgb, a; Flame: core rgb, absorption; Smoke: albedo, a
layout(location = 2) flat out vec4 out_info; // x: texture layer; y: kind; z: soft range; w: haze
layout(location = 3) out vec3 out_world;
layout(location = 4) flat out vec4 out_decal; // Scorch, Mark: centre, radius; Flame: tip rgb, life_fade; Smoke: sun_local
layout(location = 5) flat out vec4 out_aux;   // Flame: base rgb, age t; Smoke: sun_color; Mark: normal, rotation
layout(location = 6) flat out vec4 out_aux2;  // Smoke: ambient + fire light; Mark: x depth (world units)

const uint kBlock = 16u;
const uint kFlagBurst = 1u;
const uint kFlagTexB = 2u;
const float kFlame = 0.0, kSmoke = 1.0, kEmber = 2.0, kSpark = 3.0, kGlow = 4.0, kHaze = 5.0, kScorch = 6.0,
            kSpray = 7.0, kDebris = 8.0, kMark = 9.0;
// Texture layers (render::ParticleTexture).
const float kTexFlameA = 0.0, kTexSmokeA = 2.0, kTexDot = 4.0, kTexHaze = 5.0, kTexScorch = 6.0, kTexStreak = 7.0;

void hide() {
    gl_Position = vec4(-2.0, -2.0, 0.0, 1.0);
    out_uv = vec2(0.0);
    out_color = vec4(0.0);
    out_info = vec4(0.0);
    out_world = vec3(0.0);
    out_decal = vec4(0.0);
    out_aux = vec4(0.0);
    out_aux2 = vec4(0.0);
}

float rnd(uint h, uint k) {
    return hash01(h ^ (k * 0x9E3779B9u));
}

vec3 random_in_sphere(uint h) {
    float z = rnd(h, 11u) * 2.0 - 1.0;
    float a = rnd(h, 12u) * 6.2831853;
    float r = pow(rnd(h, 13u), 1.0 / 3.0);
    float s = sqrt(max(0.0, 1.0 - z * z));
    return vec3(s * cos(a), s * sin(a), z) * r;
}

void main() {
    uint instance = uint(gl_InstanceIndex);
    uint corner = uint(gl_VertexIndex);
    uint ei = blocks[instance / kBlock];
    Emitter e = emitters[ei];
    uint local = instance - uint(e.misc.z) * kBlock;
    uint count = uint(e.shape.w);
    if (local >= count) {
        hide();
        return;
    }
    uint flags = floatBitsToUint(e.misc.w);
    uint lod = uint(e.extra.w);
    float kind = e.misc.x;
    float age;
    uint birth;
    if ((flags & kFlagBurst) != 0u) {
        age = e.timing.y - float(local) * e.timing.z;
        birth = local << lod;
    } else {
        birth = (floatBitsToUint(e.timing.x) - local) << lod;
        age = (e.timing.y + float(local)) * e.timing.z;
    }
    float life = max(e.shape.z, 1e-3);
    if (age < 0.0 || age >= life) {
        hide();
        return;
    }
    uint h = hash_u32(floatBitsToUint(e.misc.y) ^ (birth * 0x9E3779B9u));
    float alive = rnd(h, 1u);
    if (alive > e.timing.w) {
        hide();
        return;
    }
    // Fades particles in and out while the intensity changes, instead of popping.
    float intensity_fade = clamp((e.timing.w - alive) * 20.0, 0.0, 1.0);
    float t = age / life;

    // Motion: start in a disc (plus a vertical extent), velocity with drag towards a
    // terminal velocity accel / drag; closed form.
    bool on_wall = dot(e.wall.xyz, e.wall.xyz) > 0.25;
    vec3 start;
    if (on_wall) {
        // Out of an opening: along its width, a little in depth.
        vec3 across = vec3(-e.wall.y, e.wall.x, 0.0);
        start = e.origin.xyz + across * ((rnd(h, 3u) * 2.0 - 1.0) * e.wall.w) +
                e.wall.xyz * ((rnd(h, 2u) - 0.5) * e.origin.w) + vec3(0.0, 0.0, rnd(h, 4u) * e.extra.x);
    } else {
        float ra = rnd(h, 2u) * 6.2831853;
        float rr = sqrt(rnd(h, 3u)) * e.origin.w;
        start = e.origin.xyz + vec3(cos(ra) * rr, sin(ra) * rr, rnd(h, 4u) * e.extra.x);
    }
    vec3 v0 = e.velocity.xyz + random_in_sphere(h) * e.velocity.w;
    float k = e.accel.w;
    vec3 a = e.accel.xyz;
    vec3 pos;
    vec3 vel;
    if (k > 1e-3) {
        float ek = exp(-k * age);
        vec3 terminal = a / k;
        pos = start + terminal * age + (v0 - terminal) * ((1.0 - ek) / k);
        vel = terminal + (v0 - terminal) * ek;
    } else {
        pos = start + v0 * age + 0.5 * a * age * age;
        vel = v0 + a * age;
    }
    // Turbulence: slow swirls that grow with age.
    float turb = e.light.w;
    if (turb > 0.0) {
        float p1 = rnd(h, 5u) * 6.2831853, p2 = rnd(h, 6u) * 6.2831853;
        float amp = turb * mix(e.shape.x, e.shape.y, t) * 0.35 * t;
        pos += vec3(sin(age * 1.9 + p1), sin(age * 1.6 + p2), 0.25 * sin(age * 2.3 + p1 + p2)) * amp;
    }
    if (on_wall) { // never behind the wall's plane: what is pulled back lies along the facade
        float behind = dot(pos - e.origin.xyz, e.wall.xyz) - 4.0;
        if (behind < 0.0) {
            pos -= e.wall.xyz * behind;
            vel -= e.wall.xyz * min(dot(vel, e.wall.xyz), 0.0);
        }
    }

    // Size and colour over the lifetime, by kind.
    float size = mix(e.shape.x, e.shape.y, t) * (0.75 + 0.5 * rnd(h, 7u));
    vec3 rgb = mix(e.color0.rgb, e.color1.rgb, t);
    float opacity = mix(e.color0.a, e.color1.a, t);
    float layer = kTexDot;
    float spin = (rnd(h, 8u) - 0.5) * e.extra.y * 2.0;
    float angle = rnd(h, 9u) * 6.2831853 + spin * age;
    float soft = size * 0.5;
    float haze = 0.0;
    bool upright = false;
    bool smoke = false;
    vec3 smoke_sun = vec3(0.0), smoke_rest = vec3(0.0);
    float stretch = 0.0;
    float time = eye.w;
    out_decal = vec4(0.0);
    out_aux = vec4(0.0);
    out_aux2 = vec4(0.0);

    if (kind == kFlame) {
        layer = ((flags & kFlagTexB) != 0u && rnd(h, 10u) > 0.5) ? kTexFlameA + 1.0 : kTexFlameA;
        size *= smoothstep(0.0, 0.16, t) * (1.0 - 0.22 * t);
        float flick = max(0.35, 1.0 + e.extra.z * 0.45 * sin(time * 13.0 * max(e.extra.y, 0.5) + rnd(h, 14u) * 40.0));
        float life_fade = smoothstep(0.0, 0.12, t) * (1.0 - smoothstep(0.42, 1.0, t));
        upright = (flags & kFlagBurst) == 0u || e.velocity.z > e.velocity.w;
        float sway = 0.16 * sin(time * 4.5 * max(e.extra.y, 0.5) + rnd(h, 15u) * 6.2831853);
        angle = upright ? (rnd(h, 9u) - 0.5) * (on_wall ? 0.3 : 0.65) + sway * (on_wall ? 0.5 : 1.0)
                        : rnd(h, 9u) * 6.2831853 + spin * age;
        out_color = vec4(e.color0.rgb * (flick * intensity_fade), e.color0.a);
        out_decal = vec4(e.color1.rgb * (flick * intensity_fade), life_fade);
        out_aux = vec4(e.light.rgb * intensity_fade, t);
    } else if (kind == kSmoke) {
        layer = ((flags & kFlagTexB) != 0u && rnd(h, 10u) > 0.5) ? kTexSmokeA + 1.0 : kTexSmokeA;
        float fade_in = (flags & kFlagBurst) != 0u ? smoothstep(0.0, 0.025, t) : smoothstep(0.0, 0.08, t);
        opacity *= fade_in * (1.0 - smoothstep(0.42, 1.0, t));
        rgb = mix(e.color0.rgb, e.color1.rgb, smoothstep(0.0, 0.75, t));
        vec3 to_eye = normalize(eye.xyz - pos);
        float forward = max(0.0, dot(-sun_dir.xyz, -to_eye));
        float density = clamp(opacity * 1.4, 0.0, 1.0);
        smoke_sun = sun_color.rgb * ((0.90 + 0.85 * pow(forward, 6.0)) * (1.0 - 0.40 * density));
        smoke_rest = ambient.rgb * 1.15 + e.light.rgb * exp(-t * 5.0) * (1.0 + density);
        smoke = true;
    } else if (kind == kEmber) {
        size *= 1.0 - t * 0.45;
        float flick = 0.6 + 0.4 * sin(time * 23.0 + rnd(h, 14u) * 60.0);
        rgb *= flick * (1.0 - smoothstep(0.7, 1.0, t));
        opacity = 0.0;
        soft = 4.0;
    } else if (kind == kSpark) {
        rgb *= 1.0 - smoothstep(0.6, 1.0, t);
        opacity = 0.0;
        stretch = e.extra.z;
        layer = kTexStreak;
        soft = 4.0;
    } else if (kind == kGlow) {
        float f = 1.0 + e.light.w * (0.5 * sin(time * 7.1 * e.extra.y + rnd(h, 15u) * 6.0) +
                                     0.3 * sin(time * 13.7 * e.extra.y + rnd(h, 16u) * 6.0));
        rgb *= max(f, 0.0);
        if (abs(e.shape.z - 1.0) > 0.01) {
            rgb *= 1.0 - t; // an explosion's flash fades
        }
        opacity = 0.0;
        soft = size * 0.8;
        angle = 0.0;
    } else if (kind == kHaze) {
        layer = kTexHaze;
        haze = e.color0.r * (1.0 - t) * smoothstep(0.0, 0.2, t);
        rgb = vec3(0.0);
        opacity = 0.0;
    } else if (kind == kScorch) {
        layer = kTexScorch;
        size = e.shape.x * 1.5; // the quad covers the mark's volume seen from any side
        rgb = e.color0.rgb * (ambient.rgb * 1.2 + sun_color.rgb * (0.25 + 0.75 * clamp(-sun_dir.z, 0.0, 1.0)));
        opacity = e.color0.a;
        angle = 0.0;
        out_decal = vec4(e.origin.xyz, e.shape.x);
    } else if (kind == kSpray) {
        stretch = e.extra.z;
        layer = stretch > 0.0 ? kTexStreak : kTexSmokeA;
        opacity *= smoothstep(0.0, 0.08, t);
        rgb = rgb * (ambient.rgb * 1.2 + sun_color.rgb * 0.65);
    } else if (kind == kMark) {
        // A combat mark (render::CombatEffects): projected along its normal (velocity) onto what the
        // scene shows within `depth` (shape.y) of it; layer extra.x, rotation extra.y. The quad covers
        // its volume seen from any side, so it never moves.
        pos = e.origin.xyz;
        vec3 n = dot(e.velocity.xyz, e.velocity.xyz) > 1e-6 ? normalize(e.velocity.xyz) : vec3(0.0, 0.0, 1.0);
        layer = e.extra.x;
        size = max(e.shape.x, e.shape.y) * 1.5;
        float facing = 0.25 + 0.75 * max(dot(-sun_dir.xyz, n), 0.0);
        rgb = e.color0.rgb * (ambient.rgb * 1.2 + sun_color.rgb * facing);
        opacity = e.color0.a;
        angle = 0.0;
        out_decal = vec4(e.origin.xyz, e.shape.x);
        out_aux = vec4(n, e.extra.y);
        out_aux2 = vec4(max(e.shape.y, 1.0), 0.0, 0.0, 0.0);
    } else if (kind == kDebris) {
        layer = kTexDot;
        rgb = rgb * (ambient.rgb + sun_color.rgb * 0.5);
        opacity = 1.0 - smoothstep(0.85, 1.0, t);
        soft = 2.0;
    }

    if (kind != kFlame && kind != kMark) {
        opacity *= intensity_fade;
        rgb *= intensity_fade;
    }

    // Sizes are diameters; the quad's corners are at +-1 half sizes.
    if (kind != kScorch && kind != kMark) {
        size *= 0.5;
    }
    vec2 corners[6] = vec2[](vec2(-1, -1), vec2(1, -1), vec2(1, 1), vec2(-1, -1), vec2(1, 1), vec2(-1, 1));
    vec2 c = corners[corner];
    vec3 right = cam_right.xyz;
    vec3 up = cam_up.xyz;
    if (upright) {
        vec3 fwd = normalize(pos - eye.xyz);
        vec3 z = vec3(0.0, 0.0, 1.0);
        if (on_wall && dot(vel, vel) > 1.0) {
            // A tongue out of an opening leans along its motion: out of the window first, then up.
            z = normalize(mix(z, normalize(vel), 0.75));
        }
        vec3 u = z - fwd * dot(z, fwd);
        float len = length(u);
        if (len > 0.2) { // not looking straight down
            up = mix(up, u / len, smoothstep(0.2, 0.5, len));
            up = normalize(up - fwd * dot(up, fwd));
            right = normalize(cross(up, fwd)) * -1.0;
            right = dot(right, cam_right.xyz) < 0.0 ? -right : right;
        }
    }
    float ca = cos(angle), sa = sin(angle);
    vec3 r2 = right * ca + up * sa;
    vec3 u2 = up * ca - right * sa;
    vec3 world;
    if (stretch > 0.0 && dot(vel, vel) > 1.0) {
        vec3 dir = vel * stretch;
        vec3 fwd = normalize(pos - eye.xyz);
        vec3 side = cross(dir, fwd);
        float sl = length(side);
        side = sl > 1e-4 ? side / sl * size : right * size;
        world = pos + side * c.x + dir * (c.y * 0.5) + normalize(dir) * size * c.y;
    } else if (upright) {
        world = pos + r2 * (c.x * size) + u2 * ((c.y + 0.92) * size * 1.35);
    } else {
        world = pos + r2 * (c.x * size) + u2 * (c.y * size);
    }

    if (smoke) {
        vec3 to_eye = normalize(eye.xyz - pos);
        vec3 sun_local = vec3(dot(-sun_dir.xyz, r2), dot(-sun_dir.xyz, u2), dot(-sun_dir.xyz, to_eye));
        out_color = vec4(rgb, opacity);
        out_decal = vec4(sun_local, 0.0);
        out_aux = vec4(smoke_sun, 0.0);
        out_aux2 = vec4(smoke_rest, 0.0);
    } else if (kind != kFlame) {
        out_color = vec4(rgb * (opacity > 0.0 ? opacity : 1.0), opacity);
    }
    out_uv = vec2(c.x * 0.5 + 0.5, 0.5 - c.y * 0.5);
    out_info = vec4(layer, kind, max(soft, 1.0), haze);
    out_world = world;
    gl_Position = view_projection * vec4(world, 1.0);
}
