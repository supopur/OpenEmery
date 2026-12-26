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

// A headlight on low beam: soft sides, weak on the road right in front of the bumper and above the
// horizon. `cone` is the cosine of its half angle.
float head_gain(vec3 to, vec3 axis, float cone) {
    float rise = to.z - axis.z;
    float low = max(-rise, 0.0) / 0.3;
    return smoothstep(cone, 1.0, dot(to, axis)) * (1.0 - smoothstep(0.08, 0.4, rise)) / (1.0 + low * low);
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
