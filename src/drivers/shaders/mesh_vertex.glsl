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
layout(location = 7) in vec3 in_burn; // render::GpuInstance burn, heat, snow

layout(set = 1, binding = 0) uniform Frame {
    mat4 view_projection;
    vec4 frame_params; // x: overlay pull (fraction of the distance); y: least pull (world units)
};

layout(location = 0) out vec3 out_world;
layout(location = 1) out vec3 out_normal;
layout(location = 2) out vec2 out_uv;
layout(location = 3) out vec4 out_color;
layout(location = 4) flat out vec3 out_burn;

// The depth pre-pass and the main pass must compute bit-identical depths.
invariant gl_Position;

void main() {
    vec3 world = transform_rows(in_row0, in_row1, in_row2, vec4(in_position, 1.0));
    out_world = world;
    out_normal = transform_rows(in_row0, in_row1, in_row2, vec4(in_normal, 0.0));
    out_uv = in_uv;
    out_burn = in_burn;
    out_color = vec4(srgb_to_linear(in_color.rgb), in_color.a);
    gl_Position = view_projection * vec4(world, 1.0);
#ifdef OVERLAY
    // Reversed infinite projection: depth = near / distance, w = distance. The
    // overlay is drawn as if it were closer by a small fraction of its distance
    // (at least a few units), so it never fights the surface under it at any
    // distance, yet stays hidden behind anything really in front of it.
    float d = gl_Position.w;
    float pulled = max(d - max(d * frame_params.x, frame_params.y), d * 0.5);
    gl_Position.z *= d / pulled;
#endif
}
