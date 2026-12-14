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

layout(location = 0) out vec4 out_color;
layout(location = 1) out vec2 out_haze;

layout(set = 2, binding = 0) uniform sampler2DArray particle_textures;
layout(set = 2, binding = 1) uniform sampler2D scene_distance;

layout(set = 3, binding = 0) uniform ParticleScreen {
    vec4 screen; // xy: 1 / target size; z: haze scale
    vec4 eye;    // xyz
};

const float kHaze = 5.0, kScorch = 6.0;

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
    float d = distance(eye.xyz, in_world);
    // Soft where the particle meets a surface; gone behind it; faded very close to the eye.
    float soft = clamp((scene - d) / in_info.z, 0.0, 1.0) * clamp((d - 30.0) / 120.0, 0.0, 1.0);
    vec4 tex = texture(particle_textures, vec3(in_uv, in_info.x));
    float coverage = tex.a * soft;
    if (kind == kHaze) {
        out_color = vec4(0.0);
        out_haze = (tex.rg * 2.0 - 1.0) * (in_info.w * coverage * screen.z);
        return;
    }
    out_color = vec4(in_color.rgb * (tex.r * coverage), in_color.a * coverage);
    out_haze = vec2(0.0);
}
