// Shared by meshes, detail polygons and liquids. A mod can override this include.
// Data textures use linear filtering. Their UV transform selects a floor chunk
// or the complete image for models. The basis follows mirrored and skinned UVs.
layout(set = 3, binding = 1) uniform Material {
    vec4 material_color;
    vec4 material_params; // cutoff, unlit, legacy shine, glass (detail.frag: modulate once)
    vec4 material_extra;  // liquid scroll velocities
    vec4 map_uv;         // scale.xy, offset.zw
    vec4 map_flags;      // x: surface map bound, y: response map bound, z: relief (texels), w: 1 to clamp UVs
    // Editor materials (render::SurfaceValues; all 0 for the others):
    vec4 map_values;     // roughness of the map's 0 and 1, metallic, occlusion strength
    vec4 map_shape;      // normal strength, height at the surface, depth (repeats), dielectric F0
    vec4 map_glow;       // rgb: emission; w: 0 not an editor material, 1 standard maps, 2 with an emission map
    vec4 map_coat;       // coat, its roughness, metal flakes, translucency
    vec4 map_look;       // how much water darkens it, break-up (1 natural, 2 patterned), edge by height, 1 on the ground
};

// Roughness and dielectric reflectance of a material whose pair lacks the map that would say so.
#define DEFAULT_ROUGHNESS 0.5
#define DEFAULT_F0 0.04

struct MapSample {
    vec2 uv;
    vec3 normal;
    float height;
    float roughness;
    vec4 response; // metallic, occlusion, emission, F0
    // Natural break-up: a second place of the texture, and how much of it shows.
    vec2 other;
    float share;
    float tone; // patterned break-up: brightness
    float sunlit; // 0 where the relief itself keeps the sun away
};

#if defined(OE_PLAIN) && !defined(OE_MATERIALS)
bool surface_mapped() { return false; }
bool response_mapped() { return false; }
bool editor_material() { return false; }
#else
bool surface_mapped() { return map_flags.x > 0.5; }
bool response_mapped() { return map_flags.y > 0.5; }
#ifdef GROUND
bool editor_material() { return true; }
#else
bool editor_material() { return map_glow.w > 0.5; }
#endif
#endif

bool material_mapped() {
    return surface_mapped() || response_mapped() || editor_material();
}

// What an unmapped surface reads as. Callers skip sample_material for it: no derivatives, no reads.
MapSample unmapped_material(vec2 uv, vec3 n) {
    return MapSample(uv, n, 0.5, DEFAULT_ROUGHNESS, vec4(0.0, 1.0, 0.0, DEFAULT_F0), vec2(0.0), 0.0, 1.0,
                     1.0);
}

// Smooth noise 0..1 of a plane, for the break-up.
float break_noise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    vec4 h = fract(sin(vec4(dot(i, vec2(127.1, 311.7)), dot(i + vec2(1.0, 0.0), vec2(127.1, 311.7)),
                            dot(i + vec2(0.0, 1.0), vec2(127.1, 311.7)), dot(i + 1.0, vec2(127.1, 311.7)))) *
                   43758.5453);
    return mix(mix(h.x, h.y, f.x), mix(h.z, h.w, f.x), f.y);
}

// One of the data maps at a place, with the second place of the natural break-up.
vec4 material_data(sampler2D map, vec2 at, vec2 dx, vec2 dy, vec2 other, float share) {
    vec4 data = textureGrad(map, at, dx, dy);
    return share > 0.0 ? mix(data, textureGrad(map, at + other, dx, dy), share) : data;
}

// Its height there, from the mip `lod`: the many steps of the relief need no finer filter.
float material_ground(vec2 at, float lod, vec2 other, float share) {
    bool glow = map_glow.w > 1.5;
    float h = glow ? textureLod(surface_map, at, lod).b : textureLod(response_map, at, lod).a;
    if (share > 0.0) {
        h = mix(h, glow ? textureLod(surface_map, at + other, lod).b : textureLod(response_map, at + other, lod).a, share);
    }
    return h;
}

// An editor material: standard maps are surface = normal XY, response = occlusion, roughness, metallic,
// height; with an emission map, surface = normal XY, height, roughness, response = metallic, occlusion,
// emission, F0 (materials/convert.hpp).
MapSample sample_editor_material(vec2 uv, vec3 world, vec3 n, vec3 camera) {
    MapSample m = unmapped_material(uv, n);
    bool with_glow = map_glow.w > 1.5;
    vec2 at = uv * map_uv.xy + map_uv.zw;
    vec2 dx = dFdx(at), dy = dFdy(at);
    vec3 px = dFdx(world), py = dFdy(world);
    vec3 u = cross(py, n) * dx.x + cross(n, px) * dy.x;
    vec3 v = cross(py, n) * dx.y + cross(n, px) * dy.y;
    float det = dot(px, cross(py, n));
    u *= sign(det) * inversesqrt(max(dot(u, u), 1e-20));
    v *= sign(det) * inversesqrt(max(dot(v, v), 1e-20));

    if (map_look.y > 0.5 && map_look.y < 1.5) {
        // Pieces of the picture from different places, joined where soft noise changes its step.
        float k = break_noise(at * 0.7) * 6.0;
        float i = floor(k), f = fract(k);
        vec2 a = sin(vec2(3.0, 7.0) * (i + 1.0)), b = sin(vec2(3.0, 7.0) * (i + 2.0));
        at += a;
        m.other = b - a;
        m.share = smoothstep(0.3, 0.7, f);
    } else if (map_look.y > 1.5) {
        // The pattern stays whole: only its tone drifts over several repeats.
        m.tone = 0.86 + 0.28 * (0.65 * break_noise(at * 0.37) + 0.35 * break_noise(at * 1.3 + 17.0));
    }

    float cavity = 1.0;
    bool has_height = with_glow ? surface_mapped() : response_mapped();
    if (map_shape.z > 0.0 && has_height) {
        // Parallax: walk down from the highest point until the height map is reached. What counts is how many
        // pixels the relief is deep, not how fine the map is: the mip that is drawn has the heights as well.
        float deep = map_shape.z / max(max(length(dx), length(dy)), 1e-6);
        float near = smoothstep(0.4, 1.5, deep);
        if (near > 0.0) {
            vec2 size = vec2(with_glow ? textureSize(surface_map, 0) : textureSize(response_map, 0));
            float lod = max(log2(sqrt(max(length(dx * size) * length(dy * size), 1e-6))), 0.0);
            vec3 view = normalize(camera - world);
            float facing = max(dot(view, n), 0.25);
            vec2 whole = vec2(dot(view, u), dot(view, v)) * (map_shape.z * near / facing);
            int steps = int(clamp(deep * sqrt(1.0 - facing * facing) / facing * 1.5, 4.0, 16.0));
            float layer = 1.0 / float(steps);
            float ray = 1.0, before = 1.0, ground = 0.0, ground_before = 0.0;
            for (int i = 0; i <= steps; ++i) {
                vec2 p = at + whole * (ray - map_shape.y);
                ground_before = ground;
                ground = material_ground(p, lod, m.other, m.share);
                if (ground >= ray) break;
                before = ray;
                ray -= layer;
            }
            // Between the last two steps.
            if (before > ray) {
                float over = ground - ray, under = before - ground_before;
                ray = mix(ray, before, clamp(over / max(over + under, 1e-4), 0.0, 1.0));
            }
            at += whole * (ray - map_shape.y);
            if (map_flags.w > 0.5) at = clamp(at, map_uv.zw, map_uv.zw + map_uv.xy);

            float here = material_ground(at, lod, m.other, m.share);
            // The sun: does higher ground stand between it and this point?
            float sun_up = dot(n, -lights[0].position.xyz);
            if (light_count.x > 0u && lights[0].position.w == 0.0 && sun_up > 0.0) {
                vec2 way = vec2(dot(-lights[0].position.xyz, u), dot(-lights[0].position.xyz, v)) *
                           (map_shape.z / max(sun_up, 0.2));
                float above = 0.0;
                for (int i = 1; i <= 4; ++i) {
                    float up = (1.0 - here) * float(i) * 0.22;
                    above = max(above, material_ground(at + way * up, lod, m.other, m.share) - here - up);
                }
                m.sunlit = 1.0 - near * smoothstep(0.02, 0.16, above);
            }
            // Joints and holes see less of the sky than what stands out around them.
            float around = material_ground(at, max(lod, log2(0.09 * size.x)), m.other, m.share);
            cavity = clamp(1.0 - near * min(map_shape.z * 70.0, 2.2) * max(around - here, 0.0), 0.25, 1.0);
            m.sunlit *= mix(1.0, cavity, 0.6);
        }
    }
    m.uv = (at - map_uv.zw) / map_uv.xy;

    vec4 surface = surface_mapped() ? material_data(surface_map, at, dx, dy, m.other, m.share)
                                    : vec4(vec2(128.0 / 255.0), 0.5, 1.0);
    vec4 data = response_mapped() ? material_data(response_map, at, dx, dy, m.other, m.share)
                                  : with_glow ? vec4(1.0, 1.0, 0.0, DEFAULT_F0) : vec4(1.0, 1.0, 1.0, 0.5);
    vec4 orm = with_glow ? vec4(data.g, surface.a, data.r, surface.b) : data;
    float glow = with_glow ? data.b : 1.0;
    if (surface_mapped()) {
        vec2 xy = clamp((surface.rg * 255.0 - 128.0) / 127.0 * map_shape.x, -1.0, 1.0);
        m.normal = normalize(n * sqrt(max(1.0 - dot(xy, xy), 0.02)) + u * xy.x + v * xy.y);
    }
    m.height = orm.a;
    float rough = mix(map_values.x, map_values.y, orm.g);
    // The normals' spread across the pixel widens the highlight; the mips' own is in the map already.
    vec3 nx = dFdx(m.normal), ny = dFdy(m.normal);
    float variance = min(0.35 * (dot(nx, nx) + dot(ny, ny)), 0.18);
    m.roughness = clamp(sqrt(min(rough * rough + variance, 1.0)), 0.045, 1.0);
    m.response = vec4(orm.b * map_values.z, mix(1.0, orm.r, map_values.w) * cavity, glow, map_shape.w);
    return m;
}

MapSample sample_material(vec2 uv, vec3 world, vec3 n, vec3 camera) {
    if (editor_material()) return sample_editor_material(uv, world, n, camera);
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

// The base colour where sample_material looked. dx, dy: the derivatives of the mesh's own UVs.
vec4 material_albedo(MapSample m, vec2 dx, vec2 dy) {
    vec4 c = textureGrad(albedo_map, m.uv, dx, dy);
    if (m.share > 0.0) c = mix(c, textureGrad(albedo_map, m.uv + m.other / map_uv.xy, dx, dy), m.share);
    c.rgb *= m.tone;
    return c;
}
