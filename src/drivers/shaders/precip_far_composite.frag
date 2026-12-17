#version 450
// Far rain and snow (precip_far.frag), drawn at half the width and height, laid over the full
// picture: one bilinear read a pixel. Premultiplied colour and cover, as the near particles.

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D far_rain;

void main() {
    vec4 c = texture(far_rain, in_uv);
    if (c.a <= 1e-4 && dot(c.rgb, vec3(1.0)) <= 1e-4) {
        discard;
    }
    out_color = c;
}
