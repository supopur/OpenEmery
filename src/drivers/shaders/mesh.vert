#version 450
// Lit, textured meshes. Instances come as the three rows of an affine transform.
// Resource sets follow SDL_GPU: vertex uniform buffers in set 1.

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;
layout(location = 3) in vec4 in_color;
layout(location = 4) in vec4 in_row0;
layout(location = 5) in vec4 in_row1;
layout(location = 6) in vec4 in_row2;

layout(set = 1, binding = 0) uniform Frame {
    mat4 view_projection;
};

layout(location = 0) out vec3 out_world;
layout(location = 1) out vec3 out_normal;
layout(location = 2) out vec2 out_uv;
layout(location = 3) out vec4 out_color;

void main() {
    vec4 p = vec4(in_position, 1.0);
    vec3 world = vec3(dot(in_row0, p), dot(in_row1, p), dot(in_row2, p));
    out_world = world;
    out_normal = vec3(dot(in_row0.xyz, in_normal), dot(in_row1.xyz, in_normal), dot(in_row2.xyz, in_normal));
    out_uv = in_uv;
    out_color = in_color;
    gl_Position = view_projection * vec4(world, 1.0);
}
