#pragma once
// Falling rain, snow and rain splashes on the GPU (shaders/precip*.vert, docs/presentation.md
// "Weather"): stateless particles computed in the vertex shader from the instance and the time,
// drawn into the resolved HDR image after the particles and before the bloom. No buffers: the
// frame's numbers go in as uniforms.

#include "oe/core/result.hpp"
#include "oe/render/frame.hpp"
#include "oe/render/precipitation.hpp"

#include <SDL3/SDL_gpu.h>

#include <cstdint>

namespace oe::drivers {

class GpuPrecip {
  public:
    // `nearest`: a clamping sampler for the scene's distance, `linear`: one for the snowflake atlas,
    // both owned by the caller.
    Result<void> create(SDL_GPUDevice* device, SDL_GPUSampler* nearest, SDL_GPUSampler* linear,
                        SDL_GPUTextureFormat hdr_format);
    void release();

    // One pass over `hdr` (loaded, not cleared): the rain, the snow and the splashes of `precip`,
    // hidden behind what `distance` (the scene's distance from the eye) says is nearer.
    // `view_projection` is already in the layout the shaders read (the renderer's gpu_matrix()).
    // Returns the number of draw calls.
    std::uint32_t record(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* hdr, SDL_GPUTexture* distance,
                         std::uint32_t width, std::uint32_t height, const Mat4& view_projection,
                         const render::FrameParams& frame, const render::PrecipFrame& precip);

  private:
    SDL_GPUDevice* device_ = nullptr;
    SDL_GPUTexture* upload_atlas();

    SDL_GPUSampler* nearest_ = nullptr;
    SDL_GPUSampler* linear_ = nullptr;
    SDL_GPUTexture* atlas_ = nullptr; // render::snowflake_atlas(), R8, with mip levels
    SDL_GPUSampler* atlas_sampler_ = nullptr; // linear, mipmapped, clamped; ours
    SDL_GPUGraphicsPipeline* streaks_ = nullptr; // rain streaks and snow flakes
    SDL_GPUGraphicsPipeline* splashes_ = nullptr;
    SDL_GPUGraphicsPipeline* far_ = nullptr; // far rain and snow, half size (precip_far.frag)
    SDL_GPUGraphicsPipeline* far_composite_ = nullptr; // ... laid over the picture
    SDL_GPUTexture* far_target_ = nullptr; // half the picture's width and height
    std::uint32_t far_w_ = 0, far_h_ = 0;
    SDL_GPUTextureFormat hdr_format_ = SDL_GPU_TEXTUREFORMAT_INVALID;
    bool record_far(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* distance, std::uint32_t width,
                    std::uint32_t height, const render::FrameParams& frame, const render::PrecipFrame& precip);
};

} // namespace oe::drivers
