// Body of the static mesh vertex shaders: instanced, every instance an affine
// transform given as three rows. mesh.vert draws surfaces; overlay.vert defines
// OVERLAY and pulls overlays (decals) slightly towards the camera.
// Vertex uniform buffer 0 (SDL_GPU: set 1, binding 0) holds the camera.

#include "common.glsl"

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;
layout(location = 3) in vec4 in_color; // sRGB
layout(location = 4) in vec4 in_row0;
layout(location = 5) in vec4 in_row1;
layout(location = 6) in vec4 in_row2;
layout(location = 7) in uvec4 in_instance; // rigid tag, burn, heat, snow

layout(set = 1, binding = 0) uniform Frame {
    mat4 view_projection;
    vec4 frame_params; // x: overlay pull (fraction of the distance)
};

layout(location = 0) out vec3 out_world;
layout(location = 1) out vec3 out_normal;
layout(location = 2) out vec2 out_uv;
layout(location = 3) out vec4 out_color;
layout(location = 4) flat out vec4 out_burn;

// The depth pre-pass and the main pass must compute bit-identical depths.
invariant gl_Position;

void main() {
    vec3 world = transform_rows(in_row0, in_row1, in_row2, vec4(in_position, 1.0));
    out_world = world;
    out_normal = transform_rows(in_row0, in_row1, in_row2, vec4(in_normal, 0.0));
    out_uv = in_uv;
    out_burn = vec4(uintBitsToFloat(in_instance.yzw), in_instance.x == 0xffffffffu ? 1.0 : 0.0);
    out_color = vec4(srgb_to_linear(in_color.rgb), in_color.a);
    gl_Position = view_projection * vec4(world, 1.0);
#ifdef OVERLAY
    // Reversed depth = near / distance. Use one scale across the whole triangle.
    // A vertex behind the eye can otherwise double z before clipping, pulling a
    // large floor decal through objects even at pixels far from that vertex.
    gl_Position.z /= 1.0 - frame_params.x;
#endif
}
