#pragma once
// SMAA 1x on the GPU (D-122, docs/presentation.md "Anti-aliasing"): three passes on the tone-mapped
// picture, which the renderer draws into color() first: edges from the picture's luma, blending
// weights from the edges and the two lookup textures, then the neighbourhood blend into the
// output, which stays open for the interface to draw over (it is not smoothed).

#include "oe/core/result.hpp"
#include "oe/render/smaa.hpp"

#include <SDL3/SDL_gpu.h>

#include <cstdint>
#include <utility>
#include <vector>

namespace oe::drivers {

class GpuSmaa {
  public:
    // `linear` and `nearest` clamp to the edge; both are owned by the caller.
    Result<void> create(SDL_GPUDevice* device, SDL_GPUSampler* linear, SDL_GPUSampler* nearest);
    void release();

    // The format of color(): what the tone mapper draws into when SMAA is on.
    static constexpr SDL_GPUTextureFormat color_format() { return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM; }

    // The texture the tone-mapped picture goes into (width x height, made or resized on demand),
    // and the pipelines for an output of `output_format`; null if something could not be made (draw
    // without SMAA then). It is sampled by finish().
    SDL_GPUTexture* color(std::uint32_t width, std::uint32_t height, SDL_GPUTextureFormat output_format);

    // After the picture is in color(): edges, weights and the blend into `output`. Returns the
    // blend's pass, still open, for the caller to add to and end; null on failure (then `output`
    // is not written).
    SDL_GPURenderPass* finish(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* output, SDL_GPUTextureFormat format,
                              std::uint32_t width, std::uint32_t height, const render::SmaaParams& params);

    std::uint32_t memory() const; // bytes of the textures and the lookup tables

  private:
    bool ensure(std::uint32_t width, std::uint32_t height);
    void release_targets();
    SDL_GPUGraphicsPipeline* blend_pipeline(SDL_GPUTextureFormat format);
    SDL_GPUTexture* upload(SDL_GPUTextureFormat format, std::uint32_t width, std::uint32_t height,
                           const std::uint8_t* data, std::uint32_t bytes);

    SDL_GPUDevice* device_ = nullptr;
    SDL_GPUSampler* linear_ = nullptr;
    SDL_GPUSampler* nearest_ = nullptr;
    SDL_GPUShader* vertex_ = nullptr;
    SDL_GPUShader* blend_fs_ = nullptr;
    SDL_GPUGraphicsPipeline* edges_ = nullptr;
    SDL_GPUGraphicsPipeline* weights_ = nullptr;
    std::vector<std::pair<SDL_GPUTextureFormat, SDL_GPUGraphicsPipeline*>> blends_;
    SDL_GPUTexture* area_ = nullptr;   // RG8
    SDL_GPUTexture* search_ = nullptr; // R8
    SDL_GPUTexture* color_ = nullptr;  // RGBA8: the picture
    SDL_GPUTexture* edges_texture_ = nullptr;   // RG8
    SDL_GPUTexture* weights_texture_ = nullptr; // RGBA8
    SDL_GPUTexture* mask_ = nullptr;            // D16: 0 where there is an edge, else 1
    std::uint32_t width_ = 0, height_ = 0;
};

} // namespace oe::drivers
