#pragma once
// The lamp map on the GPU (render/lamps.hpp): the heights of the static scene seen from above,
// which the renderer draws with its shadow casters' pipelines, and the two layers of lamp
// light baked over them, which the mesh shaders read as one texture array (one sampler slot).

#include "oe/core/result.hpp"
#include "oe/render/lamps.hpp"

#include <SDL3/SDL_gpu.h>

#include <cstdint>

namespace oe::drivers {

class GpuLamps {
  public:
    // `depth_format`: of the height texture, one that the shadow casters can be drawn into.
    Result<void> create(SDL_GPUDevice* device, SDL_GPUTextureFormat depth_format);
    void release();

    // Before the frame's passes: the textures of the frame's map, and its lamps.
    Result<void> upload(SDL_GPUCommandBuffer* cmd, const render::LampFrame* frame);
    // The frame with heights to draw into height(), or null.
    const render::LampFrame* frame() const { return frame_; }
    SDL_GPUTexture* height() const { return height_; }
    // Bakes the frame's chunks, after their heights.
    void record(SDL_GPUCommandBuffer* cmd);

    bool shown() const { return frame_ && frame_->strength > 0; }
    // The array of two layers (light, towards) for the shaders, black without a map.
    void bind(SDL_GPURenderPass* pass, std::uint32_t slot) const;
    // The same for a vertex shader.
    void bind_vertex(SDL_GPURenderPass* pass, std::uint32_t slot) const;
    std::uint32_t memory() const;

  private:
    Result<void> make_textures(SDL_GPUCommandBuffer* cmd, std::uint32_t width, std::uint32_t height);
    void release_textures();

    SDL_GPUDevice* device_ = nullptr;
    SDL_GPUTextureFormat depth_format_ = SDL_GPU_TEXTUREFORMAT_D16_UNORM;
    SDL_GPUGraphicsPipeline* bake_ = nullptr;
    SDL_GPUSampler* linear_ = nullptr;
    SDL_GPUSampler* nearest_ = nullptr;
    SDL_GPUTexture* height_ = nullptr;
    SDL_GPUTexture* maps_ = nullptr; // layer 0: light, 1: towards the lamps
    SDL_GPUTexture* black_ = nullptr;
    SDL_GPUBuffer* lamps_ = nullptr;
    SDL_GPUTransferBuffer* transfer_ = nullptr;
    std::uint32_t capacity_ = 0; // of lamps_ and transfer_
    std::uint32_t width_ = 0, height_texels_ = 0, generation_ = 0;
    const render::LampFrame* frame_ = nullptr;
};

} // namespace oe::drivers
