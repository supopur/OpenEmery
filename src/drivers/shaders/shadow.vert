#version 450
#extension GL_GOOGLE_include_directive : require
// Shadow casters, static meshes, instanced: depth only, plus texture coordinates
// for alpha-tested casters. Vertex uniform buffer 0 holds the light's view-projection.

#include "common.glsl"

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec4 in_row0;
layout(location = 3) in vec4 in_row1;
layout(location = 4) in vec4 in_row2;

layout(set = 1, binding = 0) uniform Frame {
    mat4 view_projection;
};

layout(location = 0) out vec2 out_uv;

void main() {
    vec3 world = transform_rows(in_row0, in_row1, in_row2, vec4(in_position, 1.0));
    out_uv = in_uv;
    gl_Position = view_projection * vec4(world, 1.0);
}
