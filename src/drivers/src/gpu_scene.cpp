#include "sdl_gpu_renderer.hpp"

namespace oe::drivers::sdl_gpu {

void SdlGpuRenderer::update_detail_sampler() {
    const auto& requested = detail_debug.sampling;
    if (requested == applied_sampling_) {
        return;
    }
    SDL_GPUSampler* next = nullptr;
    SDL_GPUSampler* next_tile = nullptr;
    if (requested != DetailDebug::Sampling{}) {
        auto info = material_sampler_info_;
        info.enable_anisotropy = requested.anisotropy > 1;
        info.max_anisotropy = static_cast<float>(requested.anisotropy);
        info.mipmap_mode = requested.linear_mips ? SDL_GPU_SAMPLERMIPMAPMODE_LINEAR
                                                 : SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
        if (requested.mip >= 0) {
            info.min_lod = info.max_lod = static_cast<float>(requested.mip);
        } else {
            info.mip_lod_bias = requested.bias;
        }
        next = SDL_CreateGPUSampler(device_, &info);
        info.address_mode_u = info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        next_tile = SDL_CreateGPUSampler(device_, &info);
    }
    for (auto* old : {detail_sampler_, detail_tile_sampler_}) {
        if (old) {
            SDL_ReleaseGPUSampler(device_, old);
        }
    }
    detail_sampler_ = next;
    detail_tile_sampler_ = next_tile;
    applied_sampling_ = requested;
    stats_.sampler_failed = !next && requested != DetailDebug::Sampling{};
}

// Splits the frame's instances by level of detail and drops those too small to see. The meshes keep
// their largest instance's level, for their dynamic shadows.
void SdlGpuRenderer::choose_detail(const render::DrawList& list, const Mat4& view, float focal, bool shadows,
                                   render::LodList& out) {
    out.clear();
    out.list.instances.reserve(list.instances.size());
    const int forced = detail_debug.mesh - 1;
    const auto thresholds = render::crowd_thresholds(detail_debug.lod, list.instances.size());
    for (const auto& range : list.ranges) {
        if (range.mesh >= meshes_.size() || range.count == 0 ||
            std::uint64_t{range.first} + range.count > list.instances.size()) {
            continue;
        }
        GpuMesh& m = meshes_[range.mesh];
        const float size =
            render::split_by_lod(list, range, m.shape, view, focal, thresholds, forced, out);
        if (shadows && size > m.diameter) {
            m.diameter = size;
            const unsigned level =
                forced >= 0 ? static_cast<unsigned>(forced) : render::mesh_lod_level(size, thresholds);
            m.level = m.shape.level[std::min(level, render::kMeshLods)];
        }
    }
}

Result<void> SdlGpuRenderer::record_scene(SDL_GPUCommandBuffer* cmd, const Target& target,
                                          const render::FrameParams& frame, const render::DrawList& all,
                                          const render::ShadowFrame* shadows) {
    upload_stream_textures(cmd);
    update_detail_sampler();
    // The full surface shaders cost GPU time even with their features off, so they are used only when needed.
    const int surfaces = surfaces_for(frame);
    // Only the surfaces with material maps pay for the full shaders; the others keep the slim ones.
    for (const int set : {surfaces, material_maps_used_ ? kFullSurfaces : surfaces}) {
        if (scene_.water_pipeline[set]) {
            continue;
        }
        if (auto r = create_pipelines(set); !r) {
            // Half a set would be bound as if it were whole: give back what was made.
            ScenePipelines partial;
            std::swap(partial.pipelines[set], scene_.pipelines[set]);
            std::swap(partial.after_prepass_pipelines[set], scene_.after_prepass_pipelines[set]);
            std::swap(partial.dry_pipelines[set], scene_.dry_pipelines[set]);
            std::swap(partial.overlay_pipeline[set], scene_.overlay_pipeline[set]);
            if (set == kFullSurfaces) std::swap(partial.material_pipeline, scene_.material_pipeline);
            std::swap(partial.detail_pipeline[set], scene_.detail_pipeline[set]);
            std::swap(partial.water_pipeline[set], scene_.water_pipeline[set]);
            partial.release(device_);
            return r;
        }
    }
    if (stencil_ && material_maps_used_ && !scene_.cover_pipeline[surfaces]) {
        if (auto r = create_cover_pipelines(surfaces); !r) return r;
    }
    stats_.scene_width = target.width;
    stats_.scene_height = target.height;
    stats_.streamed_bytes = streamed_bytes_;
    std::fill(std::begin(stats_.lod_instances), std::end(stats_.lod_instances), 0u);
    stats_.shadow_draws = 0;
    stats_.shadow_passes = 0;
    stats_.shadow_triangles = 0;
    if (shadows && (shadows->quality == render::ShadowQuality::Off || shadows->levels == 0)) {
        shadows = nullptr;
    }
    if (shadows) {
        const std::uint32_t dynamic_resolution =
            shadows->dynamic_resolution ? shadows->dynamic_resolution : shadows->resolution;
        if (auto r = ensure_shadow_textures(cmd, shadows->resolution, dynamic_resolution, shadows->levels);
            !r) {
            return r;
        }
    }
    const render::TargetHighlightFrame* targets =
        frame.targets && !frame.targets->empty() && scene_.highlight_pipelines[0] && scene_.highlight_pipelines[1]
            ? frame.targets
            : nullptr;
    ++mesh_frame_;
    reuse_retired();
    // The detail of every instance, before their upload. Depth, colour and the highlight agree on it:
    // it depends on the instance alone.
    for (auto& m : meshes_) {
        m.diameter = 0;
        m.level = 0;
    }
    const float focal = std::abs(frame.projection.m[1][1]) * 0.5f * static_cast<float>(target.height);
    choose_detail(all, frame.view, focal, true, scene_detail_);
    if (targets) {
        choose_detail(targets->list, frame.view, focal, false, highlight_detail_);
    }
    const render::DrawList& list = scene_detail_.list;
    if (auto r = upload_frame_data(cmd, list, shadows, frame.lamps, frame.hero, frame.vehicle_shadows,
                                   targets ? &highlight_detail_.list : nullptr);
        !r) {
        return r;
    }
    upload_ground(cmd, frame.ground);
    const auto sky_image = [&](std::uint32_t texture) {
        return texture < textures_.size() ? textures_[texture] : nullptr;
    };
    SDL_GPUTexture* const sky_images[2] = {sky_image(frame.sky.image_from), sky_image(frame.sky.image_to)};
    sky_ready_ = gpu_sky_.update(cmd, frame.sky, sky_images, textures_[black_]);
    stats_.sky_bytes = gpu_sky_.memory();
    const render::ParticleFrame* particles =
        frame.particles && frame.particles->particles > 0 && particle_pipeline_ ? frame.particles : nullptr;
    stats_.particle_draws = 0;
    stats_.particles = 0;
    haze_this_frame_ = false;
    if (particles) {
        if (auto r = upload_particles(cmd, *particles); !r) {
            return r;
        }
    }
    LightCamera light_camera;
    light_camera.view_projection = gpu_matrix(render::operator*(frame.projection, frame.view));
    light_camera.eye = frame.eye;
    light_camera.right = {frame.view.m[0][0], frame.view.m[0][1], frame.view.m[0][2]};
    light_camera.up = {frame.view.m[1][0], frame.view.m[1][1], frame.view.m[1][2]};
    light_camera.fog_start = frame.fog_start;
    light_camera.fog_end = frame.fog_end;
    light_camera.width = target.width;
    light_camera.height = target.height;
    light_camera.focal = frame.projection.m[1][1] * 0.5f * static_cast<float>(target.height);
    // The fire's lights go into the light grid with the lamps.
    extra_lights_.clear();
    const bool enhanced = frame.object_lights && frame.object_lights->enhanced;
    for (std::uint32_t i = 0; enhanced && i < std::min(frame.light_count, render::kMaxLights); ++i) {
        const render::Light& l = frame.lights[i];
        if (l.type == render::Light::Type::Directional) {
            continue;
        }
        LiveLightGpu& o = extra_lights_.emplace_back();
        o = {{l.position.x, l.position.y, l.position.z},
             l.range,
             {l.direction.x, l.direction.y, l.direction.z},
             l.type == render::Light::Type::Spot ? l.cone_cos : -2.0f,
             {l.color.x, l.color.y, l.color.z},
             0.01f};
    }
    // A rotating beacon's beam shows faintly in clear air too, and strongly in fog.
    const bool beacon_beams = enhanced && frame.object_lights->beams;
    if (auto r = gpu_lights_.upload(cmd, frame.object_lights, light_camera, extra_lights_,
                                    frame.fog > 0 || beacon_beams);
        !r) {
        return r;
    }
    gpu_lights_.record_clusters(cmd, frame.ray_links, frame.headlight_fog);
    if (auto r = gpu_lamps_.upload(cmd, frame.lamps); !r) {
        return r;
    }
    record_lamp_heights(cmd);
    gpu_lamps_.record(cmd);
    if (frame.hero && frame.hero->count > 0) {
        record_hero_shadows(cmd, *frame.hero);
    }
    if (frame.vehicle_shadows && frame.vehicle_shadows->count > 0) {
        record_vehicle_shadows(cmd, *frame.vehicle_shadows);
    }
    if (shadows) {
        record_shadows(cmd, *shadows);
    }

    // Draw items in four buckets; within a bucket in mesh order, so buffers and
    // textures change rarely. Overlays and water have lists of their own.
    for (auto& b : buckets_) {
        b.clear();
    }
    for (auto& d : depth_items_) {
        d.clear();
    }
    ground_items_.clear();
    ground_overlays_.clear();
    ground_covers_.clear();
    glass_items_.clear();
    overlay_items_.clear();
    detail_items_.clear();
    water_items_.clear();
    stats_.draws = 0;
    stats_.prepass_draws = 0;
    stats_.overlay_draws = 0;
    stats_.water_draws = 0;
    stats_.highlight_draws = 0;
    stats_.instances = 0;
    stats_.triangles = 0;
    std::uint8_t overlay_layers = 0;
    // A mod's own shaders replace those of the overlays, and without the pre-pass the ground must come first.
    const bool covers = stencil_ && depth_prepass_ && mods_.set.stages.empty() && scene_.cover_pipeline[surfaces];
    bool order_ground_overlays = false;
    for (std::size_t r = 0; r < list.ranges.size(); ++r) {
        const auto& range = list.ranges[r];
        const std::uint8_t level = scene_detail_.levels[r];
        const GpuMesh& m = meshes_[range.mesh];
        stats_.instances += range.count;
        stats_.lod_instances[level] += range.count;
        auto& depth = depth_items_[m.skinned ? 1 : 0];
        const std::size_t first_run = depth.size();
        const auto& parts = m.parts(level);
        for (std::uint32_t s = 0; s < parts.size(); ++s) {
            const auto& sm = parts[s];
            const render::Material mat =
                sm.material < m.materials.size() ? m.materials[sm.material] : render::Material{};
            DrawItem item{range.mesh, s, range.first, range.count, level};
            item.full = surfaces == kFullSurfaces || mapped(mat);
            item.ground = mat.maps.ground;
            if (mat.shading == render::Shading::Water && !m.skinned) {
                if (frame.water_quality == 0) {
                    continue;
                }
                water_items_.push_back(item);
            } else if (mat.shading == render::Shading::Glass && !m.skinned) {
                glass_items_.push_back(item);
            } else if (mat.alpha == render::AlphaMode::Blend && !m.skinned) {
                if (!frame.overlays) {
                    continue;
                }
                if (mat.shading == render::Shading::Detail || mat.shading == render::Shading::Modulate) {
                    detail_items_.push_back(item);
                    stats_.triangles += std::uint64_t{sm.index_count / 3} * range.count;
                    continue;
                }
                item.layer = static_cast<std::uint16_t>(std::min(mat.layer, kMaxOverlayLayers) << 8 | mat.maps.order);
                item.solid = covers && m.ground && mat.maps.ground && mat.maps.solid;
                order_ground_overlays |= m.ground && (item.solid || mat.maps.order > 0);
                (m.ground ? ground_overlays_ : overlay_items_).push_back(item);
                overlay_layers = std::max<std::uint8_t>(
                    overlay_layers, static_cast<std::uint8_t>(std::min(mat.layer, kMaxOverlayLayers) + 1));
            } else {
                const bool alpha = mat.alpha == render::AlphaMode::Test;
                const int kind = (alpha ? kStaticAlpha : kStaticOpaque) + (m.skinned ? 1 : 0);
                auto& bucket = kind == kStaticOpaque && m.ground ? ground_items_ : buckets_[kind];
                bucket.push_back(item);
                // The full shaders' items last: `full` splits the list in two runs.
                bucket.back().order = std::uint64_t{item.full} << 63 |
                                      std::uint64_t{m.block & 0x7fffffffu} << 32 | mat.texture;
                if (!alpha) {
                    if (depth.size() > first_run && depth.back().first_index + depth.back().index_count ==
                                                        m.first_index + sm.first_index) {
                        depth.back().index_count += sm.index_count;
                    } else {
                        depth.push_back({range.mesh, m.first_index + sm.first_index, sm.index_count,
                                         range.first, range.count});
                    }
                }
            }
            stats_.triangles += std::uint64_t{sm.index_count / 3} * range.count;
        }
    }
    // Their order does not show: the depth test sorts them. Few changes of texture save the driver work.
    const auto sort_items = [](std::vector<DrawItem>& items) {
        std::sort(items.begin(), items.end(), [](const DrawItem& x, const DrawItem& y) {
            return x.order != y.order ? x.order < y.order : x.first_instance < y.first_instance;
        });
    };
    for (auto& b : buckets_) {
        sort_items(b);
    }
    sort_items(ground_items_);
    for (auto& d : depth_items_) {
        std::stable_sort(d.begin(), d.end(), [this](const DepthItem& x, const DepthItem& y) {
            return meshes_[x.mesh].block < meshes_[y.mesh].block;
        });
    }
    if (order_ground_overlays) {
        order_ground();
    }
    sort_glass(frame, list);
    // The target highlight's items: the targets' surfaces as the scene sorts them; overlays, glass
    // and water are left untinted.
    for (auto& b : highlight_buckets_) {
        b.clear();
    }
    if (targets) {
        const std::uint32_t base = shadow_bases_[highlight_base_];
        for (std::size_t r = 0; r < highlight_detail_.list.ranges.size(); ++r) {
            const auto& range = highlight_detail_.list.ranges[r];
            const std::uint8_t level = highlight_detail_.levels[r];
            const GpuMesh& m = meshes_[range.mesh];
            const auto& parts = m.parts(level);
            for (std::uint32_t s = 0; s < parts.size(); ++s) {
                const auto& sm = parts[s];
                const render::Material mat =
                    sm.material < m.materials.size() ? m.materials[sm.material] : render::Material{};
                const bool untinted =
                    mat.shading == render::Shading::Water || mat.alpha == render::AlphaMode::Blend;
                if (untinted && !m.skinned) {
                    continue;
                }
                const bool alpha = mat.alpha == render::AlphaMode::Test;
                highlight_buckets_[(alpha ? kStaticAlpha : kStaticOpaque) + (m.skinned ? 1 : 0)].push_back(
                    {range.mesh, s, base + range.first, range.count, level});
            }
        }
    }

    SDL_GPUColorTargetInfo color{};
    color.clear_color = {frame.background.x, frame.background.y, frame.background.z, 1};
    color.load_op = SDL_GPU_LOADOP_CLEAR;
    if (target.hdr_ms) {
        color.texture = target.hdr_ms;
        color.store_op = SDL_GPU_STOREOP_RESOLVE;
        color.resolve_texture = target.hdr;
    } else {
        color.texture = target.hdr;
        color.store_op = SDL_GPU_STOREOP_STORE;
    }
    SDL_GPUColorTargetInfo colors[3] = {color, {}, {}};
    colors[1].clear_color = {kFarDistance, 0, 0, 0};
    colors[1].load_op = SDL_GPU_LOADOP_CLEAR;
    if (target.dist_ms) {
        colors[1].texture = target.dist_ms;
        colors[1].store_op = SDL_GPU_STOREOP_RESOLVE;
        colors[1].resolve_texture = target.dist;
    } else {
        colors[1].texture = target.dist;
        colors[1].store_op = SDL_GPU_STOREOP_STORE;
    }
    colors[2].clear_color = {0, 0, 0, 0}; // nothing reflects until a shader says so
    colors[2].load_op = SDL_GPU_LOADOP_CLEAR;
    if (!frame.ssr.enabled || frame.ssr.depth_only) {
        colors[2].texture = target.reflect_ms ? target.reflect_ms : target.reflect;
        colors[2].load_op = SDL_GPU_LOADOP_DONT_CARE;
        colors[2].store_op = SDL_GPU_STOREOP_DONT_CARE;
    } else if (target.reflect_ms) {
        colors[2].texture = target.reflect_ms;
        colors[2].store_op = SDL_GPU_STOREOP_RESOLVE;
        colors[2].resolve_texture = target.reflect;
    } else {
        colors[2].texture = target.reflect;
        colors[2].store_op = SDL_GPU_STOREOP_STORE;
    }
    SDL_GPUDepthStencilTargetInfo depth{};
    depth.texture = target.depth;
    depth.clear_depth = 0; // reversed depth: 0 is infinitely far
    depth.load_op = SDL_GPU_LOADOP_CLEAR;
    depth.store_op = SDL_GPU_STOREOP_DONT_CARE;
    depth.stencil_load_op = stencil_ ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_DONT_CARE;
    depth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, colors, 3, &depth);
    if (!pass) {
        return make_error(sdl_error("SDL_BeginGPURenderPass"));
    }
    SDL_GPUViewport vp{0, 0, static_cast<float>(target.width), static_cast<float>(target.height), 0, 1};
    SDL_SetGPUViewport(pass, &vp);

    VertexFrameUniforms vfu{};
    vfu.view_projection = gpu_matrix(render::operator*(frame.projection, frame.view));
    // The pull is a fraction of the distance as the usual lens would have it: a very long lens (the
    // editor's orthographic views) stands far back and would otherwise draw decals through things.
    vfu.params[0] = kOverlayPull * std::min(1.0f, kUsualLens / std::max(frame.projection.m[1][1], 1e-3f));
    LightingUniforms lu{};
    FireShapeUniforms fire{};
    set3(lu.eye, frame.eye);
    set3(lu.sky_ambient, frame.sky_ambient);
    lu.sky_ambient[3] = ray_scale_;
    lu.reflect_flags[1] = frame.ray_ao ? ray_side_ : 0;
    ray_texture_ = frame.ray_texture;
    if (ray_texture_ < textures_.size() && textures_[ray_texture_]) {
        lu.light_count[3] = 1;
        for (std::size_t row = 0; row < 4; ++row) {
            std::copy_n(frame.ray_projection.m[row].begin(), 4, lu.ray_projection[row]);
        }
    }
    lu.reflect_flags[2] = std::bit_cast<Uint32>(ray_origin_.x);
    lu.reflect_flags[3] = std::bit_cast<Uint32>(ray_origin_.y);
    set3(lu.ground_ambient, frame.ground_ambient);
    set3(lu.fog_color, frame.background);
    lu.fog_color[3] = frame.overcast;
    lu.fog_range[0] = frame.fog_start;
    lu.fog_range[1] = frame.fog_end;
    const bool photographic = frame.photographic && frame.ray_debug == 0;
    lu.fog_range[2] = photographic ? 1.0f : 0.0f;
    const std::uint32_t lights = std::min(frame.light_count, render::kMaxLights);
    lu.light_count[0] = lights;
    lu.light_count[2] = frame.ray_debug;
    lu.light_count[1] = frame.daylight_on && lights > 0 ? 1 : 0;
    for (std::uint32_t i = 0; i < render::kDaylightColumns; ++i) {
        set3(lu.daylight[i], frame.daylight[i]);
    }
    for (std::size_t r = 0; r < 3; ++r) {
        for (std::size_t c = 0; c < 3; ++c) {
            lu.view_axes[r][c] = frame.view.m[r][c];
        }
    }
    reflection_texture_ = frame.reflection_texture;
    burn_texture_ = frame.burn_texture;
    lu.reflect_flags[0] = frame.ssr.enabled ? frame.ssr.surfaces : 0u; // which surfaces write a reflectance
    lu.hero_count[1] = sky_ready_ ? frame.sky.strength * frame.sky.reflection : 0.0f;
    if (const render::HeroFrame* h = frame.hero) {
        lu.hero_count[0] = static_cast<float>(h->count);
        std::copy(h->lights.begin(), h->lights.begin() + h->count, lu.hero);
    }
    if (const render::LampFrame* l = frame.lamps; l && l->strength > 0 && l->width > 0 && l->height > 0) {
        lu.lamp_map[0] = l->origin[0];
        lu.lamp_map[1] = l->origin[1];
        lu.lamp_map[2] = 1.0f / (static_cast<float>(l->width) * l->texel);
        lu.lamp_map[3] = 1.0f / (static_cast<float>(l->height) * l->texel);
        lu.lamp_params[0] = l->strength;
        lu.lamp_params[1] = l->texel;
        lu.cluster_depth[3] = 1; // night
    }
    if (gpu_lights_.clustered()) {
        lu.cluster_grid[0] = gpu_lights_.ground_shape();
        lu.cluster_grid[3] = 1;
        lu.cluster_depth[3] = frame.object_lights->night ? 1.0f : 0.0f;
        for (std::size_t c = 0; c < 3; ++c) {
            lu.cluster_forward[c] = -frame.view.m[2][c];
        }
    }
    {
        // Wet ground, snow and slush (docs/presentation.md "Weather"): the grid's mapping, the
        // constants that replace it (--wet, --snow-cover, the editor's rain) and what is switched on.
        const render::GroundWeatherFrame& gw = frame.ground;
        const bool grid = gw.wet && gw.width > 0 && gw.height > 0 && gw.cell > 0;
        if (grid) {
            lu.ground_grid[0] = gw.origin_x;
            lu.ground_grid[1] = gw.origin_y;
            lu.ground_grid[2] = 1.0f / (static_cast<float>(gw.width) * gw.cell);
            lu.ground_grid[3] = 1.0f / (static_cast<float>(gw.height) * gw.cell);
        }
        const float wet_all = gw.wet_all >= 0 ? gw.wet_all : grid ? -1.0f : frame.wetness;
        const float snow_all = gw.snow_all >= 0 ? gw.snow_all : grid && gw.snow ? -1.0f : 0.0f;
        if ((gw.water || gw.water_shelter) && gw.water_width > 0 && gw.water_height > 0 && gw.water_size_x > 0 &&
            gw.water_size_y > 0) {
            lu.ground_water[0] = gw.water_origin_x;
            lu.ground_water[1] = gw.water_origin_y;
            lu.ground_water[2] = 1.0f / gw.water_size_x;
            lu.ground_water[3] = 1.0f / gw.water_size_y;
        }
        lu.ground_params[0] = wet_all;
        lu.ground_params[1] = snow_all;
        lu.ground_params[2] = gw.rain;
        const bool wet_here = wet_all > 0.0f || (wet_all < 0.0f && ground_any_wet_);
        const bool snow_here = snow_all > 0.0f || (snow_all < 0.0f && ground_any_snow_);
        lu.ground_flags[0] = wet_here ? gw.wet_quality : 0u;
        lu.ground_flags[1] = (gw.puddles ? 1u : 0u) | (gw.detailed_rain ? 2u : 0u);
        lu.ground_flags[2] = gw.snow_cover && snow_here ? 1u : 0u;
        lu.ground_flags[3] = gw.slush_on && grid && slush_any_ && snow_here ? 1u : 0u;
    }
    for (std::uint32_t i = 0; i < lights; ++i) {
        const render::Light& l = frame.lights[i];
        LightUniform& o = lu.lights[i];
        const bool directional = l.type == render::Light::Type::Directional;
        set3(o.position, directional ? l.direction : l.position, directional ? 0.0f : 1.0f);
        set3(o.color, l.color, l.range);
        set3(o.spot, l.direction, l.type == render::Light::Type::Spot ? l.cone_cos : -2.0f);
        if (directional) { // the shader expects a unit direction
            const float len = std::sqrt(l.direction.x * l.direction.x + l.direction.y * l.direction.y +
                                        l.direction.z * l.direction.z);
            for (int c = 0; c < 3 && len > 0; ++c) {
                o.position[c] /= len;
            }
        }
    }
    const std::uint32_t chars = std::min(frame.char_count, render::kMaxCharSources);
    lu.char_count[0] = chars;
    for (std::uint32_t i = 0; i < chars; ++i) {
        const render::CharSource& c = frame.char_sources[i];
        set3(fire.char_sources[2 * i], c.position, c.radius);
        fire.char_sources[2 * i + 1][0] = c.amount;
        fire.char_sources[2 * i + 1][1] = c.heat;
    }
    const std::uint32_t vents = std::min(frame.fire_vent_count, render::kMaxFireVents);
    lu.fire_params[0] = static_cast<float>(vents);
    lu.fire_params[1] = static_cast<float>(std::fmod(frame.time, 3600.0));
    lu.fire_params[2] = frame.ground.water_z_min;
    lu.fire_params[3] = frame.ground.water_z_span;
    for (std::uint32_t i = 0; i < vents; ++i) {
        const render::FireVent& v = frame.fire_vents[i];
        set3(fire.fire_vents[3 * i], v.center, v.half_width);
        set3(fire.fire_vents[3 * i + 1], v.normal, v.half_height);
        fire.fire_vents[3 * i + 2][0] = v.glow;
        fire.fire_vents[3 * i + 2][1] = v.soot;
    }
    render::ShadowUniforms su = shadows ? shadows->uniforms : no_shadows_;
    for (auto& set : su.sets) {
        set.basis[3][1] -= 1.5f / 65535.0f; // the cache rounds depth to 16 bits: never into shadow
    }
    auto push_frame = [&] {
        SDL_PushGPUVertexUniformData(cmd, 0, &vfu, sizeof(vfu));
        SDL_PushGPUFragmentUniformData(cmd, 0, &lu, sizeof(lu));
        SDL_PushGPUFragmentUniformData(cmd, 2, &su, sizeof(su));
        SDL_PushGPUFragmentUniformData(cmd, 3, &fire, sizeof(fire)); // water.frag's slot 3 is its own
    };

    // Depth pre-pass: depth alone, no shading; the solid surfaces first, so that they hide leaves. With
    // the full surface shaders the alpha test may read moved texture coordinates (relief, a mod's
    // shader), which the pre-pass cannot know: alpha-tested surfaces are then tested and shaded at once.
    const bool prepass = depth_prepass_;
    const bool dry =
        lu.ground_flags[0] == 0 && lu.ground_flags[2] == 0 &&
        frame.ground.rain <= 0 &&
        std::none_of(list.instances.begin(), list.instances.end(), [](const auto& i) { return i.snow > 0; });
    const auto in_prepass = [&](int bucket, bool full) {
        return prepass && (!full || (bucket != kStaticAlpha && bucket != kSkinnedAlpha));
    };
    // Calls `draw(items, set of shaders)` for every run of items that share their shaders, in order.
    const auto for_runs = [&](std::span<const DrawItem> items, auto&& draw) {
        for (std::size_t from = 0; from < items.size();) {
            std::size_t to = from + 1;
            while (to < items.size() && items[to].full == items[from].full && items[to].ground == items[from].ground &&
                   items[to].rank == items[from].rank) {
                ++to;
            }
            draw(items.subspan(from, to - from), items[from].full ? kFullSurfaces : surfaces);
            from = to;
        }
    };
    if (prepass) {
        for (int bucket : {kStaticOpaque, kSkinnedOpaque, kStaticAlpha, kSkinnedAlpha}) {
            const bool alpha = bucket == kStaticAlpha || bucket == kSkinnedAlpha;
            std::span<const DrawItem> tested;
            if (alpha) { // those of the slim shaders, which come first
                const auto& items = buckets_[bucket];
                const auto end = std::find_if(items.begin(), items.end(), [](const DrawItem& i) { return i.full; });
                tested = std::span(items).first(static_cast<std::size_t>(end - items.begin()));
            }
            if (alpha ? tested.empty() : depth_items_[bucket == kSkinnedOpaque ? 1 : 0].empty()) {
                continue;
            }
            SDL_BindGPUGraphicsPipeline(pass, scene_.prepass_pipelines[bucket]);
            SDL_PushGPUVertexUniformData(cmd, 0, &vfu, sizeof(vfu));
            SDL_PushGPUFragmentUniformData(cmd, 0, lu.eye,
                                           sizeof(lu.eye)); // a mod's depth_only.frag: the eye
            if (bucket == kSkinnedOpaque || bucket == kSkinnedAlpha) {
                SDL_BindGPUVertexStorageBuffers(pass, 0, &bones_, 1);
            }
            const std::uint32_t before = stats_.draws;
            if (alpha) {
                draw_items(pass, cmd, tested, true, kAlphaCutoff, -1, MapBindings::None);
            } else {
                draw_depth(pass, depth_items_[bucket == kSkinnedOpaque ? 1 : 0]);
            }
            stats_.prepass_draws += stats_.draws - before;
        }
    }

    const auto draw_surfaces = [&](int bucket, const std::vector<DrawItem>& all_items) {
        const bool skinned = bucket == kSkinnedOpaque || bucket == kSkinnedAlpha;
        const bool tested = bucket == kStaticAlpha || bucket == kSkinnedAlpha;
        for_runs(all_items, [&](std::span<const DrawItem> items, int set) {
            const bool full = set == kFullSurfaces, first = in_prepass(bucket, full);
            const auto& after = dry && !full ? scene_.dry_pipelines : scene_.after_prepass_pipelines;
            SDL_BindGPUGraphicsPipeline(pass,
                                        first ? after[set][skinned ? 1 : 0] : scene_.pipelines[set][bucket]);
            push_frame();
            bind_shadow_maps(pass, shadows);
            if (skinned) {
                SDL_BindGPUVertexStorageBuffers(pass, 0, &bones_, 1);
            }
            draw_items(pass, cmd, items, true, !tested ? 0 : first ? kMatteCutoff : kAlphaCutoff);
        });
    };
    // Materials that cover the ground, the topmost first: each pixel is lit once, and the ground under them
    // (reference 0) not at all.
    if (!ground_covers_.empty()) {
        const std::uint32_t before = stats_.draws;
        SDL_BindGPUGraphicsPipeline(pass, dry && scene_.cover_dry_pipeline[surfaces]
                                              ? scene_.cover_dry_pipeline[surfaces]
                                              : scene_.cover_pipeline[surfaces]);
        push_frame();
        bind_shadow_maps(pass, shadows);
        for (std::size_t from = 0; from < ground_covers_.size();) {
            std::size_t to = from + 1;
            while (to < ground_covers_.size() && ground_covers_[to].rank == ground_covers_[from].rank) {
                ++to;
            }
            SDL_SetGPUStencilReference(pass, ground_covers_[from].rank);
            draw_items(pass, cmd, std::span(ground_covers_).subspan(from, to - from), true, 0);
            from = to;
        }
        stats_.overlay_draws += stats_.draws - before;
    }
    SDL_SetGPUStencilReference(pass, 0);
    draw_surfaces(kStaticOpaque, ground_items_);

    // The sky, on the pixels that are still empty. An orthographic camera sees none.
    if (sky_ready_ && frame.projection.m[3][3] == 0) {
        SDL_BindGPUGraphicsPipeline(pass, scene_.sky_pipeline);
        const SDL_GPUTextureSamplerBinding map{gpu_sky_.map(), gpu_sky_.sampler()};
        SDL_BindGPUFragmentSamplers(pass, 0, &map, 1);
        const SkyUniforms sky = GpuSky::uniforms(frame.sky);
        SDL_PushGPUFragmentUniformData(cmd, 0, &sky, sizeof(sky));
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
        ++stats_.draws;
    }

    // Detail polygons, multiplied onto the surfaces; then overlays, layer by layer.
    if (!detail_items_.empty()) {
        const std::uint32_t before = stats_.draws;
        for_runs(detail_items_, [&](std::span<const DrawItem> items, int set) {
            SDL_BindGPUGraphicsPipeline(pass, scene_.detail_pipeline[set]);
            push_frame();
            bind_shadow_maps(pass, shadows); // the sun's, for the relief of surface maps
            draw_items(pass, cmd, items, true, 0, -1, MapBindings::Detail);
        });
        stats_.overlay_draws += stats_.draws - before;
    }
    // `layers`: how many to draw, one after the other; 0: all items in the order of the list.
    const auto draw_overlays = [&](const std::vector<DrawItem>& all_items, int layers) {
        if (all_items.empty()) {
            return;
        }
        int bound = -1;
        for (int layer = layers > 0 ? 0 : -1; layer < layers; ++layer) {
            for_runs(all_items, [&](std::span<const DrawItem> items, int set) {
                const bool any = layer < 0 || std::any_of(items.begin(), items.end(), [&](const DrawItem& i) {
                    return overlay_layer(i) == layer;
                });
                if (!any) {
                    return;
                }
                const int wanted = items[0].ground ? kSurfaceSets : set;
                if (wanted != bound) {
                    SDL_GPUGraphicsPipeline* material = dry ? scene_.edge_dry_pipeline[surfaces] : nullptr;
                    if (!material) material = scene_.edge_pipeline[surfaces];
                    if (!material) material = scene_.material_pipeline;
                    SDL_BindGPUGraphicsPipeline(pass, items[0].ground ? material : scene_.overlay_pipeline[set]);
                    push_frame();
                    bind_shadow_maps(pass, shadows);
                    bound = wanted;
                }
                SDL_SetGPUStencilReference(pass, items[0].rank);
                draw_items(pass, cmd, items, true, kOverlayAlphaCutoff, layer);
            });
        }
    };
    const std::uint32_t before_overlays = stats_.draws;
    draw_overlays(ground_overlays_, overlay_layers);
    stats_.overlay_draws += stats_.draws - before_overlays;

    SDL_SetGPUStencilReference(pass, 0xff); // objects stand on all of it
    // Ground paint never writes depth. Every object competes with the actual ground,
    // independent of the paint's authored height, depth bias and the depth pre-pass.
    for (int bucket : {kStaticOpaque, kSkinnedOpaque, kStaticAlpha, kSkinnedAlpha}) {
        draw_surfaces(bucket, buckets_[bucket]);
    }
    const std::uint32_t before_object_overlays = stats_.draws;
    for (auto* items : {&overlay_items_, &glass_items_}) {
        for (DrawItem& i : *items) i.rank = 0xff;
    }
    draw_overlays(overlay_items_, overlay_layers); // Object overlays such as lit windows.
    stats_.overlay_draws += stats_.draws - before_object_overlays;

    if (!glass_items_.empty()) {
        vfu.params[0] = 0; // glass has no decal bias
        draw_overlays(glass_items_, 0);
    }

    // Lit polygons of lamps: they light what lies under them.
    gpu_lights_.record_polygons(cmd, pass);

    // Water last: it is seen through, over everything under it.
    if (!water_items_.empty()) {
        // Water is few, large pieces: all of it takes the full shaders when one piece has maps.
        const bool full = std::any_of(water_items_.begin(), water_items_.end(),
                                      [](const DrawItem& i) { return i.full; });
        SDL_BindGPUGraphicsPipeline(pass, scene_.water_pipeline[full ? kFullSurfaces : surfaces]);
        push_frame();
        bind_shadow_maps(pass, shadows);
        water_.params[0] = static_cast<float>(std::fmod(frame.time, 4096.0));
        water_.params[1] = static_cast<float>(frame.water_quality);
        water_.params[3] = frame.ripples ? 1.f : 0.f;
        if (frame.ripples) water_.ripples = *frame.ripples;
        // With no visible sources the shader only reads the original three vectors.
        SDL_PushGPUFragmentUniformData(cmd, 3, &water_,
                                       frame.ripples ? sizeof(water_) : offsetof(WaterUniforms, ripples));
        const SDL_GPUTextureSamplerBinding maps[2] = {{wave_map_, sampler_},
                                                      {terrain_heights_, clamp_linear_}};
        SDL_BindGPUFragmentSamplers(pass, 4, maps, 2);
        auto* atlas = ray_texture_ < textures_.size() ? textures_[ray_texture_] : nullptr;
        const SDL_GPUTextureSamplerBinding traced{atlas ? atlas : textures_[black_], clamp_linear_};
        SDL_BindGPUFragmentSamplers(pass, 6, &traced, 1);
        const SDL_GPUTextureSamplerBinding mirrored = sky_binding();
        SDL_BindGPUFragmentSamplers(pass, 9, &mirrored, 1);
        const std::uint32_t before = stats_.draws;
        draw_items(pass, cmd, water_items_, true, 0, -1, MapBindings::Water);
        stats_.water_draws = stats_.draws - before;
    }

    // The target highlight last (D-131): blended over what the scene drew of the targets. Its own
    // fragment uniform in slot 0 is the last push of this pass.
    if (targets) {
        const float e = std::max(frame.exposure, 1e-3f);
        const HighlightUniforms hu{{frame.eye.x, frame.eye.y, frame.eye.z, 0},
                                   {targets->colour.x / e, targets->colour.y / e, targets->colour.z / e,
                                    std::clamp(targets->strength, 0.0f, 1.0f)}};
        const std::uint32_t before = stats_.draws;
        for (int k = 0; k < 2; ++k) {
            const auto& opaque = highlight_buckets_[k == 0 ? kStaticOpaque : kSkinnedOpaque];
            const auto& tested = highlight_buckets_[k == 0 ? kStaticAlpha : kSkinnedAlpha];
            if (opaque.empty() && tested.empty()) {
                continue;
            }
            SDL_BindGPUGraphicsPipeline(pass, scene_.highlight_pipelines[k]);
            SDL_PushGPUVertexUniformData(cmd, 0, &vfu, sizeof(vfu));
            SDL_PushGPUFragmentUniformData(cmd, 0, &hu, sizeof(hu));
            if (k == 1) {
                SDL_BindGPUVertexStorageBuffers(pass, 0, &bones_, 1);
            }
            draw_items(pass, cmd, opaque, true, 0, -1, MapBindings::None); // opaque: nothing is cut out
            draw_items(pass, cmd, tested, true, kAlphaCutoff, -1,
                       MapBindings::None); // cut out as the scene does
        }
        stats_.highlight_draws = stats_.draws - before;
    }
    SDL_EndGPURenderPass(pass);
    gpu_lights_.record_glow(cmd, target.hdr, target.dist);
    if (particles) {
        record_particles(cmd, target, frame, *particles);
    }
    stats_.precip_draws = 0;
    stats_.precip_particles = 0;
    if (frame.precipitation && frame.precipitation->active()) {
        const render::PrecipFrame& precip = *frame.precipitation;
        // What the detailed rain reads besides the distance: the lights in the air, and how the ground
        // reflects (written only while the reflection pass is on).
        GpuPrecip::Surroundings around;
        around.lights = &gpu_lights_;
        around.lamps = &gpu_lamps_;
        around.light_grid_shape = lu.cluster_grid[0];
        around.light_grid = lu.cluster_grid[3] != 0;
        around.lamp_strength = lu.lamp_params[0];
        std::copy(lu.lamp_map, lu.lamp_map + 4, around.lamp_map);
        around.reflect = target.reflect;
        around.ground_known = (lu.reflect_flags[0] & 1u) != 0 && lu.ground_flags[0] != 0;
        stats_.precip_draws = gpu_precip_.record(cmd, target.hdr, target.dist, target.width, target.height,
                                                 gpu_matrix(render::operator*(frame.projection, frame.view)),
                                                 frame, precip, around);
        if (stats_.precip_draws > 0) {
            stats_.precip_particles = precip.rain_instances + precip.snow_instances + precip.splash_instances;
            stats_.draws += stats_.precip_draws;
        }
    }
    // Reflections of the lit scene (fire and smoke included), added before the fog and the bloom.
    const bool reflections =
        gpu_ssr_.run(cmd,
                     {target.hdr, target.dist, target.reflect, target.width, target.height,
                      sky_ready_ ? gpu_sky_.map() : nullptr, gpu_sky_.sampler(), lu.hero_count[1]},
                     frame);
    stats_.ssr_bytes = reflections ? gpu_ssr_.memory() : 0;
    fog_this_frame_ = false;
    const bool beams = beacon_beams && lu.cluster_grid[3] != 0;
    if ((frame.fog > 0 && (lu.cluster_grid[3] != 0 || lu.lamp_params[0] > 0)) || beams) {
        if (SDL_GPURenderPass* fog =
                gpu_fog_.begin(cmd, target.dist, target.width, target.height, frame.fog_divide)) {
            constexpr float kScatter = 5e-5f; // per world unit at fog 1
            FogUniforms fu{};
            set3(fu.eye, frame.eye, std::max(frame.fog, 0.0f) * kScatter);
            for (std::size_t c = 0; c < 3; ++c) {
                fu.forward[c] = -frame.view.m[2][c];
                fu.right[c] = frame.view.m[0][c] / frame.projection.m[0][0];
                fu.up[c] = frame.view.m[1][c] / frame.projection.m[1][1];
            }
            fu.forward[3] = static_cast<float>(lu.cluster_grid[3]);
            fu.cluster_grid[0] = gpu_lights_.tiles_x();
            fu.cluster_grid[1] = gpu_lights_.tiles_y();
            fu.cluster_grid[2] = gpu_lights_.tile_size();
            fu.cluster_depth[0] = kClusterNear;
            fu.cluster_depth[1] = kClusterScale;
            fu.screen[0] = static_cast<float>(target.width);
            fu.screen[1] = static_cast<float>(target.height);
            std::copy(lu.lamp_map, lu.lamp_map + 4, fu.lamp_map);
            std::copy(lu.lamp_params, lu.lamp_params + 4, fu.lamp_params);
            fu.right[3] = beams ? kScatter * (0.4f + 5.0f * std::max(frame.fog, 0.0f)) : 0.0f;
            if (frame.fog <= 0) {
                fu.lamp_params[0] = 0;
            }
            gpu_lamps_.bind(fog, 1);
            gpu_lights_.bind_volume(fog);
            gpu_fog_.draw(cmd, fog, fu);
            fog_this_frame_ = true;
        }
    }
    // The lens before the bloom, which then spreads the blurred picture.
    if (auto r = record_lens(cmd, target, frame); !r) {
        return r;
    }
    // Bloom here, not with the tone mapping, so that waiting for the scene's commands times it.
    stats_.light_draws = 0;
    bloom_strength_ = 0;
    if (frame.bloom > 0) {
        // Its reach is measured in pixels: made at the size of the picture this one must look like.
        const float detail = std::clamp(frame.detail_scale, 0.25f, 8.0f);
        const auto seen = [detail](std::uint32_t size) {
            return std::max(static_cast<std::uint32_t>(std::lround(static_cast<float>(size) / detail)), 2u);
        };
        // In the photographic curve (CAMERA_WHITE = 6), sunlit surfaces and warm mod time gradients
        // sit around 1.5..3.9 after exposure; 1.0 (designed for pbr_neutral) would bloom every lit
        // surface. Night emitters (lamps, windows, fire) are boosted by auto-exposure above 4.5, and
        // coronas are drawn directly into the first bloom level.
        const float threshold = frame.photographic && frame.ray_debug == 0 ? 4.5f : 1.0f;
        if (SDL_GPURenderPass* first =
                gpu_bloom_.begin(cmd, lens_picture_ ? lens_picture_ : target.hdr, seen(target.width),
                                 seen(target.height), frame.exposure, frame.bloom_levels, threshold)) {
            Result<void> glow;
            if (!lens_coronas_) {
                glow = gpu_lights_.record_coronas(cmd, first, target.dist, gpu_bloom_.format(), true);
            }
            SDL_EndGPURenderPass(first);
            if (!glow) {
                return glow;
            }
            gpu_bloom_.finish(cmd);
            bloom_strength_ = gpu_bloom_.strength() * frame.bloom;
        }
    }
    return {};
}

SDL_GPUTextureSamplerBinding SdlGpuRenderer::sky_binding() const {
    return sky_ready_ ? SDL_GPUTextureSamplerBinding{gpu_sky_.map(), gpu_sky_.sampler()}
                      : SDL_GPUTextureSamplerBinding{textures_[black_], clamp_linear_};
}

// Sets the ranks of the ground's overlays in the order they lie on each other, and takes those that cover
// out into `ground_covers_`, the topmost first. A cover hides what came before it: it gets a higher rank
// than that. Covers that follow each other share one, since the first drawn keeps the pixel.
void SdlGpuRenderer::order_ground() {
    std::stable_sort(ground_overlays_.begin(), ground_overlays_.end(),
                     [](const DrawItem& a, const DrawItem& b) { return a.layer < b.layer; });
    int rank = 1;
    bool blended = false;
    for (DrawItem& item : ground_overlays_) {
        if (item.solid && blended) {
            rank = std::min(rank + 1, 0xfe);
        }
        blended = !item.solid;
        item.rank = static_cast<std::uint8_t>(rank);
        if (item.solid) {
            ground_covers_.push_back(item);
        }
    }
    std::erase_if(ground_overlays_, [](const DrawItem& i) { return i.solid; });
    std::reverse(ground_covers_.begin(), ground_covers_.end());
}

// Glass blends without writing depth: one item for each pane, the furthest first.
void SdlGpuRenderer::sort_glass(const render::FrameParams& frame, const render::DrawList& list) {
    glass_order_.clear();
    for (const DrawItem& item : glass_items_) {
        const GpuMesh& m = meshes_[item.mesh];
        const std::size_t end = std::min<std::size_t>(std::size_t{item.first_instance} + item.instance_count,
                                                      list.instances.size());
        for (std::size_t i = item.first_instance; i < end; ++i) {
            const auto& r = list.instances[i].rows;
            const auto at = [&](int row) {
                return r[row][0] * m.center.x + r[row][1] * m.center.y + r[row][2] * m.center.z + r[row][3];
            };
            const float dx = at(0) - frame.eye.x, dy = at(1) - frame.eye.y, dz = at(2) - frame.eye.z;
            glass_order_.push_back({dx * dx + dy * dy + dz * dz,
                                    {item.mesh, item.submesh, static_cast<std::uint32_t>(i), 1, item.level}});
        }
    }
    std::sort(glass_order_.begin(), glass_order_.end(), [](const auto& a, const auto& b) {
        if (a.first != b.first) return a.first > b.first;
        if (a.second.first_instance != b.second.first_instance) {
            return a.second.first_instance < b.second.first_instance;
        }
        return a.second.submesh < b.second.submesh;
    });
    glass_items_.clear();
    for (const auto& [distance, item] : glass_order_) {
        glass_items_.push_back(item);
    }
}

void SdlGpuRenderer::draw_depth(SDL_GPURenderPass* pass, const std::vector<DepthItem>& items) {
    if (!instances_) {
        return;
    }
    std::uint32_t bound_block = 0xffffffff;
    for (const DepthItem& item : items) {
        const GpuMesh& m = meshes_[item.mesh];
        if (m.block >= blocks_.size() || !blocks_[m.block].vertices || !blocks_[m.block].indices) {
            continue;
        }
        if (m.block != bound_block) {
            const Block& b = blocks_[m.block];
            const SDL_GPUBufferBinding vbs[2] = {{b.vertices, 0}, {instances_, 0}};
            SDL_BindGPUVertexBuffers(pass, 0, vbs, 2);
            const SDL_GPUBufferBinding ib{b.indices, 0};
            SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
            bound_block = m.block;
        }
        SDL_DrawGPUIndexedPrimitives(pass, item.index_count, item.instance_count, item.first_index,
                                     static_cast<Sint32>(m.first_vertex), item.first_instance);
        ++stats_.draws;
    }
}

int SdlGpuRenderer::overlay_layer(const DrawItem& item) const {
    const GpuMesh& m = meshes_[item.mesh];
    const auto material = m.parts(item.level)[item.submesh].material;
    return material < m.materials.size() ? std::min(m.materials[material].layer, kMaxOverlayLayers) : 0;
}

void SdlGpuRenderer::draw_items(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd,
                                std::span<const DrawItem> items, bool bind_materials, float alpha_cutoff,
                                int only_layer, MapBindings maps) {
    if (!instances_) {
        return;
    }
    std::uint32_t bound_block = 0xffffffff;
    SDL_GPUTexture* bound_texture = nullptr;
    MaterialUniforms bound_material{{-1, -1, -1, -1}, {}, {}};
    SDL_GPUSampler* bound_sampler = nullptr;
    SDL_GPUTexture* bound_surface = nullptr;
    SDL_GPUTexture* bound_response = nullptr;
    for (const DrawItem& item : items) {
        const GpuMesh& m = meshes_[item.mesh];
        if (m.block >= blocks_.size() || !blocks_[m.block].vertices || !blocks_[m.block].indices) {
            continue;
        }
        const auto& sm = m.parts(item.level)[item.submesh];
        const render::Material mat =
            sm.material < m.materials.size() ? m.materials[sm.material] : render::Material{};
        if (only_layer >= 0 && std::min(mat.layer, kMaxOverlayLayers) != only_layer) {
            continue;
        }
        if (m.block != bound_block) {
            const Block& b = blocks_[m.block];
            const SDL_GPUBufferBinding vbs[2] = {{b.vertices, 0}, {instances_, 0}};
            SDL_BindGPUVertexBuffers(pass, 0, vbs, 2);
            const SDL_GPUBufferBinding ib{b.indices, 0};
            SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
            bound_block = m.block;
        }
        if (bind_materials) {
            SDL_GPUTexture* tex = material_texture(mat.texture);
            SDL_GPUSampler* sampler =
                mat.clamp_texture ? (detail_tile_sampler_ ? detail_tile_sampler_ : tile_sampler_)
                                  : (detail_sampler_ ? detail_sampler_ : sampler_);
            if (tex != bound_texture || sampler != bound_sampler) {
                const SDL_GPUTextureSamplerBinding tsb{tex, sampler};
                bound_sampler = sampler;
                SDL_BindGPUFragmentSamplers(pass, 0, &tsb, 1);
                bound_texture = tex;
            }
            const bool matte =
                mat.matte && mat.alpha == render::AlphaMode::Opaque && maps == MapBindings::Mesh;
            MaterialUniforms mu{{mat.color.x, mat.color.y, mat.color.z, mat.color.w},
                                {matte ? kMatteCutoff : alpha_cutoff, mat.unlit ? 1.0f : 0.0f,
                                 mat.reflective ? 1.0f : 0.0f,
                                 mat.shading == render::Shading::Glass || mat.shading == render::Shading::Modulate
                                     ? 1.0f
                                     : 0.0f},
                                {mat.scroll.x, mat.scroll.y, mat.scroll.z, mat.scroll.w}};
            if (mat.maps.pbr && mat.alpha == render::AlphaMode::Test && alpha_cutoff == kAlphaCutoff) {
                mu.params[0] = mat.maps.values.cutoff;
            }
            if (maps != MapBindings::None) {
                // Surface map and response map; where they are bound depends on the shader. A mesh's
                // response map takes the slot of the legacy shine picture, which it replaces.
                const Uint32 surface_slot = maps == MapBindings::Water    ? 7u
                                            : maps == MapBindings::Detail ? 4u
                                                                          : 14u;
                const Uint32 response_slot = maps == MapBindings::Water    ? 8u
                                             : maps == MapBindings::Detail ? 5u
                                                                           : 4u;
                const std::uint32_t response_fallback =
                    maps == MapBindings::Mesh ? reflection_texture_ : black_;
                const auto bind = [&](Uint32 slot, SDL_GPUTexture*& bound, Uint32 id, Uint32 fallback) {
                    const bool present = id < textures_.size() && textures_[id];
                    if (!present) id = fallback;
                    auto* image = id < textures_.size() && textures_[id] ? textures_[id] : textures_[black_];
                    if (image != bound) {
                        const SDL_GPUTextureSamplerBinding data{image, sampler_};
                        SDL_BindGPUFragmentSamplers(pass, slot, &data, 1);
                        bound = image;
                    }
                    return present ? 1.0f : 0.0f;
                };
                mu.map_flags[0] = bind(surface_slot, bound_surface, mat.maps.surface, black_);
                if (mat.maps.reflection_mask) {
                    // This slot holds linear shine data. Keep the surface shader on its unmapped path.
                    mu.params[2] = 2.0f * mu.map_flags[0];
                    mu.map_flags[0] = 0.0f;
                }
                mu.map_flags[1] = bind(response_slot, bound_response, mat.maps.response, response_fallback);
                mu.map_flags[2] = mat.maps.relief;
                mu.map_flags[3] = mat.maps.clamp_uv ? 1.0f : 0.0f;
                if (mat.maps.pbr) {
                    const render::SurfaceValues& v = mat.maps.values;
                    mu.map_values[0] = v.roughness_min;
                    mu.map_values[1] = v.roughness_max;
                    mu.map_values[2] = v.metallic;
                    mu.map_values[3] = v.occlusion;
                    mu.map_shape[0] = v.normal_strength;
                    mu.map_shape[1] = v.height_level;
                    mu.map_shape[2] = v.depth;
                    mu.map_shape[3] = v.f0;
                    mu.map_glow[0] = v.emission.x;
                    mu.map_glow[1] = v.emission.y;
                    mu.map_glow[2] = v.emission.z;
                    mu.map_glow[3] = v.emissive_layout ? 2.0f : 1.0f;
                    mu.map_coat[0] = v.coat;
                    mu.map_coat[1] = v.coat_roughness;
                    mu.map_coat[2] = v.flakes;
                    mu.map_coat[3] = v.translucency;
                    mu.map_look[0] = v.absorbs;
                    mu.map_look[1] = static_cast<float>(v.break_up);
                    mu.map_look[2] = v.edge_blend;
                    mu.map_look[3] = mat.maps.ground ? 1.0f : 0.0f;
                }
                const auto uv = mat.maps.uv;
                mu.map_uv[0] = uv.x;
                mu.map_uv[1] = uv.y;
                mu.map_uv[2] = uv.z;
                mu.map_uv[3] = uv.w;
            }
            if (detail_debug.tint && mat.shading == render::Shading::Surface &&
                mat.alpha != render::AlphaMode::Blend) {
                // From green (full) over amber to magenta (the tiniest). Keep material alpha for cutouts.
                const float t = static_cast<float>(item.level) / static_cast<float>(render::kMeshLods);
                mu.color[0] = item.level == 0 ? 0.1f : 1.0f;
                mu.color[1] = 1.0f - 0.9f * t;
                mu.color[2] = item.level == 0 ? 0.1f : t * t;
                mu.params[1] = 1;
            }
            if (!(mu == bound_material)) {
                SDL_PushGPUFragmentUniformData(cmd, 1, &mu, sizeof(mu));
                bound_material = mu;
            }
        }
        SDL_DrawGPUIndexedPrimitives(pass, sm.index_count, item.instance_count,
                                     m.first_index + sm.first_index, static_cast<Sint32>(m.first_vertex),
                                     item.first_instance);
        ++stats_.draws;
    }
}

} // namespace oe::drivers::sdl_gpu
