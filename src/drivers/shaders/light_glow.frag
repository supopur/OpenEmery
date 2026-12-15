#version 450
#extension GL_GOOGLE_include_directive : require
// Radiation quads, after the scene into the resolved image: flat at their height, hidden where
// the scene is nearer (its distance from the eye), single sample.

#include "light_shade.glsl"

layout(set = 2, binding = 1) uniform sampler2D scene_distance;

layout(location = 0) out vec4 out_color;

void main() {
    float scene = texture(scene_distance, gl_FragCoord.xy * screen.xy).r;
    float d = distance(eye.xyz, in_world);
    // Quads at ground height (most mods) must not fight with the ground.
    if (d > scene + max(8.0, 0.003 * d)) {
        discard;
    }
    out_color = light_multiplier();
}
