// Body of the mesh fragment shaders: a textured surface lit by lighting.glsl.
// mesh.frag is the opaque variant, mesh_alpha.frag defines ALPHA_TEST and
// mesh_overlay.frag defines BLEND (output alpha for blending).

#include "common.glsl"
#include "lighting.glsl"

layout(location = 0) in vec3 in_world;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;
layout(location = 3) in vec4 in_color; // linear

layout(location = 0) out vec4 out_color;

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
    Surface s = Surface(in_world, n, c.rgb);
    vec3 rgb = material_params.y > 0.5 ? c.rgb : shadow_debug_view(evaluate_lighting(s), s);
#ifdef BLEND
    out_color = vec4(apply_fog(rgb, in_world), c.a);
#else
    out_color = vec4(apply_fog(rgb, in_world), 1.0);
#endif
}
