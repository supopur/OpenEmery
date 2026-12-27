// The sky map's layout (docs/presentation.md "Sky"): the upper half of an octahedron unfolded onto a
// square, the zenith in its middle and the horizon along its edges. Whatever reads or draws the map
// includes this; it has no resources of its own.

vec2 sky_uv(vec3 dir) {
    dir.z = max(dir.z, 0.0);
    dir /= max(abs(dir.x) + abs(dir.y) + dir.z, 1e-6);
    return vec2(dir.x + dir.y, dir.x - dir.y) * 0.498 + 0.5;
}

vec3 sky_dir(vec2 uv) {
    vec2 p = clamp((uv - 0.5) / 0.498, -1.0, 1.0);
    vec2 side = vec2(p.x + p.y, p.x - p.y) * 0.5;
    return normalize(vec3(side, max(1.0 - abs(side.x) - abs(side.y), 0.0)));
}

// The sky mirrored in `dir` by a surface of a roughness: the smaller copies of the map are its blur.
vec3 sky_mirror(sampler2D sky_map, vec3 dir, float roughness) {
    float levels = float(textureQueryLevels(sky_map) - 1);
    return textureLod(sky_map, sky_uv(dir), clamp(roughness * 1.4, 0.0, 1.0) * levels).rgb;
}
