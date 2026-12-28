// Shared by meshes, detail polygons and liquids. A mod can override this include.
// Data textures use linear filtering. Their UV transform selects a floor chunk
// or the complete image for models. The basis follows mirrored and skinned UVs.
layout(set = 3, binding = 1) uniform Material {
    vec4 material_color;
    vec4 material_params; // cutoff, unlit, legacy shine, glass (detail.frag: modulate once)
    vec4 material_extra;  // liquid scroll velocities
    vec4 map_uv;         // scale.xy, offset.zw
    vec4 map_flags;      // x: surface map bound, y: response map bound, z: relief (texels), w: 1 to clamp UVs
};

// Roughness and dielectric reflectance of a material whose pair lacks the map that would say so.
#define DEFAULT_ROUGHNESS 0.5
#define DEFAULT_F0 0.04

struct MapSample {
    vec2 uv;
    vec3 normal;
    float height;
    float roughness;
    vec4 response;
};

#ifdef OE_PLAIN
bool surface_mapped() { return false; }
bool response_mapped() { return false; }
#else
bool surface_mapped() { return map_flags.x > 0.5; }
bool response_mapped() { return map_flags.y > 0.5; }
#endif

bool material_mapped() {
    return surface_mapped() || response_mapped();
}

// What an unmapped surface reads as. Callers skip sample_material for it: no derivatives, no reads.
MapSample unmapped_material(vec2 uv, vec3 n) {
    return MapSample(uv, n, 0.5, DEFAULT_ROUGHNESS, vec4(0.0, 1.0, 0.0, DEFAULT_F0));
}

MapSample sample_material(vec2 uv, vec3 world, vec3 n, vec3 camera) {
    MapSample m = unmapped_material(uv, n);
    vec2 at = uv * map_uv.xy + map_uv.zw;
    vec2 dx = dFdx(at), dy = dFdy(at);
    vec3 px = dFdx(world), py = dFdy(world);
    if (map_flags.x > 0.5) {
        vec3 u = cross(py, n) * dx.x + cross(n, px) * dy.x;
        vec3 v = cross(py, n) * dx.y + cross(n, px) * dy.y;
        float det = dot(px, cross(py, n));
        u *= sign(det) * inversesqrt(max(dot(u, u), 1e-20));
        v *= sign(det) * inversesqrt(max(dot(v, v), 1e-20));
        vec4 data = textureGrad(surface_map, at, dx, dy);
        vec3 view = normalize(camera - world);
        // Relief scale in material texels. Keep UV displacement bounded at grazing angles.
        vec2 size = vec2(textureSize(surface_map, 0));
        float footprint = max(length(dx * size), length(dy * size));
        float depth = map_flags.z * (1.0 - smoothstep(1.0, 4.0, footprint));
        vec2 delta = vec2(dot(view, u), dot(view, v)) / max(0.3, dot(view, n));
        vec2 shift = delta * (data.b - 0.5) * depth / size;
        if (depth > 0.0) {
            at += shift;
            m.uv += shift / map_uv.xy;
            if (map_flags.w > 0.5) m.uv = clamp(m.uv, vec2(0.0), vec2(1.0)); // a floor chunk's own tile
            data = textureGrad(surface_map, at, dx, dy);
        }
        vec2 xy = clamp((data.rg * 255.0 - 128.0) / 127.0, -1.0, 1.0);
        m.normal = normalize(n * sqrt(max(1.0 - dot(xy, xy), 0.0001)) + u * xy.x + v * xy.y);
        m.height = data.b;
        // A mip averages the normals away: widen the highlight by how much they vary across the pixel.
        vec3 nx = dFdx(m.normal), ny = dFdy(m.normal);
        float variance = min(0.5 * (dot(nx, nx) + dot(ny, ny)), 0.18);
        m.roughness = sqrt(min(data.a * data.a + variance, 1.0));
    }
    if (map_flags.y > 0.5) m.response = textureGrad(response_map, at, dx, dy);
    return m;
}
