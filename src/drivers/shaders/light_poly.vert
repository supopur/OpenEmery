#version 450
#extension GL_GOOGLE_include_directive : require
// Lit polygons and radiation quads of one prototype's lights, one instance per visible object.
// A dark light's triangles are degenerate.

#define LIGHT_STORAGE 0
#include "light_common.glsl"

layout(set = 1, binding = 1) uniform LightDrawUniform {
    uvec4 draw; // x: first object; y: 1 for radiation quads
};

layout(location = 0) in vec3 in_position;
layout(location = 1) in uint in_light;
layout(location = 2) in vec4 in_color; // display space
layout(location = 3) in vec2 in_uv;
layout(location = 4) in uint in_layer;

layout(location = 0) out vec2 out_uv;
layout(location = 1) out vec3 out_color;
layout(location = 2) out vec3 out_world;
layout(location = 3) flat out float out_level;
layout(location = 4) flat out uint out_layer;

void main() {
    LightObject o = light_objects[draw.x + uint(gl_InstanceIndex)];
    // A baked object's fixed lamps light the ground through the lamp map: no quads for them.
    float level = draw.y != 0u && o.info.w != 0u ? 0.0 : light_level(light_records[in_light], o, in_light);
    out_uv = in_uv;
    out_color = in_color.rgb;
    out_level = level;
    out_layer = in_layer;
    vec3 world = light_world(o, in_position);
    out_world = world;
    if (level <= 0.0) {
        gl_Position = vec4(-2.0, -2.0, 0.0, 1.0);
        return;
    }
    // The original's depth offset: drawn a little in front of the surface it lies on.
    vec3 to_eye = eye.xyz - world;
    float d = max(length(to_eye), 1.0);
    float shift = min(max(d * pull.x, pull.y), d * 0.5);
    gl_Position = view_projection * vec4(world + to_eye * (shift / d), 1.0);
}
