#include "gpu_fog.hpp"

#include "gpu_common.hpp"

#include <algorithm>
#include <string>

namespace oe::drivers {

Result<void> GpuFog::create(SDL_GPUDevice* device, SDL_GPUSampler* nearest) {
    device_ = device;
    nearest_ = nearest;
    SDL_GPUShader* vs = make_shader(device_, shaders::kFullscreenVert, SDL_GPU_SHADERSTAGE_VERTEX);
    SDL_GPUShader* fs = make_shader(device_, shaders::kFogLightFrag, SDL_GPU_SHADERSTAGE_FRAGMENT);
    if (vs && fs) {
        SDL_GPUColorTargetDescription color{};
        color.format = kFormat;
        SDL_GPUGraphicsPipelineCreateInfo pi{};
        pi.vertex_shader = vs;
        pi.fragment_shader = fs;
        pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        pi.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
        pi.target_info.color_target_descriptions = &color;
        pi.target_info.num_color_targets = 1;
        pipeline_ = SDL_CreateGPUGraphicsPipeline(device_, &pi);
    }
    for (auto* shader : {vs, fs}) {
        if (shader) {
            SDL_ReleaseGPUShader(device_, shader);
        }
    }
    if (!pipeline_) {
        return make_error(std::string("creating the fog pipeline: ") + SDL_GetError());
    }
    return {};
}

void GpuFog::release() {
    if (!device_) {
        return;
    }
    if (texture_) {
        SDL_ReleaseGPUTexture(device_, texture_);
        texture_ = nullptr;
    }
    if (pipeline_) {
        SDL_ReleaseGPUGraphicsPipeline(device_, pipeline_);
        pipeline_ = nullptr;
    }
    width_ = height_ = 0;
}

SDL_GPURenderPass* GpuFog::begin(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* distance, std::uint32_t width,
                                 std::uint32_t height, std::uint32_t divide) {
    divide = std::clamp(divide, 2u, 32u);
    const std::uint32_t w = std::max(width / divide, 1u), h = std::max(height / divide, 1u);
    if (!texture_ || w != width_ || h != height_) {
        if (texture_) {
            SDL_ReleaseGPUTexture(device_, texture_);
        }
        SDL_GPUTextureCreateInfo ci{};
        ci.type = SDL_GPU_TEXTURETYPE_2D;
        ci.format = kFormat;
        ci.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
        ci.width = w;
        ci.height = h;
        ci.layer_count_or_depth = 1;
        ci.num_levels = 1;
        texture_ = SDL_CreateGPUTexture(device_, &ci);
        width_ = texture_ ? w : 0;
        height_ = texture_ ? h : 0;
    }
    if (!texture_ || !pipeline_) {
        return nullptr;
    }
    SDL_GPUColorTargetInfo color{};
    color.texture = texture_;
    color.load_op = SDL_GPU_LOADOP_DONT_CARE;
    color.store_op = SDL_GPU_STOREOP_STORE;
    color.cycle = true;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color, 1, nullptr);
    if (!pass) {
        return nullptr;
    }
    const SDL_GPUViewport vp{0, 0, static_cast<float>(width_), static_cast<float>(height_), 0, 1};
    SDL_SetGPUViewport(pass, &vp);
    SDL_BindGPUGraphicsPipeline(pass, pipeline_);
    const SDL_GPUTextureSamplerBinding binding{distance, nearest_};
    SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
    return pass;
}

void GpuFog::draw(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass, const FogUniforms& uniforms) {
    SDL_PushGPUFragmentUniformData(cmd, 0, &uniforms, sizeof(uniforms));
    SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    SDL_EndGPURenderPass(pass);
}

} // namespace oe::drivers
