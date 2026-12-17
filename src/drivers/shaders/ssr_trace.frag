#version 450
#extension GL_GOOGLE_include_directive : require
// The reflection trace, at a fraction of the frame's size (docs/presentation.md "Reflections", D-125).
// For one pixel of each block (a different one every frame, so the history fills the block in four
// frames) of a surface that reflects, it walks the reflected ray through the depth pyramid in screen
// space and returns what it meets: the lit scene's colour where it hits, the sky colour where it
// leaves the frame or runs out of steps. rgb: the radiance seen; a: the reflection's weight
// (Fresnel times strength; 0 where nothing reflects). The composite adds it to the scene.

#include "ssr_common.glsl"
#include "ssr_normal.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D scene_color; // the lit scene, resolved
layout(set = 2, binding = 1) uniform sampler2D reflect_map; // see ssr_normal.glsl
layout(set = 2, binding = 2) uniform sampler2D distance_map;
layout(set = 2, binding = 3) uniform sampler2D hiz0;
layout(set = 2, binding = 4) uniform sampler2D hiz1;
layout(set = 2, binding = 5) uniform sampler2D hiz2;
layout(set = 2, binding = 6) uniform sampler2D hiz3;
layout(set = 2, binding = 7) uniform sampler2D hiz4;

float hiz_at(int level, ivec2 c) {
    switch (level) {
    case 0:
        return texelFetch(hiz0, c, 0).r;
    case 1:
        return texelFetch(hiz1, c, 0).r;
    case 2:
        return texelFetch(hiz2, c, 0).r;
    case 3:
        return texelFetch(hiz3, c, 0).r;
    default:
        return texelFetch(hiz4, c, 0).r;
    }
}

// Walks the ray from `origin` along `dir` (world space, unit). In screen space the ray is a straight
// line in (uv, 1 / depth), so it is stepped with t from 0 to 1 over that line, one cell of the pyramid
// at a time: where a cell's nearest surface lies behind the ray the whole cell is skipped, where it
// may cut the ray the walk goes down a level, and at the first level it is a hit.
bool hiz_trace(vec3 origin, vec3 dir, out vec2 hit_uv, out float hit_t) {
    hit_uv = vec2(0.0);
    hit_t = 1.0;
    float length_world = trace_params.y;
    float near_plane = forward.w;
    vec3 a = project_now(origin);
    float dz = dot(dir, forward.xyz) * length_world;
    if (a.z + dz < near_plane) { // the ray would pass behind the camera: stop at the near plane
        length_world *= clamp((a.z - near_plane) / max(-dz, 1e-3), 0.0, 1.0) * 0.98;
    }
    vec3 b = project_now(origin + dir * length_world);
    vec3 o = vec3(a.xy, 1.0 / a.z);
    vec3 d = vec3(b.xy - a.xy, 1.0 / b.z - 1.0 / a.z);

    vec2 size0 = sizes.zw;
    vec2 texels = d.xy * size0; // the ray's path in first-level texels, per unit of t
    float reach = max(abs(texels.x), abs(texels.y));
    if (reach < 1.0) {
        return false; // shorter than a texel: nothing to find
    }
    float t = 2.0 / reach; // leave the surface's own texels first
    int top = int(mode.x) - 1;
    int level = 0;
    int steps = int(trace_params.x);
    for (int i = 0; i < steps && t < 1.0; ++i) {
        vec3 p = o + d * t;
        if (p.x < 0.0 || p.y < 0.0 || p.x >= 1.0 || p.y >= 1.0) {
            return false; // left the frame
        }
        float cell = exp2(float(level));
        vec2 p0 = p.xy * size0;
        ivec2 count = (ivec2(size0) + (1 << level) - 1) >> level;
        ivec2 c = clamp(ivec2(floor(p0 / cell)), ivec2(0), count - 1);
        float depth_min = hiz_at(level, c); // the nearest surface in the cell
        float k_surface = 1.0 / max(depth_min, 1e-3);

        // Where the ray leaves the cell (a quarter texel beyond its edge, so the next step is inside the next).
        vec2 lo = vec2(c) * cell;
        vec2 hi = lo + cell;
        vec2 tb;
        tb.x = texels.x > 0.0 ? (hi.x - p0.x) / texels.x : (texels.x < 0.0 ? (lo.x - p0.x) / texels.x : 1e9);
        tb.y = texels.y > 0.0 ? (hi.y - p0.y) / texels.y : (texels.y < 0.0 ? (lo.y - p0.y) / texels.y : 1e9);
        float t_exit = t + max(min(tb.x, tb.y), 0.0) + 0.25 / reach;

        if (p.z > k_surface) {
            // In front of everything in the cell. Where does the ray reach the cell's nearest depth?
            float t_depth = d.z < 0.0 ? (k_surface - o.z) / d.z : 1e9;
            if (t_depth < t_exit) {
                t = max(t_depth, t);
                if (level == 0) {
                    hit_uv = (o + d * t).xy;
                    hit_t = t;
                    return true;
                }
                level -= 1;
            } else {
                t = t_exit;
                level = min(level + 1, top);
            }
        } else if (level > 0) {
            level -= 1; // behind something in this cell: look closer
        } else {
            // Behind the surface of this texel: a hit unless it is far behind (the ray passed under a thin thing).
            float thickness = trace_params.z + trace_params.w * depth_min;
            if (1.0 / p.z - depth_min < thickness) {
                hit_uv = p.xy;
                hit_t = t;
                return true;
            }
            t = t_exit;
        }
    }
    return false;
}

vec3 position_at(ivec2 q) {
    q = clamp(q, ivec2(0), ivec2(sizes.xy) - 1);
    vec2 uv = (vec2(q) + 0.5) / sizes.xy;
    return eye.xyz + normalize(ray_of(uv)) * texelFetch(distance_map, q, 0).r;
}

// Without a reflection target: the surface's normal from the distances around it.
vec3 normal_from_distance(ivec2 p) {
    vec3 c = position_at(p);
    vec3 l = position_at(p + ivec2(-1, 0));
    vec3 r = position_at(p + ivec2(1, 0));
    vec3 u = position_at(p + ivec2(0, -1));
    vec3 d = position_at(p + ivec2(0, 1));
    vec3 dx = length(r - c) < length(c - l) ? r - c : c - l;
    vec3 dy = length(d - c) < length(c - u) ? d - c : c - u;
    vec3 n = normalize(cross(dx, dy) + vec3(1e-9));
    return dot(n, eye.xyz - c) < 0.0 ? -n : n;
}

void main() {
    ivec2 trace_size = ivec2(sizes.zw);
    ivec2 t = min(ivec2(in_uv * sizes.zw), trace_size - 1);
    // The pixel of the block this frame takes.
    int frame_index = int(eye.w);
    vec2 jitter = vec2((frame_index == 1 || frame_index == 2) ? 0.75 : 0.25,
                       (frame_index == 1 || frame_index == 3) ? 0.75 : 0.25);
    ivec2 p = min(ivec2((vec2(t) + jitter) * (sizes.xy / sizes.zw)), ivec2(sizes.xy) - 1);
    vec2 uv = (vec2(p) + 0.5) / sizes.xy;

    float dist = texelFetch(distance_map, p, 0).r;
    out_color = vec4(0.0);
    if (dist >= kSkyDistance) {
        return;
    }
    vec3 normal;
    float f0;
    float roughness;
    if (mode.y > 0.5) {
        normal = normal_from_distance(p);
        f0 = 0.1 * clamp(mode.z, 0.0, 1.0) * smoothstep(0.8, 0.95, normal.z); // z is up
        roughness = 0.1;
    } else {
        vec4 r = texelFetch(reflect_map, p, 0);
        normal = decode_reflect_normal(r.xy);
        f0 = r.z;
        roughness = r.w;
    }
    if (f0 <= 0.0005 || roughness >= shade.z) {
        return;
    }

    vec3 world = eye.xyz + normalize(ray_of(uv)) * dist;
    vec3 view = normalize(world - eye.xyz);
    float facing = clamp(dot(normal, -view), 0.0, 1.0);
    float fresnel = f0 + (1.0 - f0) * pow(1.0 - facing, 5.0);
    float weight = clamp(fresnel * sky.w, 0.0, 1.0) * (1.0 - smoothstep(0.4 * shade.z, shade.z, roughness));
    vec3 dir = reflect(view, normal);

    vec3 color = sky.rgb;
    if (dot(dir, normal) > 0.01) {
        vec2 hit_uv;
        float hit_t;
        if (hiz_trace(world + normal * (0.001 * dist + 1.0), dir, hit_uv, hit_t)) {
            float edge = min(min(hit_uv.x, 1.0 - hit_uv.x), min(hit_uv.y, 1.0 - hit_uv.y));
            float fade = smoothstep(0.0, max(shade.w, 1e-3), edge) * (1.0 - smoothstep(0.7, 1.0, hit_t));
            vec3 seen = min(textureLod(scene_color, hit_uv, 0.0).rgb, vec3(shade.y));
            color = mix(sky.rgb, seen, fade); // where the hit fades, the sky is what is left
        }
    }
    out_color = vec4(color, weight);
}
