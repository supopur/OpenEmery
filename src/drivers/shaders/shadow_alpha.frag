#version 450
// Alpha-tested shadow casters (foliage, fences): pixels below the material's
// alpha cutoff cast no shadow, as they are not drawn in the scene either.

layout(location = 0) in vec2 in_uv;

layout(set = 2, binding = 0) uniform sampler2D albedo_map;

layout(set = 3, binding = 0) uniform Material {
    vec4 material_color;
    vec4 material_params; // x: alpha cutoff
};

void main() {
    if (texture(albedo_map, in_uv).a * material_color.a < material_params.x) {
        discard;
    }
}
