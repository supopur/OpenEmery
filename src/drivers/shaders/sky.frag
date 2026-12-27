#version 450
#extension GL_GOOGLE_include_directive : require
// The sky behind the scene, where nothing else was drawn: the sky map, and what is too small for it, the
// sun, the moon and the stars. Only the colour target is written; the distance stays "far".

#include "common.glsl"
#include "sky.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D sky_map;

// Stars on a grid of cells around the eye, one at a random place in some of them. `pixel`: the size of
// a pixel as an angle, so that a star is never smaller than one and does not flicker.
float stars(vec3 dir, float pixel) {
    const float CELLS = 90.0;
    vec3 p = dir * CELLS;
    vec3 cell = floor(p);
    ivec3 c = ivec3(cell);
    uint seed = uint(c.x) * 73856093u ^ uint(c.y) * 19349663u ^ uint(c.z) * 83492791u;
    float luck = hash01(seed);
    if (luck > 0.12) return 0.0;
    vec3 at = cell + 0.2 + 0.6 * vec3(hash01(seed + 1u), hash01(seed + 2u), hash01(seed + 3u));
    float away = length(cross(dir, normalize(at))) / max(pixel, 0.0004);
    float bright = hash01(seed + 4u);
    return exp(-away * away * 1.2) * (0.15 + 3.0 * pow(bright, 9.0));
}

void main() {
    vec2 ndc = vec2(in_uv.x * 2.0 - 1.0, 1.0 - in_uv.y * 2.0);
    vec3 dir = normalize(sky[16].xyz + sky[17].xyz * ndc.x + sky[18].xyz * ndc.y);
    float pixel = length(fwidth(dir));
    // The mean of a square of two by two texels, wherever it falls (see clouds() in sky_map.frag).
    vec2 uv = sky_uv(dir);
    vec2 half_texel = vec2(0.5 / sky_params.y);
    float blur = 4.0 * smoothstep(0.0, 0.1, -dir.z); // land shows no clouds
    vec4 seen = 0.25 * (textureLod(sky_map, uv - half_texel, blur) + textureLod(sky_map, uv + half_texel, blur) +
                        textureLod(sky_map, uv + half_texel * vec2(1.0, -1.0), blur) +
                        textureLod(sky_map, uv + half_texel * vec2(-1.0, 1.0), blur));
    vec3 colour = seen.rgb;
    if (dir.z > 0.0) {
        vec3 above = vec3(0.0);
        if (sky[7].w > 0.0) {
            above += vec3(0.85, 0.92, 1.0) * (stars(dir, pixel) * 5.0 * sky[7].w * smoothstep(0.02, 0.35, dir.z));
        }
        float moon_size = sky[9].w;
        if (moon_size > 0.0 && dot(sky[10].rgb, vec3(1.0)) > 0.0 && dot(dir, sky[9].xyz) > 0.5) {
            // The moon as a ball lit from the side its phase says.
            vec3 side = normalize(cross(vec3(0.0, 0.0, 1.0), sky[9].xyz) + vec3(1e-5, 0.0, 0.0));
            vec3 top = cross(sky[9].xyz, side);
            vec2 q = vec2(dot(dir, side), dot(dir, top)) / moon_size;
            float r = length(q);
            float edge = 1.0 - smoothstep(1.0 - 1.5 * pixel / moon_size, 1.0, r);
            if (edge > 0.0) {
                vec3 ball = vec3(q, sqrt(max(1.0 - r * r, 0.0)));
                float turn = sky[10].w * 2.0 * SKY_PI;
                float lit = smoothstep(-0.05, 0.25, dot(ball, vec3(sin(turn), 0.0, -cos(turn))));
                float seas = value_noise3(ball * 2.3 + 5.0) * 0.6 + value_noise3(ball * 6.0) * 0.4;
                above = mix(above, sky[10].rgb * (0.03 + lit * mix(0.45, 1.0, smoothstep(0.35, 0.65, seas))), edge);
            }
        }
        float sun_size = sky[11].w;
        if (sun_size > 0.0 && dot(sky[19].rgb, vec3(1.0)) > 0.0) {
            float away = length(dir - sky[0].xyz);
            above += sky[19].rgb * (1.0 - smoothstep(sun_size - pixel, sun_size + pixel, away));
        }
        colour += above * seen.a * seen.a;
    } else {
        // Below the horizon: the haze over land that is not there.
        vec3 land = mix(colour, vec3(dot(colour, vec3(0.2126, 0.7152, 0.0722))), 0.6) * vec3(0.34, 0.38, 0.36);
        colour = mix(colour, land, smoothstep(-0.005, 0.11, -dir.z) * 0.85);
    }
    colour = mix(colour, sky[15].rgb, sky[14].z);
    out_color = vec4(colour * sky_params.x, 1.0);
}
