#include "gpu_sky.hpp"

#include "gpu_common.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace oe::drivers {
namespace {

constexpr SDL_GPUTextureFormat kFormat = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
constexpr std::uint32_t kStrips = 64;  // frames to renew the whole map
constexpr std::uint32_t kSmallest = 8; // side of the last mip level

std::uint32_t levels_of(std::uint32_t size) {
    std::uint32_t levels = 1;
    while (size > kSmallest) {
        size /= 2;
        ++levels;
    }
    return levels;
}

// Whether the sky changed by more than strips a second apart may show.
bool jumped(const render::SkyFrame& a, const render::SkyFrame& b) {
    if (a.size != b.size || a.image_from != b.image_from || a.image_to != b.image_to) {
        return true;
    }
    for (std::size_t i = 0; i < 15; ++i) {
        if (i == 12) {
            continue; // the drift
        }
        const float x[4] = {a.block[i].x, a.block[i].y, a.block[i].z, a.block[i].w};
        const float y[4] = {b.block[i].x, b.block[i].y, b.block[i].z, b.block[i].w};
        for (int k = 0; k < 4; ++k) {
            if ((i == 8 && k == 3) || (i == 14 && k == 2)) {
                continue; // the clock; the fog, which the map does not hold
            }
            if (std::fabs(x[k] - y[k]) > 0.03f + 0.1f * std::max(std::fabs(x[k]), std::fabs(y[k]))) {
                return true;
            }
        }
    }
    return false;
}

} // namespace

bool GpuSky::create(SDL_GPUDevice* device, SDL_GPUSampler* wrap) {
    device_ = device;
    wrap_ = wrap;
    SDL_GPUSamplerCreateInfo si{};
    si.min_filter = si.mag_filter = SDL_GPU_FILTER_LINEAR;
    si.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
    si.address_mode_u = si.address_mode_v = si.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    si.max_lod = 16;
    linear_ = SDL_CreateGPUSampler(device_, &si);
    SDL_GPUShader* vs = make_shader(device_, shaders::kFullscreenVert, SDL_GPU_SHADERSTAGE_VERTEX);
    SDL_GPUShader* fs = make_shader(device_, shaders::kSkyMapFrag, SDL_GPU_SHADERSTAGE_FRAGMENT);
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
        pipeline_ = create_graphics_pipeline(device_, &pi);
    }
    if (vs) {
        SDL_ReleaseGPUShader(device_, vs);
    }
    if (fs) {
        SDL_ReleaseGPUShader(device_, fs);
    }
    if (!pipeline_ || !linear_) {
        return false;
    }
    noise_data_ = std::async(std::launch::async, render::make_cloud_noise);
    return true;
}

void GpuSky::release() {
    if (noise_data_.valid()) {
        noise_data_.wait();
    }
    if (!device_) {
        return;
    }
    for (SDL_GPUTexture** texture : {&map_, &noise_}) {
        if (*texture) {
            SDL_ReleaseGPUTexture(device_, *texture);
            *texture = nullptr;
        }
    }
    if (pipeline_) {
        SDL_ReleaseGPUGraphicsPipeline(device_, pipeline_);
        pipeline_ = nullptr;
    }
    if (linear_) {
        SDL_ReleaseGPUSampler(device_, linear_);
        linear_ = nullptr;
    }
    size_ = 0;
    drawn_ = false;
}

bool GpuSky::upload_noise(SDL_GPUCommandBuffer* cmd) {
    if (noise_) {
        return true;
    }
    const std::vector<std::uint8_t> data =
        noise_data_.valid() ? noise_data_.get() : render::make_cloud_noise();
    SDL_GPUTextureCreateInfo ci{};
    ci.type = SDL_GPU_TEXTURETYPE_3D;
    ci.format = SDL_GPU_TEXTUREFORMAT_R8G8_UNORM;
    ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ci.width = ci.height = ci.layer_count_or_depth = render::kCloudNoiseSize;
    ci.num_levels = 1;
    noise_ = SDL_CreateGPUTexture(device_, &ci);
    SDL_GPUTransferBufferCreateInfo ti{};
    ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    ti.size = static_cast<Uint32>(data.size());
    SDL_GPUTransferBuffer* transfer = noise_ ? SDL_CreateGPUTransferBuffer(device_, &ti) : nullptr;
    void* at = transfer ? SDL_MapGPUTransferBuffer(device_, transfer, false) : nullptr;
    if (at) {
        std::memcpy(at, data.data(), data.size());
        SDL_UnmapGPUTransferBuffer(device_, transfer);
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTextureTransferInfo from{};
        from.transfer_buffer = transfer;
        SDL_GPUTextureRegion to{};
        to.texture = noise_;
        to.w = to.h = to.d = render::kCloudNoiseSize;
        SDL_UploadToGPUTexture(copy, &from, &to, false);
        SDL_EndGPUCopyPass(copy);
    }
    if (transfer) {
        SDL_ReleaseGPUTransferBuffer(device_, transfer);
    }
    if (!at && noise_) {
        SDL_ReleaseGPUTexture(device_, noise_);
        noise_ = nullptr;
    }
    return noise_ != nullptr;
}

bool GpuSky::ensure(std::uint32_t size) {
    if (map_ && size_ == size) {
        return true;
    }
    if (map_) {
        SDL_ReleaseGPUTexture(device_, map_);
    }
    SDL_GPUTextureCreateInfo ci{};
    ci.type = SDL_GPU_TEXTURETYPE_2D;
    ci.format = kFormat;
    ci.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ci.width = ci.height = size;
    ci.layer_count_or_depth = 1;
    ci.num_levels = levels_of(size);
    map_ = SDL_CreateGPUTexture(device_, &ci);
    size_ = map_ ? size : 0;
    drawn_ = false;
    return map_ != nullptr;
}

SkyUniforms GpuSky::uniforms(const render::SkyFrame& sky) {
    SkyUniforms u{};
    for (std::size_t i = 0; i < render::kSkyVectors; ++i) {
        const Vec4& v = sky.block[i];
        u.sky[i][0] = v.x;
        u.sky[i][1] = v.y;
        u.sky[i][2] = v.z;
        u.sky[i][3] = v.w;
    }
    u.params[0] = sky.strength;
    u.params[1] = static_cast<float>(sky.size);
    return u;
}

bool GpuSky::update(SDL_GPUCommandBuffer* cmd, const render::SkyFrame& sky, SDL_GPUTexture* const images[2],
                    SDL_GPUTexture* fallback) {
    if (!pipeline_ || !sky.enabled) {
        return false;
    }
    if (!upload_noise(cmd) || !ensure(sky.size)) {
        return false;
    }
    const bool all = !drawn_ || jumped(sky, last_);
    last_ = sky;
    SDL_GPUColorTargetInfo color{};
    color.texture = map_;
    color.load_op = all ? SDL_GPU_LOADOP_DONT_CARE : SDL_GPU_LOADOP_LOAD;
    color.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color, 1, nullptr);
    if (!pass) {
        return drawn_;
    }
    const auto side = static_cast<float>(size_);
    const SDL_GPUViewport view{0, 0, side, side, 0, 1};
    SDL_SetGPUViewport(pass, &view);
    if (!all) {
        const int high = static_cast<int>(size_ / kStrips);
        const SDL_Rect strip{0, static_cast<int>(strip_) * high, static_cast<int>(size_), high};
        SDL_SetGPUScissor(pass, &strip);
    }
    SDL_BindGPUGraphicsPipeline(pass, pipeline_);
    const SDL_GPUTextureSamplerBinding maps[3] = {{noise_, wrap_},
                                                  {images[0] ? images[0] : fallback, wrap_},
                                                  {images[1] ? images[1] : fallback, wrap_}};
    SDL_BindGPUFragmentSamplers(pass, 0, maps, 3);
    const SkyUniforms u = uniforms(sky);
    SDL_PushGPUFragmentUniformData(cmd, 0, &u, sizeof(u));
    SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    SDL_EndGPURenderPass(pass);
    strip_ = all ? 0 : (strip_ + 1) % kStrips;
    // The blurred copies follow once the map is through.
    if (all || strip_ == 0) {
        SDL_GenerateMipmapsForGPUTexture(cmd, map_);
    }
    drawn_ = true;
    return true;
}

std::uint32_t GpuSky::memory() const {
    const std::uint32_t noise =
        noise_ ? render::kCloudNoiseSize * render::kCloudNoiseSize * render::kCloudNoiseSize * 2 : 0;
    return noise + size_ * size_ * 8 / 3 * 4;
}

} // namespace oe::drivers
