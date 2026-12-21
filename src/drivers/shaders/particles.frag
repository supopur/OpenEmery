#version 450
#extension GL_GOOGLE_include_directive : require
// Fire, smoke and explosion particles (particles.vert). Drawn after the scene into
// the resolved HDR image, without a depth buffer: the scene's distance from the eye
// (written by the scene pass) hides particles behind surfaces and softens their
// edges where they meet them. Output is premultiplied (blend ONE, ONE_MINUS_SRC_ALPHA):
// added light has alpha 0, smoke has its opacity. The second output collects screen
// offsets for heat haze (blend ONE, ONE), applied by the tone-mapping pass.
// Marks (soot, foam) are projected: the pixel's surface point, rebuilt from the
// scene's distance, is looked up in the mark's volume.

#include "common.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 1) in vec4 in_color;
layout(location = 2) flat in vec4 in_info; // x: layer; y: kind; z: soft range; w: haze
layout(location = 3) in vec3 in_world;
layout(location = 4) flat in vec4 in_decal;
layout(location = 5) flat in vec4 in_aux;
layout(location = 6) flat in vec4 in_aux2;

layout(location = 0) out vec4 out_color;
layout(location = 1) out vec2 out_haze;

layout(set = 2, binding = 0) uniform sampler2DArray particle_textures;
layout(set = 2, binding = 1) uniform sampler2D scene_distance;

layout(set = 2, binding = 2) uniform sampler2D sprites;

layout(set = 3, binding = 0) uniform ParticleScreen {
    vec4 screen; // xy: 1 / target size; z: haze scale
    vec4 eye;    // xyz
};

const float kFlame = 0.0, kSmoke = 1.0, kHaze = 5.0, kScorch = 6.0, kSpray = 7.0, kMark = 9.0;

void main() {
    float scene = texture(scene_distance, gl_FragCoord.xy * screen.xy).r;
    float kind = in_info.y;
    if (kind == kScorch) {
        vec3 ray = normalize(in_world - eye.xyz);
        vec3 p = eye.xyz + ray * scene;
        vec3 local = (p - in_decal.xyz) / in_decal.w;
        float r = length(local.xy);
        if (r > 1.0 || abs(local.z) > 0.8) {
            discard;
        }
        float soot = texture(particle_textures, vec3(local.xy * 0.5 + 0.5, in_info.x)).a;
        float a = soot * in_color.a * (1.0 - smoothstep(0.3, 0.8, abs(local.z)));
        // in_color is premultiplied by the mark's opacity: unpremultiply, then apply a.
        out_color = vec4(in_color.rgb * (a / max(in_color.a, 1e-4)), a);
        out_haze = vec2(0.0);
        return;
    }
    if (kind == kMark) {
        // Combat marks (render::CombatEffects): the surface point in the mark's frame, the normal
        // in_aux.xyz, rotated by in_aux.w; nothing farther than in_aux2.x from its plane.
        vec3 ray = normalize(in_world - eye.xyz);
        vec3 p = eye.xyz + ray * scene - in_decal.xyz;
        vec3 n = in_aux.xyz;
        vec3 t = abs(n.z) > 0.7 ? vec3(1.0, 0.0, 0.0) : vec3(-n.y, n.x, 0.0);
        t = normalize(t - n * dot(t, n));
        vec3 b = cross(n, t);
        float depth = abs(dot(p, n));
        vec2 uv = vec2(dot(p, t), dot(p, b)) / in_decal.w;
        float ca = cos(in_aux.w), sa = sin(in_aux.w);
        uv = vec2(ca * uv.x - sa * uv.y, sa * uv.x + ca * uv.y);
        if (max(abs(uv.x), abs(uv.y)) > 1.0 || depth > in_aux2.x) {
            discard;
        }
        vec4 tex = texture(particle_textures, vec3(uv * 0.5 + 0.5, in_info.x));
        float a = tex.a * in_color.a * (1.0 - smoothstep(0.6, 1.0, depth / in_aux2.x));
        // in_color is premultiplied by the mark's opacity: unpremultiply, shade by the texture's grey.
        out_color = vec4(in_color.rgb * (tex.r * a / max(in_color.a, 1e-4)), a);
        out_haze = vec2(0.0);
        return;
    }
    float d = distance(eye.xyz, in_world);
    // Soft where the particle meets a surface; gone behind it; faded very close to the eye.
    float soft = clamp((scene - d) / in_info.z, 0.0, 1.0) * clamp((d - 30.0) / 120.0, 0.0, 1.0);
    if (kind == 10.0) {
        vec2 tile = vec2(mod(in_info.x, 16.0), floor(in_info.x / 16.0));
        vec2 uv = (tile * 128.0 + vec2(2.5) + in_uv * 123.0) / 2048.0;
        vec4 sprite = textureLod(sprites, uv, clamp(log2(max(length(fwidth(uv)) * 1448.0, 1.0)), 0.0, 2.0));
        float a = sprite.a * in_color.a * soft;
        uint flags = uint(in_info.w);
        if ((flags & 4u) != 0u) {
            out_color = vec4(0.0);
            out_haze = sin(in_world.xy * 0.19 + in_world.z * 0.07) * (a * screen.z);
        } else {
            out_color = vec4(sprite.rgb * in_color.rgb * a, (flags & 2u) != 0u ? 0.0 : a);
            out_haze = vec2(0.0);
        }
        return;
    }
    vec4 tex = texture(particle_textures, vec3(in_uv, in_info.x));
    float coverage = tex.a * soft;
    if (kind == kHaze) {
        out_color = vec4(0.0);
        out_haze = (tex.rg * 2.0 - 1.0) * (in_info.w * coverage * screen.z);
        return;
    }
    if (kind == kFlame) {
        float life_fade = in_decal.w;
        float c = coverage * life_fade;
        if (c <= 1e-4) {
            out_color = vec4(0.0);
            out_haze = vec2(0.0);
            return;
        }
        float t = in_aux.w;
        float temp = clamp(tex.r * (1.0 - 0.45 * t) * (0.65 + 0.55 * tex.g), 0.0, 1.0);
        vec3 core = in_color.rgb;
        vec3 tip = in_decal.rgb;
        vec3 mid = mix(tip, core, 0.52) * vec3(1.0, 0.70, 0.30);
        vec3 col = temp < 0.5 ? mix(tip, mid, temp * 2.0) : mix(mid, core, (temp - 0.5) * 2.0);
        // Gas / electrical base tint confined to the lowest zone of young particles.
        float base_amt = clamp(dot(in_aux.rgb, vec3(0.33)), 0.0, 1.0);
        if (base_amt > 0.001) {
            float base_zone = smoothstep(0.35, 0.85, in_uv.y) * pow(clamp(1.0 - t * 1.6, 0.0, 1.0), 1.2);
            col = mix(col, in_aux.rgb, clamp(base_zone * base_amt * 1.15, 0.0, 0.92));
        }
        float lum = mix(0.22, 1.55, temp * temp) * (0.55 + 0.65 * tex.g);
        float absorb = in_color.a * c * smoothstep(0.12, 0.70, tex.a) * (1.0 - 0.65 * t);
        out_color = vec4(col * (lum * c), clamp(absorb, 0.0, 0.80));
        out_haze = vec2(0.0);
        return;
    }
    if (kind == kSmoke) {
        float a = in_color.a * coverage;
        if (a <= 1e-4) {
            out_color = vec4(0.0);
            out_haze = vec2(0.0);
            return;
        }
        float cavity = mix(0.42, 1.08, tex.r);
        vec2 billow = (tex.gb * 2.0 - 1.0) * 1.6;
        vec2 sphere = vec2(in_uv.x * 2.0 - 1.0, 1.0 - in_uv.y * 2.0) * 0.65;
        vec3 n = normalize(vec3(billow + sphere, 0.80));
        float sun_l = 0.22 + 0.78 * max(dot(n, in_decal.xyz), 0.0);
        vec3 lit = (in_aux.rgb * sun_l + in_aux2.rgb * (0.72 + 0.35 * max(-n.y, 0.0))) * cavity;
        out_color = vec4(in_color.rgb * lit * a, a);
        out_haze = vec2(0.0);
        return;
    }
    if (kind == kSpray) {
        float detail = mix(0.85, 1.0, tex.r);
        out_color = vec4(in_color.rgb * (detail * coverage), in_color.a * coverage);
        out_haze = vec2(0.0);
        return;
    }
    out_color = vec4(in_color.rgb * (tex.r * coverage), in_color.a * coverage);
    out_haze = vec2(0.0);
}
