#include "gpu_lamps.hpp"

#include "gpu_common.hpp"

#include <algorithm>
#include <cstring>
#include <string>

namespace oe::drivers {
namespace {

constexpr SDL_GPUTextureFormat kLightFormat = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;

struct BakeUniforms {
    float map[4];
    float range[4];
    std::uint32_t chunk[4];
};

std::string failed(const char* what) {
    return std::string(what) + ": " + SDL_GetError();
}

SDL_GPUTexture* make_texture(SDL_GPUDevice* device, SDL_GPUTextureFormat format, SDL_GPUTextureUsageFlags usage,
                             std::uint32_t width, std::uint32_t height, std::uint32_t layers = 1) {
    SDL_GPUTextureCreateInfo ci{};
    ci.type = layers > 1 ? SDL_GPU_TEXTURETYPE_2D_ARRAY : SDL_GPU_TEXTURETYPE_2D;
    ci.format = format;
    ci.usage = usage;
    ci.width = width;
    ci.height = height;
    ci.layer_count_or_depth = layers;
    ci.num_levels = 1;
    return SDL_CreateGPUTexture(device, &ci);
}

void clear_color(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* texture, std::uint32_t layer) {
    SDL_GPUColorTargetInfo c{};
    c.texture = texture;
    c.layer_or_depth_plane = layer;
    c.load_op = SDL_GPU_LOADOP_CLEAR;
    c.store_op = SDL_GPU_STOREOP_STORE;
    if (SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &c, 1, nullptr)) {
        SDL_EndGPURenderPass(pass);
    }
}

} // namespace

Result<void> GpuLamps::create(SDL_GPUDevice* device, SDL_GPUTextureFormat depth_format) {
    device_ = device;
    depth_format_ = depth_format;
    SDL_GPUShader* vs = make_shader(device_, shaders::kFullscreenVert, SDL_GPU_SHADERSTAGE_VERTEX);
    SDL_GPUShader* fs = make_shader(device_, shaders::kLampBakeFrag, SDL_GPU_SHADERSTAGE_FRAGMENT);
    if (vs && fs) {
        SDL_GPUColorTargetDescription targets[2] = {};
        targets[0].format = targets[1].format = kLightFormat;
        SDL_GPUGraphicsPipelineCreateInfo pi{};
        pi.vertex_shader = vs;
        pi.fragment_shader = fs;
        pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        pi.target_info.color_target_descriptions = targets;
        pi.target_info.num_color_targets = 2;
        bake_ = create_graphics_pipeline(device_, &pi);
    }
    for (auto* s : {vs, fs}) {
        if (s) {
            SDL_ReleaseGPUShader(device_, s);
        }
    }
    SDL_GPUSamplerCreateInfo si{};
    si.min_filter = si.mag_filter = SDL_GPU_FILTER_LINEAR;
    si.address_mode_u = si.address_mode_v = si.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    linear_ = SDL_CreateGPUSampler(device_, &si);
    si.min_filter = si.mag_filter = SDL_GPU_FILTER_NEAREST;
    nearest_ = SDL_CreateGPUSampler(device_, &si);
    black_ = make_texture(device_, kLightFormat,
                          SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, 1, 1, 2);
    if (!bake_ || !linear_ || !nearest_ || !black_) {
        return make_error(failed("creating the lamp map"));
    }
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device_);
    if (!cmd) {
        return make_error(failed("SDL_AcquireGPUCommandBuffer"));
    }
    clear_color(cmd, black_, 0);
    clear_color(cmd, black_, 1);
    SDL_SubmitGPUCommandBuffer(cmd);
    return {};
}

void GpuLamps::release_textures() {
    for (auto* t : {&height_, &maps_}) {
        if (*t) {
            SDL_ReleaseGPUTexture(device_, *t);
            *t = nullptr;
        }
    }
    width_ = height_texels_ = 0;
}

void GpuLamps::release() {
    if (!device_) {
        return;
    }
    release_textures();
    if (black_) {
        SDL_ReleaseGPUTexture(device_, black_);
    }
    if (bake_) {
        SDL_ReleaseGPUGraphicsPipeline(device_, bake_);
    }
    for (auto* s : {linear_, nearest_}) {
        if (s) {
            SDL_ReleaseGPUSampler(device_, s);
        }
    }
    if (lamps_) {
        SDL_ReleaseGPUBuffer(device_, lamps_);
    }
    if (transfer_) {
        SDL_ReleaseGPUTransferBuffer(device_, transfer_);
    }
    *this = {};
}

Result<void> GpuLamps::make_textures(SDL_GPUCommandBuffer* cmd, std::uint32_t width, std::uint32_t height) {
    release_textures();
    constexpr SDL_GPUTextureUsageFlags kColor =
        SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    height_ = make_texture(device_, depth_format_,
                           SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET,
                           width * render::kLampHeightScale, height * render::kLampHeightScale);
    maps_ = make_texture(device_, kLightFormat, kColor, width, height, 2);
    if (!height_ || !maps_) {
        const std::string error = failed("creating the lamp map textures");
        release_textures();
        return make_error(error);
    }
    clear_color(cmd, maps_, 0);
    clear_color(cmd, maps_, 1);
    SDL_GPUDepthStencilTargetInfo d{};
    d.texture = height_;
    d.clear_depth = 1;
    d.load_op = SDL_GPU_LOADOP_CLEAR;
    d.store_op = SDL_GPU_STOREOP_STORE;
    d.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    d.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
    if (SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, nullptr, 0, &d)) {
        SDL_EndGPURenderPass(pass);
    }
    width_ = width;
    height_texels_ = height;
    return {};
}

Result<void> GpuLamps::upload(SDL_GPUCommandBuffer* cmd, const render::LampFrame* frame) {
    frame_ = nullptr;
    if (!device_ || !frame || frame->width == 0 || frame->height == 0) {
        return {};
    }
    if (!height_ || generation_ != frame->generation || width_ != frame->width || height_texels_ != frame->height) {
        if (auto r = make_textures(cmd, frame->width, frame->height); !r) {
            return r;
        }
        generation_ = frame->generation;
    }
    frame_ = frame;
    if (frame->chunks.empty()) {
        return {};
    }
    const auto bytes = static_cast<std::uint32_t>(std::max<std::size_t>(frame->lamps.size(), 1) *
                                                  sizeof(render::LampGpu));
    if (bytes > capacity_) {
        if (lamps_) {
            SDL_ReleaseGPUBuffer(device_, lamps_);
        }
        if (transfer_) {
            SDL_ReleaseGPUTransferBuffer(device_, transfer_);
        }
        capacity_ = std::max<std::uint32_t>(bytes + bytes / 2, 64 * 1024);
        SDL_GPUBufferCreateInfo bi{};
        bi.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
        bi.size = capacity_;
        lamps_ = SDL_CreateGPUBuffer(device_, &bi);
        SDL_GPUTransferBufferCreateInfo ti{};
        ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        ti.size = capacity_;
        transfer_ = SDL_CreateGPUTransferBuffer(device_, &ti);
        if (!lamps_ || !transfer_) {
            capacity_ = 0;
            return make_error(failed("creating the lamp buffers"));
        }
    }
    if (frame->lamps.empty()) {
        return {};
    }
    const auto used = static_cast<std::uint32_t>(frame->lamps.size() * sizeof(render::LampGpu));
    void* p = SDL_MapGPUTransferBuffer(device_, transfer_, true);
    if (!p) {
        return make_error(failed("SDL_MapGPUTransferBuffer"));
    }
    std::memcpy(p, frame->lamps.data(), used);
    SDL_UnmapGPUTransferBuffer(device_, transfer_);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUTransferBufferLocation src{transfer_, 0};
    const SDL_GPUBufferRegion dst{lamps_, 0, used};
    SDL_UploadToGPUBuffer(copy, &src, &dst, true);
    SDL_EndGPUCopyPass(copy);
    return {};
}

void GpuLamps::record(SDL_GPUCommandBuffer* cmd) {
    if (!frame_ || frame_->chunks.empty()) {
        return;
    }
    SDL_GPUColorTargetInfo colors[2] = {};
    colors[0].texture = colors[1].texture = maps_;
    colors[1].layer_or_depth_plane = 1;
    for (auto& c : colors) {
        c.load_op = SDL_GPU_LOADOP_LOAD;
        c.store_op = SDL_GPU_STOREOP_STORE;
    }
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, colors, 2, nullptr);
    if (!pass) {
        return;
    }
    SDL_BindGPUGraphicsPipeline(pass, bake_);
    const SDL_GPUTextureSamplerBinding heights{height_, nearest_};
    SDL_BindGPUFragmentSamplers(pass, 0, &heights, 1);
    SDL_BindGPUFragmentStorageBuffers(pass, 0, &lamps_, 1);
    BakeUniforms u{};
    u.map[0] = frame_->origin[0];
    u.map[1] = frame_->origin[1];
    u.map[2] = frame_->texel;
    u.map[3] = static_cast<float>(render::kLampHeightScale);
    u.range[0] = frame_->bottom;
    u.range[1] = frame_->top;
    for (const render::LampChunk& c : frame_->chunks) {
        const SDL_GPUViewport viewport{0, 0, static_cast<float>(width_), static_cast<float>(height_texels_), 0, 1};
        SDL_SetGPUViewport(pass, &viewport);
        const SDL_Rect scissor{static_cast<int>(c.x), static_cast<int>(c.y), static_cast<int>(c.width),
                               static_cast<int>(c.height)};
        SDL_SetGPUScissor(pass, &scissor);
        u.chunk[0] = c.first;
        u.chunk[1] = c.count;
        SDL_PushGPUFragmentUniformData(cmd, 0, &u, sizeof(u));
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    }
    SDL_EndGPURenderPass(pass);
}

void GpuLamps::bind(SDL_GPURenderPass* pass, std::uint32_t slot) const {
    const SDL_GPUTextureSamplerBinding maps{shown() && maps_ ? maps_ : black_, linear_};
    SDL_BindGPUFragmentSamplers(pass, slot, &maps, 1);
}

void GpuLamps::bind_vertex(SDL_GPURenderPass* pass, std::uint32_t slot) const {
    const SDL_GPUTextureSamplerBinding maps{shown() && maps_ ? maps_ : black_, linear_};
    SDL_BindGPUVertexSamplers(pass, slot, &maps, 1);
}

std::uint32_t GpuLamps::memory() const {
    const std::uint32_t height_bytes = depth_format_ == SDL_GPU_TEXTUREFORMAT_D16_UNORM ? 2u : 4u;
    return width_ * height_texels_ * (8 + 8 + height_bytes * render::kLampHeightScale * render::kLampHeightScale) +
           capacity_;
}

} // namespace oe::drivers
