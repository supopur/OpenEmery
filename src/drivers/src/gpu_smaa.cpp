#include "gpu_smaa.hpp"

#include "gpu_common.hpp"

#include <cstring>
#include <string>

namespace oe::drivers {
namespace {

constexpr SDL_GPUTextureFormat kEdgesFormat = SDL_GPU_TEXTUREFORMAT_R8G8_UNORM;
constexpr SDL_GPUTextureFormat kWeightsFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;

// The same block as smaa_common.glsl: 48 bytes.
struct SmaaUniforms {
    float rt_metrics[4];  // 1 / width, 1 / height, width, height
    float params[4];      // threshold, local contrast adaptation, most search steps, most diagonal steps
    float extra[4];       // corner rounding, 0, 0, 0
};
static_assert(sizeof(SmaaUniforms) == 48);

constexpr SDL_GPUTextureFormat kMaskFormat = SDL_GPU_TEXTUREFORMAT_D16_UNORM;

// The mask lets the GPU skip whole blocks of pixels without an edge in the costly weights pass.
enum class Mask { None, Write, Test };

SDL_GPUGraphicsPipeline* make_pipeline(SDL_GPUDevice* device, SDL_GPUShader* vs, SDL_GPUShader* fs,
                                       SDL_GPUTextureFormat format, Mask mask = Mask::None) {
    SDL_GPUColorTargetDescription color{};
    color.format = format;
    SDL_GPUGraphicsPipelineCreateInfo pi{};
    pi.vertex_shader = vs;
    pi.fragment_shader = fs;
    pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pi.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
    pi.target_info.color_target_descriptions = &color;
    pi.target_info.num_color_targets = 1;
    if (mask != Mask::None) {
        pi.target_info.depth_stencil_format = kMaskFormat;
        pi.target_info.has_depth_stencil_target = true;
        pi.depth_stencil_state.enable_depth_test = true;
        pi.depth_stencil_state.enable_depth_write = mask == Mask::Write;
        pi.depth_stencil_state.compare_op =
            mask == Mask::Write ? SDL_GPU_COMPAREOP_ALWAYS : SDL_GPU_COMPAREOP_EQUAL;
    }
    return create_graphics_pipeline(device, &pi);
}

SDL_GPUGraphicsPipeline* make_pipeline(SDL_GPUDevice* device, SDL_GPUShader* vs,
                                       const shaders::ShaderCode& fragment, SDL_GPUTextureFormat format,
                                       Mask mask) {
    SDL_GPUShader* fs = make_shader(device, fragment, SDL_GPU_SHADERSTAGE_FRAGMENT);
    SDL_GPUGraphicsPipeline* pipeline = fs ? make_pipeline(device, vs, fs, format, mask) : nullptr;
    if (fs) {
        SDL_ReleaseGPUShader(device, fs);
    }
    return pipeline;
}

} // namespace

SDL_GPUTexture* GpuSmaa::upload(SDL_GPUTextureFormat format, std::uint32_t width, std::uint32_t height,
                                const std::uint8_t* data, std::uint32_t bytes) {
    SDL_GPUTextureCreateInfo ci{};
    ci.type = SDL_GPU_TEXTURETYPE_2D;
    ci.format = format;
    ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ci.width = width;
    ci.height = height;
    ci.layer_count_or_depth = 1;
    ci.num_levels = 1;
    SDL_GPUTexture* texture = SDL_CreateGPUTexture(device_, &ci);
    SDL_GPUTransferBufferCreateInfo ti{};
    ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    ti.size = bytes;
    SDL_GPUTransferBuffer* tb = texture ? SDL_CreateGPUTransferBuffer(device_, &ti) : nullptr;
    auto* mapped = tb ? static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(device_, tb, false)) : nullptr;
    SDL_GPUCommandBuffer* cmd = mapped ? SDL_AcquireGPUCommandBuffer(device_) : nullptr;
    if (!cmd) {
        if (mapped) {
            SDL_UnmapGPUTransferBuffer(device_, tb);
        }
        if (tb) {
            SDL_ReleaseGPUTransferBuffer(device_, tb);
        }
        if (texture) {
            SDL_ReleaseGPUTexture(device_, texture);
        }
        return nullptr;
    }
    std::memcpy(mapped, data, bytes);
    SDL_UnmapGPUTransferBuffer(device_, tb);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureTransferInfo src{};
    src.transfer_buffer = tb;
    SDL_GPUTextureRegion dst{};
    dst.texture = texture;
    dst.w = width;
    dst.h = height;
    dst.d = 1;
    SDL_UploadToGPUTexture(copy, &src, &dst, false);
    SDL_EndGPUCopyPass(copy);
    SDL_SubmitGPUCommandBuffer(cmd);
    SDL_ReleaseGPUTransferBuffer(device_, tb);
    return texture;
}

Result<void> GpuSmaa::create(SDL_GPUDevice* device, SDL_GPUSampler* linear, SDL_GPUSampler* nearest) {
    device_ = device;
    linear_ = linear;
    nearest_ = nearest;
    const auto area = render::smaa_area_texture();
    const auto search = render::smaa_search_texture();
    area_ = upload(SDL_GPU_TEXTUREFORMAT_R8G8_UNORM, render::kSmaaAreaWidth, render::kSmaaAreaHeight,
                   area.data(), static_cast<std::uint32_t>(area.size()));
    search_ = upload(SDL_GPU_TEXTUREFORMAT_R8_UNORM, render::kSmaaSearchWidth, render::kSmaaSearchHeight,
                     search.data(), static_cast<std::uint32_t>(search.size()));
    vertex_ = make_shader(device_, shaders::kFullscreenVert, SDL_GPU_SHADERSTAGE_VERTEX);
    if (vertex_) {
        edges_ = make_pipeline(device_, vertex_, shaders::kSmaaEdgesFrag, kEdgesFormat, Mask::Write);
        weights_ = make_pipeline(device_, vertex_, shaders::kSmaaWeightsFrag, kWeightsFormat, Mask::Test);
        blend_fs_ = make_shader(device_, shaders::kSmaaBlendFrag, SDL_GPU_SHADERSTAGE_FRAGMENT);
    }
    if (!area_ || !search_ || !edges_ || !weights_ || !blend_fs_) {
        return make_error(std::string("creating SMAA: ") + SDL_GetError());
    }
    return {};
}

void GpuSmaa::release_targets() {
    for (SDL_GPUTexture** texture : {&color_, &edges_texture_, &weights_texture_, &mask_}) {
        if (*texture) {
            SDL_ReleaseGPUTexture(device_, *texture);
            *texture = nullptr;
        }
    }
    width_ = height_ = 0;
}

void GpuSmaa::release() {
    if (!device_) {
        return;
    }
    release_targets();
    for (SDL_GPUTexture** texture : {&area_, &search_}) {
        if (*texture) {
            SDL_ReleaseGPUTexture(device_, *texture);
            *texture = nullptr;
        }
    }
    for (auto* pipeline : {edges_, weights_}) {
        if (pipeline) {
            SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
        }
    }
    edges_ = weights_ = nullptr;
    for (auto& entry : blends_) {
        SDL_ReleaseGPUGraphicsPipeline(device_, entry.second);
    }
    blends_.clear();
    for (SDL_GPUShader** shader : {&vertex_, &blend_fs_}) {
        if (*shader) {
            SDL_ReleaseGPUShader(device_, *shader);
            *shader = nullptr;
        }
    }
}

bool GpuSmaa::ensure(std::uint32_t width, std::uint32_t height) {
    if (color_ && width == width_ && height == height_) {
        return true;
    }
    release_targets();
    SDL_GPUTextureCreateInfo ci{};
    ci.type = SDL_GPU_TEXTURETYPE_2D;
    ci.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ci.width = width;
    ci.height = height;
    ci.layer_count_or_depth = 1;
    ci.num_levels = 1;
    ci.format = color_format();
    color_ = SDL_CreateGPUTexture(device_, &ci);
    ci.format = kEdgesFormat;
    edges_texture_ = SDL_CreateGPUTexture(device_, &ci);
    ci.format = kWeightsFormat;
    weights_texture_ = SDL_CreateGPUTexture(device_, &ci);
    ci.format = kMaskFormat;
    ci.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
    mask_ = SDL_CreateGPUTexture(device_, &ci);
    if (!color_ || !edges_texture_ || !weights_texture_ || !mask_) {
        release_targets();
        return false;
    }
    width_ = width;
    height_ = height;
    return true;
}

SDL_GPUTexture* GpuSmaa::color(std::uint32_t width, std::uint32_t height,
                              SDL_GPUTextureFormat output_format) {
    return edges_ && ensure(width, height) && blend_pipeline(output_format) ? color_ : nullptr;
}

SDL_GPUGraphicsPipeline* GpuSmaa::blend_pipeline(SDL_GPUTextureFormat format) {
    for (auto& [f, p] : blends_) {
        if (f == format) {
            return p;
        }
    }
    SDL_GPUGraphicsPipeline* pipeline = make_pipeline(device_, vertex_, blend_fs_, format);
    if (pipeline) {
        blends_.emplace_back(format, pipeline);
    }
    return pipeline;
}

SDL_GPURenderPass* GpuSmaa::finish(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* output,
                                   SDL_GPUTextureFormat format, std::uint32_t width, std::uint32_t height,
                                   const render::SmaaParams& params) {
    SDL_GPUGraphicsPipeline* blend = color_ && width == width_ && height == height_ ? blend_pipeline(format)
                                                                                      : nullptr;
    if (!blend) {
        return nullptr;
    }
    const SmaaUniforms u{
        {1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height), static_cast<float>(width),
         static_cast<float>(height)},
        {params.threshold, params.local_contrast_adaptation, static_cast<float>(params.max_search_steps),
         static_cast<float>(params.max_search_steps_diag)},
        {params.corner_rounding, 0, 0, 0}};
    const SDL_GPUViewport vp{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};

    SDL_GPUDepthStencilTargetInfo mask{};
    mask.texture = mask_;
    mask.clear_depth = 1; // the full-screen triangle is at 0
    mask.load_op = SDL_GPU_LOADOP_CLEAR;
    mask.store_op = SDL_GPU_STOREOP_STORE;
    mask.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    mask.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;

    // Pass 1: edges. The target is cleared; pixels without an edge are discarded.
    {
        SDL_GPUColorTargetInfo target{};
        target.texture = edges_texture_;
        target.load_op = SDL_GPU_LOADOP_CLEAR;
        target.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &target, 1, &mask);
        if (!pass) {
            return nullptr;
        }
        SDL_SetGPUViewport(pass, &vp);
        SDL_BindGPUGraphicsPipeline(pass, edges_);
        const SDL_GPUTextureSamplerBinding picture{color_, nearest_};
        SDL_BindGPUFragmentSamplers(pass, 0, &picture, 1);
        SDL_PushGPUFragmentUniformData(cmd, 0, &u, sizeof(u));
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
        SDL_EndGPURenderPass(pass);
    }
    // Pass 2: blending weights, where there is an edge.
    mask.load_op = SDL_GPU_LOADOP_LOAD;
    mask.store_op = SDL_GPU_STOREOP_DONT_CARE;
    {
        SDL_GPUColorTargetInfo target{};
        target.texture = weights_texture_;
        target.load_op = SDL_GPU_LOADOP_CLEAR;
        target.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &target, 1, &mask);
        if (!pass) {
            return nullptr;
        }
        SDL_SetGPUViewport(pass, &vp);
        SDL_BindGPUGraphicsPipeline(pass, weights_);
        const SDL_GPUTextureSamplerBinding maps[3] = {
            {edges_texture_, linear_}, {area_, linear_}, {search_, linear_}};
        SDL_BindGPUFragmentSamplers(pass, 0, maps, 3);
        SDL_PushGPUFragmentUniformData(cmd, 0, &u, sizeof(u));
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
        SDL_EndGPURenderPass(pass);
    }
    // Pass 3: the blend, into the output, which the caller goes on drawing in.
    SDL_GPUColorTargetInfo target{};
    target.texture = output;
    target.load_op = SDL_GPU_LOADOP_DONT_CARE;
    target.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &target, 1, nullptr);
    if (!pass) {
        return nullptr;
    }
    SDL_SetGPUViewport(pass, &vp);
    SDL_BindGPUGraphicsPipeline(pass, blend);
    const SDL_GPUTextureSamplerBinding maps[2] = {{color_, linear_}, {weights_texture_, linear_}};
    SDL_BindGPUFragmentSamplers(pass, 0, maps, 2);
    SDL_PushGPUFragmentUniformData(cmd, 0, &u, sizeof(u));
    SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    return pass;
}

std::uint32_t GpuSmaa::memory() const {
    std::uint32_t bytes = render::kSmaaAreaWidth * render::kSmaaAreaHeight * 2 +
                          render::kSmaaSearchWidth * render::kSmaaSearchHeight;
    if (color_) {
        bytes += width_ * height_ * (4 + 2 + 4 + 2);
    }
    return bytes;
}

} // namespace oe::drivers
