#version 450
// Lambert lighting from one sun plus ambient, alpha test, distance fog.
// Resource sets follow SDL_GPU: fragment samplers in set 2, uniform buffers in set 3.

layout(location = 0) in vec3 in_world;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;
layout(location = 3) in vec4 in_color;

layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D albedo;

layout(set = 3, binding = 0) uniform Shading {
    vec4 material_color;
    vec4 sun_direction; // xyz: direction the light travels; w: alpha test threshold (0 = off)
    vec4 sun_color;     // rgb; a: 1 to light the surface, 0 for unlit
    vec4 ambient;       // rgb
    vec4 eye;           // xyz: camera position; w: fog start distance
    vec4 fog;           // rgb: fog color; a: fog end distance
};

void main() {
    vec4 c = texture(albedo, in_uv) * material_color * in_color;
    if (c.a < sun_direction.w) {
        discard;
    }
    vec3 to_eye = eye.xyz - in_world;
    vec3 n = normalize(in_normal);
    // Light both sides of a surface: face the normal towards the camera.
    if (dot(n, to_eye) < 0.0) {
        n = -n;
    }
    float diffuse = max(dot(n, -sun_direction.xyz), 0.0);
    vec3 light = mix(vec3(1.0), ambient.rgb + sun_color.rgb * diffuse, sun_color.a);
    vec3 rgb = c.rgb * light;
    float f = clamp((length(to_eye) - eye.w) / max(fog.a - eye.w, 1e-3), 0.0, 1.0);
    out_color = vec4(mix(rgb, fog.rgb, f), 1.0);
}
