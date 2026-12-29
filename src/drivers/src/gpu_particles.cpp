#include "sdl_gpu_renderer.hpp"

namespace oe::drivers::sdl_gpu {

// --- Particles (render::FireEffects) ----------------------------------------------

Result<void> SdlGpuRenderer::create_particle_resources() {
    // The texture array: generated once, mipmapped on the GPU.
    const auto layers = render::build_particle_textures(kParticleTextureSize);
    SDL_GPUTextureCreateInfo ci{};
    ci.type = SDL_GPU_TEXTURETYPE_2D_ARRAY;
    ci.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM; // shapes and coverage, not colours
    ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    ci.width = ci.height = kParticleTextureSize;
    ci.layer_count_or_depth = render::kParticleTextureLayers;
    ci.num_levels = static_cast<Uint32>(std::bit_width(kParticleTextureSize));
    particle_textures_ = SDL_CreateGPUTexture(device_, &ci);
    const std::uint32_t layer_bytes = kParticleTextureSize * kParticleTextureSize * 4;
    SDL_GPUTransferBufferCreateInfo ti{};
    ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    ti.size = layer_bytes * render::kParticleTextureLayers;
    SDL_GPUTransferBuffer* tb = particle_textures_ ? SDL_CreateGPUTransferBuffer(device_, &ti) : nullptr;
    if (!tb) {
        return make_error(sdl_error("creating the particle textures"));
    }
    if (auto* p = static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(device_, tb, false))) {
        for (std::uint32_t l = 0; l < layers.size(); ++l) {
            std::memcpy(p + std::size_t{l} * layer_bytes, layers[l].rgba.data(), layer_bytes);
        }
        SDL_UnmapGPUTransferBuffer(device_, tb);
    }
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device_);
    if (!cmd) {
        SDL_ReleaseGPUTransferBuffer(device_, tb);
        return make_error(sdl_error("SDL_AcquireGPUCommandBuffer"));
    }
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    for (std::uint32_t l = 0; l < render::kParticleTextureLayers; ++l) {
        SDL_GPUTextureTransferInfo src{};
        src.transfer_buffer = tb;
        src.offset = l * layer_bytes;
        SDL_GPUTextureRegion dst{};
        dst.texture = particle_textures_;
        dst.layer = l;
        dst.w = dst.h = kParticleTextureSize;
        dst.d = 1;
        SDL_UploadToGPUTexture(copy, &src, &dst, false);
    }
    SDL_EndGPUCopyPass(copy);
    SDL_GenerateMipmapsForGPUTexture(cmd, particle_textures_);
    SDL_SubmitGPUCommandBuffer(cmd);
    SDL_ReleaseGPUTransferBuffer(device_, tb);

    // The pipeline: no vertex buffers, no depth buffer, premultiplied colour and
    // added haze offsets.
    SDL_GPUShader* vs = make_shader(shaders::kParticlesVert, SDL_GPU_SHADERSTAGE_VERTEX);
    SDL_GPUShader* fs = make_shader(shaders::kParticlesFrag, SDL_GPU_SHADERSTAGE_FRAGMENT);
    if (!vs || !fs) {
        const std::string error = sdl_error("SDL_CreateGPUShader (particles)");
        for (auto* sh : {vs, fs}) {
            if (sh) {
                SDL_ReleaseGPUShader(device_, sh);
            }
        }
        return make_error(error);
    }
    SDL_GPUColorTargetDescription targets[2]{};
    targets[0].format = hdr_format_;
    targets[0].blend_state.enable_blend = true;
    targets[0].blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    targets[0].blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    targets[0].blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
    targets[0].blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
    targets[0].blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    targets[0].blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    targets[1].format = kHazeFormat;
    targets[1].blend_state.enable_blend = true;
    targets[1].blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    targets[1].blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    targets[1].blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
    targets[1].blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    targets[1].blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    targets[1].blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    SDL_GPUGraphicsPipelineCreateInfo pi{};
    pi.vertex_shader = vs;
    pi.fragment_shader = fs;
    pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pi.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
    pi.target_info.color_target_descriptions = targets;
    pi.target_info.num_color_targets = 2;
    particle_pipeline_ = create_graphics_pipeline(device_, &pi);
    SDL_ReleaseGPUShader(device_, vs);
    SDL_ReleaseGPUShader(device_, fs);
    if (!particle_pipeline_) {
        return make_error(sdl_error("SDL_CreateGPUGraphicsPipeline (particles)"));
    }
    return {};
}

Result<void> SdlGpuRenderer::upload_particles(SDL_GPUCommandBuffer* cmd,
                                              const render::ParticleFrame& particles) {
    const auto emitter_bytes =
        static_cast<std::uint32_t>(particles.emitters.size() * sizeof(render::ParticleEmitterGpu));
    const auto block_bytes = static_cast<std::uint32_t>(particles.blocks.size() * sizeof(std::uint32_t));
    if (emitter_bytes == 0 || block_bytes == 0) {
        return {};
    }
    const auto& library = particles.library;
    const auto profile_bytes = library && library != particle_library_.lock()
        ? static_cast<std::uint32_t>(library->profiles.size() * sizeof(render::ParticleProfile)) : 0u;
    if (!ensure_buffer(particle_profiles_, particle_profile_capacity_,
                       std::max<std::uint32_t>(profile_bytes, sizeof(render::ParticleProfile)),
                       SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ) ||
        !ensure_buffer(particle_emitters_, particle_emitter_capacity_, emitter_bytes,
                       SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ) ||
        !ensure_buffer(particle_blocks_, particle_block_capacity_, block_bytes,
                       SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ) ||
        !ensure_transfer(particle_transfer_, particle_transfer_capacity_, emitter_bytes + block_bytes + profile_bytes)) {
        return make_error(sdl_error("creating the particle buffers"));
    }
    auto* p = static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(device_, particle_transfer_, true));
    if (!p) {
        return make_error(sdl_error("SDL_MapGPUTransferBuffer"));
    }
    std::memcpy(p, particles.emitters.data(), emitter_bytes);
    std::memcpy(p + emitter_bytes, particles.blocks.data(), block_bytes);
    if (profile_bytes) {
        std::memcpy(p + emitter_bytes + block_bytes, library->profiles.data(), profile_bytes);
    }
    SDL_UnmapGPUTransferBuffer(device_, particle_transfer_);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTransferBufferLocation src{particle_transfer_, 0};
    SDL_GPUBufferRegion dst{particle_emitters_, 0, emitter_bytes};
    SDL_UploadToGPUBuffer(copy, &src, &dst, true);
    src.offset = emitter_bytes;
    dst = {particle_blocks_, 0, block_bytes};
    SDL_UploadToGPUBuffer(copy, &src, &dst, true);
    if (profile_bytes) {
        src.offset += block_bytes;
        dst = {particle_profiles_, 0, profile_bytes};
        SDL_UploadToGPUBuffer(copy, &src, &dst, true);
        particle_library_ = library;
    }
    SDL_EndGPUCopyPass(copy);
    return {};
}

void SdlGpuRenderer::record_particles(SDL_GPUCommandBuffer* cmd, const Target& target,
                                      const render::FrameParams& frame,
                                      const render::ParticleFrame& particles) {
    SDL_GPUColorTargetInfo colors[2]{};
    colors[0].texture = target.hdr;
    colors[0].load_op = SDL_GPU_LOADOP_LOAD;
    colors[0].store_op = SDL_GPU_STOREOP_STORE;
    colors[1].texture = target.haze;
    colors[1].clear_color = {0, 0, 0, 0};
    colors[1].load_op = SDL_GPU_LOADOP_CLEAR;
    colors[1].store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, colors, 2, nullptr);
    if (!pass) {
        return;
    }
    SDL_GPUViewport vp{0, 0, static_cast<float>(target.width), static_cast<float>(target.height), 0, 1};
    SDL_SetGPUViewport(pass, &vp);
    SDL_BindGPUGraphicsPipeline(pass, particle_pipeline_);
    ParticleCameraUniforms cu{};
    cu.view_projection = gpu_matrix(render::operator*(frame.projection, frame.view));
    set3(cu.eye, frame.eye, particles.time);
    // The camera's axes in world space: the rows of the view matrix.
    set3(cu.right, {frame.view.m[0][0], frame.view.m[0][1], frame.view.m[0][2]});
    set3(cu.up, {frame.view.m[1][0], frame.view.m[1][1], frame.view.m[1][2]});
    set3(cu.sun_dir, particles.sun_direction);
    set3(cu.sun_color, particles.sun_color);
    set3(cu.ambient, particles.ambient);
    SDL_PushGPUVertexUniformData(cmd, 0, &cu, sizeof(cu));
    ParticleScreenUniforms su{};
    su.screen[0] = 1.0f / static_cast<float>(target.width);
    su.screen[1] = 1.0f / static_cast<float>(target.height);
    // Haze offsets in pixels, scaled with the frame's height (1080p reference).
    su.screen[2] = kHazePixels * static_cast<float>(target.height) / 1080.0f;
    set3(su.eye, frame.eye);
    SDL_PushGPUFragmentUniformData(cmd, 0, &su, sizeof(su));
    SDL_GPUBuffer* storage[3] = {particle_emitters_, particle_blocks_, particle_profiles_};
    SDL_BindGPUVertexStorageBuffers(pass, 0, storage, 3);
    const auto atlas = particles.library ? particles.library->atlas : black_;
    const auto sprites = atlas < textures_.size() && textures_[atlas] ? textures_[atlas] : textures_[black_];
    const SDL_GPUTextureSamplerBinding maps[3] = {
        {particle_textures_, sampler_}, {target.dist, frame_sampler_}, {sprites, sampler_}};
    SDL_BindGPUFragmentSamplers(pass, 0, maps, 3);
    SDL_DrawGPUPrimitives(pass, 6, particles.particles, 0, 0);
    stats_.particle_draws = 1;
    stats_.particles = particles.particles;
    ++stats_.draws;
    SDL_EndGPURenderPass(pass);
    haze_this_frame_ = particles.haze;
}

} // namespace oe::drivers::sdl_gpu
