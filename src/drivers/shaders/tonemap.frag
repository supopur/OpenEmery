#version 450
#extension GL_GOOGLE_include_directive : require
// Tone mapping: the linear HDR frame to the display. Exposure, then the Khronos
// PBR Neutral curve (keeps the colors of the original art up to about 0.8 and
// rolls off highlights without hue shifts), then sRGB encoding into a UNORM
// target. Post effects go before the curve: the light in fog and the bloom are added here.

#include "common.glsl"
#include "look.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D hdr_frame;
layout(set = 2, binding = 1) uniform sampler2D haze_offsets; // particles.frag: heat haze, in pixels
layout(set = 2, binding = 2) uniform sampler2D bloom_frame;  // bloom_*.frag, already exposed
layout(set = 2, binding = 3) uniform sampler2D fog_frame;    // fog_light.frag, linear light

layout(set = 2, binding = 4) uniform sampler2D scene_distance;
layout(set = 2, binding = 5) uniform sampler2D lut_from; // look.glsl: lookup table strips, linear data
layout(set = 2, binding = 6) uniform sampler2D lut_to;

layout(set = 3, binding = 0) uniform Tonemap {
    // x: exposure; y: bit 0 haze offsets are to be applied, bit 1 keep the dark values (the
    // original's time-of-day light); zw: 1 / frame size
    vec4 tonemap_params;
    // x: what the bloom is multiplied by, 0: none; y: fog; z: photographic, 2: hdr_frame is the lens's
    // and its alpha says how sharp a pixel is; w: focal pixels
    vec4 bloom_params;
    vec4 look[LOOK_VECTORS]; // look.glsl; read only while y has bit 2
    vec4 detail; // x: pixels that count as one for grain and sharpening
};

vec3 pbr_neutral(vec3 color) {
    const float start = 0.8 - 0.04;
    const float desaturation = 0.15;
    float x = min(color.r, min(color.g, color.b));
    float offset = x < 0.08 ? x - 6.25 * x * x : 0.04;
    // The toe would crush the original's night, whose values are very small.
    if (mod(tonemap_params.y, 4.0) < 2.0) {
        color -= offset;
    }
    float peak = max(color.r, max(color.g, color.b));
    if (peak < start) {
        return color;
    }
    const float d = 1.0 - start;
    float new_peak = 1.0 - d * d / (peak + d - start);
    color *= new_peak / peak;
    float g = 1.0 - 1.0 / (desaturation * (peak - new_peak) + 1.0);
    return mix(color, vec3(new_peak), g);
}

// Contact shading (photographic only), in world units unless said otherwise.
#define AO_RADIUS 24.0
#define AO_MIN_RADIUS 0.002 // of the frame's height
#define AO_MAX_RADIUS 0.014 // of the frame's height
#define AO_BIAS 0.13
#define AO_STRENGTH 0.19
#define AO_FADE_NEAR 4200.0
#define AO_FADE_FAR 12000.0

// Paired horizon samples cancel the slope of a flat road. Ignore large
// depth jumps so a roof does not leave a dark outline on the street below.
float horizon(vec2 uv, vec2 delta, float depth, float span) {
    vec2 h = depth - vec2(textureLod(scene_distance, uv + delta, 0.0).r,
                          textureLod(scene_distance, uv - delta, 0.0).r);
    vec2 slope = h * inversesqrt(h * h + vec2(span * span));
    // At close zoom the screen radius cap makes each tap cover less world space.
    // Scale depth rejection with that footprint, including the shorter diagonal taps.
    float reach = min(span, AO_RADIUS);
    float range = 1.0 - smoothstep(0.75 * reach, 2.0 * reach, max(abs(h.x), abs(h.y)));
    return clamp(slope.x + slope.y - AO_BIAS, 0.0, 1.0) * range;
}

float contact_visibility(vec2 uv) {
    float depth = textureLod(scene_distance, uv, 0.0).r;
    if (depth < 1.0 || depth > AO_FADE_FAR) return 1.0;
    float scale = depth / max(bloom_params.w, 1.0);
    // The limits are parts of the frame's height, so that the same view shades alike at any resolution.
    float height = 1.0 / tonemap_params.w;
    float radius = clamp(AO_RADIUS / scale, AO_MIN_RADIUS * height, AO_MAX_RADIUS * height);
    vec2 offset = tonemap_params.zw * radius;
    float span = scale * radius;
    float occlusion = horizon(uv, vec2(offset.x, 0), depth, span)
                    + horizon(uv, vec2(0, offset.y), depth, span)
                    + horizon(uv, offset * 0.35, depth, span * 0.5)
                    + horizon(uv, offset * vec2(-0.35, 0.35), depth, span * 0.5);
    return 1.0 - AO_STRENGTH * occlusion * (1.0 - smoothstep(AO_FADE_NEAR, AO_FADE_FAR, depth));
}

// A camera's response: middle grey (0.18) a little lifted, a soft toe, and a long shoulder that
// reaches white at CAMERA_WHITE. Each channel bends by itself, so bright light fades towards white as
// on film; part of the hue is kept, for the coloured lamps of vehicles.
#define CAMERA_CONTRAST 1.18
#define CAMERA_WHITE 6.0
#define CAMERA_GREY 0.20 // what middle grey becomes
vec3 photographic_curve(vec3 c) {
    const float white = pow(CAMERA_WHITE, CAMERA_CONTRAST);
    const float grey = pow(0.18, CAMERA_CONTRAST);
    // Solved for camera(0.18) = CAMERA_GREY.
    const float bend = grey * white * (1.0 - CAMERA_GREY) / (CAMERA_GREY * white - grey);
    c = max(c, vec3(0.0));
    c = mix(vec3(dot(c, vec3(0.2126, 0.7152, 0.0722))), c, 0.92);
    vec3 x = pow(c, vec3(CAMERA_CONTRAST));
    vec3 film = x / (x + bend) * ((white + bend) / white);
    float peak = max(c.r, max(c.g, c.b));
    vec3 hue = c * (max(film.r, max(film.g, film.b)) / max(peak, 0.0001));
    return clamp(mix(film, hue, 0.25 + 0.30 * smoothstep(1.0, 4.0, peak)), 0.0, 1.0);
}

void main() {
    vec2 uv = in_uv;
    if (mod(tonemap_params.y, 2.0) >= 1.0) {
        uv += texture(haze_offsets, in_uv).rg * tonemap_params.zw;
    }
    vec4 scene = texture(hdr_frame, uv);
    vec3 hdr = scene.rgb * tonemap_params.x;
    bool looked = tonemap_params.y >= 4.0;
    if (looked && look[7].x > 0.0) {
        vec2 px = tonemap_params.zw * detail.x;
        vec3 around = texture(hdr_frame, uv + vec2(px.x, 0.0)).rgb + texture(hdr_frame, uv - vec2(px.x, 0.0)).rgb +
                      texture(hdr_frame, uv + vec2(0.0, px.y)).rgb + texture(hdr_frame, uv - vec2(0.0, px.y)).rgb;
        // Limited, so that bright edges get no dark rings.
        vec3 detail = hdr - around * 0.25 * tonemap_params.x;
        hdr = max(hdr + clamp(detail, -0.25 * hdr, 0.25 * hdr) * look[7].x * 2.0, vec3(0.0));
    }
    bool photo = bloom_params.z > 0.5;
    // What shines by itself (lamps, lit windows, fire) is not in anyone's contact shadow.
    float glows = smoothstep(0.6, 1.4, max(hdr.r, max(hdr.g, hdr.b)));
    if (photo) {
        float visibility = contact_visibility(uv);
        // Contact shading comes from the sharp distance: none over what the lens blurred.
        if (bloom_params.z > 1.5) visibility = mix(1.0, visibility, scene.a);
        if (looked) visibility = clamp(1.0 - (1.0 - visibility) * look[7].z, 0.0, 1.0);
        hdr *= mix(visibility, 1.0, glows);
    }
    if (looked) {
        hdr = look_atmosphere(look, hdr, uv, textureLod(scene_distance, uv, 0.0).r, tonemap_params.x, glows);
    }
    if (bloom_params.y > 0.0) {
        hdr += texture(fog_frame, in_uv).rgb * tonemap_params.x;
    }
    if (bloom_params.x > 0.0) {
        hdr += texture(bloom_frame, in_uv).rgb * bloom_params.x;
    }
    int curve = looked ? int(look[5].z + 0.5) : 0;
    if (curve == 0) curve = photo ? 2 : 1;
    vec3 display;
    if (curve == 1) {
        display = pbr_neutral(hdr);
    } else if (curve == 2) {
        display = photographic_curve(hdr);
    } else if (curve == 3) { // filmic: the Narkowicz fit of the ACES curve
        vec3 x = hdr * 0.8;
        display = clamp(x * (2.51 * x + 0.03) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
    } else {
        display = clamp(hdr, 0.0, 1.0);
    }
    vec3 encoded = linear_to_srgb(display);
    if (looked) {
        encoded = look_grade(look, lut_from, lut_to, encoded, in_uv, floor(gl_FragCoord.xy / detail.x));
    }
    out_color = vec4(encoded, 1.0);
}
