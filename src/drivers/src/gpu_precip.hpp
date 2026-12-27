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

class GpuLamps;
class GpuLights;

class GpuPrecip {
  public:
    // `nearest`: a clamping sampler for the scene's distance, `linear`: one for the snowflake atlas,
    // both owned by the caller.
    Result<void> create(SDL_GPUDevice* device, SDL_GPUSampler* nearest, SDL_GPUSampler* linear,
                        SDL_GPUTextureFormat hdr_format);
    void release();

    // What detailed rain reads of the frame, all owned by the caller.
    struct Surroundings {
        const GpuLights* lights = nullptr;
        const GpuLamps* lamps = nullptr;
        bool light_grid = false;           // the ground grid of lights holds this frame's
        float lamp_strength = 0;           // of the street lamps' map; 0: none
        float lamp_map[4] = {};            // its origin and 1 / size
        SDL_GPUTexture* reflect = nullptr; // the reflection target (shaders/ssr_normal.glsl)
        bool ground_known = false;         // ... and it tells wet hard ground from soft
    };

    // One pass over `hdr` (loaded, not cleared): the rain, the snow and the splashes of `precip`,
    // hidden behind what `distance` (the scene's distance from the eye) says is nearer.
    // `view_projection` is already in the layout the shaders read (the renderer's gpu_matrix()).
    // Returns the number of draw calls.
    std::uint32_t record(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* hdr, SDL_GPUTexture* distance,
                         std::uint32_t width, std::uint32_t height, const Mat4& view_projection,
                         const render::FrameParams& frame, const render::PrecipFrame& precip,
                         const Surroundings& around);

  private:
    SDL_GPUDevice* device_ = nullptr;
    SDL_GPUTexture* upload_atlas();

    SDL_GPUSampler* nearest_ = nullptr;
    SDL_GPUSampler* linear_ = nullptr;
    SDL_GPUTexture* atlas_ = nullptr; // render::snowflake_atlas(), R8, with mip levels
    SDL_GPUSampler* atlas_sampler_ = nullptr; // linear, mipmapped, clamped; ours
    SDL_GPUGraphicsPipeline* streaks_ = nullptr; // rain streaks and snow flakes
    SDL_GPUGraphicsPipeline* splashes_ = nullptr;
    SDL_GPUGraphicsPipeline* crowns_ = nullptr; // the splashes of detailed rain
    SDL_GPUGraphicsPipeline* far_ = nullptr; // far rain and snow, half size (precip_far.frag)
    SDL_GPUGraphicsPipeline* far_composite_ = nullptr; // ... laid over the picture
    SDL_GPUTexture* far_target_ = nullptr; // half the picture's width and height
    std::uint32_t far_w_ = 0, far_h_ = 0;
    bool record_far(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* distance, std::uint32_t width,
                    std::uint32_t height, const render::FrameParams& frame, const render::PrecipFrame& precip,
                    const Surroundings& around);
};

} // namespace oe::drivers
