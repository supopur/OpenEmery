#pragma once
// Screen-space reflections on the GPU (graphics plan stage 5, D-125, docs/presentation.md
// "Reflections"): five kinds of full-screen pass over the resolved scene.
//   1. the depth pyramid (ssr_hiz.frag): the nearest depth per cell, up to five levels, the first at
//      the trace's size (the frame divided by SsrParams::divide);
//   2. the trace (ssr_trace.frag): one pixel of each block per frame, walked through the pyramid;
//   3. the resolve (ssr_resolve.frag): a light blur and the reflection buffer's own short history;
//   4. the composite (ssr_composite.frag): added to the lit scene (the scene target, blended), before
//      bloom and tone mapping.
// Only the reflection buffer has a history: the shown picture never does (D-120).

#include "oe/core/result.hpp"
#include "oe/render/frame.hpp"

#include <SDL3/SDL_gpu.h>

#include <cstdint>
#include <vector>

namespace oe::drivers {

// As ssr_common.glsl's block: 16 vectors.
struct SsrUniforms {
    float eye[4];
    float forward[4];
    float right[4];
    float up[4];
    float proj_right[4];
    float proj_up[4];
    float prev_eye[4];
    float prev_forward[4];
    float prev_proj_right[4];
    float prev_proj_up[4];
    float sky[4];
    float sizes[4];
    float trace[4];
    float shade[4];
    float mode[4];
    float pass_size[4];
};
static_assert(sizeof(SsrUniforms) == 256);

// What the passes read: the textures of the frame's target, all of its size.
struct SsrInput {
    SDL_GPUTexture* scene = nullptr;    // the lit HDR scene, resolved; the composite adds to it
    SDL_GPUTexture* distance = nullptr; // distance from the eye, resolved
    SDL_GPUTexture* reflect = nullptr;  // RGBA8 normal, reflectance, roughness (shaders/ssr_normal.glsl); may be null
    std::uint32_t width = 0, height = 0;
};

class GpuSsr {
  public:
    // `linear` and `nearest` clamp to the edge and are owned by the caller; `scene_format` is the
    // scene target's (the composite blends onto it).
    Result<void> create(SDL_GPUDevice* device, SDL_GPUSampler* linear, SDL_GPUSampler* nearest,
                        SDL_GPUTextureFormat scene_format);
    void release();

    // Records the passes for a frame. Returns false and records nothing when there is nothing to
    // do: SsrParams off, an orthographic camera (the passes assume a perspective one), or no
    // reflection target while SsrParams::depth_only is off.
    bool run(SDL_GPUCommandBuffer* cmd, const SsrInput& input, const render::FrameParams& frame);

    std::uint32_t memory() const; // bytes of the pyramid, the trace and the two resolve textures

  private:
    bool ensure(std::uint32_t trace_width, std::uint32_t trace_height, std::uint32_t levels);
    void release_targets();
    void pass(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* target, SDL_GPUGraphicsPipeline* pipeline,
              const SDL_GPUTextureSamplerBinding* samplers, std::uint32_t sampler_count,
              const SsrUniforms& uniforms, std::uint32_t width, std::uint32_t height);

    SDL_GPUDevice* device_ = nullptr;
    SDL_GPUSampler* linear_ = nullptr;
    SDL_GPUSampler* nearest_ = nullptr;
    SDL_GPUGraphicsPipeline* hiz_ = nullptr;
    SDL_GPUGraphicsPipeline* trace_ = nullptr;
    SDL_GPUGraphicsPipeline* resolve_ = nullptr;
    SDL_GPUGraphicsPipeline* composite_ = nullptr;
    std::vector<SDL_GPUTexture*> pyramid_;  // R16F, level 0 first
    SDL_GPUTexture* trace_texture_ = nullptr; // RGBA16F, the trace's size
    SDL_GPUTexture* resolved_[2] = {};        // RGBA16F, the trace's size; one is last frame's
    std::uint32_t trace_width_ = 0, trace_height_ = 0;
    std::uint32_t current_ = 0;       // which resolved_ texture this frame writes
    bool have_history_ = false;       // the other resolved_ texture holds the last frame's result
    std::uint32_t frames_ = 0;
    std::uint32_t last_width_ = 0, last_height_ = 0;
    SsrUniforms previous_{};          // the last frame's camera
};

} // namespace oe::drivers
