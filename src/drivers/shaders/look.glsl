// The look (docs/modding/look.md): haze, cloud shadows and colour grading of the tone-mapping pass.
// The values come from render::apply_look (src/render/src/look.cpp), in this order:
//   0 lift.rgb, saturation          9 haze colour towards the sun, haze start
//   1 gamma.rgb, contrast          10 haze distance, height, ground, grain seed
//   2 gain.rgb, pivot              11 cloud strength, coverage, scale, softness
//   3 shadow tint, vibrance        12 eye, cloud drift x
//   4 highlight tint, balance      13 camera right, cloud drift y
//   5 temperature, tint, curve,    14 camera up, calm
//     lut strength                 15 camera forward, foliage
//   6 black, white, vignette, size 16 towards the sun
//   7 sharpen, grain, contact shadows, lut mix
//   8 haze colour, haze amount
// A mod's tonemap.frag includes this file and calls the same functions.

#define LOOK_VECTORS 17

float look_hash(vec2 p) {
    vec3 q = fract(vec3(p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}

float look_noise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    // Cells repeat every 512, so that far drift keeps its precision.
    vec2 a = mod(i, 512.0);
    vec2 b = mod(i + 1.0, 512.0);
    return mix(mix(look_hash(a), look_hash(vec2(b.x, a.y)), f.x),
               mix(look_hash(vec2(a.x, b.y)), look_hash(b), f.x), f.y);
}

// How far the ray of this pixel is from straight: its world direction. uv (0, 0) is the top left.
vec3 look_ray(vec4 look[LOOK_VECTORS], vec2 uv) {
    vec2 ndc = vec2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    return normalize(look[15].xyz + look[13].xyz * ndc.x + look[14].xyz * ndc.y);
}

// Cloud shadows and haze on the exposed scene colour. `depth`: distance from the eye, below 1 where
// nothing was drawn; `glows`: 0..1, what shines by itself takes no cloud shadow.
vec3 look_atmosphere(vec4 look[LOOK_VECTORS], vec3 hdr, vec2 uv, float depth, float exposure,
                     float glows) {
    if (depth < 1.0 || (look[11].x <= 0.0 && look[8].w <= 0.0)) return hdr;
    vec3 ray = look_ray(look, uv);
    vec3 world = look[12].xyz + ray * depth;
    if (look[11].x > 0.0 && depth < 60000.0) { // not on the sky
        // Seen along the sun, so that walls and ground in one shadow agree.
        vec3 sun = look[16].xyz;
        vec2 ground = world.xy - sun.xy * (world.z / max(sun.z, 0.25));
        vec2 p = (ground - vec2(look[12].w, look[13].w)) / look[11].z;
        float n = look_noise(p) * 0.6 + look_noise(p * 2.13 + 17.0) * 0.28 +
                  look_noise(p * 4.37 + 41.0) * 0.12;
        // Value noise gathers around 0.5: coverage moves the threshold over 0.25..0.75.
        float edge = mix(0.80, 0.20, look[11].y);
        float soft = max(look[11].w * 0.3, 0.005);
        float shade = smoothstep(edge - soft, edge + soft, n);
        hdr *= 1.0 - look[11].x * 0.6 * shade * (1.0 - glows);
    }
    if (look[8].w > 0.0) {
        float along = max(depth - look[9].w, 0.0) / look[10].x;
        float high = exp(-max(world.z - look[10].z, 0.0) / look[10].y);
        float amount = look[8].w * (1.0 - exp(-along * high));
        float toward = pow(max(dot(ray, look[16].xyz), 0.0), 4.0);
        vec3 colour = mix(look[8].rgb, look[9].rgb, toward) * exposure;
        hdr = mix(hdr, colour, amount);
    }
    return hdr;
}

vec3 look_lut(sampler2D lut, vec3 c) {
    // A strip: `size` slices of blue side by side, red across and green down each.
    float size = float(textureSize(lut, 0).y);
    if (size < 2.0) return c;
    float slice = c.b * (size - 1.0);
    float low = floor(slice);
    float x = c.r * (size - 1.0) + 0.5;
    float y = (c.g * (size - 1.0) + 0.5) / size;
    vec3 a = textureLod(lut, vec2((low * size + x) / (size * size), y), 0.0).rgb;
    vec3 b = textureLod(lut, vec2((min(low + 1.0, size - 1.0) * size + x) / (size * size), y), 0.0).rgb;
    return mix(a, b, slice - low);
}

// Colour grading of the display value (sRGB encoded). `grain_at`: the grain's place, in whole steps.
vec3 look_grade(vec4 look[LOOK_VECTORS], sampler2D lut_from, sampler2D lut_to, vec3 c, vec2 uv, vec2 grain_at) {
    float temperature = look[5].x;
    float tint = look[5].y;
    vec3 balance = vec3(1.0 + 0.18 * temperature + 0.08 * tint, 1.0 - 0.12 * tint,
                        1.0 - 0.18 * temperature + 0.08 * tint);
    c *= balance / dot(balance, vec3(0.2126, 0.7152, 0.0722));
    // Lift moves black and leaves white; gain scales; gamma bends what is between.
    c = c * look[2].rgb + look[0].rgb * (1.0 - c);
    c = pow(max(c, vec3(0.0)), 1.0 / max(look[1].rgb, vec3(0.05)));
    c = (c - look[2].w) * look[1].w + look[2].w;
    float luma = dot(c, vec3(0.2126, 0.7152, 0.0722));
    float chroma = max(c.r, max(c.g, c.b)) - min(c.r, min(c.g, c.b));
    float saturation = look[0].w * (1.0 + look[3].w * (1.0 - clamp(chroma, 0.0, 1.0)));
    c = mix(vec3(luma), c, max(saturation, 0.0));
    if (look[15].w > 0.0) {
        // Leaves and grass: green over blue and at least about as strong as red. Real ones are olive,
        // darker and duller than painted ones; yellow paint has more red and stays.
        float leaf = clamp((c.g - max(c.b * 1.05, c.r * 0.80)) / max(c.g, 0.02) * 4.0, 0.0, 1.0) * look[15].w;
        float y = dot(c, vec3(0.2126, 0.7152, 0.0722));
        c = mix(c, mix(vec3(y), c, 0.62) * vec3(1.03, 0.93, 0.92), leaf);
    }
    if (look[14].w > 0.0) {
        float top = max(c.r, max(c.g, c.b));
        float loud = (top - min(c.r, min(c.g, c.b))) / max(top, 0.15);
        c = mix(c, vec3(dot(c, vec3(0.2126, 0.7152, 0.0722))), look[14].w * 0.6 * smoothstep(0.25, 0.95, loud));
    }
    float bright = smoothstep(look[4].w - 0.25, look[4].w + 0.25, luma);
    c *= mix(look[3].rgb, look[4].rgb, bright);
    c = clamp((c - look[6].x) / max(look[6].y - look[6].x, 0.05), 0.0, 1.0);
    if (look[5].w > 0.0) {
        vec3 graded = mix(look_lut(lut_from, c), look_lut(lut_to, c), look[7].w);
        c = mix(c, graded, look[5].w);
    }
    if (look[6].z > 0.0) {
        float r = length(uv - 0.5) * 1.41421356; // 1 in the corners
        c *= 1.0 - look[6].z * smoothstep(look[6].w * 0.5, look[6].w * 0.5 + 0.75, r);
    }
    if (look[7].y > 0.0) {
        c += (look_hash(grain_at + look[10].w * 61.0) - 0.5) * look[7].y;
    }
    return clamp(c, 0.0, 1.0);
}

// Grain of one pixel (mods' tone mapping).
vec3 look_grade(vec4 look[LOOK_VECTORS], sampler2D lut_from, sampler2D lut_to, vec3 c, vec2 uv) {
    return look_grade(look, lut_from, lut_to, c, uv, gl_FragCoord.xy);
}
