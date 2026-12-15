#version 450
// The light of the fixed lamps on one texel of the lamp map (render/lamps.hpp): the map seen
// from above, one full-screen triangle per chunk. The heights say what the light falls on and
// what stands between.

layout(set = 2, binding = 0) uniform sampler2D heights; // (top - z) / (top - bottom)

struct Lamp { // render::LampGpu
    vec4 position; // w: range
    vec4 color;    // rgb: linear, times intensity
};

layout(std430, set = 2, binding = 1) readonly buffer Lamps {
    Lamp lamps[];
};

layout(set = 3, binding = 0) uniform Bake {
    vec4 map;    // xy: world origin, z: size of a light texel, w: height texels per light texel
    vec4 range;  // x: bottom, y: top of the heights
    uvec4 chunk; // x: first lamp, y: how many
};

layout(location = 0) out vec4 out_light;  // rgb: what arrives, before the surface's angle
layout(location = 1) out vec4 out_toward; // weighted by it: xy to the lamps, z their height, w weight

float height_at(vec2 xy) {
    ivec2 at = clamp(ivec2((xy - map.xy) / map.z * map.w), ivec2(0), textureSize(heights, 0) - 1);
    return range.y - texelFetch(heights, at, 0).r * (range.y - range.x);
}

// How far around a lamp the heights are its own post and head, not something in the way.
const float OWN = 128.0;

void main() {
    vec2 xy = map.xy + gl_FragCoord.xy * map.z;
    float top = height_at(xy);
    vec3 light = vec3(0.0);
    vec4 toward = vec4(0.0);
    for (uint i = chunk.x; i < chunk.x + chunk.y; ++i) {
        Lamp l = lamps[i];
        vec2 to = l.position.xy - xy;
        float across2 = dot(to, to);
        float range2 = l.position.w * l.position.w;
        if (across2 >= range2) {
            continue;
        }
        float ground = top;
        if (across2 < OWN * OWN) { // right under it: the lowest around, past the post
            for (int k = 0; k < 4; ++k) {
                vec2 side = k < 2 ? vec2(float(k * 2 - 1), 0.0) : vec2(0.0, float(k * 2 - 5));
                ground = min(ground, height_at(xy + side * OWN));
            }
        }
        float above = l.position.z - ground;
        if (above <= 0.0) {
            continue; // a roof over the lamp
        }
        float visible = 1.0;
        for (int k = 1; k < 16 && visible > 0.0; ++k) {
            float t = float(k) / 16.0;
            vec2 p = xy + to * t;
            if (distance(p, l.position.xy) < OWN) {
                break;
            }
            float z = mix(ground + 20.0, l.position.z, t);
            visible *= 1.0 - clamp((height_at(p) - z - 16.0) / 48.0, 0.0, 1.0);
        }
        float q = across2 / range2;
        float window = clamp(1.0 - q * q, 0.0, 1.0);
        vec3 c = l.color.rgb * (window * window * visible / (across2 + above * above + 0.04 * range2));
        float weight = dot(c, vec3(0.3, 0.6, 0.1));
        light += c;
        toward += vec4(to, l.position.z, 1.0) * weight;
    }
    out_light = vec4(light, 1.0);
    out_toward = toward;
}
