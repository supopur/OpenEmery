#pragma once
// Render scale (docs/presentation.md "Render scale"): with a scale below 1 the scene and its post
// effects are drawn into color(), smaller than the output, and enlarged here by a sharpened
// Catmull-Rom filter. The interface is drawn over the result, at the output's own resolution.

#include "oe/core/result.hpp"
#include "oe/render/frame.hpp"

#include <SDL3/SDL_gpu.h>

#include <cstdint>
#include <utility>
#include <vector>

namespace oe::drivers {

class GpuUpscale {
  public:
    // `linear` clamps to the edge and is owned by the caller.
    Result<void> create(SDL_GPUDevice* device, SDL_GPUSampler* linear);
    void release();

    static constexpr SDL_GPUTextureFormat color_format() { return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM; }
    // The texture the finished small picture goes into, made or resized on demand; null on failure.
    SDL_GPUTexture* color(std::uint32_t width, std::uint32_t height);
    // Enlarges color() into `output`, or into its `part` with black around it. Returns the pass, still open, for the interface; null on failure.
    SDL_GPURenderPass* finish(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* output, SDL_GPUTextureFormat format,
                              std::uint32_t width, std::uint32_t height,
                              const render::FrameParams::Part& part = {});

  private:
    SDL_GPUGraphicsPipeline* pipeline(SDL_GPUTextureFormat format);

    SDL_GPUDevice* device_ = nullptr;
    SDL_GPUSampler* linear_ = nullptr;
    SDL_GPUShader* vertex_ = nullptr;
    SDL_GPUShader* fragment_ = nullptr;
    std::vector<std::pair<SDL_GPUTextureFormat, SDL_GPUGraphicsPipeline*>> pipelines_;
    SDL_GPUTexture* color_ = nullptr;
    std::uint32_t width_ = 0, height_ = 0;
};

} // namespace oe::drivers
