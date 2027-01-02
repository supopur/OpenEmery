#pragma once
// HDR bloom on the GPU (docs/presentation.md "Lights", extras): what is brighter than the
// display's white in the lit frame, and the coronas, spread over their surroundings. A chain of
// halved textures is filled downwards and added back upwards; tone mapping adds the first one.

#include "oe/core/result.hpp"

#include <SDL3/SDL_gpu.h>

#include <array>
#include <cstdint>

namespace oe::drivers {

class GpuBloom {
  public:
    // `linear`: a bilinear sampler that clamps, owned by the caller.
    Result<void> create(SDL_GPUDevice* device, SDL_GPUSampler* linear);
    void release();

    // The textures' format, for what else is drawn into the first level.
    SDL_GPUTextureFormat format() const { return format_; }

    // Writes the bright parts of `hdr` (width x height) above `threshold` (exposed linear) into
    // the first level and returns its pass, still open, for the caller to add to and end; null if
    // there is nothing to draw into.
    SDL_GPURenderPass* begin(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* hdr, std::uint32_t width,
                             std::uint32_t height, float exposure, std::uint32_t levels,
                             float threshold = 1.0f);
    // After that pass has ended: the chain down and up again.
    void finish(SDL_GPUCommandBuffer* cmd);

    SDL_GPUTexture* result() const { return levels_[0]; }
    // What the tone mapper multiplies result() by: it holds the levels' sum.
    float strength() const;
    std::uint32_t memory() const;

  private:
    static constexpr std::uint32_t kLevels = 6;

    bool ensure(std::uint32_t width, std::uint32_t height, std::uint32_t levels);
    void release_textures();
    SDL_GPURenderPass* draw(SDL_GPUCommandBuffer* cmd, SDL_GPUGraphicsPipeline* pipeline,
                            SDL_GPUTexture* source, std::uint32_t source_width, std::uint32_t source_height,
                            std::uint32_t level, bool keep, float exposure, float threshold);

    SDL_GPUDevice* device_ = nullptr;
    SDL_GPUSampler* linear_ = nullptr;
    SDL_GPUTextureFormat format_ = SDL_GPU_TEXTUREFORMAT_R11G11B10_UFLOAT;
    SDL_GPUGraphicsPipeline* down_ = nullptr;
    SDL_GPUGraphicsPipeline* up_ = nullptr;
    std::array<SDL_GPUTexture*, kLevels> levels_{};
    std::array<std::uint32_t, kLevels> widths_{}, heights_{};
    std::uint32_t count_ = 0, width_ = 0, height_ = 0, wanted_ = 0;
};

} // namespace oe::drivers
