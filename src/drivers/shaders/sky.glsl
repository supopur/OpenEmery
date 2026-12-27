// The sky (docs/presentation.md "Sky"), in units of its own mean brightness. render::apply_sky
// (src/render/src/sky.cpp) fills the block and has the same air, for the light it gives.
//   0 towards the sun, cirrus          10 moonlight, moon phase
//   1 sunlight before the air, glow    11 city glow, sun's angular radius
//   2 light on clouds, cover           12 cloud drift xy (km), change, samples
//   3 towards that light, density      13 pictures: mix, first is there, second is there, turn
//   4 light on clouds' tops, detail    14 pictures: brightness of the first, of the second; fog
//   5 on their undersides, 1 / scale   15 fog colour
//   6 zenith tint, haze                16 camera forward
//   7 horizon tint, stars              17 camera right
//   8 night sky, time (s)              18 camera up
//   9 towards the moon, its radius     19 the sun's disc
#define SKY_VECTORS 20

#include "sky_dome.glsl"

layout(set = 3, binding = 0) uniform Sky {
    vec4 sky[SKY_VECTORS];
    vec4 sky_params; // x: the sky's brightness in the frame's light; y: side of the map
};

const float SKY_PI = 3.14159265;
const float PLANET = 6360.0; // km
const float AIR_TOP = 70.0;
const vec3 RAYLEIGH = vec3(0.0058, 0.01356, 0.0331);
const vec3 OZONE = vec3(0.00975, 0.0282, 0.0013);
const float MIE = 0.007;
const float SPREAD = 0.05;
// Three colours stand for the whole spectrum, which leaves low skies greener than they are.
const vec3 WHITE = vec3(1.07, 0.96, 1.05);

// How far it is from the ground to a height (km) along a ray of slope `mu`, on the round Earth.
float way_to(float height, float mu) {
    float r = PLANET + 0.1;
    return (2.0 * r * height + height * height) / (r * mu + sqrt(r * r * mu * mu + 2.0 * r * height + height * height));
}

float air_mass(float x, float mu) {
    float c = sqrt(0.5 * SKY_PI * x);
    if (mu >= 0.0) return c / ((c - 1.0) * mu + 1.0);
    float low = x * sqrt(max(1.0 - mu * mu, 0.0));
    return 2.0 * sqrt(0.5 * SKY_PI * low) * exp(min(x - low, 50.0)) - c / ((c - 1.0) * -mu + 1.0);
}

vec3 sun_depth(float height, float mu, float haze) {
    float r = exp(-height / 8.0) * 8.0 * air_mass((PLANET + height) / 8.0, mu);
    float m = exp(-height / 1.2) * 1.2 * air_mass((PLANET + height) / 1.2, mu);
    float o = air_mass((PLANET + max(height, 20.0)) / 8.0, mu);
    return RAYLEIGH * r + OZONE * o + vec3(1.1 * MIE * haze * m);
}

// The clear sky for a sun of 1 outside the air; `glow` scales the bright patch around the sun.
vec3 clear_sky(vec3 dir, vec3 sun, float haze, float glow) {
    float mu = max(dir.z, 0.0);
    float r0 = PLANET + 0.1;
    float reach = way_to(AIR_TOP, mu);
    float c = dot(vec3(dir.xy, mu), sun);
    float rayleigh = 3.0 / (16.0 * SKY_PI) * (1.0 + c * c);
    const float g = 0.76;
    float mie = 3.0 / (8.0 * SKY_PI) * (1.0 - g * g) * (1.0 + c * c) /
                ((2.0 + g * g) * pow(1.0 + g * g - 2.0 * g * c, 1.5)) * glow;
    vec3 light = vec3(0.0);
    vec3 seen = vec3(0.0);
    const int STEPS = 12;
    for (int i = 0; i < STEPS; ++i) {
        float a = float(i) / float(STEPS);
        float b = float(i + 1) / float(STEPS);
        float t = reach * 0.25 * (a + b) * (a + b);
        float dt = reach * (b * b - a * a);
        float rise = 2.0 * r0 * mu * t + t * t;
        float radius = sqrt(r0 * r0 + rise);
        float height = 0.1 + rise / (r0 + radius);
        float to_sun = (t * dot(dir.xy, sun.xy) + (r0 + t * mu) * sun.z) / radius;
        float dr = exp(-height / 8.0) * dt;
        float dm = exp(-height / 1.2) * dt * haze;
        vec3 part = RAYLEIGH * dr + vec3(1.1 * MIE * dm);
        vec3 way = seen + part * 0.5;
        vec3 sunward = sun_depth(height, to_sun, haze);
        light += exp(-(way + sunward)) * (RAYLEIGH * (dr * rayleigh) + vec3(MIE * dm * mie)) +
                 exp(-(way * 0.6 + sunward * 0.25)) * (RAYLEIGH * dr + vec3(MIE * dm)) * SPREAD;
        seen += part;
    }
    return light * WHITE;
}
