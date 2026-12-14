#version 450
#extension GL_GOOGLE_include_directive : require
// Detail polygons (D-031): a grey detail texture multiplied onto the surface under
// it, as the original's "modulate 2x" (twice the texture's color, so mid grey
// changes nothing), faded out by the vertex alpha at the polygon's edges. The
// surface under it is already lit, so this needs no lighting of its own.
// Blend: destination times (2 x output): src DST_COLOR, dst SRC_COLOR.

// The start of lighting.glsl's Lighting block (fragment uniform buffer 0): only the
// camera and the fog are needed here.
layout(set = 3, binding = 0) uniform Lighting {
    vec4 eye;
    vec4 sky_ambient;
    vec4 ground_ambient;
    vec4 fog_color;
    vec4 fog_range;
};

layout(location = 0) in vec3 in_world;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;
layout(location = 3) in vec4 in_color; // linear

layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D albedo_map; // sRGB

void main() {
    // The original multiplied in gamma space; in linear terms the factor is
    // (2 t)^2.2 for the gamma-space texture value t, about 4.6 times the linear one.
    vec3 factor = min(texture(albedo_map, in_uv).rgb * 4.59, vec3(4.0));
    float span = max(fog_range.y - fog_range.x, 1e-3);
    float fog = clamp((distance(eye.xyz, in_world) - fog_range.x) / span, 0.0, 1.0);
    float weight = in_color.a * (1.0 - fog);
    if (weight < 0.004) {
        discard;
    }
    out_color = vec4(mix(vec3(1.0), factor, weight) * 0.5, 1.0);
}
