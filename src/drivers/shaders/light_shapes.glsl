// The emission shapes of emergency lights (render/light_shapes.hpp has the same tables and the
// tests): small fixed lookups, as cheap as a spot.

const float kWideLobe[9] = float[](0.85, 0.9, 1.0, 0.92, 0.7, 0.35, 0.08, 0.0, 0.0);
const float kLinearSide[9] = float[](1.0, 1.0, 0.97, 0.9, 0.75, 0.48, 0.16, 0.0, 0.0);
const float kLinearUp[9] = float[](1.0, 0.9, 0.66, 0.4, 0.2, 0.09, 0.03, 0.0, 0.0);

// A wide flood lens: `to` (unit) from the lamp, `axis` (unit) where it is aimed.
float wide_gain(vec3 to, vec3 axis) {
    float x = clamp(sqrt(max(0.5 - 0.5 * dot(to, axis), 0.0)), 0.0, 1.0) * 8.0;
    int i = min(int(x), 7);
    return mix(kWideLobe[i], kWideLobe[i + 1], x - float(i));
}

// A headlight on low beam, as it shows on a wall: brightest just under a sharp cut-off at the lamp's
// height (which steps up to the right, right-hand traffic), fading downwards so the road near the
// bumper is not burnt out, a hot spot ahead in a wide soft spread, a little stray light above.
// `axis` is level with the vehicle; `cone` is the cosine of the half angle.
float head_gain(vec3 to, vec3 axis, float cone) {
    float side = max(1.0 - (1.0 - dot(to, axis)) / (1.0 - cone), 0.0);
    float per_ahead = 1.0 / max(dot(to.xy, axis.xy), 1e-3);
    float x = (to.y * axis.x - to.x * axis.y) * per_ahead; // to the left
    float y = (to.z - axis.z) * per_ahead;                 // up
    float cut = -0.01 + clamp(-0.27 * x, 0.0, 0.05);
    float low = max(cut - y, 0.0) / 0.1;
    float under = (1.0 - smoothstep(cut - 0.02, cut + 0.02, y)) / (1.0 + low * low);
    float stray = 0.05 * (1.0 - smoothstep(cut + 0.05, cut + 0.35, y));
    // No hot spot in the wide cone of the fog mode (cluster_expand.comp).
    float hot = clamp((cone - 0.65) * 7.0, 0.0, 1.0) * 1.6 / (1.0 + 70.0 * x * x + 1.5 * low * low);
    return side * (0.6 + hot) * max(under, stray);
}

// A light bar head: wide sideways, narrow up and down.
float linear_gain(vec3 to, vec3 axis) {
    float a = length(to.xy), b = length(axis.xy);
    float side = a > 1e-4 && b > 1e-4 ? dot(to.xy, axis.xy) / (a * b) : 1.0;
    float x = clamp(sqrt(max(0.5 - 0.5 * side, 0.0)), 0.0, 1.0) * 8.0;
    float y = clamp(abs(to.z - axis.z) * 2.0, 0.0, 1.0) * 8.0;
    int i = min(int(x), 7), j = min(int(y), 7);
    return mix(kLinearSide[i], kLinearSide[i + 1], x - float(i)) * mix(kLinearUp[j], kLinearUp[j + 1], y - float(j));
}
