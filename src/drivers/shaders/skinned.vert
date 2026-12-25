#version 450
#extension GL_GOOGLE_include_directive : require
// Skinned meshes, instanced. Every vertex has up to four bone influences, each
// with the vertex position and normal in that bone's space (decision D-011):
// the posed position is the weighted sum of bone * local position. Bones come
// from a storage buffer of model-space transforms (three rows each); every
// instance names the first bone of its palette, so instances of one mesh can
// share a pose or have their own.

#include "common.glsl"

layout(location = 0) in vec4 in_influence0; // xyz: position in the bone's space; w: weight
layout(location = 1) in vec4 in_influence1;
layout(location = 2) in vec4 in_influence2;
layout(location = 3) in vec4 in_influence3;
layout(location = 4) in vec3 in_normal0;    // normal in the bone's space
layout(location = 5) in vec3 in_normal1;
layout(location = 6) in vec3 in_normal2;
layout(location = 7) in vec3 in_normal3;
layout(location = 8) in uvec4 in_bones;     // bone of each influence, within the palette
layout(location = 9) in vec2 in_uv;
layout(location = 10) in vec4 in_color;     // sRGB
layout(location = 11) in vec4 in_row0;
layout(location = 12) in vec4 in_row1;
layout(location = 13) in vec4 in_row2;
layout(location = 14) in uvec4 in_instance; // x: first bone of the palette; y, z, w: burn, heat, snow (float bits)

// Vertex storage buffer 0 (SDL_GPU: set 0, binding 0).
layout(std430, set = 0, binding = 0) readonly buffer Bones {
    vec4 bone_rows[]; // three per bone
};

layout(set = 1, binding = 0) uniform Frame {
    mat4 view_projection;
    vec4 frame_params; // see mesh_vertex.glsl
};

layout(location = 0) out vec3 out_world;
layout(location = 1) out vec3 out_normal;
layout(location = 2) out vec2 out_uv;
layout(location = 3) out vec4 out_color;
layout(location = 4) flat out vec4 out_burn;

// The depth pre-pass and the main pass must compute bit-identical depths.
invariant gl_Position;

void add_influence(uint bone, vec4 influence, vec3 normal, inout vec3 p, inout vec3 n) {
    if (influence.w > 0.0) {
        uint b = (in_instance.x + bone) * 3u;
        vec4 r0 = bone_rows[b];
        vec4 r1 = bone_rows[b + 1u];
        vec4 r2 = bone_rows[b + 2u];
        p += influence.w * transform_rows(r0, r1, r2, vec4(influence.xyz, 1.0));
        n += influence.w * transform_rows(r0, r1, r2, vec4(normal, 0.0));
    }
}

void main() {
    vec3 p = vec3(0.0);
    vec3 n = vec3(0.0);
    add_influence(in_bones.x, in_influence0, in_normal0, p, n);
    add_influence(in_bones.y, in_influence1, in_normal1, p, n);
    add_influence(in_bones.z, in_influence2, in_normal2, p, n);
    add_influence(in_bones.w, in_influence3, in_normal3, p, n);
    if (in_influence0.w <= 0.0) { // no influences: the position is in model space
        p = in_influence0.xyz;
        n = in_normal0;
    }
    vec3 world = transform_rows(in_row0, in_row1, in_row2, vec4(p, 1.0));
    out_world = world;
    out_normal = transform_rows(in_row0, in_row1, in_row2, vec4(n, 0.0));
    out_uv = in_uv;
    // The heat goes out as -1 - heat: a negative y tells the fragment shader this is a person (skinned),
    // which never reflects (mesh_fragment.glsl).
    out_burn = vec4(uintBitsToFloat(in_instance.y), -1.0 - uintBitsToFloat(in_instance.z),
                    uintBitsToFloat(in_instance.w), 0.0);
    out_color = vec4(srgb_to_linear(in_color.rgb), in_color.a);
    gl_Position = view_projection * vec4(world, 1.0);
}
