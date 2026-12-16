#version 450
// Coronas, in the tone-mapping pass: added to the finished, display-space frame (d + s alpha(s),
// alpha test at 0.01, as the original's Corona shader). The light's colour does not tint them.

layout(location = 0) in vec3 in_uv;
layout(location = 1) flat in float in_strength;
layout(location = 2) flat in vec3 in_tint; // white, but for the glows made for a sidecar

layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2DArray coronas; // display space

void main() {
    vec4 t = texture(coronas, in_uv);
    if (t.a < 0.01) {
        discard;
    }
    out_color = vec4(t.rgb * in_tint * (t.a * in_strength), 0.0);
}
