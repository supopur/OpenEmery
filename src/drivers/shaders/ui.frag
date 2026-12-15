#version 450
// Interface pictures and glyphs times the vertex colour. Textures are sampled
// without sRGB decoding and written to the display's UNORM target as they are,
// so the art is blended in the colour space it was made in, as the original did.

layout(location = 0) in vec2 in_uv;
layout(location = 1) in vec4 in_color;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D ui_texture;

void main() {
    out_color = texture(ui_texture, in_uv) * in_color;
}
