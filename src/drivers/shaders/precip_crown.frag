#version 450
// One splash of the detailed rain (precip_crown.vert), all from its seed and its age: the thin wall of
// water that jumps up around the drop and tears at the rim, droplets thrown out of it on their arcs, and
// in standing water the jet that shoots up as the crater closes. Seen from afar a splash is only a few
// pixels: there it is one soft fleck of the same light. The rings on the water are the surface's
// (lighting.glsl, `ripple_slope`). Premultiplied output (blend ONE, ONE_MINUS_SRC_ALPHA).

layout(location = 0) in vec2 in_uv; // x: -1..1, y: -0.15 (in front of the foot) .. 1
layout(location = 1) in vec4 in_color;
layout(location = 2) flat in vec4 in_info; // x: age 0..1, y: seed 0..1, z: pixels up, w: puddle

layout(location = 0) out vec4 out_color;

float rnd(float n) {
    return fract(sin(n * 12.9898 + in_info.y * 78.233) * 43758.5453);
}

void main() {
    float t = in_info.x;
    float soft = 1.0 / max(in_info.z, 1.0); // a pixel
    vec2 p = in_uv;

    // The fleck.
    // Low and wide, like the crown it stands for: a round dot would read as a flake of snow.
    float low = (p.y - 0.12) / max(0.16, 0.7 * soft);
    float fleck = exp(-(p.x * p.x * 6.0 + low * low)) * (1.0 - t) * smoothstep(0.0, 0.08, t);
    float near = smoothstep(4.0, 8.0, in_info.z);
    float shape = fleck * 0.7;
    if (near > 0.0) {
        float light = 0.0;
        // The crown: a widening ring seen from the side, brightest at its edges where the wall is seen
        // along; its rim is torn into teeth. It has fallen back after two thirds of the time.
        float rise = min(t * 1.6, 1.0);
        float height = 0.25 * sin(3.14159 * sqrt(rise));
        if (height > 0.01) {
            float up = clamp(p.y / height, 0.0, 1.0);
            float radius = (0.08 + 0.30 * sqrt(t)) * (0.9 + 0.25 * up); // it opens upwards
            float x = p.x / radius;
            float round_ = sqrt(max(1.0 - x * x, 0.0));
            float teeth = 0.72 + 0.16 * sin(x * 4.3 + in_info.y * 40.0) + 0.12 * sin(x * 9.7 + in_info.y * 91.0);
            // A thin film, seen only where it is looked along (its sides) and at the thick, torn rim. The
            // foot melts into the wet ground.
            float side = smoothstep(1.0 + 1.5 * soft / radius, 0.85, abs(x)) * (0.12 + 0.88 * (1.0 - round_));
            float top = height * teeth;
            float below = 1.0 - smoothstep(top - soft, top + soft, p.y);
            float rim = exp(-pow((p.y - top) / max(0.05, soft), 2.0)) * step(abs(x), 1.0);
            float foot = smoothstep(-0.12 * round_, 0.10, p.y);
            light += (side * below * 0.5 + rim * 0.28) * foot * (1.0 - rise);
        }
        // The spray: each drop smeared along its way for a sixtieth of a second.
        for (int i = 0; i < 6; ++i) {
            float n = float(i) + 1.0;
            float vx = (rnd(n) * 2.0 - 1.0) * 0.85;
            float vy = 1.3 + 1.8 * rnd(n + 11.0);
            vec2 at = vec2(vx * t + 0.10 * sign(vx), vy * t - 3.1 * t * t);
            if (at.y < 0.0) {
                continue; // landed
            }
            vec2 way = vec2(vx, vy - 6.2 * t) * 0.045;
            vec2 d = p - at;
            d -= way * clamp(dot(d, way) / max(dot(way, way), 1e-6), -1.0, 1.0);
            float size = 0.012 + 0.022 * rnd(n + 23.0) * rnd(n + 31.0);
            float r = max(size, 0.55 * soft);
            light += exp(-dot(d, d) / (r * r)) * pow(size / r, 1.2) * 1.2 * (1.0 - 0.6 * t);
        }
        // The jet out of standing water.
        if (in_info.w > 0.0 && in_info.y > 0.55) {
            float jet = clamp((t - 0.35) / 0.6, 0.0, 1.0);
            float high = 0.42 * sin(3.14159 * jet);
            if (high > 0.02 && p.y < high + 0.05) {
                float w = max(0.035 * (1.0 - 0.6 * clamp(p.y / high, 0.0, 1.0)), 0.6 * soft);
                light += in_info.w * exp(-(p.x * p.x) / (w * w)) * smoothstep(-0.05, 0.02, p.y) *
                         (1.0 - smoothstep(high - 0.05, high + 0.05, p.y)) * (0.035 / w) * 0.4;
            }
        }
        shape = mix(shape, min(light, 1.4), near);
    }
    float a = in_color.a * shape;
    if (a <= 1e-3) {
        discard;
    }
    out_color = vec4(in_color.rgb * a, min(a, 1.0) * 0.35);
}
