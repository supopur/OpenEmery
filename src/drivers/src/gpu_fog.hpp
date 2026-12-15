#pragma once
// Light in fog and rain on the GPU (shaders/fog_light.frag): one pass at an eighth of the frame's
// size over the light grid and the lamp map, whose result tone mapping adds.

#include "oe/core/result.hpp"

#include <SDL3/SDL_gpu.h>

#include <cstdint>

namespace oe::drivers {

// As fog_light.frag reads it.
struct FogUniforms {
    float eye[4];
    float forward[4];
    float right[4];
    float up[4];
    std::uint32_t cluster_grid[4];
    float cluster_depth[4];
    float screen[4];
    float lamp_map[4];
    float lamp_params[4];
};

class GpuFog {
  public:
    // `nearest`: a sampler that clamps, owned by the caller.
    Result<void> create(SDL_GPUDevice* device, SDL_GPUSampler* nearest);
    void release();

    // The pass for a frame of width x height at 1/`divide` of its size, left open for the caller to bind the
    // lamp map's two textures (slot 1) and the grid's three buffers before draw(); null if it cannot be made.
    SDL_GPURenderPass* begin(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* distance, std::uint32_t width,
                             std::uint32_t height, std::uint32_t divide);
    // Draws and ends the pass.
    void draw(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass, const FogUniforms& uniforms);

    SDL_GPUTexture* result() const { return texture_; }
    std::uint32_t memory() const { return width_ * height_ * 8; }

  private:
    static constexpr SDL_GPUTextureFormat kFormat = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;

    SDL_GPUDevice* device_ = nullptr;
    SDL_GPUSampler* nearest_ = nullptr;
    SDL_GPUGraphicsPipeline* pipeline_ = nullptr;
    SDL_GPUTexture* texture_ = nullptr;
    std::uint32_t width_ = 0, height_ = 0;
};

} // namespace oe::drivers
