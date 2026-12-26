// Sun shadows: sampling of the cached static levels and the per-frame dynamic
// layer (docs/shadows.md). The data comes from render::ShadowUniforms in
// src/render/include/oe/render/shadows.hpp. Included by lighting.glsl.
//
// Light space is an orthonormal basis of the sun direction. Level k is a square
// window in it, twice the size of level k - 1, one layer of each array texture:
// - the cache (static casters) is addressed toroidally: uv = fract(light xy / extent),
//   fixed to the world, so it does not move or shimmer with the camera;
// - the dynamic layer (moving casters) covers the same window, uv = (xy - min) / extent.
// A level is used where its window covers the point and the cache tile there is
// ready; otherwise the next coarser level is. Near a window's edge a level blends
// into the next one; beyond the last level there is no shadow.

#define MAX_SHADOW_LEVELS 8

struct ShadowSet {
    vec4 basis[4];                  // right, up, forward (xyz); [3]: x depth scale, y depth offset
    vec4 window[MAX_SHADOW_LEVELS]; // xy: light-space min corner; z: 1 / extent; w: texel size
    uvec4 tiles[MAX_SHADOW_LEVELS]; // xy: ready tiles (bit ty * tiles + tx); zw: recently rendered
};

// Fragment uniform buffer 2.
layout(set = 3, binding = 2) uniform Shadows {
    vec4 shadow_params;  // x: levels (0: off); y: first level in use; z: weight of the old set; w: debug view
    vec4 shadow_params2; // x: pixel size per unit of distance; y: texels per side; z: tiles per side; w: light
    vec4 shadow_params3; // x: filter taps; y: normal offset (texels); z: blend band; w: depth bias (texels)
    vec4 shadow_params4; // x: texels per pixel at the finest level used; y: dynamic layer texels per side;
                         // z: its filter taps; w: cache texels per dynamic texel
    vec4 shadow_dynamic[MAX_SHADOW_LEVELS]; // x: depth scale; y: depth offset; z: 1 if the level has casters
    ShadowSet shadow_sets[2];               // [0]: current; [1]: previous, during a cross-fade
    // Per level, 16 x 16 cells of the dynamic layer's window, a bit each (cell y * 16 + x; word w holds
    // cells w * 32 ..): set where a moving caster's shadow can be. Elsewhere the layer is not read.
    uvec4 shadow_occupancy[MAX_SHADOW_LEVELS * 2];
};

layout(set = 2, binding = 1) uniform sampler2DArrayShadow shadow_cache;     // shadow_sets[0]
layout(set = 2, binding = 2) uniform sampler2DArrayShadow shadow_cache_old; // shadow_sets[1]
layout(set = 2, binding = 3) uniform sampler2DArrayShadow shadow_moving;    // dynamic layer

// Percentage-closer filtering with bilinear depth comparisons (1 = lit). `texels`: the map's size,
// `taps`: 4 (2 x 2 bilinear taps) or 9 (3 x 3, tent weights).
float shadow_filter(sampler2DArrayShadow map, vec2 uv, float layer, float depth, float texels, float taps) {
    float t = 1.0 / texels;
    if (taps < 6.0) {
        // 2 x 2 taps half a texel apart: a smooth 3 x 3 texel footprint.
        float s = texture(map, vec4(uv + vec2(-0.5, -0.5) * t, layer, depth));
        s += texture(map, vec4(uv + vec2(0.5, -0.5) * t, layer, depth));
        s += texture(map, vec4(uv + vec2(-0.5, 0.5) * t, layer, depth));
        s += texture(map, vec4(uv + vec2(0.5, 0.5) * t, layer, depth));
        return s * 0.25;
    }
    // 3 x 3 taps a texel apart, tent weights 1 2 1: a smooth 4 x 4 texel footprint.
    // The four corner taps already read every texel of the footprint: if they
    // agree (fully lit or fully shadowed, most of the screen), so do the rest.
    float c = texture(map, vec4(uv + vec2(-1.0, -1.0) * t, layer, depth));
    c += texture(map, vec4(uv + vec2(1.0, -1.0) * t, layer, depth));
    c += texture(map, vec4(uv + vec2(-1.0, 1.0) * t, layer, depth));
    c += texture(map, vec4(uv + vec2(1.0, 1.0) * t, layer, depth));
    if (c == 0.0 || c == 4.0) {
        return c * 0.25;
    }
    float e = texture(map, vec4(uv + vec2(0.0, -1.0) * t, layer, depth));
    e += texture(map, vec4(uv + vec2(-1.0, 0.0) * t, layer, depth));
    e += texture(map, vec4(uv + vec2(1.0, 0.0) * t, layer, depth));
    e += texture(map, vec4(uv + vec2(0.0, 1.0) * t, layer, depth));
    float m = texture(map, vec4(uv, layer, depth));
    return (c + 2.0 * e + 4.0 * m) * (1.0 / 16.0);
}

bool shadow_tile_ready(uvec4 tiles, vec2 uv) {
    float n = shadow_params2.z;
    vec2 t = min(floor(fract(uv) * n), vec2(n - 1.0));
    uint bit = uint(t.y * n + t.x);
    uint word = bit < 32u ? tiles.x : tiles.y;
    return ((word >> (bit & 31u)) & 1u) != 0u;
}

// True if every cache tile the filter reads around uv is ready.
bool shadow_tiles_ready(uvec4 tiles, vec2 uv) {
    // Nearly always every tile of the window is ready: one compare instead of four lookups.
    uint bits = uint(shadow_params2.z * shadow_params2.z);
    uint full_lo = bits >= 32u ? 0xffffffffu : ((1u << bits) - 1u);
    uint full_hi = bits >= 64u ? 0xffffffffu : (bits > 32u ? ((1u << (bits - 32u)) - 1u) : 0u);
    if (tiles.x == full_lo && tiles.y == full_hi) {
        return true;
    }
    float r = 2.0 / shadow_params2.y;
    return shadow_tile_ready(tiles, uv + vec2(-r, -r)) && shadow_tile_ready(tiles, uv + vec2(r, -r)) &&
           shadow_tile_ready(tiles, uv + vec2(-r, r)) && shadow_tile_ready(tiles, uv + vec2(r, r));
}

// True if a moving caster's shadow can be at `local` (0..1 in the window) of level k.
bool shadow_dynamic_cell(int k, vec2 local) {
    ivec2 c = ivec2(clamp(floor(local * 16.0), vec2(0.0), vec2(15.0)));
    int bit = c.y * 16 + c.x;
    uvec4 words = shadow_occupancy[k * 2 + (bit >> 7)];
    int w = (bit >> 5) & 3;
    uint word = w == 0 ? words.x : (w == 1 ? words.y : (w == 2 ? words.z : words.w));
    return ((word >> uint(bit & 31)) & 1u) != 0u;
}

// Light reaching p from cache set `which` (0 current, 1 old) at level k, the
// dynamic layer included for the current set; -1 if the level cannot be used
// there. `edge`: distance to the usable window's edge, as a fraction of the window.
float shadow_level(int which, int k, vec3 p, vec3 n, float n_dot_l, out float edge) {
    edge = 0.0;
    vec4 win = shadow_sets[which].window[k];
    float texel = win.w;
    // Normal offset: the receiver moves out of its own surface by about a filter
    // radius, more where the light grazes it (no acne), little where it faces the
    // light (no peter-panning). The depth bias moves it towards the light.
    vec3 q = p + n * (texel * shadow_params3.y * (1.25 - n_dot_l));
    vec2 xy = vec2(dot(shadow_sets[which].basis[0].xyz, q), dot(shadow_sets[which].basis[1].xyz, q));
    float along = dot(shadow_sets[which].basis[2].xyz, q) - texel * shadow_params3.w;
    vec2 local = (xy - win.xy) * win.z;
    float margin = 3.0 / shadow_params2.y;
    if (any(lessThan(local, vec2(margin))) || any(greaterThan(local, vec2(1.0 - margin)))) {
        return -1.0;
    }
    vec2 uv = fract(xy * win.z);
    if (!shadow_tiles_ready(shadow_sets[which].tiles[k], uv)) {
        return -1.0;
    }
    vec4 depth_map = shadow_sets[which].basis[3];
    float depth = min(along * depth_map.x + depth_map.y, 1.0);
    float v;
    if (which == 0) {
        v = shadow_filter(shadow_cache, uv, float(k), depth, shadow_params2.y, shadow_params3.x);
        // Nothing to add where the cache is fully dark or no moving caster's shadow can be.
        if (shadow_dynamic[k].z > 0.5 && v > 0.0 && shadow_dynamic_cell(k, local)) {
            // A coarser dynamic layer needs a bigger bias: its texels are shadow_params4.w times wider.
            float bias = texel * shadow_params3.w * max(shadow_params4.w - 1.0, 0.0);
            float d = clamp((along - bias) * shadow_dynamic[k].x + shadow_dynamic[k].y, 0.0, 1.0);
            v = min(v, shadow_filter(shadow_moving, local, float(k), d, shadow_params4.y, shadow_params4.z));
        }
    } else {
        v = shadow_filter(shadow_cache_old, uv, float(k), depth, shadow_params2.y, shadow_params3.x);
    }
    vec2 e = min(local - margin, 1.0 - margin - local);
    edge = min(e.x, e.y);
    return v;
}

// The finest level worth sampling at p: coarser where pixels are large.
int shadow_first_level(vec3 p) {
    float pixel = distance(eye.xyz, p) * shadow_params2.x;
    float texel0 = shadow_sets[0].window[0].w;
    float k = ceil(log2(max(pixel / (shadow_params4.x * texel0), 1e-6)));
    return max(int(shadow_params.y), int(k));
}

// Light reaching p from set `which`; `none` where no level covers p. The level found counts whole, or,
// near its window's edge, for a part, and the next one (or no shadow beyond the last) for the rest.
// One loop with one place that samples: twice as fast on a GTX 1070 as sampling the two levels apart.
float shadow_from_set(int which, vec3 p, vec3 n, float n_dot_l, int first, float none) {
    int levels = int(shadow_params.x);
    float band = shadow_params3.z;
    float sum = 0.0, left = 1.0;
    for (int k = first; k < levels; ++k) {
        float edge;
        float v = shadow_level(which, k, p, n, n_dot_l, edge);
        if (v < 0.0) {
            if (left < 1.0) {
                return sum / (1.0 - left); // the next level is not ready: the found one alone
            }
            continue;
        }
        float weight = left < 1.0 || edge >= band ? left : smoothstep(0.0, 1.0, edge / band);
        sum += v * weight;
        left -= weight;
        if (left <= 0.0) {
            return sum;
        }
    }
    return left < 1.0 ? sum + left : none;
}

// How much of the sun reaches the surface (1 = all).
float sun_shadow(Surface s, float n_dot_l) {
    if (shadow_params.x < 0.5 || n_dot_l <= 0.0) {
        return 1.0;
    }
    int first = shadow_first_level(s.position);
    float v = shadow_from_set(0, s.position, s.normal, n_dot_l, first, 1.0);
    if (shadow_params.z > 0.0) { // cross-fade from the previous sun direction
        float old = shadow_from_set(1, s.position, s.normal, n_dot_l, first, -1.0);
        if (old >= 0.0) {
            v = mix(v, old, shadow_params.z);
        }
    }
    return v;
}

// Debug view: each level in its own color, tile edges, tiles rendered recently in red.
vec3 shadow_debug_view(vec3 rgb, Surface s) {
    if (shadow_params.w < 0.5 || shadow_params.x < 0.5) {
        return rgb;
    }
    const vec3 colors[8] = vec3[](vec3(1.0, 0.35, 0.35), vec3(1.0, 0.8, 0.3), vec3(0.4, 1.0, 0.4),
                                  vec3(0.3, 0.9, 1.0), vec3(0.45, 0.5, 1.0), vec3(1.0, 0.45, 1.0),
                                  vec3(0.8, 0.8, 0.8), vec3(0.5, 0.5, 0.5));
    int levels = int(shadow_params.x);
    float margin = 3.0 / shadow_params2.y;
    for (int k = shadow_first_level(s.position); k < levels; ++k) {
        vec4 win = shadow_sets[0].window[k];
        vec2 xy = vec2(dot(shadow_sets[0].basis[0].xyz, s.position), dot(shadow_sets[0].basis[1].xyz, s.position));
        vec2 local = (xy - win.xy) * win.z;
        if (any(lessThan(local, vec2(margin))) || any(greaterThan(local, vec2(1.0 - margin)))) {
            continue;
        }
        vec2 uv = fract(xy * win.z);
        uvec4 tiles = shadow_sets[0].tiles[k];
        if (!shadow_tile_ready(tiles, uv)) {
            continue;
        }
        vec3 c = rgb * mix(vec3(1.0), colors[k], 0.6);
        // Tile edges, 1.5 texels wide.
        vec2 f = fract(uv * shadow_params2.z);
        float w = 1.5 * shadow_params2.z / shadow_params2.y;
        if (min(min(f.x, f.y), min(1.0 - f.x, 1.0 - f.y)) < w) {
            c = mix(c, vec3(0.0), 0.6);
        }
        float n = shadow_params2.z;
        vec2 t = min(floor(uv * n), vec2(n - 1.0));
        uint bit = uint(t.y * n + t.x);
        uint recent = bit < 32u ? tiles.z : tiles.w;
        if (((recent >> (bit & 31u)) & 1u) != 0u) {
            c = mix(c, vec3(1.5, 0.0, 0.0), 0.5);
        }
        return c;
    }
    return rgb * 0.5; // no level ready here
}
