#version 450
#extension GL_GOOGLE_include_directive : require
// The reflection trace, at a fraction of the frame's size (docs/presentation.md "Reflections", D-126).
// For one pixel of each block it takes the reflected ray and marches it in screen space through the
// scene's distance target: a few jittered steps, each comparing the ray's depth with the surface's; at
// the first step that is just behind a surface a binary search finds the crossing, and the lit scene's
// colour there is the result. Where nothing is hit, or the pixel reflects nothing, the result is the
// sky colour (so that the composite's smooth upsampling never blends in black). No pyramid: the target
// is sampled directly, and the steps are few and long, so thin things may be missed.
// Output: rgb, the radiance seen. The weight is the composite's, from the surface at full size.

#include "ssr_common.glsl"
#include "ssr_normal.glsl"

layout(location = 0) in vec2 in_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D scene_color; // the lit scene, resolved
layout(set = 2, binding = 1) uniform sampler2D reflect_map; // see ssr_normal.glsl
layout(set = 2, binding = 2) uniform sampler2D distance_map; // nearest

#include "ssr_surface.glsl"

// The ray's depth minus the scene's depth at a point of the march: positive when the ray is behind.
float behind(vec2 uv, float ray_depth) {
    return ray_depth - textureLod(distance_map, uv, 0.0).r / ray_len(uv);
}

// What the ray from `origin` along `dir` (world space, unit) sees.
vec3 march(vec3 origin, vec3 dir, float noise) {
    float length_world = trace_params.y;
    float near_plane = forward.w;
    vec3 a = project_now(origin);
    float dz = dot(dir, forward.xyz) * length_world;
    if (a.z + dz < near_plane) { // the ray would pass behind the camera: stop at the near plane
        length_world *= clamp((a.z - near_plane) / max(-dz, 1e-3), 0.0, 1.0) * 0.98;
    }
    vec3 b = project_now(origin + dir * length_world);
    vec2 duv = b.xy - a.xy;
    // The part of the path inside the frame.
    vec2 room = vec2(duv.x > 0.0 ? (1.0 - a.x) / duv.x : (duv.x < 0.0 ? -a.x / duv.x : 1e9),
                     duv.y > 0.0 ? (1.0 - a.y) / duv.y : (duv.y < 0.0 ? -a.y / duv.y : 1e9));
    float t_end = min(1.0, min(room.x, room.y));
    float pixels = max(abs(duv.x * sizes.x), abs(duv.y * sizes.y)) * t_end;
    if (pixels < 3.0) {
        return sky.rgb;
    }
    // A step is at least three pixels of the frame, at most the quality's count of them.
    float count = clamp(floor(pixels / 3.0), 1.0, trace_params.x);
    float dt = t_end / count;
    float k0 = 1.0 / a.z; // 1 / depth is linear along the path on the screen
    float dk = 1.0 / b.z - k0;

    float t_before = 0.0;
    for (float i = 0.0; i < count; i += 1.0) {
        float t = (i + 0.25 + 0.75 * noise) * dt;
        vec2 uv = a.xy + duv * t;
        float z_ray = 1.0 / (k0 + dk * t);
        float gap = behind(uv, z_ray);
        float z_step = abs(z_ray - 1.0 / (k0 + dk * t_before));
        // Behind a surface by less than its thickness (the quality's, the ray's depth, the step's length).
        if (gap > 0.0 && gap < trace_params.z + trace_params.w * z_ray + z_step) {
            float lo = t_before;
            float hi = t;
            for (int j = 0; j < 3; ++j) { // the crossing, to an eighth of a step
                float mid = 0.5 * (lo + hi);
                if (behind(a.xy + duv * mid, 1.0 / (k0 + dk * mid)) > 0.0) {
                    hi = mid;
                } else {
                    lo = mid;
                }
            }
            vec2 hit = a.xy + duv * hi;
            float edge = min(min(hit.x, 1.0 - hit.x), min(hit.y, 1.0 - hit.y));
            float fade = smoothstep(0.0, max(shade.w, 1e-3), edge) * (1.0 - smoothstep(0.7, 1.0, hi));
            vec3 seen = min(textureLod(scene_color, hit, 0.0).rgb, vec3(shade.y));
            return mix(sky.rgb, seen, fade); // where the hit fades, the sky is what is left
        }
        t_before = t;
    }
    return sky.rgb;
}

void main() {
    ivec2 trace_size = ivec2(sizes.zw);
    ivec2 t = min(ivec2(in_uv * sizes.zw), trace_size - 1);
    // The pixel of the block this frame takes: the middle one, or with a history one of four.
    int frame_index = int(eye.w);
    vec2 jitter = vec2(0.5);
    if (frame_index < 4) {
        jitter = vec2((frame_index == 1 || frame_index == 2) ? 0.75 : 0.25,
                      (frame_index == 1 || frame_index == 3) ? 0.75 : 0.25);
    }
    ivec2 p = min(ivec2((vec2(t) + jitter) * (sizes.xy / sizes.zw)), ivec2(sizes.xy) - 1);

    out_color = vec4(sky.rgb, 1.0);
    vec3 normal;
    float f0;
    float roughness;
    float dist;
    if (!surface_at(p, normal, f0, roughness, dist)) {
        return;
    }
    vec2 uv = (vec2(p) + 0.5) / sizes.xy;
    vec3 view = normalize(ray_of(uv));
    vec3 dir = reflect(view, normal);
    if (dot(dir, normal) <= 0.01) {
        return;
    }
    // The start of each ray is moved by an interleaved gradient noise (a fixed pattern on the screen; it
    // moves with the frame when a history smooths it), which turns the steps' banding into fine grain.
    float noise = fract(52.9829189 * fract(dot(vec2(t), vec2(0.06711056, 0.00583715)) +
                                           (frame_index < 4 ? 0.618 * float(frame_index) : 0.0)));
    vec3 world = eye.xyz + view * dist;
    out_color = vec4(march(world + normal * (0.001 * dist + 1.0), dir, noise), 1.0);
}
