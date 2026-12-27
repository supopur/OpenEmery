#version 450
#extension GL_GOOGLE_include_directive : require
// The sky map: the whole sky but sun disc, moon disc and stars, which sky.frag adds behind the scene.
// rgb: light in units of the sky's mean; a: how much of what is above the clouds shows. The renderer
// draws a strip of it per frame (gpu_sky.cpp).

#include "sky.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler3D cloud_noise; // render::make_cloud_noise
layout(set = 2, binding = 1) uniform sampler2D image_from;  // a mod's panoramas, render::encode_sky_image
layout(set = 2, binding = 2) uniform sampler2D image_to;

const float CLOUD_LOW = 1.3; // km
const float CLOUD_DEEP = 1.7;

// Cloud at a point (km), 0..1; `h` is its height in the layer, 0..1. Coarse: without the ragged edge.
float cloud_at(vec3 p, float h, bool fine) {
    vec3 q = (p + vec3(sky[12].xy, 0.0)) * sky[5].w;
    float change = sky[12].z;
    // Large patches of more and less cloud, so that the sky is not one even pattern.
    float patches = textureLod(cloud_noise, vec3(q.xy / 61.0, 0.37 + change * 0.1), 0.0).r - 0.5;
    float cover = sky[2].w;
    float share = clamp(cover + patches * 0.7 * cover * (1.0 - cover) * 2.0, 0.0, 1.0);
    // The noise repeats: bent by the patches and turned, it does not do so in rows.
    q.xy = mat2(0.819, 0.574, -0.574, 0.819) * q.xy + patches * vec2(3.5, -2.0);
    float shape = textureLod(cloud_noise, vec3(q.xy / 7.3, q.z / 6.5 + change), 0.0).r;
    // Flat below, round above; a closed cover fills its layer.
    float rounded = smoothstep(0.0, 0.12, h) * (1.0 - smoothstep(mix(0.35, 0.8, shape), 1.0, h));
    float d = shape * mix(rounded, smoothstep(0.0, 0.1, h) * smoothstep(1.0, 0.85, h), cover * cover) - (1.0 - share);
    d /= max(share, 0.15);
    if (cover > 0.9) d += (cover - 0.9) * 5.0 * smoothstep(0.0, 0.1, h) * smoothstep(1.0, 0.85, h);
    if (d <= 0.0) return 0.0;
    if (fine) {
        float ragged = 1.0 - textureLod(cloud_noise, vec3(q.xy / 1.9, q.z / 1.9 - change * 2.0), 0.0).g;
        ragged = 0.65 * ragged + 0.35 * (1.0 - textureLod(cloud_noise, q / 0.53, 0.0).g);
        d -= ragged * sky[4].w * 1.3 * (1.0 - clamp(d, 0.0, 1.0));
    }
    return clamp(d * 1.6, 0.0, 1.0);
}

float hg(float c, float g) {
    return (1.0 - g * g) / (4.0 * SKY_PI * pow(1.0 + g * g - 2.0 * g * c, 1.5));
}

// The clouds over `behind`, the clear sky in the same direction; what shows through goes to `clear`.
vec3 clouds(vec3 dir, vec3 behind, inout float clear) {
    float mu = max(dir.z, 0.0);
    float t0 = way_to(CLOUD_LOW, mu);
    float t1 = way_to(CLOUD_LOW + CLOUD_DEEP, mu);
    float steps = sky[12].w;
    float dt = min(t1 - t0, 14.0) / steps;
    vec3 sun = normalize(vec3(sky[3].xy, max(sky[3].z, 0.06)));
    float c = dot(dir, sky[3].xyz);
    float sigma = 14.0 * sky[3].w;
    // Four neighbours take their samples a quarter of a step apart. sky.frag's filter and the smaller
    // copies average exactly such squares, so four times the samples are seen and no pattern.
    ivec2 at4 = ivec2(gl_FragCoord.xy) & 1;
    float phase = (float((at4.x ^ at4.y) * 2 + at4.y) + 0.5) * 0.25;
    float t = t0 + dt * phase;
    float end = t0 + dt * steps;
    // Long steps through clear air; where one lands in a cloud, back and on in quarters.
    float small_step = dt * 0.25;
    bool inside = false;
    int misses = 0;
    vec3 light = vec3(0.0);
    float through = 1.0;
    float far = 0.0;
    float weight = 0.0;
    for (float i = 0.0; i < steps * 4.0 && t < end && through > 0.02; i += 1.0) {
        vec3 p = dir * t;
        float high = p.z + dot(p.xy, p.xy) / (2.0 * PLANET);
        float h = (high - CLOUD_LOW) / CLOUD_DEEP;
        if (!inside) {
            if (cloud_at(vec3(p.xy, high), h, false) <= 0.0) {
                t += dt;
                continue;
            }
            inside = true;
            misses = 0;
            t = max(t - dt * 0.75 - small_step * phase, t0);
            continue;
        }
        float d = cloud_at(vec3(p.xy, high), h, true);
        if (d <= 0.0) {
            inside = ++misses < 6;
            t += small_step;
            continue;
        }
        misses = 0;
        // How much cloud is between here and the sun.
        float depth = 0.0;
        float reach = 0.09;
        float at = 0.05;
        for (int k = 0; k < 4; ++k) {
            vec3 q = vec3(p.xy, high) + sun * at;
            float hq = (q.z - CLOUD_LOW) / CLOUD_DEEP;
            if (hq < 1.0) depth += cloud_at(q, hq, false) * reach;
            at += reach * 1.5;
            reach *= 2.0;
        }
        depth *= sigma;
        // Light scattered once, and twice more by weaker, rounder copies of it.
        float beam = exp(-depth) * mix(hg(c, 0.75), hg(c, -0.2), 0.35) +
                     0.5 * exp(-0.35 * depth) * mix(hg(c, 0.4), hg(c, -0.1), 0.4) +
                     0.28 * exp(-0.1 * depth) / (4.0 * SKY_PI);
        // Thin edges scatter little back.
        beam *= 1.0 - 0.6 * exp(-d * sigma * 0.25);
        vec3 lit = sky[2].rgb * (beam * SKY_PI) + mix(sky[5].rgb, sky[4].rgb, clamp(h, 0.0, 1.0));
        float passes = exp(-d * sigma * small_step);
        light += lit * (through * (1.0 - passes));
        far += t * through * (1.0 - passes);
        weight += through * (1.0 - passes);
        through *= passes;
        t += small_step;
    }
    if (weight > 0.0) {
        // Air in front of far clouds: they fade into the sky behind them.
        float veil = 1.0 - exp(-max(far / weight - 4.0, 0.0) / 38.0);
        light = mix(light, behind * weight, veil);
    }
    clear *= through;
    return behind * through + light;
}

vec3 picture(sampler2D image, vec3 dir, float brightness) {
    vec2 uv = vec2(atan(dir.y, dir.x) / (2.0 * SKY_PI) + sky[13].w, acos(clamp(dir.z, 0.0, 1.0)) / SKY_PI);
    vec4 c = textureLod(image, uv, 0.0);
    vec3 root = c.rgb * c.a * 8.0;
    return root * root * brightness;
}

void main() {
    vec3 dir = sky_dir(in_uv);
    float clear = 1.0;
    float low = 1.0 - dir.z;
    float weight_from = sky[13].y * (1.0 - sky[13].x);
    float weight_to = sky[13].z * sky[13].x;
    float drawn = 1.0 - weight_from - weight_to;
    vec3 colour = vec3(0.0);
    if (drawn > 0.0) {
        colour = clear_sky(dir, sky[0].xyz, sky[6].w, sky[1].w) * sky[1].rgb;
        colour += sky[8].rgb * (0.75 + 0.6 * low * low);
        // Moonlight in the air, and the city's over the horizon.
        float moon = max(dot(dir, sky[9].xyz), 0.0);
        colour += sky[10].rgb * (0.05 * pow(moon, 350.0) + 0.012 * pow(moon, 24.0));
        colour += sky[11].rgb * exp(-dir.z * 7.0);
        colour *= mix(sky[6].rgb, sky[7].rgb, pow(low, 3.0));
        if (sky[0].w > 0.0) {
            vec2 p = dir.xy * way_to(8.0, dir.z) + sky[12].xy * 1.7;
            // Long streaks, combed by the wind, in some parts of the sky.
            float streaks = textureLod(cloud_noise, vec3(p.x / 70.0 + p.y / 160.0, p.y / 19.0, 0.61), 0.0).r;
            float comb = textureLod(cloud_noise, vec3(p.x / 21.0 + p.y / 50.0, p.y / 4.1, 0.13), 0.0).r;
            float where = textureLod(cloud_noise, vec3(p / 190.0, 0.83), 0.0).r;
            float thin = smoothstep(0.45, 1.3, streaks * 0.7 + comb * 0.35 + where * 0.4) * sky[0].w;
            thin *= smoothstep(0.02, 0.2, dir.z);
            float c = dot(dir, sky[3].xyz);
            vec3 lit = sky[2].rgb * (SKY_PI * (0.6 * hg(c, 0.7) + 0.09)) + sky[4].rgb * 0.6;
            colour = mix(colour, lit, thin * 0.75);
            clear *= 1.0 - thin * 0.75;
        }
        if (sky[2].w > 0.0) colour = clouds(dir, colour, clear);
    }
    colour *= drawn;
    clear *= drawn;
    if (weight_from > 0.0) colour += picture(image_from, dir, sky[14].x) * weight_from;
    if (weight_to > 0.0) colour += picture(image_to, dir, sky[14].y) * weight_to;
    out_color = vec4(min(colour, vec3(60.0)), clear);
}
