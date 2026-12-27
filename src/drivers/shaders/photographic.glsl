// The dielectric reflectance of a coat where only traced reflections add one.
#define COAT_F0 0.07
// The most a sun highlight may be, against the sun's colour: small facets would sparkle.
#define GLINT_LIMIT 40.0

// Inputs are linear colours. Most mounted models have only a diffuse map.
// Gloss is a dielectric coat, with the captured scene preferred over sky.
float photo_luma(vec3 c) {
    return dot(c, vec3(0.2126, 0.7152, 0.0722));
}

// The GGX sun highlight, D * V * n.l, times pi: the engine's lights are not divided by pi for diffuse
// surfaces (albedo * irradiance), so the highlight must not be either.
float sun_glint(vec3 n, vec3 v, vec3 l, float roughness) {
    // GGX distribution and height-correlated Smith visibility. The finite
    // roughness floor keeps small roof and ladder facets from sparkling.
    float nl = max(dot(n, l), 0.0);
    float nv = max(dot(n, v), 0.001);
    vec3 h = (l + v) * inversesqrt(max(dot(l + v, l + v), 0.0001));
    float nh = clamp(dot(n, h), 0.0, 1.0);
    float a = roughness * roughness;
    float a2 = a * a;
    float d = nh * nh * (a2 - 1.0) + 1.0;
    float vis = nl * sqrt(nv * nv * (1.0 - a2) + a2) +
                nv * sqrt(nl * nl * (1.0 - a2) + a2);
    return nl * a2 / max(2.0 * d * d * vis, 0.00001);
}

vec3 photo_coat(vec3 rgb, Surface s, bool car, bool glass, float damage, out float traced) {
    traced = 0.0;
    float y = photo_luma(s.albedo);
    float vertical = 1.0 - smoothstep(0.14, 0.34, abs(s.normal.z));
    // Only what the data says is shiny gets a coat: the reflective mask of an AlphaReflection texture,
    // glass material, and the dark upright surfaces of houses (painted windows). Guessing vehicle paint
    // and windscreens from brightness made interiors and clothing glossy.
    float window = surface_snow <= -2.5 && !car ? vertical * (1.0 - smoothstep(0.035, 0.085, y)) : 0.0;
    if (glass) window = 1.0;
    float coat = max(surface_shine, window) * (1.0 - clamp(damage, 0.0, 1.0)) * (1.0 - snow_layer);
    if (coat < 0.001) return rgb;

    vec3 v = normalize(eye.xyz - s.position);
    vec3 r = reflect(-v, s.normal);
    float f0 = mix(0.045, 0.09, window);
    float f = schlick(f0, dot(v, s.normal));
    vec3 sky = sky_radiance(r, 0.12) * smoothstep(-0.3, 0.32, r.z);
    vec3 env = mix(sky, ray_image, ray_mirror);
    traced = ray_mirror * coat;
    float rough = mix(0.36, 0.24, max(window, surface_shine));
    float glint = min(sun_glint(s.normal, v, -lights[0].position.xyz, rough), GLINT_LIMIT);
    vec3 spec = lights[0].color.rgb * (photo_sun * glint * f0);
    return mix(rgb, env, f * coat) + spec * coat;
}
