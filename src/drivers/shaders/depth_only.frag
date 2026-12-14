#version 450
// Depth pre-pass: the scene's opaque surfaces write depth, and their distance from
// the eye into the second target (soft particles, scorch marks); the main pass then
// shades each pixel once (no work for hidden fragments).

layout(location = 0) in vec3 in_world;

layout(location = 1) out float out_distance;

// Vertex uniform buffer 0 is the camera; the eye comes from the lighting uniform in
// other shaders. The pre-pass has its own fragment uniform: the eye.
layout(set = 3, binding = 0) uniform PrepassFrame {
    vec4 prepass_eye;
};

void main() {
    out_distance = distance(prepass_eye.xyz, in_world);
}
