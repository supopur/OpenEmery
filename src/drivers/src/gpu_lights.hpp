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
//
// The better look adds lights that shine on the surroundings: before the scene pass compute passes
// decide which are lit (cluster_expand.comp) and list, per cell of the ground, those that reach it
// (ground_bin.comp); the mesh shaders light each pixel from its cell's list (lighting.glsl). Frames
// with fog or beams also list them per tile and depth slice of the view (cluster_bin.comp).

#include "oe/core/math.hpp"
#include "oe/core/result.hpp"
#include "oe/drivers/renderer.hpp"
#include "oe/render/lights.hpp"

#include <SDL3/SDL.h>

#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace oe::drivers {

struct LightViewUniforms;

// The light grid, as in shaders/cluster_common.glsl.
inline constexpr std::uint32_t kClusterSlices = 24, kClusterCapacity = 64;
inline constexpr float kClusterNear = 200, kClusterFar = 60000; // view depth where the slices lie
inline constexpr float kClusterScale = 24 / 8.2288187f;         // kClusterSlices / log2(far / near)
// The ground grid (GROUND_* there).
inline constexpr std::uint32_t kGroundCapacity = 64, kGroundBlock = 8;

// A light of the frame in world space, as the shaders read it (LiveLight).
struct LiveLightGpu {
    float position[3] = {};
    float range = 0;
    float direction[3] = {0, 0, -1};
    float cone_cos = -2;     // all round
    float color[3] = {};     // linear, times intensity
    float softening = 0.01f; // of the falloff: part of range^2
    float shadow[4] = {};    // a vehicle's: where its shadows are cast from, and its tile + 1
};
static_assert(sizeof(LiveLightGpu) == 64);
inline constexpr std::uint32_t kLightBoundsBytes = 48; // LightBounds

// What the light shaders need of the camera and the frame.
struct LightCamera {
    Mat4 view_projection; // as the GPU takes it (column-major)
    Vec3 eye, right, up;
    float fog_start = 1e30f, fog_end = 1e31f;
    std::uint32_t width = 1, height = 1; // of the scene's targets
    float focal = 1;                     // focal length in pixels
};

class GpuLights {
  public:
    // The formats of the scene pass (colour, distance, depth, reflection data).
    struct Formats {
        SDL_GPUTextureFormat hdr, distance, depth, reflect;
        SDL_GPUSampleCount samples;
    };

    Result<void> create(SDL_GPUDevice* device, const Formats& formats);
    // Replace the pipelines that draw into the multisampled scene, retaining the light library.
    Result<void> create_polygons(const Formats& formats);
    void release();

    // Before the frame's render passes. False: nothing to draw (or it could not be uploaded).
    // `extras`: further lights for the grid (fire); used only when the frame has surface lights.
    // `volume`: the frame draws fog or beams, which need the lights along the view rays too.
    Result<void> upload(SDL_GPUCommandBuffer* cmd, const render::LightFrame* frame, const LightCamera& camera,
                        std::span<const LiveLightGpu> extras, bool volume);
    bool active() const { return frame_ != nullptr; }

    // Fills the light grid, after upload() and before the passes that read it.
    void record_clusters(SDL_GPUCommandBuffer* cmd, const std::array<Vec4, render::kRayVehicles>& links,
                         float headlight_fog);
    bool clustered() const { return clustered_; }
    std::uint32_t tile_size() const { return tile_size_; }
    std::uint32_t ground_shape() const { return ground_shape_.packed(); }
    std::uint32_t tiles_x() const { return tiles_x_; }
    std::uint32_t tiles_y() const { return tiles_y_; }
    // The grid for the mesh shaders' three storage buffers (bound also when it is off).
    void bind_clusters(SDL_GPURenderPass* pass) const;
    // The same for a vertex shader (drops lit in the air).
    void bind_clusters_vertex(SDL_GPURenderPass* pass) const;
    // The screen grid instead, for the fog; only in a frame uploaded with `volume`.
    void bind_volume(SDL_GPURenderPass* pass) const;

    // In the scene pass, after the surfaces and overlays.
    void record_polygons(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass);
    // A pass of its own into `hdr`, reading the scene's `distance`.
    void record_glow(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* hdr, SDL_GPUTexture* distance);
    // In the tone-mapping pass, into a target of `format`; `bloom`: once more, into the bloom's
    // first level, in linear light.
    Result<void> record_coronas(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass, SDL_GPUTexture* distance,
                                SDL_GPUTextureFormat format, bool bloom = false);

    ClusterStats read_clusters(); // see Renderer::cluster_stats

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
    SDL_GPUGraphicsPipeline* corona_pipeline(SDL_GPUTextureFormat format, bool bloom);
    bool ensure(Buffer& b, std::uint32_t bytes, SDL_GPUBufferUsageFlags usage, bool exact = false);
    Result<void> upload_library(SDL_GPUCommandBuffer* cmd, const render::LightLibrary& library);
    Result<void> create_compute();
    LightViewUniforms view_uniforms() const;
    void draw_ranges(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass, int kind);
    void push_view(SDL_GPUCommandBuffer* cmd) const;
    void push_pixel(SDL_GPUCommandBuffer* cmd, int kind) const;

    SDL_GPUDevice* device_ = nullptr;
    SDL_GPUGraphicsPipeline* emissive_ = nullptr;
    SDL_GPUGraphicsPipeline* brighten_ = nullptr;
    SDL_GPUGraphicsPipeline* darken_ = nullptr;
    SDL_GPUGraphicsPipeline* glow_ = nullptr;
    std::vector<std::pair<SDL_GPUTextureFormat, SDL_GPUGraphicsPipeline*>> coronas_;
    SDL_GPUShader* corona_vs_ = nullptr;
    SDL_GPUShader* corona_fs_ = nullptr;
    // read_clusters(): the download under way and what the last one said.
    SDL_GPUTransferBuffer* readback_ = nullptr;
    SDL_GPUFence* readback_fence_ = nullptr;
    std::uint32_t readback_size_ = 0, readback_counts_ = 0;
    ClusterStats cluster_stats_;
    SDL_GPUShader* corona_bloom_fs_ = nullptr;
    SDL_GPUSampler* linear_ = nullptr;  // clamped, mipmapped: light textures
    SDL_GPUSampler* nearest_ = nullptr; // the distance target

    // The library.
    std::uint64_t library_id_ = 0;
    std::uint64_t version_ = 0;
    Buffer records_, vertices_, surfaces_, rules_;
    Buffer texels_; // the lightmaps at kQuadTexels square, RGBA8, for the quad lights of lighting.glsl
    Textures corona_textures_, lightmaps_;
    SDL_GPUTransferBuffer* library_transfer_ = nullptr;
    std::uint32_t library_transfer_capacity_ = 0;

    // The frame.
    const render::LightFrame* frame_ = nullptr;
    LightCamera camera_{};
    Buffer objects_, blocks_, surface_refs_, extras_;
    // The light grids: the frame's lights in world space, per cell or cluster a count and the lights.
    SDL_GPUComputePipeline* expand_ = nullptr;
    SDL_GPUComputePipeline* bin_ = nullptr;
    SDL_GPUComputePipeline* ground_ = nullptr;
    Buffer live_, bounds_, cluster_counts_, cluster_indices_, ground_counts_, ground_indices_;
    bool clustered_ = false, volume_ = false;
    render::GroundGridShape ground_shape_{};
    std::uint32_t tile_size_ = 64;
    std::uint32_t tiles_x_ = 0, tiles_y_ = 0, surface_threads_ = 0, threads_ = 0;
    SDL_GPUTransferBuffer* transfer_ = nullptr;
    std::uint32_t transfer_capacity_ = 0;
    std::uint32_t draws_ = 0, corona_slots_ = 0;
};

} // namespace oe::drivers
