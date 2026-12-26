#include "gpu_bloom.hpp"

#include "gpu_common.hpp"

#include <algorithm>

namespace oe::drivers {
namespace {

constexpr float kStrength = 1.0f;  // of the levels' average
constexpr float kThreshold = 1.0f; // of the exposed frame: what the display cannot show brighter

struct BloomUniforms {
    float params[4]; // xy: a texel of the source; z: exposure, 0: not the first level; w: threshold
};

SDL_GPUGraphicsPipeline* make_pipeline(SDL_GPUDevice* device, const shaders::ShaderCode& fragment,
                                       SDL_GPUTextureFormat format, bool add) {
    SDL_GPUShader* vs = make_shader(device, shaders::kFullscreenVert, SDL_GPU_SHADERSTAGE_VERTEX);
    SDL_GPUShader* fs = make_shader(device, fragment, SDL_GPU_SHADERSTAGE_FRAGMENT);
    SDL_GPUGraphicsPipeline* pipeline = nullptr;
    if (vs && fs) {
        SDL_GPUColorTargetDescription color{};
        color.format = format;
        if (add) {
            color.blend_state.enable_blend = true;
            color.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            color.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            color.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
            color.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
            color.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            color.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        }
        SDL_GPUGraphicsPipelineCreateInfo pi{};
        pi.vertex_shader = vs;
        pi.fragment_shader = fs;
        pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        pi.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
        pi.target_info.color_target_descriptions = &color;
        pi.target_info.num_color_targets = 1;
        pipeline = create_graphics_pipeline(device, &pi);
    }
    for (auto* shader : {vs, fs}) {
        if (shader) {
            SDL_ReleaseGPUShader(device, shader);
        }
    }
    return pipeline;
}

} // namespace

Result<void> GpuBloom::create(SDL_GPUDevice* device, SDL_GPUSampler* linear) {
    device_ = device;
    linear_ = linear;
    if (!SDL_GPUTextureSupportsFormat(device_, format_, SDL_GPU_TEXTURETYPE_2D,
                                      SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER)) {
        format_ = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
    }
    down_ = make_pipeline(device_, shaders::kBloomDownFrag, format_, false);
    up_ = make_pipeline(device_, shaders::kBloomUpFrag, format_, true);
    if (!down_ || !up_) {
        const std::string err = std::string("creating the bloom pipelines: ") + SDL_GetError();
        release();
        return make_error(err);
    }
    return {};
}

void GpuBloom::release() {
    if (!device_) {
        return;
    }
    release_textures();
    for (auto* pipeline : {down_, up_}) {
        if (pipeline) {
            SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
        }
    }
    down_ = up_ = nullptr;
}

void GpuBloom::release_textures() {
    for (auto*& texture : levels_) {
        if (texture) {
            SDL_ReleaseGPUTexture(device_, texture);
            texture = nullptr;
        }
    }
    count_ = width_ = height_ = 0;
}

bool GpuBloom::ensure(std::uint32_t width, std::uint32_t height, std::uint32_t levels) {
    levels = std::clamp(levels, 1u, kLevels);
    if (count_ > 0 && width == width_ && height == height_ && levels == wanted_) {
        return true;
    }
    release_textures();
    SDL_GPUTextureCreateInfo ci{};
    ci.type = SDL_GPU_TEXTURETYPE_2D;
    ci.format = format_;
    ci.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ci.layer_count_or_depth = 1;
    ci.num_levels = 1;
    std::uint32_t w = width, h = height;
    while (count_ < levels) {
        w = std::max(w / 2, 1u);
        h = std::max(h / 2, 1u);
        if (count_ > 0 && std::min(w, h) < 8) {
            break;
        }
        ci.width = w;
        ci.height = h;
        levels_[count_] = SDL_CreateGPUTexture(device_, &ci);
        if (!levels_[count_]) {
            release_textures();
            return false;
        }
        widths_[count_] = w;
        heights_[count_] = h;
        ++count_;
    }
    width_ = width;
    height_ = height;
    wanted_ = levels;
    return true;
}

SDL_GPURenderPass* GpuBloom::draw(SDL_GPUCommandBuffer* cmd, SDL_GPUGraphicsPipeline* pipeline,
                                  SDL_GPUTexture* source, std::uint32_t source_width,
                                  std::uint32_t source_height, std::uint32_t level, bool keep,
                                  float exposure) {
    SDL_GPUColorTargetInfo color{};
    color.texture = levels_[level];
    color.load_op = keep ? SDL_GPU_LOADOP_LOAD : SDL_GPU_LOADOP_DONT_CARE;
    color.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color, 1, nullptr);
    if (!pass) {
        return nullptr;
    }
    const SDL_GPUViewport vp{0, 0, static_cast<float>(widths_[level]), static_cast<float>(heights_[level]),
                             0, 1};
    SDL_SetGPUViewport(pass, &vp);
    SDL_BindGPUGraphicsPipeline(pass, pipeline);
    const SDL_GPUTextureSamplerBinding binding{source, linear_};
    SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
    const BloomUniforms u{{1.0f / static_cast<float>(source_width), 1.0f / static_cast<float>(source_height),
                           exposure, kThreshold}};
    SDL_PushGPUFragmentUniformData(cmd, 0, &u, sizeof(u));
    SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    return pass;
}

SDL_GPURenderPass* GpuBloom::begin(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* hdr, std::uint32_t width,
                                   std::uint32_t height, float exposure, std::uint32_t levels) {
    if (!down_ || !ensure(width, height, levels)) {
        return nullptr;
    }
    return draw(cmd, down_, hdr, width, height, 0, false, exposure);
}

void GpuBloom::finish(SDL_GPUCommandBuffer* cmd) {
    for (std::uint32_t i = 1; i < count_; ++i) {
        if (auto* pass = draw(cmd, down_, levels_[i - 1], widths_[i - 1], heights_[i - 1], i, false, 0)) {
            SDL_EndGPURenderPass(pass);
        }
    }
    for (std::uint32_t i = count_; i-- > 1;) {
        if (auto* pass = draw(cmd, up_, levels_[i], widths_[i], heights_[i], i - 1, true, 0)) {
            SDL_EndGPURenderPass(pass);
        }
    }
}

float GpuBloom::strength() const {
    return count_ > 0 ? kStrength / static_cast<float>(count_) : 0.0f;
}

std::uint32_t GpuBloom::memory() const {
    const std::uint32_t texel = format_ == SDL_GPU_TEXTUREFORMAT_R11G11B10_UFLOAT ? 4 : 8;
    std::uint32_t bytes = 0;
    for (std::uint32_t i = 0; i < count_; ++i) {
        bytes += widths_[i] * heights_[i] * texel;
    }
    return bytes;
}

} // namespace oe::drivers
