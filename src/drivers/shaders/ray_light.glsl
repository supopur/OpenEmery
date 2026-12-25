// Sampling the traced lighting (render::RayTracer). ray_colour is OE_RAY_PLANES planes of
// width x height, one above the other:
//   0  rgb bounced light (square root, / OE_RAY_HDR_MAX), a the sun is blocked
//   1  rgb reflection (same encoding), a something is reflected
//   2  rg view depth (16 bits, logarithmic), ba octahedral normal
//   3+ half-size tiles of the emergency vehicles, four to a plane: rgb light returned by
//      walls (square root, / OE_RAY_TRANSFER_MAX), a the direct path is blocked
// Planes are read with texelFetch: depth and normals must not be filtered.
#include "oe/render/ray_shared.h"

vec2 ray_uv = vec2(-1.0); // where this pixel is in the traced view; below 0: not in it
float ray_weight = 0.0;
vec3 ray_indirect = vec3(0.0);
vec3 ray_image = vec3(0.0);
float ray_mirror = 0.0;

ivec2 ray_plane_size() {
    ivec2 size = textureSize(traced_light, 0);
    return ivec2(size.x, size.y / OE_RAY_PLANES);
}

vec4 ray_fetch(ivec2 texel, int plane, ivec2 size) {
    return texelFetch(traced_light, texel + ivec2(0, plane * size.y), 0);
}

vec3 ray_colour_of(vec3 encoded, float range) { return encoded * encoded * range; }

// The four texels around the pixel, weighted by how much they see the same surface.
void ray_sample(Surface s, vec2 ripple) {
#ifndef OE_PLAIN
    if (light_count.w == 0u) return;
    vec4 p = vec4(s.position, 1.0);
    float depth = dot(ray_projection[3], p);
    if (depth <= 0.0) return;
    vec2 uv = 0.5 + vec2(0.5, -0.5) * vec2(dot(ray_projection[0], p), dot(ray_projection[1], p)) / depth;
    vec2 edge = min(uv, 1.0 - uv);
    if (min(edge.x, edge.y) <= 0.0) return;
    ray_uv = uv;
    // The surface as it is drawn, not as its normal map shades it: the trace knows no maps.
    vec3 flat_normal = cross(dFdx(s.position), dFdy(s.position));
    float len = length(flat_normal);
    vec3 n = len > 1e-6 ? flat_normal / len : s.normal;
    if (dot(n, s.normal) < 0.0) n = -n;
    ivec2 size = ray_plane_size();
    vec2 at = uv * vec2(size) - 0.5;
    ivec2 base = ivec2(floor(at));
    vec2 f = at - vec2(base);
    float total = 0.0, shade = 0.0, mirrored = 0.0;
    vec3 bounce = vec3(0.0), image = vec3(0.0);
    for (int i = 0; i < 4; ++i) {
        ivec2 offset = ivec2(i & 1, i >> 1);
        ivec2 texel = clamp(base + offset, ivec2(0), size - 1);
        vec4 meta = ray_fetch(texel, 2, size);
        float z = (floor(meta.r * 255.0 + 0.5) * 256.0 + floor(meta.g * 255.0 + 0.5)) / 65535.0;
        if (z <= 0.0) continue;
        float other = exp2(z * float(OE_RAY_DEPTH_LOG2_MAX));
        float same = clamp(2.0 - abs(other - depth) / (depth * 0.01 + 8.0), 0.0, 1.0) *
                     smoothstep(0.4, 0.85, dot(n, decode_reflect_normal(meta.ba)));
        float w = (offset.x == 1 ? f.x : 1.0 - f.x) * (offset.y == 1 ? f.y : 1.0 - f.y) * same;
        if (w <= 0.0) continue;
        vec4 light = ray_fetch(texel, 0, size);
        vec4 mirror = ray_fetch(texel, 1, size);
        total += w;
        bounce += ray_colour_of(light.rgb, float(OE_RAY_HDR_MAX)) * w;
        shade += light.a * w;
        image += ray_colour_of(mirror.rgb, float(OE_RAY_HDR_MAX)) * (mirror.a * w);
        mirrored += mirror.a * w;
    }
    if (total <= 0.0) return;
    // Fade out at the edges of the traced view; partly matching neighbourhoods count less.
    ray_weight = clamp(2.0 * total, 0.0, 1.0) * smoothstep(0.0, 0.03, min(edge.x, edge.y));
    traced_shadow = ray_weight * shade / total;
    ray_indirect = bounce * (ray_weight / total);
    ray_mirror = ray_weight * mirrored / total;
    ray_image = mirrored > 0.0 ? image / mirrored : vec3(0.0);
    if (ripple != vec2(0.0) && mirrored > 0.0) {
        // Water: the reflection is read where the ripple points, if something is reflected there.
        ivec2 moved = clamp(ivec2((uv + ripple) * vec2(size)), ivec2(0), size - 1);
        vec4 mirror = ray_fetch(moved, 1, size);
        if (mirror.a > 0.5) ray_image = ray_colour_of(mirror.rgb, float(OE_RAY_HDR_MAX));
    }
#endif
}

// Lamp transfer of traced vehicle `slot`: rgb the light walls return, a how blocked the direct
// path is. Four half-size tiles share a plane; fetches stay inside their tile.
vec4 ray_transfer(int slot) {
    if (slot < 0 || slot >= OE_RAY_VEHICLES || ray_uv.x < 0.0) return vec4(0.0);
    ivec2 size = ray_plane_size();
    ivec2 tile = size / 2;
    vec2 at = ray_uv * vec2(tile) - 0.5;
    ivec2 base = ivec2(floor(at));
    vec2 f = at - vec2(base);
    int index = slot % 4;
    ivec2 origin = ivec2((index & 1) * tile.x, (index >> 1) * tile.y);
    vec4 sum = vec4(0.0);
    for (int i = 0; i < 4; ++i) {
        ivec2 offset = ivec2(i & 1, i >> 1);
        vec4 t = ray_fetch(origin + clamp(base + offset, ivec2(0), tile - 1), 3 + slot / 4, size);
        float w = (offset.x == 1 ? f.x : 1.0 - f.x) * (offset.y == 1 ? f.y : 1.0 - f.y);
        sum += vec4(ray_colour_of(t.rgb, float(OE_RAY_TRANSFER_MAX)), t.a) * w;
    }
    return sum;
}

vec3 ray_debug_colour() {
    if (light_count.z == 1u) return vec3(1.0 - traced_shadow);
    if (light_count.z == 2u) return ray_image * ray_mirror;
    if (light_count.z == 3u) return ray_indirect * 2.0;
    vec4 paths = vec4(0.0);
    for (int i = 0; i < OE_RAY_VEHICLES; ++i) paths = max(paths, ray_transfer(i));
    return vec3(paths.a, 0.0, 0.0) + paths.rgb * vec3(0.0, 5.0, 5.0);
}
