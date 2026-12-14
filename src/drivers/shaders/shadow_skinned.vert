#version 450
#extension GL_GOOGLE_include_directive : require
// Shadow casters, skinned meshes, instanced: the positions of skinned.vert
// (sum of weight * bone * position in the bone's space), without normals.

#include "common.glsl"

layout(location = 0) in vec4 in_influence0; // xyz: position in the bone's space; w: weight
layout(location = 1) in vec4 in_influence1;
layout(location = 2) in vec4 in_influence2;
layout(location = 3) in vec4 in_influence3;
layout(location = 4) in uvec4 in_bones;
layout(location = 5) in vec2 in_uv;
layout(location = 6) in vec4 in_row0;
layout(location = 7) in vec4 in_row1;
layout(location = 8) in vec4 in_row2;
layout(location = 9) in uvec4 in_instance; // x: first bone of the palette

layout(std430, set = 0, binding = 0) readonly buffer Bones {
    vec4 bone_rows[]; // three per bone
};

layout(set = 1, binding = 0) uniform Frame {
    mat4 view_projection;
};

layout(location = 0) out vec2 out_uv;

vec3 bone_point(uint bone, vec4 influence) {
    uint b = (in_instance.x + bone) * 3u;
    return influence.w * transform_rows(bone_rows[b], bone_rows[b + 1u], bone_rows[b + 2u], vec4(influence.xyz, 1.0));
}

void main() {
    vec3 p = in_influence0.xyz; // no influences: the position is in model space
    if (in_influence0.w > 0.0) {
        p = bone_point(in_bones.x, in_influence0);
        if (in_influence1.w > 0.0) p += bone_point(in_bones.y, in_influence1);
        if (in_influence2.w > 0.0) p += bone_point(in_bones.z, in_influence2);
        if (in_influence3.w > 0.0) p += bone_point(in_bones.w, in_influence3);
    }
    vec3 world = transform_rows(in_row0, in_row1, in_row2, vec4(p, 1.0));
    out_uv = in_uv;
    gl_Position = view_projection * vec4(world, 1.0);
}
