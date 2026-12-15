#version 450
#extension GL_GOOGLE_include_directive : require
// Lit polygons, in the scene pass after the opaque surfaces: depth tested, no depth or distance
// write (the second target is masked).

#include "light_shade.glsl"

layout(location = 0) out vec4 out_color;
layout(location = 1) out vec4 out_distance; // masked

void main() {
    out_color = light_multiplier();
    out_distance = vec4(0.0);
}
