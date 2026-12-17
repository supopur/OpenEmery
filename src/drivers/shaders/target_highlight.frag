#version 450
// The target highlight (D-131, docs/presentation.md "Target highlight"): the picked command's
// targets are drawn once more, last in the scene pass, with the scene's vertex shaders (the same
// depth, so the depth test GREATER_OR_EQUAL passes exactly on their visible surfaces) and blended
// towards a blue: premultiplied, dst * (1 - k) + colour * k. A soft tint where the surface faces
// the eye, stronger at the silhouette, pulsing with `highlight_colour.a` (render/target_highlight).
// Only the colour target is written; the distance and reflection targets are masked.

layout(location = 0) in vec3 in_world;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;
layout(location = 3) in vec4 in_color; // linear; its alpha takes part in the alpha test

layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D albedo_map; // for the alpha test only

// Fragment uniform buffer 0: the highlight.
layout(set = 3, binding = 0) uniform Highlight {
    vec4 highlight_eye;    // xyz: the eye
    vec4 highlight_colour; // rgb: linear, divided by the exposure; a: strength now, 0..1
};

// Fragment uniform buffer 1: the material (as mesh_fragment.glsl). x: the alpha cutoff, 0 for
// opaque materials (nothing is discarded) and the scene's cutoff for alpha-tested ones.
layout(set = 3, binding = 1) uniform Material {
    vec4 material_color;
    vec4 material_params;
    vec4 material_extra;
};

void main() {
    float alpha = texture(albedo_map, in_uv).a * material_color.a * in_color.a;
    if (alpha < material_params.x) {
        discard;
    }
    // The data's winding is not consistent (no culling): the normal may face away.
    vec3 n = normalize(in_normal);
    vec3 v = normalize(highlight_eye.xyz - in_world);
    float facing = abs(dot(n, v));
    float rim = (1.0 - facing) * (1.0 - facing);
    float k = clamp(highlight_colour.a * (0.4 + 0.6 * rim), 0.0, 1.0);
    out_color = vec4(highlight_colour.rgb * k, k);
}
