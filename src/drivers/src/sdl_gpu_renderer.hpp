#pragma once
// Private SDL backend. Renderer is the platform-independent interface.

#include "oe/drivers/renderer.hpp"

#include "gpu_bloom.hpp"
#include "gpu_common.hpp"
#include "gpu_fog.hpp"
#include "gpu_lamps.hpp"
#include "gpu_lens.hpp"
#include "gpu_lights.hpp"
#include "gpu_precip.hpp"
#include "gpu_sky.hpp"
#include "gpu_smaa.hpp"
#include "gpu_ssr.hpp"
#include "gpu_upscale.hpp"
#include "shaders.generated.hpp"

#include "imgui.h"

#include "oe/render/fire.hpp"
#include "oe/render/slush_map.hpp"
#include "oe/render/water_ripples.hpp"
#include "oe/render/math.hpp"
#include "oe/render/mesh_lod.hpp"
#include "oe/render/mesh_order.hpp"
#include "oe/render/precipitation.hpp"
#include "oe/render/target_highlight.hpp"
#include "oe/render/range_allocator.hpp"
#include "oe/render/texture_streaming.hpp"
#include "oe/render/ui.hpp"
#include "oe/render/weather_textures.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <span>
#include <utility>
#include <vector>

namespace oe::drivers::sdl_gpu {

// Uniform blocks, laid out as in the shaders (std140). SDL_GPU's Vulkan backend binds only the
// first 4096 bytes of one; tools/compile_shaders.py rejects a longer block.
inline constexpr std::size_t kMaxUniformBlock = 4096;
struct LightUniform {
    float position[4];
    float color[4];
    float spot[4];
};
struct LightingUniforms {
    float eye[4];
    float sky_ambient[4];
    float ground_ambient[4];
    float fog_color[4];
    float fog_range[4];
    std::uint32_t light_count[4];
    LightUniform lights[render::kMaxLights];
    std::uint32_t char_count[4]; // x
    float fire_params[4];        // x: vents; y: time (s, wraps); z: water_z_min; w: water_z_span
    float daylight[render::kDaylightColumns][4];
    float view_axes[3][4];
    std::uint32_t cluster_grid[4];
    float cluster_depth[4];
    float cluster_forward[4];
    float lamp_map[4];
    float lamp_params[4];
    float hero_count[4];
    float ground_grid[4];   // xy: origin of the weather grid, zw: 1 / its size
    float ground_params[4]; // x: wetness everywhere (< 0: the grid), y: snow cover, z: rain
    std::uint32_t ground_flags[4]; // x: wet quality, y: 1 puddles, 2 detailed rain, z: snow, w: slush
    float ground_water[4];  // xy: origin of the water mask, zw: 1 / its size (zw 0: none)
    std::uint32_t reflect_flags[4]; // x: SsrSurface bits the shaders write a reflectance for (0: none)
    render::HeroLightGpu hero[render::kMaxHeroLights];
    float ray_projection[4][4];
};
static_assert(sizeof(LightingUniforms) == 96 + 48 * render::kMaxLights + 16 + 16 +
                                              16 * render::kDaylightColumns + 48 + 48 + 32 + 16 + 64 + 16 +
                                              112 * render::kMaxHeroLights + 64);
static_assert(sizeof(LightingUniforms) <= kMaxUniformBlock);
struct FireShapeUniforms {
    float char_sources[2 * render::kMaxCharSources]
                      [4];                          // per source: xyz position, w radius; x amount, y heat
    float fire_vents[3 * render::kMaxFireVents][4]; // per vent: centre, half width; normal, half height;
                                                    // glow, soot
};
static_assert(sizeof(FireShapeUniforms) == 32 * render::kMaxCharSources + 48 * render::kMaxFireVents);
static_assert(sizeof(FireShapeUniforms) <= kMaxUniformBlock);
struct MaterialUniforms {
    float color[4];
    float params[4]; // x: alpha cutoff, y: unlit
    float extra[4];  // water: texture scroll
    float map_uv[4]{};
    float map_flags[4]{};
    // Editor materials (render::SurfaceValues), named as in material_maps.glsl.
    float map_values[4]{};
    float map_shape[4]{};
    float map_glow[4]{};
    float map_coat[4]{};
    float map_look[4]{};
    bool operator==(const MaterialUniforms&) const = default;
};
struct VertexFrameUniforms {
    Mat4 view_projection;
    float params[4]; // x: overlay pull (fraction of the distance)
};
// target_highlight.frag's Highlight block (D-131).
struct HighlightUniforms {
    float eye[4];
    float colour[4]; // rgb: linear, divided by the exposure; a: strength now
};
struct ParticleCameraUniforms {
    Mat4 view_projection;
    float eye[4]; // w: time
    float right[4];
    float up[4];
    float sun_dir[4];
    float sun_color[4];
    float ambient[4];
};
struct ParticleScreenUniforms {
    float screen[4]; // xy: 1 / target size; z: haze scale
    float eye[4];
};
struct WaterUniforms {
    float params[4];   // x: time, y: quality, z: terrain heights bound
    float terrain[4];  // xy: origin, z: 1 / spacing
    float terrain2[4]; // xy: 1 / texture size, z: height scale, w: height offset
    render::RippleGrid ripples;
};
static_assert(sizeof(WaterUniforms) == 2112); // std140, below SDL's 4096 byte limit

inline constexpr SDL_GPUTextureFormat kImageFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
// The scene's distance from the eye (soft particles, scorch marks), and heat haze offsets.
inline constexpr SDL_GPUTextureFormat kHazeFormat = SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT;
// Normal, reflectance and roughness of the shaded surfaces: the third target of the scene pass,
// read by the reflection pass (shaders/ssr_normal.glsl, docs/presentation.md "Reflections").
inline constexpr SDL_GPUTextureFormat kReflectFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
inline constexpr float kFarDistance = 65000; // what the distance target holds where nothing was drawn
inline constexpr std::uint32_t kParticleTextureSize = 256;
inline constexpr float kHazePixels = 6; // the strongest heat haze offset, in pixels at 1080p
// Shadow maps: the cache keeps one depth range for the whole map (32-bit float);
// the dynamic layer fits its range to the casters of each level every frame (16 bits).
inline constexpr SDL_GPUTextureFormat kShadowDynamicFormat = SDL_GPU_TEXTUREFORMAT_D16_UNORM;
inline constexpr float kShadowSlopeBias = 1.5f;
inline constexpr std::uint32_t kWholeMesh = 0xffffffff; // DrawItem::submesh: all submeshes in one draw
// In the proportion the mods' models fill them (with their simpler levels): the first full half ends a block.
inline constexpr std::uint32_t kStaticBlockVertexBytes = 32u << 20;
inline constexpr std::uint32_t kStaticBlockIndexBytes = 10u << 20;
inline constexpr std::uint32_t kSkinnedBlockVertexBytes = 8u << 20;
inline constexpr std::uint32_t kSkinnedBlockIndexBytes = 5u << 18;
inline constexpr std::uint32_t kStagingBytes = 32u << 20;
inline constexpr std::size_t kFlushBytes = std::size_t{256} << 20;
inline constexpr float kAlphaCutoff = 0.5f;
inline constexpr float kMatteCutoff =
    2.0f; // with the opaque shader: looks as an alpha-tested surface (Material::matte)
inline constexpr float kOverlayAlphaCutoff = 0.004f; // overlays: skip pixels that would not change anything
// Overlays are drawn as if closer to the camera by this fraction of their distance (see mesh_vertex.glsl).
inline constexpr float kOverlayPull = 0.002f;
inline constexpr float kUsualLens = 2.07f; // 1 / tan(fov / 2) of render::Camera::kDefaultFov
inline constexpr std::uint32_t kWaveMapSize = 256;
inline constexpr std::uint8_t kMaxOverlayLayers = 8;

inline std::string sdl_error(const char* what) {
    return std::string(what) + ": " + SDL_GetError();
}

inline double ms_since(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
}

// GLSL matrices are column-major: the transpose of our row-major matrix.
inline Mat4 gpu_matrix(const Mat4& m) {
    Mat4 t;
    for (std::size_t i = 0; i < 4; ++i) {
        for (std::size_t j = 0; j < 4; ++j) {
            t.m[j][i] = m.m[i][j];
        }
    }
    return t;
}

inline void set3(float* dst, Vec3 v, float w = 0) {
    dst[0] = v.x;
    dst[1] = v.y;
    dst[2] = v.z;
    dst[3] = w;
}

struct SampleTargets {
    SDL_GPUTexture* hdr_ms = nullptr; // multisampled scene color, or null without MSAA
    SDL_GPUTexture* depth = nullptr;
    SDL_GPUTexture* dist_ms = nullptr; // multisampled distance from the eye, or null without MSAA
    SDL_GPUTexture* reflect_ms = nullptr;
};

struct Target : SampleTargets {
    SDL_GPUTexture* hdr = nullptr;    // resolved (or only) scene color
    SDL_GPUTexture* ldr = nullptr;     // tone-mapped RGBA8, offscreen targets only
    SDL_GPUTexture* dist = nullptr;    // resolved (or only) distance from the eye
    SDL_GPUTexture* haze = nullptr;    // heat haze offsets (particles)
    // Normal, reflectance and roughness of the shaded surfaces (shaders/ssr_normal.glsl), written by the
    // scene pass (cleared to 0: nothing reflects), and its multisampled twin.
    SDL_GPUTexture* reflect = nullptr;
    std::uint32_t width = 0; // of the scene: the output's times the render scale
    std::uint32_t height = 0;
    std::uint32_t out_width = 0, out_height = 0;
};

// A pair of vertex and index buffers that meshes are packed into.
struct Block {
    SDL_GPUBuffer* vertices = nullptr;
    SDL_GPUBuffer* indices = nullptr;
    render::RangeAllocator vertex_room; // in vertices
    render::RangeAllocator index_room;  // in indices
    bool skinned = false;
    bool dedicated = false; // one mesh only (dynamic or oversized)
};

struct GpuMesh {
    std::uint32_t block = 0;
    std::uint32_t first_vertex = 0; // in vertices of the block's layout
    std::uint32_t vertex_count = 0;
    std::uint32_t first_index = 0;
    std::uint32_t vertices_taken = 0, indices_taken = 0; // of the block, levels of detail included
    bool skinned = false;
    bool dynamic = false;
    bool ground = false;
    // All submeshes opaque and contiguous: shadow passes draw the mesh in one call.
    bool shadow_whole = false;
    bool has_glass = false;
    // The submeshes are contiguous in the index buffer, alpha-tested or not: with alpha tests ignored
    // (the dynamic layer at Low) the mesh is one draw.
    bool shadow_contiguous = false;
    std::uint32_t shadow_first = 0, shadow_count = 0; // indices, relative to first_index
    std::vector<render::Submesh> submeshes;
    std::array<std::vector<render::Submesh>, render::kCardLevel> simplified; // levels 1 and up, then the cards
    render::Submesh shadow_lod[render::kMeshLods + 1] =
        {};                 // contiguous ranges for single-draw opaque shadows
    render::LodShape shape; // which level is drawn for which, and the size
    // Of this frame's largest instance: the level of its dynamic shadows. 0: not in view.
    float diameter = 0;
    unsigned level = 0;

    const std::vector<render::Submesh>& parts(unsigned lod) const {
        return lod == 0 ? submeshes : simplified[lod - 1];
    }
    std::vector<render::Material> materials;
    // For texture streaming: the mesh's bounding sphere, and per submesh the model units one repeat
    // of its texture covers (0: unknown, the texture is wanted whole).
    Vec3 center{};
    float radius = 0;
    std::vector<float> texture_size;
};

// A destroyed mesh of a shared block. Its room and its handle are used again once no frame on its way
// can still read them.
struct RetiredMesh {
    std::uint32_t mesh = 0, block = 0;
    std::uint32_t first_vertex = 0, vertices = 0, first_index = 0, indices = 0;
    std::uint64_t frame = 0;
};

// A texture of which only some levels are on the GPU (create_streamed_texture).
struct StreamedTexture {
    std::uint32_t handle = 0;
    std::shared_ptr<render::TextureSource> source;
    SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_INVALID;
    std::uint32_t resident = 0; // the largest level on the GPU
    std::uint32_t lowest = 0;   // the level it starts with and goes back to
    std::uint32_t wanted = 0;   // the largest level a frame asked for, this frame
    std::uint64_t used = 0;     // the last frame that drew it
    std::uint64_t bytes = 0;    // of the resident levels
    bool fetching = false;      // asked the source for its large levels
};

// The answer of a folder dialog, which may come on another thread.
struct FolderChoice {
    std::mutex mutex;
    std::optional<std::string> path;
};

struct DrawItem {
    std::uint32_t mesh;
    std::uint32_t submesh;
    std::uint32_t first_instance;
    std::uint32_t instance_count;
    std::uint8_t level = 0;  // of the mesh's detail (shadow casters: chosen when drawn)
    std::uint64_t order = 0; // what is bound for it: block, then texture (opaque and tested surfaces)
    bool ground = false;     // of an editor material on the ground: material_pipeline
    bool full = false;       // drawn with the full surface shaders: its material has maps, or the frame needs them
    std::uint16_t layer = 0; // of an overlay: its layer, then its order there
    // Ground overlays: a covering material keeps everything of a lower rank off its pixels (order_ground).
    bool solid = false;
    std::uint8_t rank = 1;
};

// A run of opaque triangles in the depth pre-pass, across materials: they do not matter there.
struct DepthItem {
    std::uint32_t mesh, first_index, index_count, first_instance, instance_count;
};

enum Bucket { kStaticOpaque, kSkinnedOpaque, kStaticAlpha, kSkinnedAlpha, kBucketCount };
enum ShadowFormat { kShadowCache, kShadowDynamic, kShadowFormatCount };

struct ShadowTextures {
    SDL_GPUTexture* cache[2] = {};
    SDL_GPUTexture* dynamic = nullptr;
    std::uint32_t resolution = 0, dynamic_resolution = 0, levels = 0;
};

// Which build of the surface shaders draws (shaders/lighting.glsl OE_PLAIN, OE_PHOTO): plain, everything
// (ray tracing, material maps, a mod's shaders), or plain in the photographic style.
inline constexpr int kPlainSurfaces = 0, kFullSurfaces = 1, kPhotoSurfaces = 2, kSurfaceSets = 3;

// Everything that draws into the multisampled scene, except the object lights.
struct ScenePipelines {
    // By set of surface shaders; all but the plain ones are made when a frame first needs them.
    SDL_GPUGraphicsPipeline* pipelines[kSurfaceSets][kBucketCount] = {};
    SDL_GPUGraphicsPipeline* prepass_pipelines[kBucketCount] = {}; // depth only; the alpha-tested discard
    // Static, skinned opaque: depth equal, no write. `dry`: without weather (OE_DRY), not in the full set.
    SDL_GPUGraphicsPipeline* after_prepass_pipelines[kSurfaceSets][2] = {};
    SDL_GPUGraphicsPipeline* dry_pipelines[kSurfaceSets][2] = {};
    SDL_GPUGraphicsPipeline* overlay_pipeline[kSurfaceSets] = {};
    // Ground materials that cover (render::MaterialMaps::solid), and the same without weather; made when used.
    SDL_GPUGraphicsPipeline* cover_pipeline[kSurfaceSets] = {};
    SDL_GPUGraphicsPipeline* cover_dry_pipeline[kSurfaceSets] = {};
    // Their soft edges, with the same slim lighting. Not in the full set, which has material_pipeline.
    SDL_GPUGraphicsPipeline* edge_pipeline[kSurfaceSets] = {};
    SDL_GPUGraphicsPipeline* edge_dry_pipeline[kSurfaceSets] = {};
    SDL_GPUGraphicsPipeline* material_pipeline = nullptr; // the full overlay's, with its own reflection data
    SDL_GPUGraphicsPipeline* detail_pipeline[kSurfaceSets] = {};
    SDL_GPUGraphicsPipeline* water_pipeline[kSurfaceSets] = {};
    // The target highlight (D-131): static, skinned; blended over the scene's own surfaces.
    SDL_GPUGraphicsPipeline* highlight_pipelines[2] = {};
    SDL_GPUGraphicsPipeline* sky_pipeline = nullptr; // where nothing was drawn
    void release(SDL_GPUDevice* device);
};

class SdlGpuRenderer final : public Renderer {
  public:
    ~SdlGpuRenderer() override;

    Result<void> init(const RendererConfig& config);

    std::string backend() const override { return SDL_GetGPUDeviceDriver(device_); }
    void poll_input(InputFrame& input) override;
    void debug_ui_begin() override;
    void set_debug_ui_visible(bool visible) override;
    void update_detail_sampler();
    Result<std::uint64_t> draw_to_view(std::uint32_t view, const render::FrameParams& frame,
                                       const render::DrawList& list, std::uint32_t width,
                                       std::uint32_t height, const render::ShadowFrame* shadows) override;
    Result<void> draw_ui() override;
    Result<model::Image> ui_to_image() override;
    void set_title(const char* title) override {
        if (window_) {
            SDL_SetWindowTitle(window_, title);
        }
    }
    void capture_mouse(bool on) override {
        if (window_) {
            SDL_SetWindowRelativeMouseMode(window_, on);
        }
    }
    std::uint32_t create_cursor(model::Image image, int hot_x, int hot_y) override;
    void show_cursor(bool show, std::uint32_t id = 0) override;
    void set_text_input(bool on) override {
        if (!window_) {
            return;
        }
        if (on) {
            // Asked again each frame: the debug HUD may have turned it off.
            if (!SDL_TextInputActive(window_)) {
                SDL_StartTextInput(window_);
            }
            text_input_ = true;
        } else if (text_input_) {
            SDL_StopTextInput(window_);
            text_input_ = false;
        }
    }
    void drawable_size(std::uint32_t& width, std::uint32_t& height) const override;

    Result<std::uint32_t> create_texture(const model::Texture& texture, bool srgb) override;
    void set_movie_texture(std::uint32_t original, std::uint32_t replacement) override {
        auto found = std::ranges::find_if(movies_, [original](const auto& m) { return m.first == original; });
        if (found != movies_.end()) {
            if (replacement) found->second = replacement;
            else movies_.erase(found);
        } else if (replacement) {
            movies_.emplace_back(original, replacement);
        }
    }
    void destroy_texture(std::uint32_t texture) override;
    Result<std::uint32_t> create_streamed_texture(std::shared_ptr<render::TextureSource> source,
                                                  bool srgb = true) override;
    std::uint64_t stream_ui_image(std::uint32_t handle) const override {
        return handle < textures_.size() ? reinterpret_cast<std::uintptr_t>(textures_[handle]) : 0;
    }
    Result<std::uint32_t> create_stream_texture(std::uint32_t width, std::uint32_t height, bool srgb) override;
    void update_stream_texture(std::uint32_t texture, std::span<const std::uint8_t> rgba) override;
    void destroy_mesh(std::uint32_t mesh) override;
    void release_scene() override;
    Result<std::uint64_t> create_ui_image(const model::Image& image) override;
    void destroy_ui_image(std::uint64_t image) override;
    std::string clipboard() override;
    void set_clipboard(const std::string& text) override;
    void choose_folder(const std::string& start) override;
    void choose_file(const std::string& start, const char* kind, const char* extension) override;
    std::optional<std::string> take_chosen_folder() override;
    Result<std::uint32_t> create_texture(const model::Image& image, bool srgb) override;
    Result<std::uint32_t> create_mesh(const render::RenderMesh& mesh, bool dynamic) override;
    void update_vertices(std::uint32_t mesh, std::span<const render::Vertex> vertices) override;
    Result<std::uint32_t> allocate_bones(std::uint32_t count) override;
    std::span<const float> bone_rows() const override { return bone_rows_; }
    void update_bones(std::uint32_t first, std::span<const Mat4> bones) override;

    Result<void> draw(const render::FrameParams& frame, const render::DrawList& list,
                      const render::ShadowFrame* shadows) override;
    Result<model::Image> draw_to_image(const render::FrameParams& frame, const render::DrawList& list,
                                       std::uint32_t width, std::uint32_t height,
                                       const render::ShadowFrame* shadows) override;
    Result<void> draw_and_wait(const render::FrameParams& frame, const render::DrawList& list,
                               std::uint32_t width, std::uint32_t height,
                               const render::ShadowFrame* shadows) override;
    const FrameStats& stats() const override { return stats_; }
    ClusterStats cluster_stats() override { return gpu_lights_.read_clusters(); }
    void set_wait_for_gpu(bool wait) override { wait_for_gpu_ = wait; }
    void set_pipelined(bool pipelined) override { pipelined_ = pipelined; }
    bool pipelined_ = false;
    SDL_GPUFence* previous_fence_ = nullptr; // of the frame before (pipelined_)
    void set_vsync(bool vsync) override {
        if (!window_) {
            return;
        }
        if (vsync) {
            SDL_SetGPUSwapchainParameters(device_, window_, SDL_GPU_SWAPCHAINCOMPOSITION_SDR,
                                          SDL_GPU_PRESENTMODE_VSYNC);
            return;
        }
        for (auto mode : {SDL_GPU_PRESENTMODE_IMMEDIATE, SDL_GPU_PRESENTMODE_MAILBOX}) {
            if (SDL_WindowSupportsGPUPresentMode(device_, window_, mode)) {
                SDL_SetGPUSwapchainParameters(device_, window_, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, mode);
                return;
            }
        }
    }
    Result<void> set_msaa_samples(std::uint32_t requested) override;
    void set_render_scale(float scale) override {
        render_scale_ = scale > 0 ? std::clamp(scale, 0.25f, 1.0f) : 1.0f;
    }
    // A side of the scene's textures for a side of the output.
    std::uint32_t scaled(std::uint32_t side) const {
        return std::max(1u,
                        static_cast<std::uint32_t>(std::lround(static_cast<float>(side) * render_scale_)));
    }
    std::uint32_t msaa_samples() const override { return 1u << static_cast<unsigned>(samples_); }
    bool depth_prepass() const override { return depth_prepass_; }
    void set_depth_prepass(bool enabled) override { depth_prepass_ = enabled; }

  private:
    SDL_GPUShader* make_shader(const shaders::ShaderCode& code, SDL_GPUShaderStage stage);
    // kPlainSurfaces: every pipeline; the other sets: the surface pipelines only.
    Result<void> create_pipelines(int surfaces = kPlainSurfaces);
    Result<void> create_cover_pipelines(int surfaces);
    void order_ground();
    // The set for surfaces without material maps; those with maps always take the full set.
    int surfaces_for(const render::FrameParams& frame) const;
    int overlay_layer(const DrawItem& item) const;
    static bool mapped(const render::Material& m) {
        return m.maps.used();
    }
    Result<void> create_shadow_pipelines();
    // Makes the mesh, shadow, tone-mapping and interface pipelines again, with the current mod shaders.
    Result<void> rebuild_core_pipelines();
    void release_core_pipelines();
    void reload_mod_shaders(ModShaderSet set) override;
    const std::vector<ModShaderMessage>& mod_shader_messages() const override { return mods_.messages; }
    GpuModState mods_;
    SDL_GPUGraphicsPipeline* tonemap_pipeline(SDL_GPUTextureFormat format);
    SDL_GPUSampleCount supported_samples(std::uint32_t requested) const;
    Result<void> ensure_target(Target& target, std::uint32_t width, std::uint32_t height, bool offscreen);
    void release_target(Target& target);
    void release_samples(SampleTargets& t);
    bool create_samples(SampleTargets& t, std::uint32_t width, std::uint32_t height);

    // Loading-time uploads, recorded into a command buffer submitted before the next frame.
    SDL_GPUCopyPass* upload_pass();
    bool stage_upload(const void* data, std::uint32_t size, SDL_GPUTransferBuffer*& buffer,
                      std::uint32_t& offset);
    void upload_buffer(SDL_GPUBuffer* buffer, std::uint32_t offset, const void* data, std::uint32_t size,
                       bool cycle);
    Result<void> flush_uploads();
    Result<std::uint32_t> upload_texture(const model::Texture& texture, SDL_GPUTextureFormat format,
                                         std::uint32_t levels, SDL_GPUTextureUsageFlags usage);
    Result<std::uint32_t> allocate_block(bool skinned, std::uint32_t vertex_bytes, std::uint32_t index_bytes,
                                         bool dedicated);

    // Per-frame data.
    Result<void> upload_frame_data(SDL_GPUCommandBuffer* cmd, const render::DrawList& list,
                                   const render::ShadowFrame* shadows, const render::LampFrame* lamps,
                                   const render::HeroFrame* heroes,
                                   const render::EmergencyShadowFrame* vehicles,
                                   const render::DrawList* highlight);
    bool ensure_buffer(SDL_GPUBuffer*& buffer, std::uint32_t& capacity, std::uint32_t needed,
                       SDL_GPUBufferUsageFlags usage);
    bool ensure_transfer(SDL_GPUTransferBuffer*& buffer, std::uint32_t& capacity, std::uint32_t needed);
    void choose_detail(const render::DrawList& list, const Mat4& view, float focal, bool shadows,
                       render::LodList& out);
    Result<void> record_scene(SDL_GPUCommandBuffer* cmd, const Target& target,
                              const render::FrameParams& frame, const render::DrawList& list,
                              const render::ShadowFrame* shadows);
    ImDrawData* end_ui_frame();
    void record_imgui(SDL_GPUCommandBuffer* cmd, ImDrawData* draw_data, SDL_GPUTexture* output,
                      SDL_GPULoadOp load);
    // The last command of `cmd` must have written `texture` (width x height, 4 bytes a pixel).
    Result<model::Image> submit_and_download(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* texture,
                                             std::uint32_t width, std::uint32_t height);
    Result<void> record_offscreen(SDL_GPUCommandBuffer* cmd, const Target& target,
                                  const render::FrameParams& frame, const render::DrawList& list,
                                  std::uint32_t width, std::uint32_t height,
                                  const render::ShadowFrame* shadows);

    // Shadows.
    Result<void> ensure_shadow_textures(SDL_GPUCommandBuffer* cmd, std::uint32_t resolution,
                                        std::uint32_t dynamic_resolution, std::uint32_t levels);
    void release_shadow_textures();
    void clear_depth_layers(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* texture, std::uint32_t layers);
    void record_shadows(SDL_GPUCommandBuffer* cmd, const render::ShadowFrame& shadows);
    // Draws `items` with the pipeline bound; materials and textures per item.
    void draw_depth(SDL_GPURenderPass* pass, const std::vector<DepthItem>& items);
    enum class MapBindings { Mesh, Detail, Water, None };
    void draw_items(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd, std::span<const DrawItem> items,
                    bool bind_materials, float alpha_cutoff, int only_layer = -1,
                    MapBindings maps = MapBindings::Mesh);
    void bind_shadow_maps(SDL_GPURenderPass* pass, const render::ShadowFrame* shadows);
    std::string adapter_name() const override;
    void set_ray_occlusion(std::span<const Vec2> cells, Vec2 origin, float step, std::uint32_t side) override;
    Result<void> set_terrain_heights(const render::HeightTexture& heights) override;
    void draw_casters(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd, const render::DrawList& list,
                      std::uint32_t base, const Mat4& view_projection, ShadowFormat format,
                      bool alpha_test = true);
    Result<void> record_tonemap(SDL_GPUCommandBuffer* cmd, const Target& target, SDL_GPUTexture* output,
                                SDL_GPUTextureFormat format, std::uint32_t width, std::uint32_t height,
                                const render::FrameParams& frame);
    // Interface: vertices and indices uploaded before the tone-mapping pass, drawn in it.
    SDL_GPUGraphicsPipeline* ui_pipeline(SDL_GPUTextureFormat format);
    Result<void> upload_ui(SDL_GPUCommandBuffer* cmd, const render::UiDrawList& ui);
    void record_ui(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd, const render::UiDrawList& ui,
                   std::uint32_t width, std::uint32_t height);
    // Particles: the texture array, the per-frame upload and the pass after the scene.
    Result<void> create_particle_resources();
    Result<void> upload_particles(SDL_GPUCommandBuffer* cmd, const render::ParticleFrame& particles);
    void record_particles(SDL_GPUCommandBuffer* cmd, const Target& target, const render::FrameParams& frame,
                          const render::ParticleFrame& particles);

    std::shared_ptr<Window> shared_window_;
    SDL_Window* window_ = nullptr;
    struct Press {
        float x = 0, y = 0; // window coordinates where the button went down
        bool down = false;
    };
    ScrollTurn scroll_turn_;
    Press press_[2]; // left, right: for telling clicks from drags
    std::vector<SDL_Cursor*> cursors_;
    std::uint32_t cursor_id_ = 0;
    bool cursor_shown_ = true;
    bool wait_for_gpu_ = false;
    SDL_GPUDevice* device_ = nullptr;
    bool material_maps_used_ = false; // a mesh of the scene has a surface or response map
    bool depth_prepass_ = true;
    ScenePipelines scene_;
    SDL_GPUTextureFormat hdr_format_ = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
    SDL_GPUTextureFormat dist_format_ = SDL_GPU_TEXTUREFORMAT_R16_FLOAT;
    SDL_GPUGraphicsPipeline* particle_pipeline_ = nullptr;
    SDL_GPUTexture* particle_textures_ = nullptr; // 2D array, render::build_particle_textures
    SDL_GPUBuffer* particle_emitters_ = nullptr;
    std::uint32_t particle_emitter_capacity_ = 0;
    SDL_GPUBuffer* particle_profiles_ = nullptr;
    std::uint32_t particle_profile_capacity_ = 0;
    std::weak_ptr<const render::ParticleLibrary> particle_library_;
    SDL_GPUBuffer* particle_blocks_ = nullptr;
    std::uint32_t particle_block_capacity_ = 0;
    SDL_GPUTransferBuffer* particle_transfer_ = nullptr;
    std::uint32_t particle_transfer_capacity_ = 0;
    bool haze_this_frame_ = false;
    GpuLights gpu_lights_;
    GpuLamps gpu_lamps_;
    GpuBloom gpu_bloom_;
    GpuFog gpu_fog_;
    GpuPrecip gpu_precip_;
    GpuSmaa gpu_smaa_;
    GpuUpscale gpu_upscale_;
    float render_scale_ = 1;
    GpuSsr gpu_ssr_;
    GpuLens gpu_lens_;
    SDL_GPUTexture* lens_picture_ = nullptr; // this scene through the lens; null: target.hdr
    bool lens_coronas_ = false;              // the coronas are in lens_picture_
    // Runs the lens on the scene (FrameParams::lens), before the bloom.
    Result<void> record_lens(SDL_GPUCommandBuffer* cmd, const Target& target, const render::FrameParams& frame);
    static LensView lens_view(const Target& target, const render::FrameParams& frame);
    GpuSky gpu_sky_;
    bool sky_ready_ = false; // this frame has a sky map
    bool fog_this_frame_ = false;
    float bloom_strength_ = 0;
    void record_lamp_heights(SDL_GPUCommandBuffer* cmd);
    void record_hero_shadows(SDL_GPUCommandBuffer* cmd, const render::HeroFrame& heroes);
    void record_vehicle_shadows(SDL_GPUCommandBuffer* cmd, const render::EmergencyShadowFrame& shadows);
    std::size_t hero_base_ = 0;    // of the hero lights' renders in shadow_bases_
    std::size_t vehicle_base_ = 0; // of the vehicles' emergency shadows
    std::size_t lamp_base_ = 0;    // of the lamp map's renders in shadow_bases_
    std::size_t highlight_base_ = 0; // of the target highlight's instances (D-131)
    SDL_GPUTexture* wave_map_ = nullptr;
    SDL_GPUTexture* terrain_heights_ = nullptr; // R16 UNORM, or 1 x 1 until set
    // Small RGBA8 textures for the weather grid and water mask. `held_*` are the bytes as last given.
    struct GroundTexture {
        SDL_GPUTexture* texture = nullptr;
        std::uint32_t width = 0, height = 0;
        std::vector<std::uint8_t> held_r, held_g, held_b;
    };
    SDL_GPUTexture* slush_ = nullptr;
    std::uint64_t slush_generation_ = 0, slush_revision_ = 0;
    std::vector<unsigned> slush_dirty_;
    SDL_GPUTransferBuffer* slush_transfer_ = nullptr;
    std::uint32_t slush_capacity_ = 0;
    void upload_tracks(SDL_GPUCommandBuffer* cmd, const render::SlushMap* map);
    GroundTexture ground_grid_, water_mask_; // water_mask_: r 255 on water
    // The tiling noise and the rain-ring flipbook (render/weather_textures.hpp), made once.
    SDL_GPUTexture* weather_maps_ = nullptr;
    bool weather_textures_tried_ = false;
    SDL_GPUSampler* weather_wrap_ = nullptr; // bilinear, repeating, no mips
    SDL_GPUTexture* make_static_texture(SDL_GPUCommandBuffer* cmd, const std::vector<std::uint8_t>& rgba,
                                        std::uint32_t size, std::uint32_t layers);
    bool ground_any_wet_ = false, ground_any_snow_ = false, slush_any_ = false;
    void upload_ground_texture(SDL_GPUCommandBuffer* cmd, GroundTexture& t, std::uint32_t width,
                               std::uint32_t height, const std::uint8_t* r, const std::uint8_t* g,
                               bool& any_r, bool& any_g, const std::uint8_t* b = nullptr);
    void upload_ground(SDL_GPUCommandBuffer* cmd, const render::GroundWeatherFrame& ground);
    SDL_GPUTextureSamplerBinding sky_binding() const;
    WaterUniforms water_{};
    SDL_GPUSampler* clamp_linear_ = nullptr;
    SDL_GPUSampler* ui_sampler_ = nullptr; // the same with mipmaps
    std::vector<DrawItem> glass_items_;
    std::vector<std::pair<float, DrawItem>> glass_order_; // scratch: squared distance, pane
    void sort_glass(const render::FrameParams& frame, const render::DrawList& list);
    std::vector<DrawItem> overlay_items_;
    std::vector<DrawItem> detail_items_;
    std::vector<DrawItem> water_items_;
    std::vector<std::pair<SDL_GPUTextureFormat, SDL_GPUGraphicsPipeline*>> tonemap_pipelines_;
    SDL_GPUShader* fullscreen_vs_ = nullptr;
    SDL_GPUShader* tonemap_fs_ = nullptr;
    std::vector<std::pair<SDL_GPUTextureFormat, SDL_GPUGraphicsPipeline*>> ui_pipelines_;
    SDL_GPUShader* ui_vs_ = nullptr;
    SDL_GPUShader* ui_fs_ = nullptr;
    SDL_GPUBuffer* ui_vertices_ = nullptr;
    SDL_GPUBuffer* ui_indices_ = nullptr;
    std::uint32_t ui_vertex_capacity_ = 0, ui_index_capacity_ = 0;
    SDL_GPUTransferBuffer* ui_transfer_ = nullptr;
    std::uint32_t ui_transfer_capacity_ = 0;
    bool ui_uploaded_ = false; // this frame's interface is in the buffers
    SDL_GPUSampler* sampler_ = nullptr;
    SDL_GPUSampler* detail_sampler_ = nullptr;
    SDL_GPUSampler* tile_sampler_ = nullptr;        // as sampler_, clamped (Material::clamp_texture)
    SDL_GPUSampler* detail_tile_sampler_ = nullptr; // as detail_sampler_, clamped
    SDL_GPUSamplerCreateInfo material_sampler_info_{};
    DetailDebug::Sampling applied_sampling_;
    SDL_GPUSampler* frame_sampler_ = nullptr;
    // The stencil says which ground is covered by a material (docs/presentation.md "Ground materials").
    SDL_GPUTextureFormat depth_format_ = SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT;
    bool stencil_ = true;
    SDL_GPUSampleCount samples_ = SDL_GPU_SAMPLECOUNT_1;
    bool srgb_images_ = true; // sRGB textures can be mipmap targets
    Target window_target_;
    Target image_target_;
    // Kept between calls: a run without a window reads a picture back every frame, and making and
    // freeing these each time runs some drivers out of memory.
    SDL_GPUTransferBuffer* download_ = nullptr;
    std::uint32_t download_capacity_ = 0;
    SDL_GPUTexture* ui_picture_ = nullptr;
    std::uint32_t ui_picture_width_ = 0, ui_picture_height_ = 0;
    std::vector<SDL_GPUTexture*> textures_; // handle = index; 0 is plain white
    std::vector<StreamedTexture> streamed_;
    std::vector<std::int32_t> streamed_of_; // handle -> index into streamed_, -1: none
    std::uint64_t streamed_bytes_ = 0;
    bool stream_settled_ = false;                    // the last look at the textures found nothing to upload
    std::uint32_t stream_waited_ = 0;                // frames since
    std::uint64_t streaming_budget_ = 2048ull << 20; // OE_TEXTURE_BUDGET_MB
    std::uint64_t stream_frame_ = 0;
    void stream_textures(const render::FrameParams& frame, const render::DrawList& list, std::uint32_t height,
                         std::uint64_t upload_limit);
    bool set_resident(StreamedTexture& s, std::uint32_t level, bool wait);
    std::optional<std::uint32_t> shrink_texture(const StreamedTexture& s, std::uint32_t level);
    std::size_t own_textures_ = 0;          // the renderer's own come first and stay
    // Textures whose pixels change (create_stream_texture): each has a transfer buffer of one picture,
    // filled by update_stream_texture() and copied to the texture at the start of the next frame.
    struct StreamTexture {
        std::uint32_t handle = 0;
        std::uint32_t width = 0, height = 0;
        SDL_GPUTransferBuffer* transfer = nullptr;
        bool dirty = false; // holds a picture the texture does not have yet
    };
    std::vector<std::pair<std::uint32_t, std::uint32_t>> movies_;
    SDL_GPUTexture* material_texture(std::uint32_t handle) const {
        for (const auto& [source, replacement] : movies_) {
            if (handle == source) {
                handle = replacement;
                break;
            }
        }
        return handle < textures_.size() && textures_[handle] ? textures_[handle] : textures_[0];
    }
    std::vector<StreamTexture> stream_textures_;
    void upload_stream_textures(SDL_GPUCommandBuffer* cmd);
    void release_stream_texture(std::uint32_t handle);
    std::vector<Block> blocks_;
    std::vector<GpuMesh> meshes_;
    std::deque<RetiredMesh> retired_;
    std::vector<std::uint32_t> free_meshes_, free_blocks_; // handles to use again
    std::uint64_t mesh_frame_ = 0;
    void reuse_retired();
    std::uint32_t keep_mesh(GpuMesh&& mesh);

    // Loading-time uploads.
    SDL_GPUCommandBuffer* upload_cmd_ = nullptr;
    SDL_GPUCopyPass* upload_pass_ = nullptr;
    SDL_GPUTransferBuffer* staging_ = nullptr;
    std::uint32_t staging_used_ = 0;
    std::size_t pending_upload_bytes_ = 0;
    std::vector<SDL_GPUTexture*> pending_mipmaps_;

    // Per-frame buffers.
    SDL_GPUBuffer* instances_ = nullptr;
    std::uint32_t instance_capacity_ = 0;
    SDL_GPUTransferBuffer* instance_transfer_ = nullptr;
    std::uint32_t instance_transfer_capacity_ = 0;
    std::uint32_t ray_texture_ = 0xffffffff;
    SDL_GPUBuffer* ray_buffer_ = nullptr; // sky occlusion cells; ray_side_ 0: none
    SDL_GPUBuffer* ray_dummy_ = nullptr;  // bound while there are none
    std::uint32_t ray_bytes_ = 0;
    Vec2 ray_origin_{};
    float ray_scale_ = 0;
    std::uint32_t ray_side_ = 0;
    SDL_GPUBuffer* bones_ = nullptr;
    std::uint32_t bone_capacity_ = 0; // bytes
    SDL_GPUTransferBuffer* bone_transfer_ = nullptr;
    std::uint32_t bone_transfer_capacity_ = 0;
    std::vector<float> bone_rows_;                              // CPU copy: 12 floats per bone
    std::uint32_t bones_dirty_begin_ = 0, bones_dirty_end_ = 0; // in bones
    bool bones_reupload_ = false;
    std::vector<DrawItem> buckets_[kBucketCount];
    std::vector<DrawItem> ground_items_; // opaque terrain, roads and building floors
    std::vector<DrawItem> ground_overlays_, ground_covers_;
    std::vector<DepthItem> depth_items_[2];                 // static, skinned
    render::LodList scene_detail_, highlight_detail_;       // the frame's instances by level of detail
    std::vector<DrawItem> highlight_buckets_[kBucketCount]; // the target highlight's, the same buckets

    // Shadows.
    SDL_GPUGraphicsPipeline* shadow_pipelines_[kShadowFormatCount][kBucketCount] = {};
    SDL_GPUGraphicsPipeline* shadow_clear_ = nullptr;
    SDL_GPUSampler* shadow_wrap_ = nullptr;         // cache: toroidal addressing
    SDL_GPUSampler* shadow_clamp_ = nullptr;        // dynamic layer
    SDL_GPUTexture* shadow_dummy_ = nullptr;        // bound while shadows are off
    SDL_GPUTexture* hero_atlas_ = nullptr;          // the hero lights' shadow maps
    SDL_GPUTexture* vehicle_atlas_ = nullptr;       // emergency lamps' shadows, kept between frames
    std::uint32_t black_ = 0;                       // handle of a black texel: nothing to reflect
    std::uint32_t burn_texture_ = 0xffffffff;
    std::uint32_t reflection_texture_ = 0xffffffff; // this frame's (FrameParams)
    std::vector<LiveLightGpu> extra_lights_;        // this frame's lights for the grid besides lamps
    SDL_GPUTextureFormat shadow_cache_format_ = kShadowDynamicFormat;
    ShadowTextures shadow_;
    std::vector<std::uint32_t> shadow_bases_; // first instance of each shadow render in the instance buffer
    std::vector<DrawItem> caster_buckets_[kBucketCount];
    render::ShadowUniforms no_shadows_{};

    FrameStats stats_;
    bool debug_ui_enabled_ = false;
    bool debug_ui_visible_ = true; // editor always accepts input
    bool debug_ui_frame_begun_ = false;
    bool debug_ui_drawn_ = false; // the last frame drew ImGui: only then may it take the input
    bool text_input_ = false;     // set_text_input(true) is in force
    std::string debug_ui_ini_path_;
    Target view_targets_[kViews];
    std::vector<SDL_GPUTexture*> ui_images_;
    std::vector<SDL_GPUTexture*> dead_ui_images_; // destroyed, freed when the next frame begins
    // Shared with a dialog that may answer after the renderer is gone.
    std::shared_ptr<FolderChoice> folder_ = std::make_shared<FolderChoice>();
};

} // namespace oe::drivers::sdl_gpu
