#pragma once
// The sky on the GPU (docs/presentation.md "Sky", render/sky.hpp): a small map of the sky, drawn a strip
// per frame, that wet ground, water, glass and the reflection pass mirror and that shows behind the
// scene. Its smaller copies (mip levels) are the blur of rough surfaces.

#include "oe/render/sky.hpp"

#include <SDL3/SDL_gpu.h>

#include <cstdint>
#include <future>
#include <vector>

namespace oe::drivers {

// As sky.glsl's block.
struct SkyUniforms {
    float sky[render::kSkyVectors][4];
    float params[4];
};

class GpuSky {
  public:
    // `wrap` is bilinear and repeats; it stays the caller's. False: no sky.
    bool create(SDL_GPUDevice* device, SDL_GPUSampler* wrap);
    void release();

    // Draws this frame's strip of the map, or all of it when the sky has jumped (another time, weather
    // or picture). `images`: a mod's two panoramas or null. False: there is no map to read.
    bool update(SDL_GPUCommandBuffer* cmd, const render::SkyFrame& sky, SDL_GPUTexture* const images[2],
                SDL_GPUTexture* fallback);

    SDL_GPUTexture* map() const { return map_; }
    SDL_GPUSampler* sampler() const { return linear_; }
    std::uint32_t memory() const; // bytes
    static SkyUniforms uniforms(const render::SkyFrame& sky);

  private:
    bool upload_noise(SDL_GPUCommandBuffer* cmd);
    bool ensure(std::uint32_t size);

    SDL_GPUDevice* device_ = nullptr;
    SDL_GPUSampler* linear_ = nullptr; // clamps to the edge, filters between mip levels
    SDL_GPUSampler* wrap_ = nullptr;
    SDL_GPUGraphicsPipeline* pipeline_ = nullptr;
    SDL_GPUTexture* map_ = nullptr; // RGBA16F, square, with mip levels
    SDL_GPUTexture* noise_ = nullptr;
    std::future<std::vector<std::uint8_t>> noise_data_; // made while the map loads
    std::uint32_t size_ = 0;
    std::uint32_t strip_ = 0;
    bool drawn_ = false;
    render::SkyFrame last_;
};

} // namespace oe::drivers
