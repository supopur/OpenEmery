// Body of the mesh fragment shaders: a textured surface lit by lighting.glsl.
// mesh.frag is the opaque variant, mesh_alpha.frag defines ALPHA_TEST and
// mesh_overlay.frag defines BLEND (output alpha for blending).

#include "common.glsl"
#include "lighting.glsl"

layout(location = 0) in vec3 in_world;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;
layout(location = 3) in vec4 in_color; // linear
layout(location = 4) flat in vec2 in_burn; // x: char 0..1; y: heat of the embers 0..1

layout(location = 0) out vec4 out_color;
// The distance from the eye, for soft particles and projected scorch marks
// (particles.frag). Written by the depth pre-pass and the surfaces it does not cover.
layout(location = 1) out float out_distance;

// Albedo texture, sampled as sRGB (decoded to linear by the GPU).
layout(set = 2, binding = 0) uniform sampler2D albedo_map;

// Fragment uniform buffer 1: the material.
layout(set = 3, binding = 1) uniform Material {
    vec4 material_color; // linear, multiplies the texture
    vec4 material_params; // x: alpha cutoff; y: 1 for unlit
    vec4 material_extra;  // water: texture scroll (water.frag)
};

void main() {
    vec4 c = texture(albedo_map, in_uv) * material_color * in_color;
#if defined(ALPHA_TEST) || defined(BLEND)
    if (c.a < material_params.x) {
        discard;
    }
#endif
    vec3 n = normalize(in_normal);
    // Light both sides of a surface: face the normal towards the camera.
    if (dot(n, eye.xyz - in_world) < 0.0) {
        n = -n;
    }
    // Fire damage: char spreads over the surface in blotches as `burn` grows; while
    // it burns, embers glow along the edge of the char.
    vec3 glow = vec3(0.0);
    if (in_burn.x > 0.0) {
        float n1 = value_noise3(in_world * 0.025) * 0.65 + value_noise3(in_world * 0.11) * 0.35;
        float front = in_burn.x * 1.25 - 0.15;
        float charred = smoothstep(n1 - 0.06, n1 + 0.06, front);
        float soot = smoothstep(0.0, 0.6, in_burn.x) * 0.45; // darkened before it chars
        c.rgb *= 1.0 - soot;
        c.rgb = mix(c.rgb, c.rgb * 0.06 + vec3(0.012, 0.010, 0.009), charred);
        if (in_burn.y > 0.0) {
            // A narrow glowing band at the char front, and faint glowing cracks in
            // the char, pulsing slowly.
            float edge = smoothstep(0.0, 0.02, front - n1) * (1.0 - smoothstep(0.02, 0.06, front - n1));
            // Cracks are thin lines where a finer noise crosses its middle, broken up
            // by a second noise so they do not join into a net.
            float v = value_noise3(in_world * 0.09 + vec3(0.0, 0.0, 3.0));
            float line = 1.0 - smoothstep(0.0, 0.03, abs(v - 0.5));
            float mask = smoothstep(0.45, 0.7, value_noise3(in_world * 0.03 + vec3(7.0, 1.0, 0.0)));
            glow = vec3(1.0, 0.22, 0.025) * (in_burn.y * (edge * 1.6 + charred * line * mask * 0.6));
        }
    }
    Surface s = Surface(in_world, n, c.rgb);
    vec3 rgb = material_params.y > 0.5 ? c.rgb : shadow_debug_view(evaluate_lighting(s), s);
    rgb += glow;
#ifdef BLEND
    out_color = vec4(apply_fog(rgb, in_world), c.a);
#else
    out_color = vec4(apply_fog(rgb, in_world), 1.0);
#endif
    out_distance = distance(eye.xyz, in_world);
}
