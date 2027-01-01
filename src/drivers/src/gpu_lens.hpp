#pragma once
// Photo mode's lens on the GPU (docs/studio-plan.md "Lens"). On the linear scene picture, before
// bloom and tone mapping: depth of field or tilt-shift (half size, near and far layers), flares and
// camera motion blur. On the finished picture: distortion, colour fringes and focus peaking.
// Textures are made when first needed and freed after the lens has been off for a while.

#include "oe/core/result.hpp"
#include "oe/render/shot.hpp"

#include <SDL3/SDL_gpu.h>

#include <array>
#include <cstdint>
#include <utility>
#include <vector>

namespace oe::drivers {

// What a lens pass needs of the frame it works on.
struct LensView {
    std::uint32_t width = 0, height = 0; // of the picture
    float p00 = 1, p11 = 1, near_plane = 1; // of the projection
    float exposure = 1;
};

class GpuLens {
  public:
    // `linear` and `nearest` clamp to the edge and are owned by the caller. `scene_format`: of the
    // scene picture, which the coronas are drawn in too.
    Result<void> create(SDL_GPUDevice* device, SDL_GPUSampler* linear, SDL_GPUSampler* nearest,
                        SDL_GPUTextureFormat scene_format);
    void release();

    // Once a scene: counts how long the lens has been off, and frees the textures then.
    void tick(bool used);

    // Whether run() has anything to do.
    static bool works_on_scene(const render::LensFrame& lens);
    // Whether the coronas should be in the picture that is blurred (else: drawn by the tone mapper).
    static bool wants_coronas(const render::LensFrame& lens) { return works_on_scene(lens); }

    // A cleared pass into a texture for the coronas, in the bloom's linear light; the caller draws
    // and ends it, then calls run() with `coronas`. Null if it cannot be made.
    SDL_GPURenderPass* begin_coronas(SDL_GPUCommandBuffer* cmd, std::uint32_t width, std::uint32_t height);

    // The picture as the lens sees it (alpha: sharpness, 1 sharp), or null if nothing was done.
    SDL_GPUTexture* run(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* picture, SDL_GPUTexture* distance,
                        const LensView& view, const render::LensFrame& lens, bool coronas);

    static bool works_on_output(const render::LensFrame& lens) {
        return lens.enabled && (lens.aberration > 0 || lens.distortion != 0 || lens.peaking);
    }
    // The RGBA8 texture the tone-mapped picture goes into before finish_output(), and the pipeline
    // for an output of `output_format`; null if something could not be made.
    SDL_GPUTexture* output_color(std::uint32_t width, std::uint32_t height,
                                 SDL_GPUTextureFormat output_format);
    // Draws output_color() into `output`. The pass is returned open, for the interface.
    SDL_GPURenderPass* finish_output(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* output,
                                     SDL_GPUTextureFormat format, SDL_GPUTexture* distance,
                                     const LensView& view, const render::LensFrame& lens);

  private:
    enum Texture {
        kCoronas,
        kHalf,
        kTile,
        kNear,
        kFar,
        kNearFilled,
        kFarFilled,
        kBright,
        kFlare,
        kComposite,
        kMotion,
        kOutput,
        kTextures
    };
    struct Slot {
        SDL_GPUTexture* texture = nullptr;
        std::uint32_t width = 0, height = 0;
    };

    SDL_GPUTexture* ensure(Texture which, std::uint32_t width, std::uint32_t height,
                           SDL_GPUTextureFormat format);
    void release_textures();
    SDL_GPUGraphicsPipeline* output_pipeline(SDL_GPUTextureFormat format);

    SDL_GPUDevice* device_ = nullptr;
    SDL_GPUSampler* linear_ = nullptr;
    SDL_GPUSampler* nearest_ = nullptr;
    SDL_GPUTextureFormat scene_format_ = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUGraphicsPipeline* half_ = nullptr;
    SDL_GPUGraphicsPipeline* tile_ = nullptr;
    SDL_GPUGraphicsPipeline* gather_ = nullptr;
    SDL_GPUGraphicsPipeline* fill_ = nullptr;
    SDL_GPUGraphicsPipeline* bright_ = nullptr;
    SDL_GPUGraphicsPipeline* flare_ = nullptr;
    SDL_GPUGraphicsPipeline* composite_ = nullptr;
    SDL_GPUGraphicsPipeline* motion_ = nullptr;
    std::vector<std::pair<SDL_GPUTextureFormat, SDL_GPUGraphicsPipeline*>> outputs_;
    std::array<Slot, kTextures> textures_{};
    std::uint32_t idle_ = 0;
};

} // namespace oe::drivers
