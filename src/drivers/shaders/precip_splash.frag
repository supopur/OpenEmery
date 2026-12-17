#version 450
// Rain splashes (precip_splash.vert): a small soft speck that fades fast, with only a hint of a
// ring as it widens. See-through: only light is added, nothing of the ground is covered. Premultiplied output
// (blend ONE, ONE_MINUS_SRC_ALPHA), mostly added light.

layout(location = 0) in vec2 in_uv; // -1..1 over the quad
layout(location = 1) in vec4 in_color;
layout(location = 2) flat in vec4 in_info; // x: age 0..1

layout(location = 0) out vec4 out_color;

void main() {
    float age = in_info.x;
    float r = length(in_uv);
    if (r > 1.0) {
        discard;
    }
    // The ring starts small and reaches the quad's edge at the end of its life.
    float ring_r = 0.3 + 0.7 * sqrt(age);
    float ring = exp(-pow((r - ring_r) / 0.14, 2.0));
    float dot_core = (1.0 - age) * (1.0 - age) * (1.0 - smoothstep(0.0, 0.4, r));
    float shape = clamp(ring * 0.6 + dot_core, 0.0, 1.0);
    float a = in_color.a * shape;
    if (a <= 1e-4) {
        discard;
    }
    // Purely added light (alpha 0): the ground shows through, the splash is a see-through sheen.
    out_color = vec4(in_color.rgb * a, 0.0);
}
