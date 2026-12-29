#include "sdl_gpu_renderer.hpp"

namespace oe::drivers::sdl_gpu {

void SdlGpuRenderer::bind_shadow_maps(SDL_GPURenderPass* pass, const render::ShadowFrame* shadows) {
    if (shadows) {
        const SDL_GPUTextureSamplerBinding maps[3] = {{shadow_.cache[shadows->current_set & 1], shadow_wrap_},
                                                      {shadow_.cache[shadows->old_set & 1], shadow_wrap_},
                                                      {shadow_.dynamic, shadow_clamp_}};
        SDL_BindGPUFragmentSamplers(pass, 1, maps, 3);
    } else {
        const SDL_GPUTextureSamplerBinding maps[3] = {
            {shadow_dummy_, shadow_clamp_}, {shadow_dummy_, shadow_clamp_}, {shadow_dummy_, shadow_clamp_}};
        SDL_BindGPUFragmentSamplers(pass, 1, maps, 3);
    }
    gpu_lamps_.bind(pass, 5);
    const SDL_GPUTextureSamplerBinding atlases[2] = {{hero_atlas_, shadow_clamp_},
                                                     {vehicle_atlas_, shadow_clamp_}};
    SDL_BindGPUFragmentSamplers(pass, 6, atlases, 2);
    if (ground_grid_.texture && water_mask_.texture && weather_maps_) {
        const SDL_GPUTextureSamplerBinding ground[5] = {{ground_grid_.texture, clamp_linear_},
                                                        {slush_any_ ? slush_ : textures_[black_], clamp_linear_},
                                                        {water_mask_.texture, clamp_linear_},
                                                        {weather_maps_, weather_wrap_},
                                                        sky_binding()};
        SDL_BindGPUFragmentSamplers(pass, 8, ground, 5);
    }
    // Burn damage; the material's surface map (slot 14) is bound per draw.
    const auto burn = burn_texture_ < textures_.size() && textures_[burn_texture_] ? textures_[burn_texture_]
                                                                                  : textures_[black_];
    const SDL_GPUTextureSamplerBinding damage{burn, sampler_};
    SDL_BindGPUFragmentSamplers(pass, 13, &damage, 1);
    auto* rays = ray_texture_ < textures_.size() ? textures_[ray_texture_] : nullptr;
    const SDL_GPUTextureSamplerBinding traced{rays ? rays : textures_[black_], clamp_linear_};
    SDL_BindGPUFragmentSamplers(pass, 15, &traced, 1);
    gpu_lights_.bind_clusters(pass);
    // The shader needs a buffer bound even while there is no occlusion grid to read.
    SDL_BindGPUFragmentStorageBuffers(pass, 3, ray_side_ ? &ray_buffer_ : &ray_dummy_, 1);
}

// --- Shadows ---------------------------------------------------------------------

void SdlGpuRenderer::release_shadow_textures() {
    for (auto* t : {shadow_.cache[0], shadow_.cache[1], shadow_.dynamic}) {
        if (t) {
            SDL_ReleaseGPUTexture(device_, t);
        }
    }
    shadow_ = {};
}

void SdlGpuRenderer::clear_depth_layers(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* texture,
                                        std::uint32_t layers) {
    for (std::uint32_t l = 0; l < layers; ++l) {
        SDL_GPUDepthStencilTargetInfo d{};
        d.texture = texture;
        d.layer = static_cast<Uint8>(l);
        d.clear_depth = 1;
        d.load_op = SDL_GPU_LOADOP_CLEAR;
        d.store_op = SDL_GPU_STOREOP_STORE;
        d.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
        d.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        if (SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, nullptr, 0, &d)) {
            SDL_EndGPURenderPass(pass);
        }
    }
}

Result<void> SdlGpuRenderer::ensure_shadow_textures(SDL_GPUCommandBuffer* cmd, std::uint32_t resolution,
                                                    std::uint32_t dynamic_resolution, std::uint32_t levels) {
    if (shadow_.cache[0] && shadow_.resolution == resolution &&
        shadow_.dynamic_resolution == dynamic_resolution && shadow_.levels == levels) {
        return {};
    }
    release_shadow_textures();
    if (resolution == 0 || levels == 0 || levels > 255) {
        return make_error("invalid shadow map size");
    }
    SDL_GPUTextureCreateInfo ci{};
    ci.type = SDL_GPU_TEXTURETYPE_2D_ARRAY;
    ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
    ci.width = ci.height = resolution;
    ci.layer_count_or_depth = levels;
    ci.num_levels = 1;
    ci.format = shadow_cache_format_;
    shadow_.cache[0] = SDL_CreateGPUTexture(device_, &ci);
    shadow_.cache[1] = SDL_CreateGPUTexture(device_, &ci);
    ci.format = kShadowDynamicFormat;
    ci.width = ci.height = dynamic_resolution; // the moving casters' layer is cheaper at a lower size
    shadow_.dynamic = SDL_CreateGPUTexture(device_, &ci);
    if (!shadow_.cache[0] || !shadow_.cache[1] || !shadow_.dynamic) {
        const std::string error = sdl_error("creating the shadow maps");
        release_shadow_textures();
        return make_error(error);
    }
    // Defined contents: the cache tiles that are not rendered yet are not read
    // (the shader checks), but filters near their edges may touch them.
    for (auto* t : {shadow_.cache[0], shadow_.cache[1], shadow_.dynamic}) {
        clear_depth_layers(cmd, t, levels);
    }
    shadow_.resolution = resolution;
    shadow_.dynamic_resolution = dynamic_resolution;
    shadow_.levels = levels;
    return {};
}

void SdlGpuRenderer::draw_casters(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd,
                                  const render::DrawList& list, std::uint32_t base,
                                  const Mat4& view_projection, ShadowFormat format, bool alpha_test) {
    const auto caster_level = [&](const GpuMesh& m) {
        return detail_debug.shadow_lod && format == kShadowDynamic && m.diameter > 0 ? m.level : 0u;
    };
    for (auto& b : caster_buckets_) {
        b.clear();
    }
    for (const auto& range : list.ranges) {
        if (range.mesh >= meshes_.size() || range.count == 0) {
            continue;
        }
        const GpuMesh& m = meshes_[range.mesh];
        const int skin = m.skinned ? 1 : 0;
        const unsigned level = caster_level(m);
        const auto& parts = m.parts(level);
        if (m.shadow_whole || (!alpha_test && !m.has_glass && m.shadow_contiguous && level == 0)) {
            caster_buckets_[kStaticOpaque + skin].push_back(
                {range.mesh, kWholeMesh, base + range.first, range.count});
            stats_.shadow_triangles += std::uint64_t{m.shadow_lod[level].index_count / 3} * range.count;
            continue;
        }
        for (std::uint32_t s = 0; s < m.submeshes.size(); ++s) {
            const auto& sm = parts[s];
            if (sm.material < m.materials.size() && m.materials[sm.material].shading == render::Shading::Glass) {
                continue;
            }
            const bool alpha = alpha_test && sm.material < m.materials.size() &&
                               m.materials[sm.material].alpha == render::AlphaMode::Test;
            caster_buckets_[(alpha ? kStaticAlpha : kStaticOpaque) + skin].push_back(
                {range.mesh, s, base + range.first, range.count});
            stats_.shadow_triangles += std::uint64_t{sm.index_count / 3} * range.count;
        }
    }
    for (int bucket : {kStaticOpaque, kSkinnedOpaque, kStaticAlpha, kSkinnedAlpha}) {
        const auto& items = caster_buckets_[bucket];
        if (items.empty()) {
            continue;
        }
        const bool alpha = bucket == kStaticAlpha || bucket == kSkinnedAlpha;
        SDL_BindGPUGraphicsPipeline(pass, shadow_pipelines_[format][bucket]);
        SDL_PushGPUVertexUniformData(cmd, 0, &view_projection, sizeof(view_projection));
        if (bucket == kSkinnedOpaque || bucket == kSkinnedAlpha) {
            SDL_BindGPUVertexStorageBuffers(pass, 0, &bones_, 1);
        }
        std::uint32_t bound_block = 0xffffffff;
        SDL_GPUTexture* bound_texture = nullptr;
        MaterialUniforms bound_material{{-1, -1, -1, -1}, {}, {}};
        for (const DrawItem& item : items) {
            const GpuMesh& m = meshes_[item.mesh];
            if (m.block != bound_block) {
                const Block& b = blocks_[m.block];
                const SDL_GPUBufferBinding vbs[2] = {{b.vertices, 0}, {instances_, 0}};
                SDL_BindGPUVertexBuffers(pass, 0, vbs, 2);
                const SDL_GPUBufferBinding ib{b.indices, 0};
                SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
                bound_block = m.block;
            }
            const unsigned level = caster_level(m);
            const auto& whole = m.shadow_lod[level];
            std::uint32_t first = m.first_index + whole.first_index, count = whole.index_count;
            if (item.submesh != kWholeMesh) {
                const auto& sm = m.parts(level)[item.submesh];
                first = m.first_index + sm.first_index;
                count = sm.index_count;
                if (alpha) {
                    const render::Material mat =
                        sm.material < m.materials.size() ? m.materials[sm.material] : render::Material{};
                    SDL_GPUTexture* tex = material_texture(mat.texture);
                    if (tex != bound_texture) {
                        const SDL_GPUTextureSamplerBinding tsb{tex, sampler_};
                        SDL_BindGPUFragmentSamplers(pass, 0, &tsb, 1);
                        bound_texture = tex;
                    }
                    const MaterialUniforms mu{
                        {mat.color.x, mat.color.y, mat.color.z, mat.color.w}, {kAlphaCutoff, 0, 0, 0}, {}};
                    if (!(mu == bound_material)) {
                        SDL_PushGPUFragmentUniformData(cmd, 0, &mu, sizeof(mu));
                        bound_material = mu;
                    }
                }
            }
            SDL_DrawGPUIndexedPrimitives(pass, count, item.instance_count, first,
                                         static_cast<Sint32>(m.first_vertex), item.first_instance);
            ++stats_.shadow_draws;
        }
    }
}

// The static scene seen from above, into the lamp map's heights, with the shadow casters'
// pipelines. Each rectangle is drawn once into a cleared texture (GpuLamps).
void SdlGpuRenderer::record_lamp_heights(SDL_GPUCommandBuffer* cmd) {
    const render::LampFrame* lamps = gpu_lamps_.frame();
    if (!lamps || lamps->render_count == 0) {
        return;
    }
    SDL_GPUDepthStencilTargetInfo d{};
    d.texture = gpu_lamps_.height();
    d.clear_depth = 1;
    d.load_op = SDL_GPU_LOADOP_LOAD;
    d.store_op = SDL_GPU_STOREOP_STORE;
    d.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    d.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, nullptr, 0, &d);
    if (!pass) {
        return;
    }
    for (std::size_t k = 0; k < lamps->render_count; ++k) {
        const render::ShadowRender& r = lamps->renders[k];
        const SDL_Rect scissor{static_cast<int>(r.x), static_cast<int>(r.y), static_cast<int>(r.width),
                               static_cast<int>(r.height)};
        SDL_SetGPUScissor(pass, &scissor);
        const SDL_GPUViewport viewport{static_cast<float>(r.x),
                                       static_cast<float>(r.y),
                                       static_cast<float>(r.width),
                                       static_cast<float>(r.height),
                                       0,
                                       1};
        SDL_SetGPUViewport(pass, &viewport);
        draw_casters(pass, cmd, r.list, shadow_bases_[lamp_base_ + k], gpu_matrix(r.view_projection),
                     kShadowDynamic);
    }
    SDL_EndGPURenderPass(pass);
}

// The hero lights' shadow maps, all of them again every frame: what moves changes them.
void SdlGpuRenderer::record_hero_shadows(SDL_GPUCommandBuffer* cmd, const render::HeroFrame& heroes) {
    SDL_GPUDepthStencilTargetInfo d{};
    d.texture = hero_atlas_;
    d.clear_depth = 1;
    d.load_op = SDL_GPU_LOADOP_CLEAR;
    d.store_op = SDL_GPU_STOREOP_STORE;
    d.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    d.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
    d.cycle = true;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, nullptr, 0, &d);
    if (!pass) {
        return;
    }
    for (std::uint32_t k = 0; k < heroes.count; ++k) {
        const render::ShadowRender& r = heroes.renders[k];
        const SDL_GPUViewport viewport{static_cast<float>(r.x),
                                       static_cast<float>(r.y),
                                       static_cast<float>(r.width),
                                       static_cast<float>(r.height),
                                       0,
                                       1};
        SDL_SetGPUViewport(pass, &viewport);
        const SDL_Rect scissor{static_cast<int>(r.x), static_cast<int>(r.y), static_cast<int>(r.width),
                               static_cast<int>(r.height)};
        SDL_SetGPUScissor(pass, &scissor);
        draw_casters(pass, cmd, r.list, shadow_bases_[hero_base_ + k], gpu_matrix(r.view_projection),
                     kShadowDynamic);
    }
    SDL_EndGPURenderPass(pass);
}

// The faces of the vehicles' shadow maps that changed; the others stay as they are.
void SdlGpuRenderer::record_vehicle_shadows(SDL_GPUCommandBuffer* cmd,
                                            const render::EmergencyShadowFrame& shadows) {
    SDL_GPUDepthStencilTargetInfo d{};
    d.texture = vehicle_atlas_;
    d.load_op = SDL_GPU_LOADOP_LOAD;
    d.store_op = SDL_GPU_STOREOP_STORE;
    d.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    d.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, nullptr, 0, &d);
    if (!pass) {
        return;
    }
    ++stats_.shadow_passes;
    for (std::uint32_t k = 0; k < shadows.count; ++k) {
        const render::ShadowRender& r = shadows.renders[k];
        const SDL_Rect scissor{static_cast<int>(r.x), static_cast<int>(r.y), static_cast<int>(r.width),
                               static_cast<int>(r.height)};
        SDL_SetGPUScissor(pass, &scissor);
        SDL_GPUViewport viewport{static_cast<float>(r.x),
                                 static_cast<float>(r.y),
                                 static_cast<float>(r.width),
                                 static_cast<float>(r.height),
                                 1,
                                 1};
        SDL_SetGPUViewport(pass, &viewport); // depth 1 everywhere in the face
        SDL_BindGPUGraphicsPipeline(pass, shadow_clear_);
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
        viewport.min_depth = 0;
        SDL_SetGPUViewport(pass, &viewport);
        draw_casters(pass, cmd, r.list, shadow_bases_[vehicle_base_ + k], gpu_matrix(r.view_projection),
                     kShadowCache);
    }
    SDL_EndGPURenderPass(pass);
}

void SdlGpuRenderer::record_shadows(SDL_GPUCommandBuffer* cmd, const render::ShadowFrame& shadows) {
    bool first_dynamic = true;
    std::size_t i = 0;
    while (i < shadows.render_count) {
        const render::ShadowRender& head = shadows.renders[i];
        const bool cache = head.target == render::ShadowRender::Target::Cache;
        // Consecutive renders into the same layer share a pass.
        std::size_t end = i + 1;
        while (end < shadows.render_count && shadows.renders[end].target == head.target &&
               shadows.renders[end].set == head.set && shadows.renders[end].level == head.level) {
            ++end;
        }
        SDL_GPUDepthStencilTargetInfo d{};
        d.texture = cache ? shadow_.cache[head.set & 1] : shadow_.dynamic;
        d.layer = static_cast<Uint8>(head.level);
        d.clear_depth = 1;
        d.load_op = cache ? SDL_GPU_LOADOP_LOAD : SDL_GPU_LOADOP_CLEAR;
        d.store_op = SDL_GPU_STOREOP_STORE;
        d.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
        d.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        // The dynamic layer is redrawn every frame: a fresh texture if the GPU still reads the last one.
        // Not when some level is shown unchanged from an earlier frame (dynamic_interval): a fresh texture
        // would have lost it.
        d.cycle = !cache && first_dynamic && !shadows.dynamic_retained;
        first_dynamic = first_dynamic && cache;
        SDL_GPURenderPass* pass =
            head.level < shadow_.levels ? SDL_BeginGPURenderPass(cmd, nullptr, 0, &d) : nullptr;
        if (!pass) {
            i = end;
            continue;
        }
        ++stats_.shadow_passes;
        for (std::size_t k = i; k < end; ++k) {
            const render::ShadowRender& r = shadows.renders[k];
            const SDL_Rect scissor{static_cast<int>(r.x), static_cast<int>(r.y), static_cast<int>(r.width),
                                   static_cast<int>(r.height)};
            SDL_SetGPUScissor(pass, &scissor);
            if (cache) {
                // Depth 1 everywhere in the rectangle: the viewport maps every depth to 1.
                const SDL_GPUViewport far{static_cast<float>(r.x),
                                          static_cast<float>(r.y),
                                          static_cast<float>(r.width),
                                          static_cast<float>(r.height),
                                          1,
                                          1};
                SDL_SetGPUViewport(pass, &far);
                SDL_BindGPUGraphicsPipeline(pass, shadow_clear_);
                SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
            }
            const SDL_GPUViewport vp{static_cast<float>(r.x),
                                     static_cast<float>(r.y),
                                     static_cast<float>(r.width),
                                     static_cast<float>(r.height),
                                     0,
                                     1};
            SDL_SetGPUViewport(pass, &vp);
            draw_casters(pass, cmd, r.list, shadow_bases_[k], gpu_matrix(r.view_projection),
                         cache ? kShadowCache : kShadowDynamic, cache || shadows.dynamic_alpha_test);
        }
        SDL_EndGPURenderPass(pass);
        i = end;
    }
}

} // namespace oe::drivers::sdl_gpu
