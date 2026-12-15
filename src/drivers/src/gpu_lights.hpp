#pragma once
// The lights of vehicles and objects on the GPU (render/lights.hpp, docs/presentation.md
// "Lights"), the three passes of the original's look:
//   - lit polygons, in the scene pass: multiply what lies under them by (1 + colour) (or by
//     the colour, the darkening ones), depth tested, pulled a little towards the camera;
//   - radiation quads, after the scene into the resolved image: the same multiplication on a
//     flat quad, hidden where the scene is nearer;
//   - coronas, in the tone-mapping pass: sprites added to the finished picture.
// The library (light table, polygon vertices, textures) is uploaded when it changes, the
// visible objects every frame. Whether a light is lit is decided in the vertex shaders.

#include "oe/core/math.hpp"
#include "oe/core/result.hpp"
#include "oe/render/lights.hpp"

#include <SDL3/SDL.h>

#include <cstdint>
#include <utility>
#include <vector>

namespace oe::drivers {

// What the light shaders need of the camera and the frame.
struct LightCamera {
    Mat4 view_projection; // as the GPU takes it (column-major)
    Vec3 eye, right, up;
    float fog_start = 1e30f, fog_end = 1e31f;
    std::uint32_t width = 1, height = 1; // of the scene's targets
};

class GpuLights {
  public:
    // The formats of the scene pass (colour, distance, depth).
    struct Formats {
        SDL_GPUTextureFormat hdr, distance, depth;
        SDL_GPUSampleCount samples;
    };

    Result<void> create(SDL_GPUDevice* device, const Formats& formats);
    void release();

    // Before the frame's render passes. False: nothing to draw (or it could not be uploaded).
    Result<void> upload(SDL_GPUCommandBuffer* cmd, const render::LightFrame* frame, const LightCamera& camera);
    bool active() const { return frame_ != nullptr; }

    // In the scene pass, after the surfaces and overlays.
    void record_polygons(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass);
    // A pass of its own into `hdr`, reading the scene's `distance`.
    void record_glow(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* hdr, SDL_GPUTexture* distance);
    // In the tone-mapping pass, into a target of `format`.
    Result<void> record_coronas(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass, SDL_GPUTexture* distance,
                                SDL_GPUTextureFormat format);

    std::uint32_t draws() const { return draws_; }
    std::uint32_t corona_slots() const { return corona_slots_; }
    std::uint32_t memory() const; // bytes of the buffers and textures on the GPU

  private:
    struct Buffer {
        SDL_GPUBuffer* buffer = nullptr;
        std::uint32_t capacity = 0;
    };
    struct Textures {
        SDL_GPUTexture* array = nullptr;
        std::uint32_t size = 0, layers = 0, uploaded = 0;
        bool dirty = false; // mipmaps to generate
    };
    SDL_GPUGraphicsPipeline* corona_pipeline(SDL_GPUTextureFormat format);
    bool ensure(Buffer& b, std::uint32_t bytes, SDL_GPUBufferUsageFlags usage);
    Result<void> upload_library(SDL_GPUCommandBuffer* cmd, const render::LightLibrary& library);
    void draw_ranges(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass, int kind);
    void push_view(SDL_GPUCommandBuffer* cmd) const;
    void push_pixel(SDL_GPUCommandBuffer* cmd, bool darken) const;

    SDL_GPUDevice* device_ = nullptr;
    SDL_GPUGraphicsPipeline* brighten_ = nullptr;
    SDL_GPUGraphicsPipeline* darken_ = nullptr;
    SDL_GPUGraphicsPipeline* glow_ = nullptr;
    std::vector<std::pair<SDL_GPUTextureFormat, SDL_GPUGraphicsPipeline*>> coronas_;
    SDL_GPUShader* corona_vs_ = nullptr;
    SDL_GPUShader* corona_fs_ = nullptr;
    SDL_GPUSampler* linear_ = nullptr;  // clamped, mipmapped: light textures
    SDL_GPUSampler* nearest_ = nullptr; // the distance target

    // The library.
    const render::LightLibrary* library_ = nullptr;
    std::uint64_t version_ = 0;
    Buffer records_, vertices_;
    Textures corona_textures_, lightmaps_;
    SDL_GPUTransferBuffer* library_transfer_ = nullptr;
    std::uint32_t library_transfer_capacity_ = 0;

    // The frame.
    const render::LightFrame* frame_ = nullptr;
    LightCamera camera_{};
    Buffer objects_, blocks_;
    SDL_GPUTransferBuffer* transfer_ = nullptr;
    std::uint32_t transfer_capacity_ = 0;
    std::uint32_t draws_ = 0, corona_slots_ = 0;
};

} // namespace oe::drivers
