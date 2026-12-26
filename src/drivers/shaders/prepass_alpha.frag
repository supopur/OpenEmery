#version 450
// Depth pre-pass of alpha-tested surfaces (foliage, fences): only the alpha test of mesh_fragment.glsl.
// The main pass then shades what is left at equal depth with the opaque shader, so a pixel under ten
// layers of leaves is lit once, not ten times.

layout(location = 2) in vec2 in_uv;
layout(location = 3) in vec4 in_color; // its alpha takes part in the test

layout(set = 2, binding = 0) uniform sampler2D albedo_map;

// Slot 0 is the pre-pass's frame (unused here); slot 1 is the material, as in mesh_fragment.glsl.
layout(set = 3, binding = 0) uniform PrepassFrame {
    vec4 prepass_eye;
};
layout(set = 3, binding = 1) uniform Material {
    vec4 material_color;
    vec4 material_params; // x: alpha cutoff
};

void main() {
    if (texture(albedo_map, in_uv).a * material_color.a * in_color.a < material_params.x) {
        discard;
    }
}
