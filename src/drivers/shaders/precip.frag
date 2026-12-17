#version 450
// Rain streaks and snow flakes (precip.vert). Drawn after the scene into the resolved HDR image,
// without a depth buffer; what is behind a surface was already dropped by the vertex shader.
// Premultiplied output (blend ONE, ONE_MINUS_SRC_ALPHA): rain is mostly added light, snow covers a
// little. One texture read at most (a snowflake's shape), no loops.

layout(location = 0) in vec2 in_uv;
layout(location = 1) in vec4 in_color;
layout(location = 2) flat in float in_kind; // 0 rain streak, 1 snow dot, 2 snowflake shape

layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D flake_atlas;

void main() {
    float shape;
    float cover;
    if (in_kind > 1.5) {
        // Mip-mapped: the arms stay as thin lines instead of vanishing into a round blob. A little
        // contrast keeps them white rather than grey once filtered down.
        shape = smoothstep(0.04, 0.55, texture(flake_atlas, in_uv).r);
        cover = 0.85;
    } else if (in_kind > 0.5) {
        vec2 p = in_uv * 2.0 - 1.0;
        shape = 1.0 - smoothstep(0.25, 1.0, length(p));
        cover = 0.85;
    } else {
        float across = in_uv.x * 2.0 - 1.0;
        float along = in_uv.y;
        // Round head, tail fading out.
        shape = (1.0 - across * across) * smoothstep(0.0, 0.1, along) * pow(1.0 - along, 1.2);
        cover = 0.5;
    }
    float a = in_color.a * shape;
    if (a <= 1e-4) {
        discard;
    }
    out_color = vec4(in_color.rgb * a, a * cover);
}
