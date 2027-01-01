#include "gpu_upscale.hpp"

#include "gpu_common.hpp"

#include <string>

namespace oe::drivers {

Result<void> GpuUpscale::create(SDL_GPUDevice* device, SDL_GPUSampler* linear) {
    device_ = device;
    linear_ = linear;
    vertex_ = make_shader(device_, shaders::kFullscreenVert, SDL_GPU_SHADERSTAGE_VERTEX);
    fragment_ = make_shader(device_, shaders::kUpscaleFrag, SDL_GPU_SHADERSTAGE_FRAGMENT);
    if (!vertex_ || !fragment_) {
        return make_error(std::string("creating the upscaler: ") + SDL_GetError());
    }
    return {};
}

void GpuUpscale::release() {
    if (!device_) {
        return;
    }
    if (color_) {
        SDL_ReleaseGPUTexture(device_, color_);
    }
    for (const auto& [format, pipeline] : pipelines_) {
        SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
    }
    for (auto* shader : {vertex_, fragment_}) {
        if (shader) {
            SDL_ReleaseGPUShader(device_, shader);
        }
    }
    *this = {};
}

SDL_GPUTexture* GpuUpscale::color(std::uint32_t width, std::uint32_t height) {
    if (!fragment_) {
        return nullptr;
    }
    if (color_ && width_ == width && height_ == height) {
        return color_;
    }
    if (color_) {
        SDL_ReleaseGPUTexture(device_, color_);
    }
    SDL_GPUTextureCreateInfo ci{};
    ci.type = SDL_GPU_TEXTURETYPE_2D;
    ci.format = color_format();
    ci.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ci.width = width;
    ci.height = height;
    ci.layer_count_or_depth = 1;
    ci.num_levels = 1;
    color_ = SDL_CreateGPUTexture(device_, &ci);
    width_ = color_ ? width : 0;
    height_ = color_ ? height : 0;
    return color_;
}

SDL_GPUGraphicsPipeline* GpuUpscale::pipeline(SDL_GPUTextureFormat format) {
    for (const auto& [f, p] : pipelines_) {
        if (f == format) {
            return p;
        }
    }
    SDL_GPUColorTargetDescription color{};
    color.format = format;
    SDL_GPUGraphicsPipelineCreateInfo pi{};
    pi.vertex_shader = vertex_;
    pi.fragment_shader = fragment_;
    pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pi.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
    pi.target_info.color_target_descriptions = &color;
    pi.target_info.num_color_targets = 1;
    SDL_GPUGraphicsPipeline* p = create_graphics_pipeline(device_, &pi);
    if (p) {
        pipelines_.emplace_back(format, p);
    }
    return p;
}

SDL_GPURenderPass* GpuUpscale::finish(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* output,
                                      SDL_GPUTextureFormat format, std::uint32_t width,
                                      std::uint32_t height, const render::FrameParams::Part& part) {
    SDL_GPUGraphicsPipeline* p = pipeline(format);
    if (!p || !color_) {
        return nullptr;
    }
    SDL_GPUColorTargetInfo target{};
    target.texture = output;
    target.load_op = part.width > 0 ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_DONT_CARE;
    target.clear_color = {0, 0, 0, 1};
    target.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &target, 1, nullptr);
    if (!pass) {
        return nullptr;
    }
    const SDL_GPUViewport all{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
    const SDL_GPUViewport vp = part.width > 0
                                   ? SDL_GPUViewport{static_cast<float>(part.x), static_cast<float>(part.y),
                                                     static_cast<float>(part.width),
                                                     static_cast<float>(part.height), 0, 1}
                                   : all;
    SDL_SetGPUViewport(pass, &vp);
    SDL_BindGPUGraphicsPipeline(pass, p);
    const SDL_GPUTextureSamplerBinding picture{color_, linear_};
    SDL_BindGPUFragmentSamplers(pass, 0, &picture, 1);
    const auto w = static_cast<float>(width_), h = static_cast<float>(height_);
    const float source[4] = {w, h, 1 / w, 1 / h};
    SDL_PushGPUFragmentUniformData(cmd, 0, source, sizeof(source));
    SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    SDL_SetGPUViewport(pass, &all); // for the interface
    return pass;
}

} // namespace oe::drivers
