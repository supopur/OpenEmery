#version 450
// Rain streaks and snow flakes (precip.vert). Drawn after the scene into the resolved HDR image,
// without a depth buffer: the scene's distance from the eye hides what is behind a surface (so
// drops end at the ground and on roofs) and softens it where it meets one. Premultiplied output
// (blend ONE, ONE_MINUS_SRC_ALPHA): rain is mostly added light, snow covers a little.

layout(location = 0) in vec2 in_uv;
layout(location = 1) in vec4 in_color;
layout(location = 2) flat in vec4 in_info; // x: kind (0 rain, 1 snow)
layout(location = 3) in vec3 in_world;

layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D scene_distance;

layout(set = 3, binding = 0) uniform PrecipScreen {
    vec4 screen; // xy: 1 / target size
    vec4 eye;    // xyz
};

void main() {
    float scene = texture(scene_distance, gl_FragCoord.xy * screen.xy).r;
    float d = distance(eye.xyz, in_world);
    // Gone behind a surface, soft where it meets one, faded very close to the eye.
    float visible = clamp((scene - d) / 30.0 + 0.25, 0.0, 1.0) * clamp((d - 25.0) / 75.0, 0.0, 1.0);
    float shape;
    float cover;
    if (in_info.x > 0.5) {
        float r = length(in_uv * 2.0 - 1.0);
        shape = 1.0 - smoothstep(0.25, 1.0, r);
        cover = 0.85;
    } else {
        float across = in_uv.x * 2.0 - 1.0;
        float along = in_uv.y;
        // Round head, tail fading out.
        shape = (1.0 - across * across) * smoothstep(0.0, 0.1, along) * pow(1.0 - along, 1.2);
        cover = 0.5;
    }
    float a = in_color.a * shape * visible;
    if (a <= 1e-4) {
        discard;
    }
    out_color = vec4(in_color.rgb * a, a * cover);
}
