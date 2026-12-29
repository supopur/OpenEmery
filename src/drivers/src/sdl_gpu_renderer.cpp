// Renderer backed by SDL3 and SDL_GPU. See oe/drivers/renderer.hpp.
//
// Frame structure:
//   1. copy pass: the frame's instances (scene and shadow casters) and changed
//      bones go to GPU buffers through transfer buffers that are reused (cycled)
//      every frame;
//   2. shadow passes (render::ShadowFrame): cache rectangles into the cached
//      shadow maps (one depth-only pass per level, each rectangle cleared and drawn
//      with a viewport and scissor), then the dynamic layer, one cleared pass per
//      level with moving casters;
//   3. scene pass into a linear HDR target (packed RGB or RGBA16F, multisampled if possible):
//      a depth pre-pass of the opaque draws (RendererConfig::depth_prepass), then
//      terrain, roads and building floors with the map overlays, then objects sorted into four buckets
//      (static/skinned x opaque/alpha-tested), each (mesh, material) pair one instanced draw;
//      then object overlays and water (premultiplied blending,
//      reading the terrain's heights and a wave normal map);
//      then, with FrameParams::bloom, the bloom's passes (gpu_bloom.hpp);
//   4. tone-mapping pass from the resolved HDR target into the swapchain (window)
//      or an RGBA8 target that is downloaded (screenshots); coronas and then the
//      interface (render::UiDrawList) are drawn over it in the same pass;
//   5. with FrameParams::smaa, step 4 draws into a texture of its own instead (coronas included),
//      three SMAA passes smooth it into the output (gpu_smaa.hpp), and the interface is drawn
//      over that last pass, so it is not smoothed.
// Lights of vehicles and objects (gpu_lights.hpp) add to 3 and 4: lit polygons
// in the scene pass, radiation quads in a pass of their own before the
// particles, coronas after tone mapping.
//
// Static meshes are packed into a few large vertex and index buffers ("blocks"),
// so consecutive draws rarely rebind buffers and later GPU-driven drawing can
// address all geometry. Skinned meshes have blocks of their own vertex layout.
// Shaders: src/drivers/shaders, compiled by tools/compile_shaders.py into
// shaders.generated.hpp.

#include "oe/drivers/renderer.hpp"

#include "gpu_bloom.hpp"
#include "gpu_common.hpp"
#include "gpu_fog.hpp"
#include "gpu_lamps.hpp"
#include "gpu_lights.hpp"
#include "gpu_precip.hpp"
#include "gpu_sky.hpp"
#include "gpu_smaa.hpp"
#include "gpu_ssr.hpp"
#include "gpu_upscale.hpp"
#include "shaders.generated.hpp"

#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlgpu3.h"

#include "oe/render/fire.hpp"
#include "oe/render/slush_map.hpp"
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
#include <utility>
#include <vector>
#include <cstdio>

#if defined(__unix__) || defined(__APPLE__)
#include <sys/resource.h>
#endif

namespace oe::drivers {

// NVIDIA's Linux driver keeps a file open for every fence and block of memory: a loaded map holds about
// 1,200, more than the 1,024 a program may have by default. Past the limit Vulkan reports "out of memory".
static void allow_open_files() {
#if defined(__unix__) || defined(__APPLE__)
    constexpr rlim_t kWanted = 10240; // macOS allows no more
    rlimit files{};
    if (getrlimit(RLIMIT_NOFILE, &files) == 0 && files.rlim_cur < kWanted) {
        files.rlim_cur = files.rlim_max == RLIM_INFINITY ? kWanted : std::min(files.rlim_max, kWanted);
        (void)setrlimit(RLIMIT_NOFILE, &files);
    }
#endif
}

class Window {
  public:
    SDL_Window* handle = nullptr;
    ~Window() {
        if (handle) {
            SDL_DestroyWindow(handle);
        }
        SDL_Quit();
    }
};

Result<std::shared_ptr<Window>> create_window(const std::string& title, int width, int height) {
    auto owner = std::make_shared<Window>();
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        return make_error(std::string("cannot start video: ") + SDL_GetError());
    }
    owner->handle = SDL_CreateWindow(title.c_str(), width, height,
                                     SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!owner->handle) {
        return make_error(std::string("cannot create game window: ") + SDL_GetError());
    }
    SDL_SetWindowMinimumSize(owner->handle, 800, 600);
    return owner;
}

void show_error(const std::string& title, const std::string& message) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title.c_str(), message.c_str(), nullptr);
}

void configure_window(Window& window, bool fullscreen, int width, int height) {
    SDL_SetWindowFullscreen(window.handle, fullscreen);
    if (!fullscreen && width > 0 && height > 0) {
        SDL_SetWindowSize(window.handle, width, height);
    }
}

namespace {

// Uniform blocks, laid out as in the shaders (std140). SDL_GPU's Vulkan backend binds only the
// first 4096 bytes of one; tools/compile_shaders.py rejects a longer block.
constexpr std::size_t kMaxUniformBlock = 4096;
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
    float fire_params[4];        // x: vents; y: time (s, wraps)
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
};

constexpr SDL_GPUTextureFormat kImageFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
// The scene's distance from the eye (soft particles, scorch marks), and heat haze offsets.
constexpr SDL_GPUTextureFormat kHazeFormat = SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT;
// Normal, reflectance and roughness of the shaded surfaces: the third target of the scene pass,
// read by the reflection pass (shaders/ssr_normal.glsl, docs/presentation.md "Reflections").
constexpr SDL_GPUTextureFormat kReflectFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
constexpr float kFarDistance = 65000; // what the distance target holds where nothing was drawn
constexpr std::uint32_t kParticleTextureSize = 256;
constexpr float kHazePixels = 6; // the strongest heat haze offset, in pixels at 1080p
// Shadow maps: the cache keeps one depth range for the whole map (32-bit float);
// the dynamic layer fits its range to the casters of each level every frame (16 bits).
constexpr SDL_GPUTextureFormat kShadowDynamicFormat = SDL_GPU_TEXTUREFORMAT_D16_UNORM;
constexpr float kShadowSlopeBias = 1.5f;
constexpr std::uint32_t kWholeMesh = 0xffffffff; // DrawItem::submesh: all submeshes in one draw
// In the proportion the mods' models fill them (with their simpler levels): the first full half ends a block.
constexpr std::uint32_t kStaticBlockVertexBytes = 32u << 20;
constexpr std::uint32_t kStaticBlockIndexBytes = 10u << 20;
constexpr std::uint32_t kSkinnedBlockVertexBytes = 8u << 20;
constexpr std::uint32_t kSkinnedBlockIndexBytes = 5u << 18;
constexpr std::uint32_t kStagingBytes = 32u << 20;
constexpr std::size_t kFlushBytes = std::size_t{256} << 20;
constexpr float kAlphaCutoff = 0.5f;
constexpr float kMatteCutoff =
    2.0f; // with the opaque shader: looks as an alpha-tested surface (Material::matte)
constexpr float kOverlayAlphaCutoff = 0.004f; // overlays: skip pixels that would not change anything
// Overlays are drawn as if closer to the camera by this fraction of their distance (see mesh_vertex.glsl).
constexpr float kOverlayPull = 0.002f;
constexpr float kUsualLens = 2.07f; // 1 / tan(fov / 2) of render::Camera::kDefaultFov
constexpr std::uint32_t kWaveMapSize = 256;
constexpr std::uint8_t kMaxOverlayLayers = 8;

std::string sdl_error(const char* what) {
    return std::string(what) + ": " + SDL_GetError();
}

double ms_since(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
}

// GLSL matrices are column-major: the transpose of our row-major matrix.
Mat4 gpu_matrix(const Mat4& m) {
    Mat4 t;
    for (std::size_t i = 0; i < 4; ++i) {
        for (std::size_t j = 0; j < 4; ++j) {
            t.m[j][i] = m.m[i][j];
        }
    }
    return t;
}

void set3(float* dst, Vec3 v, float w = 0) {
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
constexpr int kPlainSurfaces = 0, kFullSurfaces = 1, kPhotoSurfaces = 2, kSurfaceSets = 3;

// Everything that draws into the multisampled scene, except the object lights.
struct ScenePipelines {
    // By set of surface shaders; all but the plain ones are made when a frame first needs them.
    SDL_GPUGraphicsPipeline* pipelines[kSurfaceSets][kBucketCount] = {};
    SDL_GPUGraphicsPipeline* prepass_pipelines[kBucketCount] = {}; // depth only; the alpha-tested discard
    // Static, skinned opaque: depth equal, no write. `dry`: without weather (OE_DRY), not in the full set.
    SDL_GPUGraphicsPipeline* after_prepass_pipelines[kSurfaceSets][2] = {};
    SDL_GPUGraphicsPipeline* dry_pipelines[kSurfaceSets][2] = {};
    SDL_GPUGraphicsPipeline* overlay_pipeline[kSurfaceSets] = {};
    SDL_GPUGraphicsPipeline* detail_pipeline[kSurfaceSets] = {};
    SDL_GPUGraphicsPipeline* water_pipeline[kSurfaceSets] = {};
    // The target highlight (D-131): static, skinned; blended over the scene's own surfaces.
    SDL_GPUGraphicsPipeline* highlight_pipelines[2] = {};
    SDL_GPUGraphicsPipeline* sky_pipeline = nullptr; // where nothing was drawn
    void release(SDL_GPUDevice* device);
};

void ScenePipelines::release(SDL_GPUDevice* device) {
    const auto drop = [&](SDL_GPUGraphicsPipeline*& p) {
        if (p) {
            SDL_ReleaseGPUGraphicsPipeline(device, p);
            p = nullptr;
        }
    };
    for (auto& set : pipelines) {
        for (auto& p : set) drop(p);
    }
    for (auto& p : prepass_pipelines) drop(p);
    drop(sky_pipeline);
    for (auto& set : after_prepass_pipelines) {
        for (auto& p : set) drop(p);
    }
    for (auto& set : dry_pipelines) {
        for (auto& p : set)
            drop(p);
    }
    for (auto& p : highlight_pipelines) drop(p);
    for (auto& p : overlay_pipeline) drop(p);
    for (auto& p : detail_pipeline) drop(p);
    for (auto& p : water_pipeline) drop(p);
}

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
    void show_cursor(bool show) override {
        if (window_ && show != cursor_shown_) {
            cursor_shown_ = show;
            show ? SDL_ShowCursor() : SDL_HideCursor();
        }
    }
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
    Result<std::uint32_t> create_streamed_texture(std::shared_ptr<render::TextureSource> source) override;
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
    int surfaces_for(const render::FrameParams& frame) const;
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
    void draw_items(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd, const std::vector<DrawItem>& items,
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
        std::vector<std::uint8_t> held_r, held_g;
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
                               bool& any_r, bool& any_g);
    void upload_ground(SDL_GPUCommandBuffer* cmd, const render::GroundWeatherFrame& ground);
    SDL_GPUTextureSamplerBinding sky_binding() const;
    WaterUniforms water_{};
    SDL_GPUSampler* clamp_linear_ = nullptr;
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
    SDL_GPUTextureFormat depth_format_ = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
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
    std::vector<DrawItem> ground_overlays_;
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
    // Shared with a dialog that may answer after the renderer is gone.
    std::shared_ptr<FolderChoice> folder_ = std::make_shared<FolderChoice>();
};

SdlGpuRenderer::~SdlGpuRenderer() {
    if (device_) {
        if (upload_cmd_) {
            (void)flush_uploads();
        }
        SDL_WaitForGPUIdle(device_);
        if (previous_fence_) {
            SDL_ReleaseGPUFence(device_, previous_fence_);
        }
        if (debug_ui_enabled_) {
            ImGui_ImplSDLGPU3_Shutdown();
            ImGui_ImplSDL3_Shutdown();
            ImGui::DestroyContext();
            debug_ui_enabled_ = false;
        }
        release_target(window_target_);
        release_target(image_target_);
        for (auto& t : view_targets_) {
            release_target(t);
        }
        release_shadow_textures();
        gpu_lights_.release();
        gpu_lamps_.release();
        gpu_bloom_.release();
        gpu_fog_.release();
        gpu_precip_.release();
        gpu_upscale_.release();
        gpu_smaa_.release();
        gpu_ssr_.release();
        gpu_sky_.release();
        if (ray_buffer_) SDL_ReleaseGPUBuffer(device_, ray_buffer_);
        if (ray_dummy_) SDL_ReleaseGPUBuffer(device_, ray_dummy_);
        if (shadow_dummy_) {
            SDL_ReleaseGPUTexture(device_, shadow_dummy_);
        }
        if (vehicle_atlas_) {
            SDL_ReleaseGPUTexture(device_, vehicle_atlas_);
            vehicle_atlas_ = nullptr;
        }
        if (hero_atlas_) {
            SDL_ReleaseGPUTexture(device_, hero_atlas_);
        }
        for (const StreamTexture& st : stream_textures_) {
            SDL_ReleaseGPUTransferBuffer(device_, st.transfer);
        }
        for (auto* t : textures_) {
            if (t) {
                SDL_ReleaseGPUTexture(device_, t);
            }
        }
        for (auto* t : ui_images_) {
            SDL_ReleaseGPUTexture(device_, t);
        }
        for (auto& b : blocks_) {
            SDL_ReleaseGPUBuffer(device_, b.vertices);
            SDL_ReleaseGPUBuffer(device_, b.indices);
        }
        for (auto* b :
             {instances_, bones_, particle_emitters_, particle_blocks_, particle_profiles_, ui_vertices_, ui_indices_}) {
            if (b) {
                SDL_ReleaseGPUBuffer(device_, b);
            }
        }
        for (auto* t :
             {staging_, instance_transfer_, bone_transfer_, particle_transfer_, ui_transfer_, slush_transfer_, download_}) {
            if (t) {
                SDL_ReleaseGPUTransferBuffer(device_, t);
            }
        }
        for (auto* t : {wave_map_, terrain_heights_, particle_textures_, ui_picture_, ground_grid_.texture,
                        slush_, water_mask_.texture, weather_maps_}) {
            if (t) {
                SDL_ReleaseGPUTexture(device_, t);
            }
        }
        release_core_pipelines();
        if (particle_pipeline_) SDL_ReleaseGPUGraphicsPipeline(device_, particle_pipeline_);
        for (auto* s : {detail_sampler_, detail_tile_sampler_, sampler_, tile_sampler_, frame_sampler_, shadow_wrap_, shadow_clamp_, clamp_linear_, weather_wrap_}) {
            if (s) {
                SDL_ReleaseGPUSampler(device_, s);
            }
        }
        if (window_) {
            SDL_ReleaseWindowFromGPUDevice(device_, window_);
        }
        detach_mod_shaders(device_);
        SDL_DestroyGPUDevice(device_);
    }
    if (!shared_window_) {
        if (window_) {
            SDL_DestroyWindow(window_);
        }
        SDL_Quit();
    } else if (window_) {
        capture_mouse(false);
        SDL_ShowCursor();
    }
}

Result<void> SdlGpuRenderer::init(const RendererConfig& config) {
    wait_for_gpu_ = config.wait_for_gpu;
    depth_prepass_ = config.depth_prepass;
    // Two fingers on a Mac's touchpad keep a list rolling, as in other programs.
    SDL_SetHint(SDL_HINT_MAC_SCROLL_MOMENTUM, "1");
    shared_window_ = config.shared_window;
    if (!shared_window_ && !SDL_Init(SDL_INIT_VIDEO)) {
        return make_error(sdl_error("SDL_Init"));
    }
    const bool debug = SDL_getenv("OE_GPU_DEBUG") != nullptr;
    device_ = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_MSL, debug, nullptr);
    if (!device_) {
        return make_error(sdl_error("SDL_CreateGPUDevice"));
    }
    allow_open_files();
    const SDL_GPUBufferCreateInfo dummy{SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ, 16, 0};
    ray_dummy_ = SDL_CreateGPUBuffer(device_, &dummy);
    if (!ray_dummy_) {
        return make_error(sdl_error("SDL_CreateGPUBuffer"));
    }
    mods_.set = config.mod_shaders;
    mods_.messages = mods_.set.messages;
    attach_mod_shaders(device_, &mods_);
    if (config.window) {
        window_ = shared_window_ ? shared_window_->handle :
                  SDL_CreateWindow(config.title.c_str(), static_cast<int>(config.width),
                                   static_cast<int>(config.height),
                                   SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY |
                                       (config.hidden_window ? SDL_WINDOW_HIDDEN : 0));
        if (!window_) {
            return make_error(sdl_error("SDL_CreateWindow"));
        }
        if (!SDL_ClaimWindowForGPUDevice(device_, window_)) {
            return make_error(sdl_error("SDL_ClaimWindowForGPUDevice"));
        }
        if (shared_window_) {
            set_title(config.title.c_str());
        }
        if (!config.vsync) {
            set_vsync(false);
        }
    }
    if (!SDL_GPUTextureSupportsFormat(device_, depth_format_, SDL_GPU_TEXTURETYPE_2D,
                                      SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET)) {
        depth_format_ = SDL_GPU_TEXTUREFORMAT_D24_UNORM;
    }
    if (!SDL_GPUTextureSupportsFormat(device_, dist_format_, SDL_GPU_TEXTURETYPE_2D,
                                      SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER)) {
        dist_format_ = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
    }
    // Choose once for every supported sample count, independent of startup settings.
    // The resolved HDR texture is shared by post-processing and live MSAA changes.
    constexpr auto packed = SDL_GPU_TEXTUREFORMAT_R11G11B10_UFLOAT;
    if (SDL_GPUTextureSupportsFormat(device_, packed, SDL_GPU_TEXTURETYPE_2D,
                                     SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER) &&
        SDL_GPUTextureSupportsSampleCount(device_, packed, supported_samples(1)) &&
        SDL_GPUTextureSupportsSampleCount(device_, packed, supported_samples(2)) &&
        SDL_GPUTextureSupportsSampleCount(device_, packed, supported_samples(4)) &&
        SDL_GPUTextureSupportsSampleCount(device_, packed, supported_samples(8))) {
        hdr_format_ = packed;
    }
    samples_ = supported_samples(config.msaa_samples);
    if (const char* mb = SDL_getenv("OE_TEXTURE_BUDGET_MB")) {
        streaming_budget_ = static_cast<std::uint64_t>(std::max(64, SDL_atoi(mb))) << 20;
    }
    srgb_images_ = SDL_GPUTextureSupportsFormat(
        device_, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB, SDL_GPU_TEXTURETYPE_2D,
        SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET);
    const SDL_GPUTextureUsageFlags shadow_usage =
        SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
    if (auto r = create_pipelines(); !r) {
        return r;
    }
    if (auto r = create_shadow_pipelines(); !r) {
        return r;
    }
    if (auto r = create_particle_resources(); !r) {
        return r;
    }
    if (auto r = gpu_lights_.create(device_, {hdr_format_, dist_format_, depth_format_, kReflectFormat, samples_});
        !r) {
        return r;
    }
    if (auto r = gpu_lamps_.create(device_, kShadowDynamicFormat); !r) {
        return r;
    }
    SDL_GPUSamplerCreateInfo si{};
    si.min_filter = SDL_GPU_FILTER_LINEAR;
    si.mag_filter = SDL_GPU_FILTER_LINEAR;
    si.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
    si.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
    si.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
    si.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
    si.max_lod = 1000;
    si.enable_anisotropy = true;
    si.max_anisotropy = 8;
    material_sampler_info_ = si;
    sampler_ = SDL_CreateGPUSampler(device_, &si);
    si.address_mode_u = si.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    tile_sampler_ = SDL_CreateGPUSampler(device_, &si);
    SDL_GPUSamplerCreateInfo fi{};
    fi.min_filter = SDL_GPU_FILTER_NEAREST;
    fi.mag_filter = SDL_GPU_FILTER_NEAREST;
    fi.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    fi.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    fi.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    fi.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    frame_sampler_ = SDL_CreateGPUSampler(device_, &fi);
    // Shadow maps: bilinear depth comparison (lit where the receiver is not
    // farther from the sun than the stored depth).
    SDL_GPUSamplerCreateInfo ci{};
    ci.min_filter = SDL_GPU_FILTER_LINEAR;
    ci.mag_filter = SDL_GPU_FILTER_LINEAR;
    ci.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    ci.enable_compare = true;
    ci.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
    ci.address_mode_u = ci.address_mode_v = ci.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
    shadow_wrap_ = SDL_CreateGPUSampler(device_, &ci);
    ci.address_mode_u = ci.address_mode_v = ci.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    shadow_clamp_ = SDL_CreateGPUSampler(device_, &ci);
    SDL_GPUSamplerCreateInfo li = fi;
    li.min_filter = li.mag_filter = SDL_GPU_FILTER_LINEAR;
    clamp_linear_ = SDL_CreateGPUSampler(device_, &li);
    SDL_GPUSamplerCreateInfo wi = li;
    wi.address_mode_u = wi.address_mode_v = wi.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
    weather_wrap_ = SDL_CreateGPUSampler(device_, &wi);
    if (!sampler_ || !tile_sampler_ || !frame_sampler_ || !shadow_wrap_ || !shadow_clamp_ || !clamp_linear_ || !weather_wrap_) {
        return make_error(sdl_error("SDL_CreateGPUSampler"));
    }
    if (auto r = gpu_bloom_.create(device_, clamp_linear_); !r) {
        return r;
    }
    if (auto r = gpu_fog_.create(device_, frame_sampler_); !r) {
        return r;
    }
    // Rain and snow are an extra: if their pipelines cannot be made the frames are drawn without.
    if (auto r = gpu_precip_.create(device_, frame_sampler_, clamp_linear_, hdr_format_); !r) {
        SDL_Log("Rain and snow are off: %s", r.error().message.c_str());
        gpu_precip_.release();
    }
    // SMAA is an extra: if it cannot be made the frames are drawn without it.
    if (auto r = gpu_smaa_.create(device_, clamp_linear_, frame_sampler_); !r) {
        SDL_Log("SMAA is off: %s", r.error().message.c_str());
        gpu_smaa_.release();
    }
    // So is drawing at a smaller size.
    if (auto r = gpu_upscale_.create(device_, clamp_linear_); !r) {
        SDL_Log("Render scale is off: %s", r.error().message.c_str());
        gpu_upscale_.release();
    }
    // So are the reflections (D-128).
    if (auto r = gpu_ssr_.create(device_, clamp_linear_, frame_sampler_, hdr_format_); !r) {
        SDL_Log("Reflections are off: %s", r.error().message.c_str());
        gpu_ssr_.release();
    }
    if (!gpu_sky_.create(device_, weather_wrap_)) {
        SDL_Log("The sky is off: %s", SDL_GetError());
        gpu_sky_.release();
    }
    SDL_GPUTextureCreateInfo di{};
    di.type = SDL_GPU_TEXTURETYPE_2D_ARRAY;
    di.format = kShadowDynamicFormat;
    di.usage = shadow_usage;
    di.width = di.height = 1;
    di.layer_count_or_depth = 1;
    di.num_levels = 1;
    shadow_dummy_ = SDL_CreateGPUTexture(device_, &di);
    SDL_GPUCommandBuffer* clear_cmd = shadow_dummy_ ? SDL_AcquireGPUCommandBuffer(device_) : nullptr;
    if (!clear_cmd) {
        return make_error(sdl_error("creating the empty shadow map"));
    }
    di.type = SDL_GPU_TEXTURETYPE_2D;
    di.width = di.height = render::kHeroAtlas;
    hero_atlas_ = SDL_CreateGPUTexture(device_, &di);
    if (!hero_atlas_) {
        SDL_SubmitGPUCommandBuffer(clear_cmd);
        return make_error(sdl_error("creating the hero shadow atlas"));
    }
    di.format = shadow_cache_format_;
    di.width = di.height = render::kEmergencyAtlas;
    vehicle_atlas_ = SDL_CreateGPUTexture(device_, &di);
    if (!vehicle_atlas_) {
        SDL_SubmitGPUCommandBuffer(clear_cmd);
        return make_error(sdl_error("creating the vehicle shadow atlas"));
    }
    clear_depth_layers(clear_cmd, shadow_dummy_, 1);
    clear_depth_layers(clear_cmd, hero_atlas_, 1);
    clear_depth_layers(clear_cmd, vehicle_atlas_, 1);
    SDL_SubmitGPUCommandBuffer(clear_cmd);
    model::Image white{1, 1, {255, 255, 255, 255}};
    if (auto t = create_texture(white, true); !t) {
        return t.error();
    }
    if (auto t = create_texture(model::Image{1, 1, {0, 0, 0, 255}}, false); !t) {
        return t.error();
    } else {
        black_ = *t;
    }
    // Water: the wave normal map (data, not color) and flat terrain until a map sets its heights.
    if (auto t = create_texture(render::build_wave_normal_map(kWaveMapSize), false); !t) {
        return t.error();
    } else {
        wave_map_ = textures_[*t];
        textures_[*t] = nullptr; // owned by wave_map_, not by a handle
    }
    render::HeightTexture flat;
    flat.width = flat.height = 1;
    flat.values = {0};
    flat.spacing = 1;
    if (auto r = set_terrain_heights(flat); !r) {
        return r;
    }
    water_.params[2] = 0; // no terrain: water counts as deep
    own_textures_ = textures_.size();
    if (config.debug_ui && window_) {
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        debug_ui_ini_path_ = config.ui_settings_file;
        io.IniFilename = debug_ui_ini_path_.empty() ? nullptr : debug_ui_ini_path_.c_str();
        ImGui::StyleColorsDark();
        if (shared_window_) { io.Fonts->AddFontDefaultVector(); }
        if (config.editor_ui) {
            io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
            io.Fonts->AddFontDefaultVector(); // scales cleanly, unlike the pixel font
            ImGui::GetStyle().FontSizeBase = 15;
            // Where the system scales by the window's size in pixels (macOS), this is 1; where
            // windows are in pixels (Windows), it is the display's scale setting.
            const float density = SDL_GetWindowPixelDensity(window_);
            const float scale = SDL_GetWindowDisplayScale(window_) / (density > 0 ? density : 1.0f);
            if (scale > 1) {
                ImGui::GetStyle().ScaleAllSizes(scale);
                ImGui::GetStyle().FontScaleDpi = scale;
            }
        }
        ImGui_ImplSDL3_InitForSDLGPU(window_);
        ImGui_ImplSDLGPU3_InitInfo gpu_info{};
        gpu_info.Device = device_;
        gpu_info.ColorTargetFormat = SDL_GetGPUSwapchainTextureFormat(device_, window_);
        gpu_info.MSAASamples = SDL_GPU_SAMPLECOUNT_1;
        ImGui_ImplSDLGPU3_Init(&gpu_info);
        debug_ui_enabled_ = true;
    }
    // A stage the driver refused above took its whole mod with it: make the pipelines again without.
    if (mods_.refusals_new) {
        return rebuild_core_pipelines();
    }
    return {};
}

std::string SdlGpuRenderer::adapter_name() const {
#if SDL_VERSION_ATLEAST(3, 4, 0)
    return SDL_GetStringProperty(SDL_GetGPUDeviceProperties(device_), SDL_PROP_GPU_DEVICE_NAME_STRING, "");
#else
    return {};
#endif
}

void SdlGpuRenderer::set_ray_occlusion(std::span<const Vec2> cells, Vec2 origin, float step,
                                       std::uint32_t side) {
    const bool valid = side && side <= 1024 && step > 0 && cells.size() == std::size_t{side} * side;
    const auto bytes = valid ? static_cast<std::uint32_t>(cells.size_bytes()) : 0u;
    if (ray_buffer_ && ray_bytes_ != bytes) {
        SDL_ReleaseGPUBuffer(device_, ray_buffer_);
        ray_buffer_ = nullptr;
    }
    ray_side_ = 0;
    ray_bytes_ = bytes;
    if (!valid) return;
    if (!ray_buffer_) {
        SDL_GPUBufferCreateInfo info{};
        info.size = bytes;
        info.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
        ray_buffer_ = SDL_CreateGPUBuffer(device_, &info);
        if (!ray_buffer_) return;
    }
    // Cycled: frames in flight keep reading the cells they were drawn with.
    upload_buffer(ray_buffer_, 0, cells.data(), bytes, true);
    ray_side_ = side;
    ray_origin_ = origin;
    ray_scale_ = 1 / step;
}

Result<void> SdlGpuRenderer::set_terrain_heights(const render::HeightTexture& h) {
    if (h.width == 0 || h.height == 0 || h.values.size() != std::size_t{h.width} * h.height ||
        h.spacing <= 0) {
        return make_error("invalid terrain heights");
    }
    if (!SDL_GPUTextureSupportsFormat(device_, SDL_GPU_TEXTUREFORMAT_R16_UNORM, SDL_GPU_TEXTURETYPE_2D,
                                      SDL_GPU_TEXTUREUSAGE_SAMPLER)) {
        return make_error("the GPU cannot sample 16-bit height textures");
    }
    model::Texture t{model::PixelFormat::R16, h.width, h.height, {}};
    Bytes& texels = t.data.edit();
    texels.resize(h.values.size() * 2);
    for (std::size_t i = 0; i < h.values.size(); ++i) {
        texels[i * 2] = static_cast<std::uint8_t>(h.values[i] & 0xff);
        texels[i * 2 + 1] = static_cast<std::uint8_t>(h.values[i] >> 8);
    }
    auto handle = upload_texture(t, SDL_GPU_TEXTUREFORMAT_R16_UNORM, 1, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    if (!handle) {
        return handle.error();
    }
    if (terrain_heights_) {
        SDL_ReleaseGPUTexture(device_, terrain_heights_); // SDL keeps it alive while frames use it
    }
    terrain_heights_ = textures_[*handle];
    textures_[*handle] = nullptr;
    water_.params[2] = 1;
    water_.terrain[0] = h.origin.x;
    water_.terrain[1] = h.origin.y;
    water_.terrain[2] = 1.0f / h.spacing;
    water_.terrain2[0] = 1.0f / static_cast<float>(h.width);
    water_.terrain2[1] = 1.0f / static_cast<float>(h.height);
    water_.terrain2[2] = h.scale;
    water_.terrain2[3] = h.offset;
    return {};
}

SDL_GPUShader* SdlGpuRenderer::make_shader(const shaders::ShaderCode& code, SDL_GPUShaderStage stage) {
    return drivers::make_shader(device_, code, stage);
}

int SdlGpuRenderer::surfaces_for(const render::FrameParams& frame) const {
    // A mod's shaders replace the full stages only.
    const bool full = !mods_.set.stages.empty() || material_maps_used_ || frame.ray_debug != 0 ||
                      (frame.ray_ao && ray_side_ != 0) ||
                      (frame.ray_texture < textures_.size() && textures_[frame.ray_texture]);
    return full ? kFullSurfaces : frame.photographic ? kPhotoSurfaces : kPlainSurfaces;
}

Result<void> SdlGpuRenderer::create_pipelines(int surfaces) {
    const bool full = surfaces == kFullSurfaces, base = surfaces == kPlainSurfaces;
    const auto surface_shader = [&](const shaders::ShaderCode& all, const shaders::ShaderCode& plain,
                                    const shaders::ShaderCode& photo) {
        return make_shader(full ? all : base ? plain : photo, SDL_GPU_SHADERSTAGE_FRAGMENT);
    };
    const SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(device_);
    if (!(formats & (SDL_GPU_SHADERFORMAT_MSL | SDL_GPU_SHADERFORMAT_SPIRV))) {
        return make_error("the GPU backend takes neither SPIR-V nor MSL shaders");
    }
    SDL_GPUShader* mesh_vs = make_shader(shaders::kMeshVert, SDL_GPU_SHADERSTAGE_VERTEX);
    SDL_GPUShader* skinned_vs = make_shader(shaders::kSkinnedVert, SDL_GPU_SHADERSTAGE_VERTEX);
    SDL_GPUShader* opaque_fs =
        surface_shader(shaders::kMeshFrag, shaders::kMeshPlainFrag, shaders::kMeshPhotoFrag);
    SDL_GPUShader* dry_fs =
        full ? nullptr
             : surface_shader(shaders::kMeshFrag, shaders::kMeshDryFrag, shaders::kMeshPhotoDryFrag);
    SDL_GPUShader* alpha_fs =
        surface_shader(shaders::kMeshAlphaFrag, shaders::kMeshAlphaPlainFrag, shaders::kMeshAlphaPhotoFrag);
    SDL_GPUShader* overlay_vs = make_shader(shaders::kOverlayVert, SDL_GPU_SHADERSTAGE_VERTEX);
    SDL_GPUShader* overlay_fs = surface_shader(shaders::kMeshOverlayFrag, shaders::kMeshOverlayPlainFrag,
                                               shaders::kMeshOverlayPhotoFrag);
    SDL_GPUShader* water_fs =
        surface_shader(shaders::kWaterFrag, shaders::kWaterPlainFrag, shaders::kWaterPhotoFrag);
    SDL_GPUShader* detail_fs =
        surface_shader(shaders::kDetailFrag, shaders::kDetailPlainFrag, shaders::kDetailPhotoFrag);
    SDL_GPUShader* depth_fs = make_shader(shaders::kDepthOnlyFrag, SDL_GPU_SHADERSTAGE_FRAGMENT);
    SDL_GPUShader* depth_alpha_fs = make_shader(shaders::kPrepassAlphaFrag, SDL_GPU_SHADERSTAGE_FRAGMENT);
    SDL_GPUShader* highlight_fs = make_shader(shaders::kTargetHighlightFrag, SDL_GPU_SHADERSTAGE_FRAGMENT);
    if (base && !fullscreen_vs_) {
        fullscreen_vs_ = make_shader(shaders::kFullscreenVert, SDL_GPU_SHADERSTAGE_VERTEX);
        tonemap_fs_ = make_shader(shaders::kTonemapFrag, SDL_GPU_SHADERSTAGE_FRAGMENT);
        ui_vs_ = make_shader(shaders::kUiVert, SDL_GPU_SHADERSTAGE_VERTEX);
        ui_fs_ = make_shader(shaders::kUiFrag, SDL_GPU_SHADERSTAGE_FRAGMENT);
    }
    auto release = [&] {
        for (auto* s : {mesh_vs, skinned_vs, opaque_fs, dry_fs, alpha_fs, overlay_vs, overlay_fs, water_fs,
                        detail_fs, depth_fs, depth_alpha_fs, highlight_fs}) {
            if (s) {
                SDL_ReleaseGPUShader(device_, s);
            }
        }
    };
    if (!mesh_vs || !skinned_vs || !opaque_fs || (!full && !dry_fs) || !alpha_fs || !overlay_vs ||
        !overlay_fs || !water_fs || !detail_fs || !depth_fs || !depth_alpha_fs || !highlight_fs ||
        !fullscreen_vs_ || !tonemap_fs_ || !ui_vs_ || !ui_fs_) {
        const std::string error = sdl_error("SDL_CreateGPUShader");
        release();
        return make_error(error);
    }

    // Static vertices: slot 0 per vertex, slot 1 per instance (render::GpuInstance).
    SDL_GPUVertexBufferDescription buffers[2]{};
    buffers[0] = {0, sizeof(render::Vertex), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0};
    buffers[1] = {1, sizeof(render::GpuInstance), SDL_GPU_VERTEXINPUTRATE_INSTANCE, 0};
    const auto row = [](std::uint32_t r) { return r * 4 * static_cast<std::uint32_t>(sizeof(float)); };
    const SDL_GPUVertexAttribute static_attrs[] = {
        {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(render::Vertex, position)},
        {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(render::Vertex, normal)},
        {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(render::Vertex, uv)},
        {3, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, offsetof(render::Vertex, color)},
        {4, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, row(0)},
        {5, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, row(1)},
        {6, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, row(2)},
        {7, 1, SDL_GPU_VERTEXELEMENTFORMAT_UINT4, offsetof(render::GpuInstance, bone_base)},
    };
    SDL_GPUVertexBufferDescription skinned_buffers[2] = {buffers[0], buffers[1]};
    skinned_buffers[0].pitch = sizeof(render::SkinnedVertex);
    using SV = render::SkinnedVertex;
    const auto inf = [](std::uint32_t k) {
        return static_cast<std::uint32_t>(offsetof(SV, influence) + k * sizeof(Vec4));
    };
    const auto nrm = [](std::uint32_t k) {
        return static_cast<std::uint32_t>(offsetof(SV, normal) + k * sizeof(Vec3));
    };
    const SDL_GPUVertexAttribute skinned_attrs[] = {
        {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, inf(0)},
        {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, inf(1)},
        {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, inf(2)},
        {3, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, inf(3)},
        {4, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, nrm(0)},
        {5, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, nrm(1)},
        {6, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, nrm(2)},
        {7, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, nrm(3)},
        {8, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4, offsetof(SV, bones)},
        {9, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(SV, uv)},
        {10, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, offsetof(SV, color)},
        {11, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, row(0)},
        {12, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, row(1)},
        {13, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, row(2)},
        {14, 1, SDL_GPU_VERTEXELEMENTFORMAT_UINT4, offsetof(render::GpuInstance, bone_base)},
    };

    // Two targets in the scene pass: the HDR colour and the distance from the eye
    // (written by surfaces that set depth: the pre-pass, or the opaque surfaces without
    // it, and alpha-tested ones; masked for blended surfaces).
    SDL_GPUColorTargetDescription color{};
    color.format = hdr_format_;
    SDL_GPUColorTargetDescription dist_write{};
    dist_write.format = dist_format_;
    SDL_GPUColorTargetDescription dist_masked = dist_write;
    dist_masked.blend_state.enable_color_write_mask = true;
    dist_masked.blend_state.color_write_mask = 0;
    // The third target: the reflection data, written where a surface is shaded and masked elsewhere.
    SDL_GPUColorTargetDescription reflect_write{};
    reflect_write.format = kReflectFormat;
    SDL_GPUColorTargetDescription reflect_masked = reflect_write;
    reflect_masked.blend_state.enable_color_write_mask = true;
    reflect_masked.blend_state.color_write_mask = 0;
    SDL_GPUColorTargetDescription targets[3] = {color, dist_write, reflect_write};
    SDL_GPUGraphicsPipelineCreateInfo pi{};
    pi.vertex_input_state.vertex_buffer_descriptions = buffers;
    pi.vertex_input_state.num_vertex_buffers = 2;
    pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE; // winding is not consistent in the data
    pi.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
    pi.rasterizer_state.enable_depth_clip = true;
    pi.multisample_state.sample_count = samples_;
    pi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_GREATER_OR_EQUAL; // reversed depth
    pi.depth_stencil_state.enable_depth_test = true;
    pi.depth_stencil_state.enable_depth_write = true;
    pi.target_info.color_target_descriptions = targets;
    pi.target_info.num_color_targets = 3;
    pi.target_info.depth_stencil_format = depth_format_;
    pi.target_info.has_depth_stencil_target = true;
    for (int b = 0; b < kBucketCount; ++b) {
        const bool skinned = b == kSkinnedOpaque || b == kSkinnedAlpha;
        const bool alpha = b == kStaticAlpha || b == kSkinnedAlpha;
        pi.vertex_shader = skinned ? skinned_vs : mesh_vs;
        pi.fragment_shader = alpha ? alpha_fs : opaque_fs;
        pi.vertex_input_state.vertex_buffer_descriptions = skinned ? skinned_buffers : buffers;
        pi.vertex_input_state.vertex_attributes = skinned ? skinned_attrs : static_attrs;
        pi.vertex_input_state.num_vertex_attributes = skinned ? static_cast<Uint32>(std::size(skinned_attrs))
                                                              : static_cast<Uint32>(std::size(static_attrs));
        scene_.pipelines[surfaces][b] = create_graphics_pipeline(device_, &pi);
        if (!scene_.pipelines[surfaces][b]) {
            const std::string error = sdl_error("SDL_CreateGPUGraphicsPipeline");
            release();
            return make_error(error);
        }
    }
    auto failed = [&] {
        const std::string error = sdl_error("SDL_CreateGPUGraphicsPipeline");
        release();
        return make_error(error);
    };
    // Depth pre-pass of the opaque surfaces: depth only, no color written; then
    // the opaque surfaces shade only the pixels whose depth they wrote.
    for (int k = 0; k < 2; ++k) {
        const bool skinned = k == 1;
        pi.vertex_shader = skinned ? skinned_vs : mesh_vs;
        pi.vertex_input_state.vertex_buffer_descriptions = skinned ? skinned_buffers : buffers;
        pi.vertex_input_state.vertex_attributes = skinned ? skinned_attrs : static_attrs;
        pi.vertex_input_state.num_vertex_attributes = skinned ? static_cast<Uint32>(std::size(skinned_attrs))
                                                              : static_cast<Uint32>(std::size(static_attrs));
        SDL_GPUColorTargetDescription no_color = color;
        no_color.blend_state.enable_color_write_mask = true;
        no_color.blend_state.color_write_mask = 0;
        const SDL_GPUColorTargetDescription prepass_targets[3] = {no_color, dist_masked, reflect_masked};
        pi.target_info.color_target_descriptions = prepass_targets;
        pi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_GREATER_OR_EQUAL;
        pi.depth_stencil_state.enable_depth_write = true;
        for (int bucket : {kStaticOpaque + k, kStaticAlpha + k}) {
            if (base) {
                pi.fragment_shader = bucket >= kStaticAlpha ? depth_alpha_fs : depth_fs;
                scene_.prepass_pipelines[bucket] = create_graphics_pipeline(device_, &pi);
            }
            if (!scene_.prepass_pipelines[bucket]) {
                return failed();
            }
        }
        const SDL_GPUColorTargetDescription shade_targets[3] = {color, dist_write, reflect_write};
        pi.target_info.color_target_descriptions = shade_targets;
        pi.fragment_shader = opaque_fs;
        pi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_EQUAL;
        pi.depth_stencil_state.enable_depth_write = false;
        scene_.after_prepass_pipelines[surfaces][k] = create_graphics_pipeline(device_, &pi);
        if (!scene_.after_prepass_pipelines[surfaces][k]) {
            return failed();
        }
        if (!full) {
            pi.fragment_shader = dry_fs;
            scene_.dry_pipelines[surfaces][k] = create_graphics_pipeline(device_, &pi);
            if (!scene_.dry_pipelines[surfaces][k]) {
                return failed();
            }
        }
    }
    // Overlays and water: static vertices, blended, depth tested but not written.
    pi.vertex_input_state.vertex_buffer_descriptions = buffers;
    pi.vertex_input_state.vertex_attributes = static_attrs;
    pi.vertex_input_state.num_vertex_attributes = static_cast<Uint32>(std::size(static_attrs));
    pi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_GREATER_OR_EQUAL;
    pi.depth_stencil_state.enable_depth_write = false;
    SDL_GPUColorTargetDescription blended = color;
    blended.blend_state.enable_blend = true;
    blended.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
    blended.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    blended.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
    blended.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
    blended.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    blended.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    SDL_GPUColorTargetDescription overlay_targets[3] = {blended, dist_masked, reflect_masked};
    pi.target_info.color_target_descriptions = overlay_targets;
    pi.vertex_shader = overlay_vs;
    pi.fragment_shader = overlay_fs;
    scene_.overlay_pipeline[surfaces] = create_graphics_pipeline(device_, &pi);
    SDL_GPUColorTargetDescription multiply = blended;
    multiply.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_DST_COLOR;
    multiply.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_COLOR;
    overlay_targets[0] = multiply;
    pi.fragment_shader = detail_fs;
    scene_.detail_pipeline[surfaces] = create_graphics_pipeline(device_, &pi);
    SDL_GPUColorTargetDescription premultiplied = blended;
    premultiplied.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    overlay_targets[0] = premultiplied;
    // Water is the surface at its pixels: it writes its own distance and reflection data (replacing, not blended).
    overlay_targets[1] = dist_write;
    overlay_targets[2] = reflect_write;
    pi.vertex_shader = mesh_vs;
    pi.fragment_shader = water_fs;
    scene_.water_pipeline[surfaces] = create_graphics_pipeline(device_, &pi);
    if (!scene_.overlay_pipeline[surfaces] || !scene_.detail_pipeline[surfaces] ||
        !scene_.water_pipeline[surfaces]) {
        return failed();
    }
    // The target highlight (D-131): the targets' surfaces again, with the scene's vertex shaders so
    // the depths are the same, blended towards the highlight's colour (premultiplied); depth tested,
    // not written; the distance and reflection targets are left as they are.
    const SDL_GPUColorTargetDescription highlight_targets[3] = {premultiplied, dist_masked, reflect_masked};
    pi.target_info.color_target_descriptions = highlight_targets;
    pi.fragment_shader = highlight_fs;
    for (int k = 0; k < 2 && base; ++k) {
        const bool skinned = k == 1;
        pi.vertex_shader = skinned ? skinned_vs : mesh_vs;
        pi.vertex_input_state.vertex_buffer_descriptions = skinned ? skinned_buffers : buffers;
        pi.vertex_input_state.vertex_attributes = skinned ? skinned_attrs : static_attrs;
        pi.vertex_input_state.num_vertex_attributes = skinned ? static_cast<Uint32>(std::size(skinned_attrs))
                                                              : static_cast<Uint32>(std::size(static_attrs));
        scene_.highlight_pipelines[k] = create_graphics_pipeline(device_, &pi);
        if (!scene_.highlight_pipelines[k]) {
            return failed();
        }
    }
    if (base) {
        SDL_GPUShader* sky_fs = make_shader(shaders::kSkyFrag, SDL_GPU_SHADERSTAGE_FRAGMENT);
        const SDL_GPUColorTargetDescription sky_targets[3] = {color, dist_masked, reflect_masked};
        pi.target_info.color_target_descriptions = sky_targets;
        pi.vertex_shader = fullscreen_vs_;
        pi.fragment_shader = sky_fs;
        pi.vertex_input_state = {};
        scene_.sky_pipeline = sky_fs ? create_graphics_pipeline(device_, &pi) : nullptr;
        if (sky_fs) {
            SDL_ReleaseGPUShader(device_, sky_fs);
        }
        if (!scene_.sky_pipeline) {
            return failed();
        }
    }
    release();
    // With mod shaders the full set is drawn from the first frame: make it now, so that a refusal shows.
    if (base && !mods_.set.stages.empty()) {
        return create_pipelines(kFullSurfaces);
    }
    return {};
}

Result<void> SdlGpuRenderer::create_shadow_pipelines() {
    SDL_GPUShader* static_vs = make_shader(shaders::kShadowVert, SDL_GPU_SHADERSTAGE_VERTEX);
    SDL_GPUShader* skinned_vs = make_shader(shaders::kShadowSkinnedVert, SDL_GPU_SHADERSTAGE_VERTEX);
    SDL_GPUShader* opaque_fs = make_shader(shaders::kShadowFrag, SDL_GPU_SHADERSTAGE_FRAGMENT);
    SDL_GPUShader* alpha_fs = make_shader(shaders::kShadowAlphaFrag, SDL_GPU_SHADERSTAGE_FRAGMENT);
    auto release = [&] {
        for (auto* sh : {static_vs, skinned_vs, opaque_fs, alpha_fs}) {
            if (sh) {
                SDL_ReleaseGPUShader(device_, sh);
            }
        }
    };
    if (!static_vs || !skinned_vs || !opaque_fs || !alpha_fs) {
        const std::string error = sdl_error("SDL_CreateGPUShader (shadows)");
        release();
        return make_error(error);
    }
    const auto row = [](std::uint32_t r) { return r * 4 * static_cast<std::uint32_t>(sizeof(float)); };
    SDL_GPUVertexBufferDescription buffers[2]{};
    buffers[0] = {0, sizeof(render::Vertex), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0};
    buffers[1] = {1, sizeof(render::GpuInstance), SDL_GPU_VERTEXINPUTRATE_INSTANCE, 0};
    const SDL_GPUVertexAttribute static_attrs[] = {
        {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(render::Vertex, position)},
        {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(render::Vertex, uv)},
        {2, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, row(0)},
        {3, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, row(1)},
        {4, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, row(2)},
    };
    SDL_GPUVertexBufferDescription skinned_buffers[2] = {buffers[0], buffers[1]};
    skinned_buffers[0].pitch = sizeof(render::SkinnedVertex);
    using SV = render::SkinnedVertex;
    const auto inf = [](std::uint32_t k) {
        return static_cast<std::uint32_t>(offsetof(SV, influence) + k * sizeof(Vec4));
    };
    const SDL_GPUVertexAttribute skinned_attrs[] = {
        {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, inf(0)},
        {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, inf(1)},
        {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, inf(2)},
        {3, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, inf(3)},
        {4, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4, offsetof(SV, bones)},
        {5, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(SV, uv)},
        {6, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, row(0)},
        {7, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, row(1)},
        {8, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, row(2)},
        {9, 1, SDL_GPU_VERTEXELEMENTFORMAT_UINT4, offsetof(render::GpuInstance, bone_base)},
    };
    SDL_GPUGraphicsPipelineCreateInfo pi{};
    pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pi.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
    pi.rasterizer_state.enable_depth_bias = true;
    pi.rasterizer_state.depth_bias_slope_factor = kShadowSlopeBias;
    // Casters nearer to the sun than the depth range are clamped to it, not cut off.
    pi.rasterizer_state.enable_depth_clip = false;
    pi.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
    pi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
    pi.depth_stencil_state.enable_depth_test = true;
    pi.depth_stencil_state.enable_depth_write = true;
    pi.target_info.num_color_targets = 0;
    pi.target_info.has_depth_stencil_target = true;
    for (int f = 0; f < kShadowFormatCount; ++f) {
        pi.target_info.depth_stencil_format = f == kShadowCache ? shadow_cache_format_ : kShadowDynamicFormat;
        for (int b = 0; b < kBucketCount; ++b) {
            const bool skinned = b == kSkinnedOpaque || b == kSkinnedAlpha;
            const bool alpha = b == kStaticAlpha || b == kSkinnedAlpha;
            pi.vertex_shader = skinned ? skinned_vs : static_vs;
            pi.fragment_shader = alpha ? alpha_fs : opaque_fs;
            pi.vertex_input_state.vertex_buffer_descriptions = skinned ? skinned_buffers : buffers;
            pi.vertex_input_state.num_vertex_buffers = 2;
            pi.vertex_input_state.vertex_attributes = skinned ? skinned_attrs : static_attrs;
            pi.vertex_input_state.num_vertex_attributes = skinned
                                                              ? static_cast<Uint32>(std::size(skinned_attrs))
                                                              : static_cast<Uint32>(std::size(static_attrs));
            shadow_pipelines_[f][b] = create_graphics_pipeline(device_, &pi);
            if (!shadow_pipelines_[f][b]) {
                const std::string error = sdl_error("SDL_CreateGPUGraphicsPipeline (shadows)");
                release();
                return make_error(error);
            }
        }
    }
    // Clearing a rectangle of the cache: a full-screen triangle at the far depth,
    // limited by the viewport and scissor (load operations clear whole layers).
    pi.vertex_shader = fullscreen_vs_;
    pi.fragment_shader = opaque_fs;
    pi.vertex_input_state = {};
    pi.rasterizer_state.enable_depth_bias = false;
    pi.rasterizer_state.depth_bias_slope_factor = 0;
    pi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_ALWAYS;
    pi.target_info.depth_stencil_format = shadow_cache_format_;
    shadow_clear_ = create_graphics_pipeline(device_, &pi);
    release();
    if (!shadow_clear_) {
        return make_error(sdl_error("SDL_CreateGPUGraphicsPipeline (shadow clear)"));
    }
    return {};
}

void SdlGpuRenderer::release_core_pipelines() {
    scene_.release(device_);
    for (auto& row : shadow_pipelines_) {
        for (auto& p : row) {
            if (p) SDL_ReleaseGPUGraphicsPipeline(device_, std::exchange(p, nullptr));
        }
    }
    if (shadow_clear_) SDL_ReleaseGPUGraphicsPipeline(device_, std::exchange(shadow_clear_, nullptr));
    for (auto& [format, p] : tonemap_pipelines_) SDL_ReleaseGPUGraphicsPipeline(device_, p);
    for (auto& [format, p] : ui_pipelines_) SDL_ReleaseGPUGraphicsPipeline(device_, p);
    tonemap_pipelines_.clear();
    ui_pipelines_.clear();
    for (SDL_GPUShader** s : {&fullscreen_vs_, &tonemap_fs_, &ui_vs_, &ui_fs_}) {
        if (*s) {
            SDL_ReleaseGPUShader(device_, *s);
            *s = nullptr;
        }
    }
}

Result<void> SdlGpuRenderer::rebuild_core_pipelines() {
    mods_.refusals_new = false;
    SDL_WaitForGPUIdle(device_);
    release_core_pipelines();
    if (auto r = create_pipelines(); !r) {
        return r;
    }
    return create_shadow_pipelines();
}

void SdlGpuRenderer::reload_mod_shaders(ModShaderSet set) {
    mods_.set = std::move(set);
    mods_.messages = mods_.set.messages;
    mods_.refused.clear();
    if (!rebuild_core_pipelines()) {
        // Every mod stage falls back by itself, so this is the device failing: try without mods.
        mods_.set = {};
        mods_.messages.push_back({"", "", "shader reload failed; running without mod shaders", true});
        (void)rebuild_core_pipelines();
    }
}

SDL_GPUGraphicsPipeline* SdlGpuRenderer::tonemap_pipeline(SDL_GPUTextureFormat format) {
    for (auto& [f, p] : tonemap_pipelines_) {
        if (f == format) {
            return p;
        }
    }
    SDL_GPUColorTargetDescription color{};
    color.format = format;
    SDL_GPUGraphicsPipelineCreateInfo pi{};
    pi.vertex_shader = fullscreen_vs_;
    pi.fragment_shader = tonemap_fs_;
    pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pi.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
    pi.target_info.color_target_descriptions = &color;
    pi.target_info.num_color_targets = 1;
    SDL_GPUGraphicsPipeline* p = create_graphics_pipeline(device_, &pi);
    if (p) {
        tonemap_pipelines_.emplace_back(format, p);
    }
    return p;
}

SDL_GPUGraphicsPipeline* SdlGpuRenderer::ui_pipeline(SDL_GPUTextureFormat format) {
    for (auto& [f, p] : ui_pipelines_) {
        if (f == format) {
            return p;
        }
    }
    SDL_GPUVertexBufferDescription vb{};
    vb.slot = 0;
    vb.pitch = sizeof(render::UiVertex);
    vb.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
    SDL_GPUVertexAttribute attrs[3]{};
    attrs[0] = {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(render::UiVertex, x)};
    attrs[1] = {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(render::UiVertex, u)};
    attrs[2] = {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, offsetof(render::UiVertex, color)};
    SDL_GPUColorTargetDescription color{};
    color.format = format;
    color.blend_state.enable_blend = true;
    color.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
    color.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    color.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
    color.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    color.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    color.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    SDL_GPUGraphicsPipelineCreateInfo pi{};
    pi.vertex_shader = ui_vs_;
    pi.fragment_shader = ui_fs_;
    pi.vertex_input_state.vertex_buffer_descriptions = &vb;
    pi.vertex_input_state.num_vertex_buffers = 1;
    pi.vertex_input_state.vertex_attributes = attrs;
    pi.vertex_input_state.num_vertex_attributes = 3;
    pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pi.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
    pi.target_info.color_target_descriptions = &color;
    pi.target_info.num_color_targets = 1;
    SDL_GPUGraphicsPipeline* p = create_graphics_pipeline(device_, &pi);
    if (p) {
        ui_pipelines_.emplace_back(format, p);
    }
    return p;
}

Result<void> SdlGpuRenderer::upload_ui(SDL_GPUCommandBuffer* cmd, const render::UiDrawList& ui) {
    ui_uploaded_ = false;
    if (ui.empty() || ui.vertices.empty()) {
        return {};
    }
    const auto vertex_bytes = static_cast<std::uint32_t>(ui.vertices.size() * sizeof(render::UiVertex));
    const auto index_bytes = static_cast<std::uint32_t>(ui.indices.size() * sizeof(std::uint32_t));
    if (!ensure_buffer(ui_vertices_, ui_vertex_capacity_, vertex_bytes, SDL_GPU_BUFFERUSAGE_VERTEX) ||
        !ensure_buffer(ui_indices_, ui_index_capacity_, index_bytes, SDL_GPU_BUFFERUSAGE_INDEX) ||
        !ensure_transfer(ui_transfer_, ui_transfer_capacity_, vertex_bytes + index_bytes)) {
        return make_error(sdl_error("creating the interface buffers"));
    }
    auto* p = static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(device_, ui_transfer_, true));
    if (!p) {
        return make_error(sdl_error("SDL_MapGPUTransferBuffer"));
    }
    std::memcpy(p, ui.vertices.data(), vertex_bytes);
    std::memcpy(p + vertex_bytes, ui.indices.data(), index_bytes);
    SDL_UnmapGPUTransferBuffer(device_, ui_transfer_);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTransferBufferLocation src{ui_transfer_, 0};
    SDL_GPUBufferRegion dst{ui_vertices_, 0, vertex_bytes};
    SDL_UploadToGPUBuffer(copy, &src, &dst, true);
    src.offset = vertex_bytes;
    dst = {ui_indices_, 0, index_bytes};
    SDL_UploadToGPUBuffer(copy, &src, &dst, true);
    SDL_EndGPUCopyPass(copy);
    ui_uploaded_ = true;
    return {};
}

void SdlGpuRenderer::record_ui(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd,
                               const render::UiDrawList& ui, std::uint32_t width, std::uint32_t height) {
    const float params[4] = {2.0f / static_cast<float>(std::max(width, 1u)),
                             2.0f / static_cast<float>(std::max(height, 1u)), 0, 0};
    SDL_PushGPUVertexUniformData(cmd, 0, params, sizeof(params));
    const SDL_GPUBufferBinding vb{ui_vertices_, 0};
    SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
    const SDL_GPUBufferBinding ib{ui_indices_, 0};
    SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
    for (const auto& b : ui.batches) {
        if (b.index_count == 0) {
            continue;
        }
        SDL_GPUTexture* tex =
            b.texture < textures_.size() && textures_[b.texture] ? textures_[b.texture] : textures_[0];
        const SDL_GPUTextureSamplerBinding tsb{tex, b.repeat ? sampler_ : clamp_linear_};
        SDL_BindGPUFragmentSamplers(pass, 0, &tsb, 1);
        SDL_DrawGPUIndexedPrimitives(pass, b.index_count, 1, b.first_index, 0, 0);
        ++stats_.ui_draws;
    }
    stats_.ui_vertices = static_cast<std::uint32_t>(ui.vertices.size());
}

SDL_GPUSampleCount SdlGpuRenderer::supported_samples(std::uint32_t requested) const {
    const auto wanted = requested >= 8   ? SDL_GPU_SAMPLECOUNT_8
                        : requested >= 4 ? SDL_GPU_SAMPLECOUNT_4
                        : requested >= 2 ? SDL_GPU_SAMPLECOUNT_2
                                         : SDL_GPU_SAMPLECOUNT_1;
    for (auto s : {SDL_GPU_SAMPLECOUNT_8, SDL_GPU_SAMPLECOUNT_4, SDL_GPU_SAMPLECOUNT_2, SDL_GPU_SAMPLECOUNT_1}) {
        if (s <= wanted && SDL_GPUTextureSupportsSampleCount(device_, hdr_format_, s) &&
            SDL_GPUTextureSupportsSampleCount(device_, depth_format_, s) &&
            SDL_GPUTextureSupportsSampleCount(device_, dist_format_, s) &&
            SDL_GPUTextureSupportsSampleCount(device_, kReflectFormat, s)) {
            return s;
        }
    }
    return SDL_GPU_SAMPLECOUNT_1;
}

void SdlGpuRenderer::release_samples(SampleTargets& t) {
    for (auto* tex : {t.hdr_ms, t.dist_ms, t.reflect_ms, t.depth}) {
        if (tex) SDL_ReleaseGPUTexture(device_, tex);
    }
    t = {};
}

bool SdlGpuRenderer::create_samples(SampleTargets& t, std::uint32_t width, std::uint32_t height) {
    SDL_GPUTextureCreateInfo ci{};
    ci.type = SDL_GPU_TEXTURETYPE_2D;
    ci.width = width;
    ci.height = height;
    ci.layer_count_or_depth = 1;
    ci.num_levels = 1;
    if (samples_ != SDL_GPU_SAMPLECOUNT_1) {
        ci.format = hdr_format_;
        ci.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
        ci.sample_count = samples_;
        t.hdr_ms = SDL_CreateGPUTexture(device_, &ci);
        ci.format = dist_format_;
        t.dist_ms = SDL_CreateGPUTexture(device_, &ci);
        ci.format = kReflectFormat;
        t.reflect_ms = SDL_CreateGPUTexture(device_, &ci);
    }
    ci.format = depth_format_;
    ci.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
    ci.sample_count = samples_;
    t.depth = SDL_CreateGPUTexture(device_, &ci);
    return t.depth && (samples_ == SDL_GPU_SAMPLECOUNT_1 || (t.hdr_ms && t.dist_ms && t.reflect_ms));
}

Result<void> SdlGpuRenderer::set_msaa_samples(std::uint32_t requested) {
    const auto next = supported_samples(requested);
    if (next == samples_) return {};

    // Build replacements before releasing anything. In particular a larger target can fail
    // on a busy GPU. Keep the resolved textures, uploaded assets and shadow caches in place.
    const auto previous = std::exchange(samples_, next);
    auto old = std::exchange(scene_, ScenePipelines{});
    const auto previous_refusals = mods_.refused;
    const auto message_count = mods_.messages.size();
    const auto pending = mods_.refusals_new;
    std::array<Target*, 2 + kViews> targets{&window_target_, &image_target_};
    for (std::size_t i = 0; i < kViews; ++i) targets[i + 2] = &view_targets_[i];
    std::array<SampleTargets, 2 + kViews> replacements{};
    auto build = [&]() -> Result<void> {
        if (auto r = create_pipelines(); !r) return r;
        for (int set = kFullSurfaces; set < kSurfaceSets; ++set) {
            if (old.water_pipeline[set] && !scene_.water_pipeline[set]) {
                if (auto r = create_pipelines(set); !r)
                    return r;
            }
        }
        for (std::size_t i = 0; i < targets.size(); ++i) {
            const auto& t = *targets[i];
            if (t.hdr && !create_samples(replacements[i], t.width, t.height)) {
                return make_error(sdl_error("changing MSAA targets"));
            }
        }
        return gpu_lights_.create_polygons({hdr_format_, dist_format_, depth_format_, kReflectFormat, next});
    };
    auto result = build();
    if (result) {
        for (std::size_t i = 0; i < targets.size(); ++i) {
            std::swap(static_cast<SampleTargets&>(*targets[i]), replacements[i]);
        }
    } else {
        samples_ = previous;
        mods_.refused = previous_refusals;
        mods_.messages.resize(message_count);
        mods_.refusals_new = pending;
        std::swap(scene_, old);
    }
    // SDL defers destruction until submitted frames have finished using the old resources.
    old.release(device_);
    for (auto& t : replacements) release_samples(t);
    return result;
}

void SdlGpuRenderer::release_target(Target& t) {
    release_samples(t);
    for (auto* tex : {t.hdr, t.ldr, t.dist, t.haze, t.reflect}) {
        if (tex) {
            SDL_ReleaseGPUTexture(device_, tex);
        }
    }
    t = {};
}

Result<void> SdlGpuRenderer::ensure_target(Target& t, std::uint32_t width, std::uint32_t height,
                                           bool offscreen) {
    const std::uint32_t out_width = width, out_height = height;
    width = scaled(width);
    height = scaled(height);
    if (t.hdr && t.width == width && t.height == height && t.out_width == out_width &&
        t.out_height == out_height) {
        return {};
    }
    release_target(t);
    SDL_GPUTextureCreateInfo ci{};
    ci.type = SDL_GPU_TEXTURETYPE_2D;
    ci.width = width;
    ci.height = height;
    ci.layer_count_or_depth = 1;
    ci.num_levels = 1;
    ci.format = hdr_format_;
    ci.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ci.sample_count = SDL_GPU_SAMPLECOUNT_1;
    t.hdr = SDL_CreateGPUTexture(device_, &ci);
    if (offscreen) {
        ci.format = kImageFormat;
        ci.width = out_width;
        ci.height = out_height;
        t.ldr = SDL_CreateGPUTexture(device_, &ci);
        ci.width = width;
        ci.height = height;
    }
    ci.format = dist_format_;
    ci.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    t.dist = SDL_CreateGPUTexture(device_, &ci);
    ci.format = kHazeFormat;
    t.haze = SDL_CreateGPUTexture(device_, &ci);
    ci.format = kReflectFormat;
    t.reflect = SDL_CreateGPUTexture(device_, &ci);
    if (!t.hdr || !t.dist || !t.haze || !t.reflect || (offscreen && !t.ldr) ||
        !create_samples(t, width, height)) {
        release_target(t);
        return make_error(sdl_error("creating the render target"));
    }
    t.width = width;
    t.height = height;
    t.out_width = out_width;
    t.out_height = out_height;
    return {};
}

std::string SdlGpuRenderer::clipboard() {
    char* text = SDL_GetClipboardText();
    std::string out = text ? text : "";
    SDL_free(text);
    return out;
}

void SdlGpuRenderer::set_clipboard(const std::string& text) {
    SDL_SetClipboardText(text.c_str());
}

void SdlGpuRenderer::poll_input(InputFrame& input) {
    input = {};
    static constexpr SDL_Scancode kScancodes[] = {
        SDL_SCANCODE_W,      SDL_SCANCODE_A,        SDL_SCANCODE_S,      SDL_SCANCODE_D,
        SDL_SCANCODE_Q,      SDL_SCANCODE_E,        SDL_SCANCODE_R,      SDL_SCANCODE_F,
        SDL_SCANCODE_UP,     SDL_SCANCODE_DOWN,     SDL_SCANCODE_LEFT,   SDL_SCANCODE_RIGHT,
        SDL_SCANCODE_PAGEUP, SDL_SCANCODE_PAGEDOWN, SDL_SCANCODE_SPACE,  SDL_SCANCODE_LSHIFT,
        SDL_SCANCODE_ESCAPE, SDL_SCANCODE_N,        SDL_SCANCODE_P,      SDL_SCANCODE_I,
        SDL_SCANCODE_J,      SDL_SCANCODE_K,        SDL_SCANCODE_L,      SDL_SCANCODE_O,
        SDL_SCANCODE_T,      SDL_SCANCODE_V,        SDL_SCANCODE_G,      SDL_SCANCODE_B,
        SDL_SCANCODE_H,      SDL_SCANCODE_X,        SDL_SCANCODE_C,      SDL_SCANCODE_M,
        SDL_SCANCODE_U,      SDL_SCANCODE_LCTRL,    SDL_SCANCODE_0,      SDL_SCANCODE_1,
        SDL_SCANCODE_2,      SDL_SCANCODE_3,        SDL_SCANCODE_4,      SDL_SCANCODE_5,
        SDL_SCANCODE_6,      SDL_SCANCODE_7,        SDL_SCANCODE_8,      SDL_SCANCODE_9,
        SDL_SCANCODE_KP_0,   SDL_SCANCODE_KP_1,     SDL_SCANCODE_KP_2,   SDL_SCANCODE_KP_3,
        SDL_SCANCODE_F1,     SDL_SCANCODE_F2,       SDL_SCANCODE_F3,     SDL_SCANCODE_F4,
        SDL_SCANCODE_F10,    SDL_SCANCODE_F12,    SDL_SCANCODE_GRAVE,  SDL_SCANCODE_LSHIFT,
        SDL_SCANCODE_RSHIFT, SDL_SCANCODE_LCTRL,  SDL_SCANCODE_RCTRL,  SDL_SCANCODE_TAB,
        SDL_SCANCODE_LGUI, SDL_SCANCODE_Y, SDL_SCANCODE_Z,
        SDL_SCANCODE_HOME, SDL_SCANCODE_END, SDL_SCANCODE_RETURN, SDL_SCANCODE_KP_ENTER,
        SDL_SCANCODE_KP_PLUS, SDL_SCANCODE_KP_MINUS, SDL_SCANCODE_KP_4, SDL_SCANCODE_KP_5,
        SDL_SCANCODE_KP_6, SDL_SCANCODE_KP_7, SDL_SCANCODE_KP_8, SDL_SCANCODE_KP_9,
        SDL_SCANCODE_F5, SDL_SCANCODE_F6, SDL_SCANCODE_F7, SDL_SCANCODE_F8, SDL_SCANCODE_F9,
        SDL_SCANCODE_F11, SDL_SCANCODE_BACKSPACE, SDL_SCANCODE_DELETE, SDL_SCANCODE_INSERT,
        SDL_SCANCODE_LALT, SDL_SCANCODE_RALT, SDL_SCANCODE_MINUS, SDL_SCANCODE_EQUALS,
        SDL_SCANCODE_COMMA, SDL_SCANCODE_PERIOD, SDL_SCANCODE_SLASH};
    static_assert(std::size(kScancodes) == static_cast<std::size_t>(Key::Count));
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (debug_ui_enabled_ && debug_ui_visible_) {
            // Dear ImGui knows + and - by their place on a US keyboard; on others they lie elsewhere
            // (Czech, German), and then count as the numpad's.
            SDL_Event seen = e;
            if ((e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP) &&
                e.key.scancode != SDL_SCANCODE_EQUALS && e.key.scancode != SDL_SCANCODE_MINUS) {
                if (e.key.key == SDLK_PLUS) {
                    seen.key.key = SDLK_KP_PLUS, seen.key.scancode = SDL_SCANCODE_KP_PLUS;
                } else if (e.key.key == SDLK_MINUS) {
                    seen.key.key = SDLK_KP_MINUS, seen.key.scancode = SDL_SCANCODE_KP_MINUS;
                }
            }
            ImGui_ImplSDL3_ProcessEvent(&seen);
        }
        switch (e.type) {
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            input.quit = true;
            break;
        case SDL_EVENT_MOUSE_MOTION:
            input.mouse_dx += e.motion.xrel;
            input.mouse_dy += e.motion.yrel;
            break;
        case SDL_EVENT_MOUSE_WHEEL:
            if (scroll_turn_.feed((SDL_GetModState() & SDL_KMOD_ALT) != 0, e.wheel.timestamp)) {
                const float way = e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1.0f : 1.0f;
                input.scroll_turn_x += e.wheel.x * way;
                input.scroll_turn_y += e.wheel.y * way;
            } else {
                input.wheel += e.wheel.y;
            }
            break;
#if SDL_VERSION_ATLEAST(3, 4, 0)
        case SDL_EVENT_PINCH_UPDATE:
            if (e.pinch.scale > 0) {
                input.pinch *= e.pinch.scale;
            }
            break;
#endif
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (e.button.button == SDL_BUTTON_LEFT || e.button.button == SDL_BUTTON_RIGHT) {
                const int b = e.button.button == SDL_BUTTON_LEFT ? 0 : 1;
                if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                    press_[b] = {e.button.x, e.button.y, true};
                    const float density = window_ ? SDL_GetWindowPixelDensity(window_) : 1.0f;
                    const float scale = density > 0 ? density : 1.0f;
                    (b == 0 ? input.left_pressed : input.right_pressed) = true;
                    (b == 0 ? input.left_down_x : input.right_down_x) = e.button.x * scale;
                    (b == 0 ? input.left_down_y : input.right_down_y) = e.button.y * scale;
                } else if (press_[b].down) {
                    press_[b].down = false;
                    const float dx = e.button.x - press_[b].x, dy = e.button.y - press_[b].y;
                    if (dx * dx + dy * dy <= kClickSlop * kClickSlop) {
                        (b == 0 ? input.left_clicked : input.right_clicked) = true;
                        if (e.button.clicks >= 2) {
                            (b == 0 ? input.left_double_clicked : input.right_double_clicked) = true;
                        }
                    }
                }
            }
            break;
        case SDL_EVENT_TEXT_INPUT:
            if (text_input_ && e.text.text) {
                input.typed.push_back({model::TextInputEvent::Kind::Text, e.text.text});
            }
            break;
        case SDL_EVENT_KEY_DOWN:
            if (text_input_) {
                using Kind = model::TextInputEvent::Kind;
                std::optional<Kind> edit;
                switch (e.key.scancode) {
                case SDL_SCANCODE_BACKSPACE: edit = Kind::Backspace; break; // "delete" on a Mac
                case SDL_SCANCODE_DELETE: edit = Kind::Delete; break;
                case SDL_SCANCODE_LEFT: edit = Kind::Left; break;
                case SDL_SCANCODE_RIGHT: edit = Kind::Right; break;
                case SDL_SCANCODE_HOME: edit = Kind::Home; break;
                case SDL_SCANCODE_END: edit = Kind::End; break;
                case SDL_SCANCODE_RETURN:
                case SDL_SCANCODE_KP_ENTER:
                    if (!e.key.repeat) edit = Kind::Commit;
                    break;
                case SDL_SCANCODE_ESCAPE:
                    if (!e.key.repeat) edit = Kind::Cancel;
                    break;
                default: break;
                }
                if (edit) {
                    input.typed.push_back({*edit});
                }
            }
            for (std::size_t k = 0; k < std::size(kScancodes); ++k) {
                if (e.key.scancode == kScancodes[k]) {
                    input.struck[k] = true;
                    input.pressed[k] = input.pressed[k] || !e.key.repeat;
                }
            }
            break;
        default:
            break;
        }
    }
    int count = 0;
    const bool* keys = SDL_GetKeyboardState(&count);
    for (std::size_t k = 0; k < std::size(kScancodes); ++k) {
        input.held[k] = kScancodes[k] < count && keys[kScancodes[k]];
    }
    input.held[static_cast<int>(Key::Shift)] = input.held[static_cast<int>(Key::Shift)] ||
                                               (SDL_SCANCODE_RSHIFT < count && keys[SDL_SCANCODE_RSHIFT]);
    input.held[static_cast<int>(Key::Ctrl)] =
        input.held[static_cast<int>(Key::Ctrl)] || (SDL_SCANCODE_RCTRL < count && keys[SDL_SCANCODE_RCTRL]);
    input.held[static_cast<int>(Key::Cmd)] =
        input.held[static_cast<int>(Key::Cmd)] || (SDL_SCANCODE_RGUI < count && keys[SDL_SCANCODE_RGUI]);
    float mx = 0, my = 0;
    const SDL_MouseButtonFlags buttons = SDL_GetMouseState(&mx, &my);
    const float density = window_ ? SDL_GetWindowPixelDensity(window_) : 1.0f;
    input.mouse_x = mx * (density > 0 ? density : 1.0f);
    input.mouse_y = my * (density > 0 ? density : 1.0f);
    input.click_slop = kClickSlop * (density > 0 ? density : 1.0f);
    input.left_button = (buttons & SDL_BUTTON_LMASK) != 0;
    input.right_button = (buttons & SDL_BUTTON_RMASK) != 0;
    input.middle_button = (buttons & SDL_BUTTON_MMASK) != 0;
    if (debug_ui_enabled_ && debug_ui_visible_ && debug_ui_drawn_) {
        const ImGuiIO& io = ImGui::GetIO();
        input.debug_ui_mouse = io.WantCaptureMouse;
        input.debug_ui_keyboard = io.WantCaptureKeyboard;
        if (input.debug_ui_mouse) {
            if (!(window_ && SDL_GetWindowRelativeMouseMode(window_))) {
                input.mouse_dx = 0;
                input.mouse_dy = 0;
            }
            input.wheel = input.scroll_turn_x = input.scroll_turn_y = 0;
            input.left_button = input.right_button = input.middle_button = false;
            input.left_clicked = input.right_clicked = input.left_double_clicked = input.right_double_clicked = false;
            input.left_pressed = input.right_pressed = false;
        }
        if (input.debug_ui_keyboard) {
            input.typed.clear();
            const auto f12 = static_cast<std::size_t>(Key::F12);
            const auto grave = static_cast<std::size_t>(Key::Grave);
            const bool f12_pressed = input.pressed[f12];
            const bool grave_pressed = input.pressed[grave];
            const bool f12_held = input.held[f12];
            const bool grave_held = input.held[grave];
            std::fill(std::begin(input.pressed), std::end(input.pressed), false);
            std::fill(std::begin(input.held), std::end(input.held), false);
            input.pressed[f12] = f12_pressed;
            input.pressed[grave] = grave_pressed;
            input.held[f12] = f12_held;
            input.held[grave] = grave_held;
        }
    }
}

void SdlGpuRenderer::set_debug_ui_visible(bool visible) {
    if (!debug_ui_enabled_ || debug_ui_visible_ == visible) {
        return;
    }
    debug_ui_visible_ = visible;
    debug_ui_drawn_ = false;
    if (!visible) {
        // The SDL backend tracks held buttons independently of ImGuiIO. Cancel a drag
        // here since the real release may happen during gameplay and never reach it.
        SDL_Event release{};
        release.type = SDL_EVENT_MOUSE_BUTTON_UP;
        release.button.windowID = SDL_GetWindowID(window_);
        for (Uint8 button = SDL_BUTTON_LEFT; button <= SDL_BUTTON_X2; ++button) {
            release.button.button = button;
            ImGui_ImplSDL3_ProcessEvent(&release);
        }
        auto& io = ImGui::GetIO();
        io.ClearEventsQueue();
        io.ClearInputKeys();
        io.ClearInputMouse();
        ImGui::SetWindowFocus(nullptr);
        SDL_CaptureMouse(false);
        SDL_StopTextInput(window_);
    }
}

void SdlGpuRenderer::debug_ui_begin() {
    if (!debug_ui_enabled_) {
        return;
    }
    if (debug_ui_frame_begun_) {
        ImGui::EndFrame(); // the previous frame was never drawn (draw failed or was skipped)
    }
    ImGui_ImplSDLGPU3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    debug_ui_frame_begun_ = true;
}

void SdlGpuRenderer::drawable_size(std::uint32_t& width, std::uint32_t& height) const {
    int w = 0, h = 0;
    if (window_) {
        SDL_GetWindowSizeInPixels(window_, &w, &h);
    }
    width = static_cast<std::uint32_t>(std::max(w, 1));
    height = static_cast<std::uint32_t>(std::max(h, 1));
}

// --- Loading-time uploads -------------------------------------------------------

SDL_GPUCopyPass* SdlGpuRenderer::upload_pass() {
    if (!upload_cmd_) {
        upload_cmd_ = SDL_AcquireGPUCommandBuffer(device_);
    }
    if (upload_cmd_ && !upload_pass_) {
        upload_pass_ = SDL_BeginGPUCopyPass(upload_cmd_);
    }
    return upload_pass_;
}

// Copies `data` into a transfer buffer for an upload recorded right after. Small
// uploads share one staging buffer until the next flush; large ones get their own
// (released once recorded: SDL keeps it alive until the GPU is done).
bool SdlGpuRenderer::stage_upload(const void* data, std::uint32_t size, SDL_GPUTransferBuffer*& buffer,
                                  std::uint32_t& offset) {
    if (size > kStagingBytes / 4) {
        SDL_GPUTransferBufferCreateInfo ti{};
        ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        ti.size = size;
        buffer = SDL_CreateGPUTransferBuffer(device_, &ti);
        void* p = buffer ? SDL_MapGPUTransferBuffer(device_, buffer, false) : nullptr;
        if (!p) {
            if (buffer) {
                SDL_ReleaseGPUTransferBuffer(device_, buffer);
            }
            return false;
        }
        std::memcpy(p, data, size);
        SDL_UnmapGPUTransferBuffer(device_, buffer);
        offset = 0;
        return true;
    }
    if (!staging_) {
        SDL_GPUTransferBufferCreateInfo ti{};
        ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        ti.size = kStagingBytes;
        staging_ = SDL_CreateGPUTransferBuffer(device_, &ti);
        if (!staging_) {
            return false;
        }
    }
    staging_used_ = (staging_used_ + 15) & ~15u;
    if (staging_used_ + size > kStagingBytes) {
        if (!flush_uploads()) {
            return false;
        }
    }
    // A fresh buffer (cycled if the GPU still reads the old one) after every flush.
    auto* p = static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(device_, staging_, staging_used_ == 0));
    if (!p) {
        return false;
    }
    std::memcpy(p + staging_used_, data, size);
    SDL_UnmapGPUTransferBuffer(device_, staging_);
    buffer = staging_;
    offset = staging_used_;
    staging_used_ += size;
    return true;
}

void SdlGpuRenderer::upload_buffer(SDL_GPUBuffer* buffer, std::uint32_t offset, const void* data,
                                   std::uint32_t size, bool cycle) {
    SDL_GPUTransferBuffer* tb = nullptr;
    std::uint32_t at = 0;
    if (size == 0 || !stage_upload(data, size, tb, at)) {
        return;
    }
    SDL_GPUTransferBufferLocation src{tb, at};
    SDL_GPUBufferRegion dst{buffer, offset, size};
    SDL_UploadToGPUBuffer(upload_pass(), &src, &dst, cycle);
    if (tb != staging_) {
        SDL_ReleaseGPUTransferBuffer(device_, tb);
    }
    pending_upload_bytes_ += size;
}

Result<void> SdlGpuRenderer::flush_uploads() {
    if (!upload_cmd_) {
        staging_used_ = 0;
        return {};
    }
    if (upload_pass_) {
        SDL_EndGPUCopyPass(upload_pass_);
        upload_pass_ = nullptr;
    }
    for (auto* t : pending_mipmaps_) {
        SDL_GenerateMipmapsForGPUTexture(upload_cmd_, t);
    }
    pending_mipmaps_.clear();
    const bool ok = SDL_SubmitGPUCommandBuffer(upload_cmd_);
    upload_cmd_ = nullptr;
    pending_upload_bytes_ = 0;
    staging_used_ = 0;
    if (!ok) {
        return make_error(sdl_error("SDL_SubmitGPUCommandBuffer"));
    }
    return {};
}

namespace {

constexpr std::uint32_t kStreamFrom = 256; // smaller textures stay whole
constexpr std::uint32_t kStreamStart = 64; // the size a streamed texture starts with

} // namespace

Result<std::uint32_t> SdlGpuRenderer::create_streamed_texture(std::shared_ptr<render::TextureSource> source) {
    const model::Texture& shape = source->shape();
    const std::uint32_t size = std::max(shape.width, shape.height);
    const auto small = source->small();
    if (size < kStreamFrom || shape.mip_levels < 2 || !small ||
        render::texture_bytes_from(*small, 0) > small->data.size()) {
        const auto all = source->fetch(true);
        return all ? create_texture(*all, true) : Result<std::uint32_t>(make_error("texture cannot be read"));
    }
    std::uint32_t start = 0;
    while ((size >> start) > kStreamStart) {
        ++start;
    }
    const std::uint32_t kept = shape.mip_levels - small->mip_levels; // the first level always in memory
    start = std::max(render::usable_texture_level(shape, start), kept);
    auto handle = create_texture(render::texture_from_level(small, start - kept), true);
    if (!handle) {
        return handle;
    }
    StreamedTexture s;
    s.handle = *handle;
    s.format = shape.format == model::PixelFormat::Rgba8  ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB
               : shape.format == model::PixelFormat::Bc1 ? SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM_SRGB
               : shape.format == model::PixelFormat::Bc2 ? SDL_GPU_TEXTUREFORMAT_BC2_RGBA_UNORM_SRGB
                                                            : SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM_SRGB;
    s.resident = s.lowest = s.wanted = start;
    s.bytes = render::texture_bytes_from(shape, start);
    s.source = std::move(source);
    streamed_bytes_ += s.bytes;
    if (streamed_of_.size() <= *handle) {
        streamed_of_.resize(*handle + 1, -1);
    }
    streamed_of_[*handle] = static_cast<std::int32_t>(streamed_.size());
    streamed_.push_back(std::move(s));
    return handle;
}

// A new texture with the levels of `s` from `level` on, copied on the GPU from those it has.
std::optional<std::uint32_t> SdlGpuRenderer::shrink_texture(const StreamedTexture& s, std::uint32_t level) {
    const model::Texture& shape = s.source->shape();
    const auto side = [](std::uint32_t size, std::uint32_t l) { return std::max(1u, size >> l); };
    SDL_GPUTextureCreateInfo ci{};
    ci.type = SDL_GPU_TEXTURETYPE_2D;
    ci.format = s.format;
    ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ci.width = side(shape.width, level);
    ci.height = side(shape.height, level);
    ci.layer_count_or_depth = 1;
    ci.num_levels = shape.mip_levels - level;
    SDL_GPUTexture* smaller = SDL_CreateGPUTexture(device_, &ci);
    if (!smaller) {
        return std::nullopt;
    }
    SDL_GPUCopyPass* pass = upload_pass();
    for (std::uint32_t l = level; l < shape.mip_levels; ++l) {
        SDL_GPUTextureLocation from{}, to{};
        from.texture = textures_[s.handle];
        from.mip_level = l - s.resident;
        to.texture = smaller;
        to.mip_level = l - level;
        SDL_CopyGPUTextureToTexture(pass, &from, &to, side(shape.width, l), side(shape.height, l), 1, false);
    }
    textures_.push_back(smaller);
    return static_cast<std::uint32_t>(textures_.size() - 1);
}

// Replaces the GPU texture of a streamed one by one with the levels from `level` on.
// False if that failed or the source is still reading them.
bool SdlGpuRenderer::set_resident(StreamedTexture& s, std::uint32_t level, bool wait) {
    std::optional<std::uint32_t> made;
    if (level > s.resident) {
        made = shrink_texture(s, level);
    } else {
        auto pixels = s.source->small();
        std::uint32_t first = s.source->shape().mip_levels - pixels->mip_levels; // its first level
        if (level < first) {
            pixels = s.source->fetch(wait);
            s.fetching = !pixels && !wait;
            first = 0;
            if (!pixels) {
                return false;
            }
        }
        const model::Texture part = render::texture_from_level(pixels, level - first);
        if (auto uploaded = upload_texture(part, s.format, part.mip_levels, SDL_GPU_TEXTUREUSAGE_SAMPLER)) {
            made = *uploaded;
        }
    }
    if (!made) {
        return false;
    }
    SDL_GPUTexture* fresh = textures_[*made];
    if (*made == textures_.size() - 1) {
        textures_.pop_back();
    } else {
        textures_[*made] = nullptr;
    }
    SDL_ReleaseGPUTexture(device_, textures_[s.handle]); // SDL keeps it while frames use it
    textures_[s.handle] = fresh;
    streamed_bytes_ -= s.bytes;
    s.bytes = render::texture_bytes_from(s.source->shape(), level);
    streamed_bytes_ += s.bytes;
    s.resident = level;
    return true;
}

// Asks each texture drawn by `list` for the level its size on the screen needs, and loads it (at most
// `upload_limit` bytes a frame). Over the budget, what has not been drawn for longest goes back to its
// smallest levels.
void SdlGpuRenderer::stream_textures(const render::FrameParams& frame, const render::DrawList& list,
                                     std::uint32_t height, std::uint64_t upload_limit) {
    if (streamed_.empty()) {
        return;
    }
    // Once everything wanted is there, looking again every few frames is enough. A picture (no limit)
    // always looks.
    if (stream_settled_ && upload_limit != UINT64_MAX && ++stream_waited_ < 6) {
        return;
    }
    stream_waited_ = 0;
    ++stream_frame_;
    const Mat4& p = frame.projection;
    const bool perspective = p.m[3][2] != 0;
    const float focal = std::abs(p.m[1][1]) * static_cast<float>(height) * 0.5f; // pixels per unit at 1
    for (const render::DrawRange& range : list.ranges) {
        if (range.mesh >= meshes_.size()) {
            continue;
        }
        const GpuMesh& m = meshes_[range.mesh];
        // Pixels per model unit of the instance that shows the mesh largest.
        float best = 0;
        const std::size_t end = std::min<std::size_t>(std::size_t{range.first} + range.count,
                                                      list.instances.size());
        for (std::size_t i = range.first; i < end; ++i) {
            const auto& r = list.instances[i].rows;
            const float scale = std::sqrt(r[0][0] * r[0][0] + r[1][0] * r[1][0] + r[2][0] * r[2][0]);
            float pixels = focal * scale;
            if (perspective) {
                const auto at = [&](int row) {
                    return r[row][0] * m.center.x + r[row][1] * m.center.y + r[row][2] * m.center.z + r[row][3];
                };
                const float dx = at(0) - frame.eye.x, dy = at(1) - frame.eye.y, dz = at(2) - frame.eye.z;
                pixels /= std::max(std::sqrt(dx * dx + dy * dy + dz * dz) - m.radius * scale, 100.0f);
            }
            best = std::max(best, pixels);
        }
        for (std::size_t k = 0; k < m.submeshes.size(); ++k) {
            const std::uint32_t mat = m.submeshes[k].material;
            const std::uint32_t handle = mat < m.materials.size() ? m.materials[mat].texture : 0xffffffffu;
            if (handle >= streamed_of_.size() || streamed_of_[handle] < 0) {
                continue;
            }
            StreamedTexture& s = streamed_[static_cast<std::size_t>(streamed_of_[handle])];
            const float repeat = k < m.texture_size.size() ? m.texture_size[k] : 0.0f;
            // Twice the pixels: surfaces seen at a slant and detail in part of the texture.
            const std::uint32_t level =
                repeat > 0 ? render::wanted_texture_level(std::max(s.source->shape().width, s.source->shape().height),
                                                          repeat * best * 2.0f)
                           : 0;
            if (s.used != stream_frame_) {
                s.used = stream_frame_;
                s.wanted = s.lowest;
            }
            s.wanted = std::min(s.wanted, render::usable_texture_level(s.source->shape(), level));
        }
    }
    const bool wait = upload_limit == UINT64_MAX;
    // Few at a time are read in advance, so that a fast camera leaves no long queue of old wishes.
    constexpr std::size_t kFetchAtOnce = 24;
    std::size_t fetching = 0;
    for (StreamedTexture& s : streamed_) {
        const bool wanted = s.used == stream_frame_ && s.wanted < s.resident;
        if (wait && wanted) {
            s.source->prepare(); // all at once, on the source's threads
        } else if (s.fetching && !wanted) {
            s.fetching = !s.source->fetch(false); // no longer needed: takes and drops what was read
        }
        fetching += s.fetching;
    }
    std::uint64_t uploaded = 0;
    for (StreamedTexture& s : streamed_) {
        if (s.used != stream_frame_ || s.wanted >= s.resident || uploaded >= upload_limit ||
            (!wait && !s.fetching && fetching >= kFetchAtOnce)) {
            continue;
        }
        const bool was_fetching = s.fetching;
        const std::uint64_t grow = render::texture_bytes_from(s.source->shape(), s.wanted) - s.bytes;
        while (streamed_bytes_ + grow > streaming_budget_) {
            StreamedTexture* oldest = nullptr;
            for (StreamedTexture& o : streamed_) {
                const std::uint32_t keep = o.used == stream_frame_ ? o.wanted : o.lowest;
                if (o.resident < keep && (!oldest || o.used < oldest->used)) {
                    oldest = &o;
                }
            }
            if (!oldest || !set_resident(*oldest, oldest->used == stream_frame_ ? oldest->wanted : oldest->lowest,
                                         wait)) {
                break;
            }
        }
        if (streamed_bytes_ + grow <= streaming_budget_ && set_resident(s, s.wanted, wait)) {
            uploaded += s.bytes;
        }
        if (s.fetching && !was_fetching) {
            ++fetching;
        }
    }
    stream_settled_ = uploaded == 0 && fetching == 0;
}

Result<std::uint32_t> SdlGpuRenderer::create_texture(const model::Texture& texture, bool srgb) {
    SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_INVALID;
    switch (texture.format) {
    case model::PixelFormat::Rgba8:
        format = srgb ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        break;
    case model::PixelFormat::Bc1:
        format = srgb ? SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM_SRGB : SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM;
        break;
    case model::PixelFormat::Bc2:
        format = srgb ? SDL_GPU_TEXTUREFORMAT_BC2_RGBA_UNORM_SRGB : SDL_GPU_TEXTUREFORMAT_BC2_RGBA_UNORM;
        break;
    case model::PixelFormat::Bc3:
        format = srgb ? SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM_SRGB : SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM;
        break;
    default:
        return make_error("unsupported texture format");
    }
    if (!SDL_GPUTextureSupportsFormat(device_, format, SDL_GPU_TEXTURETYPE_2D,
                                      SDL_GPU_TEXTUREUSAGE_SAMPLER)) {
        return make_error("the GPU cannot sample this texture format");
    }
    return upload_texture(texture, format, texture.mip_levels, SDL_GPU_TEXTUREUSAGE_SAMPLER);
}

Result<std::uint32_t> SdlGpuRenderer::create_texture(const model::Image& image, bool srgb) {
    if (!image.valid() || image.width == 0 || image.height == 0) {
        return make_error("invalid image");
    }
    // Level 0 from the image; the GPU fills the other levels.
    const model::Texture t{model::PixelFormat::Rgba8, image.width, image.height, image.rgba};
    const auto levels = static_cast<std::uint32_t>(std::bit_width(std::max(image.width, image.height)));
    const SDL_GPUTextureFormat format = srgb && srgb_images_ ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB
                                                             : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    auto handle =
        upload_texture(t, format, levels, SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET);
    if (handle && levels > 1) {
        pending_mipmaps_.push_back(textures_[*handle]);
    }
    return handle;
}

void SdlGpuRenderer::destroy_texture(std::uint32_t texture) {
    std::erase_if(movies_, [texture](const auto& m) { return m.first == texture || m.second == texture; });
    // 0 is the white texture that stands in for missing ones.
    if (texture == 0 || texture >= textures_.size() || !textures_[texture] || !flush_uploads()) {
        return;
    }
    SDL_ReleaseGPUTexture(device_, textures_[texture]); // SDL keeps it while frames use it
    textures_[texture] = nullptr;
    release_stream_texture(texture);
    if (texture < streamed_of_.size() && streamed_of_[texture] >= 0) {
        const auto at = static_cast<std::size_t>(streamed_of_[texture]);
        streamed_bytes_ -= streamed_[at].bytes;
        streamed_[at] = std::move(streamed_.back());
        streamed_.pop_back();
        if (at < streamed_.size()) {
            streamed_of_[streamed_[at].handle] = static_cast<std::int32_t>(at);
        }
        streamed_of_[texture] = -1;
    }
}

void SdlGpuRenderer::release_stream_texture(std::uint32_t handle) {
    for (std::size_t i = 0; i < stream_textures_.size(); ++i) {
        if (stream_textures_[i].handle == handle) {
            SDL_ReleaseGPUTransferBuffer(device_, stream_textures_[i].transfer); // kept while a copy uses it
            stream_textures_.erase(stream_textures_.begin() + static_cast<std::ptrdiff_t>(i));
            return;
        }
    }
}

Result<std::uint32_t> SdlGpuRenderer::create_stream_texture(std::uint32_t width, std::uint32_t height, bool srgb) {
    if (width == 0 || height == 0 || width > 4096 || height > 4096) {
        return make_error("bad stream texture size");
    }
    SDL_GPUTextureCreateInfo ci{};
    ci.type = SDL_GPU_TEXTURETYPE_2D;
    ci.format = srgb ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ci.width = width;
    ci.height = height;
    ci.layer_count_or_depth = 1;
    ci.num_levels = 1;
    SDL_GPUTexture* tex = SDL_CreateGPUTexture(device_, &ci);
    if (!tex) {
        return make_error(sdl_error("SDL_CreateGPUTexture"));
    }
    SDL_GPUTransferBufferCreateInfo ti{};
    ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    ti.size = width * height * 4;
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(device_, &ti);
    if (!tb) {
        SDL_ReleaseGPUTexture(device_, tex);
        return make_error(sdl_error("SDL_CreateGPUTransferBuffer"));
    }
    textures_.push_back(tex);
    const auto handle = static_cast<std::uint32_t>(textures_.size() - 1);
    stream_textures_.push_back({handle, width, height, tb, false});
    return handle;
}

void SdlGpuRenderer::update_stream_texture(std::uint32_t texture, std::span<const std::uint8_t> rgba) {
    for (StreamTexture& st : stream_textures_) {
        if (st.handle != texture) {
            continue;
        }
        const std::size_t bytes = std::size_t{st.width} * st.height * 4;
        if (rgba.size() < bytes) {
            return;
        }
        // Cycling: a copy still in flight keeps its buffer, this picture gets a fresh one.
        auto* p = static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(device_, st.transfer, true));
        if (!p) {
            return;
        }
        std::memcpy(p, rgba.data(), bytes);
        SDL_UnmapGPUTransferBuffer(device_, st.transfer);
        st.dirty = true;
        return;
    }
}

void SdlGpuRenderer::upload_stream_textures(SDL_GPUCommandBuffer* cmd) {
    SDL_GPUCopyPass* copy = nullptr;
    for (StreamTexture& st : stream_textures_) {
        if (!st.dirty || st.handle >= textures_.size() || !textures_[st.handle]) {
            continue;
        }
        if (!copy) {
            copy = SDL_BeginGPUCopyPass(cmd);
            if (!copy) {
                return;
            }
        }
        SDL_GPUTextureTransferInfo src{};
        src.transfer_buffer = st.transfer;
        SDL_GPUTextureRegion dst{};
        dst.texture = textures_[st.handle];
        dst.w = st.width;
        dst.h = st.height;
        dst.d = 1;
        SDL_UploadToGPUTexture(copy, &src, &dst, true); // a frame still drawing keeps the last picture
        st.dirty = false;
    }
    if (copy) {
        SDL_EndGPUCopyPass(copy);
    }
}

void SdlGpuRenderer::destroy_mesh(std::uint32_t mesh) {
    if (mesh >= meshes_.size() || meshes_[mesh].block >= blocks_.size() || meshes_[mesh].submeshes.empty()) {
        return;
    }
    const GpuMesh& m = meshes_[mesh];
    if (blocks_[m.block].dedicated && !flush_uploads()) {
        return;
    }
    retired_.push_back({mesh, m.block, m.first_vertex, m.vertices_taken, m.first_index, m.indices_taken,
                        mesh_frame_});
    if (Block& b = blocks_[m.block]; b.dedicated) {
        SDL_ReleaseGPUBuffer(device_, b.vertices); // SDL keeps them while frames use them
        SDL_ReleaseGPUBuffer(device_, b.indices);
        b.vertices = nullptr;
        b.indices = nullptr;
    }
    meshes_[mesh] = GpuMesh{}; // nothing to draw
}

void SdlGpuRenderer::reuse_retired() {
    constexpr std::uint64_t kFramesInFlight = 4; // more than SDL lets wait
    while (!retired_.empty() && retired_.front().frame + kFramesInFlight <= mesh_frame_) {
        const RetiredMesh r = retired_.front();
        retired_.pop_front();
        free_meshes_.push_back(r.mesh);
        Block& b = blocks_[r.block];
        if (!b.dedicated) {
            b.vertex_room.give_back(r.first_vertex, r.vertices);
            b.index_room.give_back(r.first_index, r.indices);
            if (b.vertex_room.used() > 0 || b.index_room.used() > 0 || !flush_uploads()) {
                continue;
            }
            SDL_ReleaseGPUBuffer(device_, b.vertices);
            SDL_ReleaseGPUBuffer(device_, b.indices);
        }
        b = Block{};
        free_blocks_.push_back(r.block);
    }
}

std::uint32_t SdlGpuRenderer::keep_mesh(GpuMesh&& mesh) {
    if (!free_meshes_.empty()) {
        const std::uint32_t handle = free_meshes_.back();
        free_meshes_.pop_back();
        meshes_[handle] = std::move(mesh);
        return handle;
    }
    meshes_.push_back(std::move(mesh));
    return static_cast<std::uint32_t>(meshes_.size() - 1);
}

void SdlGpuRenderer::release_scene() {
    if (!flush_uploads()) {
        return;
    }
    material_maps_used_ = false;
    if (ray_buffer_) {
        SDL_ReleaseGPUBuffer(device_, ray_buffer_);
        ray_buffer_ = nullptr;
        ray_side_ = 0;
        ray_bytes_ = 0;
    }
    // SDL keeps what frames still in flight use until they are done.
    for (std::size_t i = own_textures_; i < textures_.size(); ++i) {
        if (textures_[i]) {
            SDL_ReleaseGPUTexture(device_, textures_[i]);
        }
    }
    textures_.resize(std::min(own_textures_, textures_.size()));
    streamed_.clear();
    streamed_of_.clear();
    streamed_bytes_ = 0;
    for (const StreamTexture& st : stream_textures_) {
        SDL_ReleaseGPUTransferBuffer(device_, st.transfer);
    }
    stream_textures_.clear();
    for (auto& b : blocks_) {
        if (b.vertices) { // destroy_mesh leaves its block empty
            SDL_ReleaseGPUBuffer(device_, b.vertices);
            SDL_ReleaseGPUBuffer(device_, b.indices);
        }
    }
    blocks_.clear();
    meshes_.clear();
    retired_.clear();
    free_meshes_.clear();
    free_blocks_.clear();
    bone_rows_.clear();
    bones_dirty_begin_ = bones_dirty_end_ = 0;
    render::HeightTexture flat;
    flat.width = flat.height = 1;
    flat.values = {0};
    flat.spacing = 1;
    static_cast<void>(set_terrain_heights(flat));
    water_.params[2] = 0;
}

Result<std::uint64_t> SdlGpuRenderer::create_ui_image(const model::Image& image) {
    if (!debug_ui_enabled_ || !image.valid() || image.width == 0 || image.height == 0) {
        return make_error("no user interface, or an empty picture");
    }
    // Not sRGB: the interface is drawn with the values as they are.
    const model::Texture t{model::PixelFormat::Rgba8, image.width, image.height, image.rgba};
    auto handle = upload_texture(t, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, 1, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    if (!handle) {
        return handle.error();
    }
    SDL_GPUTexture* texture = textures_.back();
    textures_.pop_back();
    ui_images_.push_back(texture);
    if (auto r = flush_uploads(); !r) {
        return r.error();
    }
    return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(texture));
}

void SdlGpuRenderer::destroy_ui_image(std::uint64_t image) {
    const auto it = std::find_if(ui_images_.begin(), ui_images_.end(), [image](SDL_GPUTexture* t) {
        return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(t)) == image;
    });
    if (it != ui_images_.end()) {
        SDL_ReleaseGPUTexture(device_, *it);
        ui_images_.erase(it);
    }
}

void SdlGpuRenderer::choose_folder(const std::string& start) {
    if (!window_) {
        return;
    }
    const auto answer = [](void* userdata, const char* const* list, int) {
        const std::unique_ptr<std::shared_ptr<FolderChoice>> choice(
            static_cast<std::shared_ptr<FolderChoice>*>(userdata));
        if (list && list[0]) {
            std::lock_guard lock((*choice)->mutex);
            (*choice)->path = list[0];
        }
    };
    SDL_ShowOpenFolderDialog(answer, new std::shared_ptr<FolderChoice>(folder_), window_,
                             start.empty() ? nullptr : start.c_str(), false);
}

void SdlGpuRenderer::choose_file(const std::string& start, const char* kind, const char* extension) {
    if (!window_) {
        return;
    }
    const auto answer = [](void* userdata, const char* const* list, int) {
        const std::unique_ptr<std::shared_ptr<FolderChoice>> choice(
            static_cast<std::shared_ptr<FolderChoice>*>(userdata));
        if (list && list[0]) {
            std::lock_guard lock((*choice)->mutex);
            (*choice)->path = list[0];
        }
    };
    // The dialog may read the filter after this returns.
    static std::string name, pattern;
    static SDL_DialogFileFilter filter;
    name = kind;
    pattern = extension;
    filter = {name.c_str(), pattern.c_str()};
    SDL_ShowOpenFileDialog(answer, new std::shared_ptr<FolderChoice>(folder_), window_, &filter, 1,
                           start.empty() ? nullptr : start.c_str(), false);
}

std::optional<std::string> SdlGpuRenderer::take_chosen_folder() {
    std::lock_guard lock(folder_->mutex);
    return std::exchange(folder_->path, std::nullopt);
}

Result<std::uint32_t> SdlGpuRenderer::upload_texture(const model::Texture& texture,
                                                     SDL_GPUTextureFormat format, std::uint32_t levels,
                                                     SDL_GPUTextureUsageFlags usage) {
    if (texture.width == 0 || texture.height == 0 || texture.mip_levels == 0) {
        return make_error("empty texture");
    }
    // Levels present in the data, all of them in one upload.
    std::size_t total = 0;
    for (std::uint32_t l = 0; l < texture.mip_levels; ++l) {
        total += model::texture_level_size(texture.format, std::max(1u, texture.width >> l),
                                           std::max(1u, texture.height >> l));
    }
    if (total > texture.data.size() || total > 0xffffffffu) {
        return make_error("texture data shorter than its mip levels");
    }
    SDL_GPUTextureCreateInfo ci{};
    ci.type = SDL_GPU_TEXTURETYPE_2D;
    ci.format = format;
    ci.usage = usage;
    ci.width = texture.width;
    ci.height = texture.height;
    ci.layer_count_or_depth = 1;
    ci.num_levels = std::max(levels, texture.mip_levels);
    SDL_GPUTexture* tex = SDL_CreateGPUTexture(device_, &ci);
    if (!tex) {
        return make_error(sdl_error("SDL_CreateGPUTexture"));
    }
    SDL_GPUTransferBuffer* tb = nullptr;
    std::uint32_t at = 0;
    if (!stage_upload(texture.data.data(), static_cast<std::uint32_t>(total), tb, at)) {
        SDL_ReleaseGPUTexture(device_, tex);
        return make_error(sdl_error("staging a texture upload"));
    }
    SDL_GPUCopyPass* pass = upload_pass();
    std::size_t offset = at;
    for (std::uint32_t l = 0; l < texture.mip_levels; ++l) {
        const std::uint32_t w = std::max(1u, texture.width >> l);
        const std::uint32_t h = std::max(1u, texture.height >> l);
        SDL_GPUTextureTransferInfo src{};
        src.transfer_buffer = tb;
        src.offset = static_cast<Uint32>(offset);
        SDL_GPUTextureRegion dst{};
        dst.texture = tex;
        dst.mip_level = l;
        dst.w = w;
        dst.h = h;
        dst.d = 1;
        SDL_UploadToGPUTexture(pass, &src, &dst, false);
        offset += model::texture_level_size(texture.format, w, h);
    }
    if (tb != staging_) {
        SDL_ReleaseGPUTransferBuffer(device_, tb);
    }
    pending_upload_bytes_ += total;
    textures_.push_back(tex);
    if (pending_upload_bytes_ > kFlushBytes) {
        if (auto r = flush_uploads(); !r) {
            return r.error();
        }
    }
    return static_cast<std::uint32_t>(textures_.size() - 1);
}

Result<std::uint32_t> SdlGpuRenderer::allocate_block(bool skinned, std::uint32_t vertex_bytes,
                                                     std::uint32_t index_bytes, bool dedicated) {
    Block b;
    b.skinned = skinned;
    b.dedicated = dedicated;
    const std::uint32_t stride = skinned ? sizeof(render::SkinnedVertex) : sizeof(render::Vertex);
    b.vertex_room = render::RangeAllocator(vertex_bytes / stride);
    b.index_room = render::RangeAllocator(index_bytes / static_cast<std::uint32_t>(sizeof(std::uint32_t)));
    SDL_GPUBufferCreateInfo bi{};
    bi.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    bi.size = vertex_bytes;
    b.vertices = SDL_CreateGPUBuffer(device_, &bi);
    bi.usage = SDL_GPU_BUFFERUSAGE_INDEX;
    bi.size = index_bytes;
    b.indices = SDL_CreateGPUBuffer(device_, &bi);
    if (!b.vertices || !b.indices) {
        SDL_ReleaseGPUBuffer(device_, b.vertices);
        SDL_ReleaseGPUBuffer(device_, b.indices);
        return make_error(sdl_error("SDL_CreateGPUBuffer"));
    }
    if (!free_blocks_.empty()) {
        const std::uint32_t at = free_blocks_.back();
        free_blocks_.pop_back();
        blocks_[at] = std::move(b);
        return at;
    }
    blocks_.push_back(std::move(b));
    return static_cast<std::uint32_t>(blocks_.size() - 1);
}

Result<std::uint32_t> SdlGpuRenderer::create_mesh(const render::RenderMesh& given, bool dynamic) {
    const bool skinned =
        !given.skinned_vertices.empty() && given.skinned_vertices.size() == given.vertices.size();
    // A mesh that keeps its vertices is made cheaper to draw: each vertex once, in the order the GPU's
    // caches want them. A caller may rewrite those of a dynamic one by their index.
    const bool ordered = !dynamic && !given.lods && render::whole_triangles(given);
    render::RenderMesh own_order;
    if (ordered) {
        own_order = given;
        render::order_mesh(own_order);
    }
    const render::RenderMesh& mesh = ordered ? own_order : given;
    GpuMesh g;
    g.skinned = skinned;
    g.dynamic = dynamic && !skinned;
    g.ground = mesh.ground;
    g.vertex_count = static_cast<std::uint32_t>(mesh.vertices.size());
    g.submeshes = mesh.submeshes;
    g.materials = mesh.materials;
    for (const render::Material& m : mesh.materials) {
        material_maps_used_ |= m.maps.surface != render::kNoTexture || m.maps.response != render::kNoTexture;
    }
    g.center = {(mesh.bounds.min.x + mesh.bounds.max.x) * 0.5f, (mesh.bounds.min.y + mesh.bounds.max.y) * 0.5f,
                (mesh.bounds.min.z + mesh.bounds.max.z) * 0.5f};
    {
        const float x = mesh.bounds.max.x - g.center.x, y = mesh.bounds.max.y - g.center.y,
                    z = mesh.bounds.max.z - g.center.z;
        g.radius = std::sqrt(x * x + y * y + z * z);
    }
    g.texture_size.reserve(mesh.submeshes.size());
    for (const render::Submesh& sm : mesh.submeshes) {
        g.texture_size.push_back(render::texture_world_size(mesh, sm));
    }
    if (!g.submeshes.empty()) {
        g.shadow_whole = true;
        g.shadow_first = g.submeshes.front().first_index;
        for (std::size_t i = 0; i < g.submeshes.size(); ++i) {
            const auto& sm = g.submeshes[i];
            const bool alpha =
                sm.material < g.materials.size() && g.materials[sm.material].alpha == render::AlphaMode::Test;
            const bool contiguous = sm.first_index == g.shadow_first + g.shadow_count;
            g.shadow_contiguous = (i == 0 ? true : g.shadow_contiguous) && contiguous;
            if (sm.material < g.materials.size() && g.materials[sm.material].shading == render::Shading::Glass) {
                g.has_glass = true;
            }
            g.shadow_whole = g.shadow_whole && !alpha && !g.has_glass && contiguous;
            g.shadow_count += sm.index_count;
        }
    }
    const std::uint32_t stride = skinned ? sizeof(render::SkinnedVertex) : sizeof(render::Vertex);
    const std::uint64_t vbytes64 = std::uint64_t{g.vertex_count} * stride;
    const std::uint64_t ibytes64 = mesh.indices.size() * sizeof(std::uint32_t);
    if (vbytes64 > 0x3fffffff || ibytes64 > 0x7fffffff) { // the levels add at most as many vertices
        return make_error("mesh too large");
    }
    auto vbytes = static_cast<std::uint32_t>(vbytes64);
    auto ibytes = static_cast<std::uint32_t>(ibytes64);
    if (vbytes == 0 || ibytes == 0) {
        g.submeshes.clear();
        return keep_mesh(std::move(g));
    }
    for (const auto& sm : g.submeshes) {
        if (std::uint64_t{sm.first_index} + sm.index_count > mesh.indices.size()) {
            return make_error("submesh outside the index list");
        }
    }
    for (const std::uint32_t i : mesh.indices) {
        if (i >= g.vertex_count) {
            return make_error("index outside the vertex list");
        }
    }
    g.shadow_lod[0] = {g.shadow_first, g.shadow_count, 0};
    g.shape.center = g.center;
    g.shape.radius = g.radius;
    g.shape.keep = skinned; // people are never too small to draw
    render::MeshLodData extra;
    if (mesh.allow_lod && !g.dynamic && g.shadow_contiguous && g.radius > 0 && ibytes < (1u << 27)) {
        render::MeshLods made_now;
        if (!mesh.lods || mesh.lods->contiguous != g.shadow_whole) {
            made_now = render::build_mesh_lods(mesh, g.shadow_whole);
        }
        const render::MeshLods& lods =
            mesh.lods && mesh.lods->contiguous == g.shadow_whole ? *mesh.lods : made_now;
        std::copy(lods.levels.begin(), lods.levels.end(), g.simplified.begin());
        g.shape.level_radius = lods.size * 0.5f;
        if (lods.cards.index_count > 0 && lods.cards.material < g.materials.size()) {
            g.simplified[render::kCardLevel - 1] = {lods.cards};
            g.shape.cards = true;
        }
        extra = lods.extra;
        for (std::uint8_t level = 1; level <= render::kMeshLods; ++level) {
            const bool made = !g.simplified[level - 1u].empty();
            g.shape.level[level] = made ? level : g.shape.level[level - 1u];
            g.shadow_lod[level] = made ? lods.whole[level - 1u] : g.shadow_lod[level - 1u];
        }
        ibytes += static_cast<std::uint32_t>(extra.indices.size() * sizeof(std::uint32_t));
        vbytes += static_cast<std::uint32_t>(extra.vertices.size() * stride); // none for a skinned mesh
    }
    const std::uint32_t block_vertex = skinned ? kSkinnedBlockVertexBytes : kStaticBlockVertexBytes;
    const std::uint32_t block_index = skinned ? kSkinnedBlockIndexBytes : kStaticBlockIndexBytes;
    const std::uint32_t vertices = vbytes / stride;
    const auto indices = ibytes / static_cast<std::uint32_t>(sizeof(std::uint32_t));
    std::uint32_t block = 0xffffffff;
    const auto take = [&](std::size_t at) {
        Block& b = blocks_[at];
        const auto vertex = b.vertex_room.take(vertices);
        if (!vertex) {
            return false;
        }
        const auto index = b.index_room.take(indices);
        if (!index) {
            b.vertex_room.give_back(*vertex, vertices);
            return false;
        }
        block = static_cast<std::uint32_t>(at);
        g.first_vertex = *vertex;
        g.first_index = *index;
        return true;
    };
    if (g.dynamic || vbytes > block_vertex / 2 || ibytes > block_index / 2) {
        auto b = allocate_block(skinned, vbytes, ibytes, true);
        if (!b) {
            return b.error();
        }
        static_cast<void>(take(*b)); // it is as large as the mesh
    } else {
        // The newest block of this kind with room; vertex offsets are in whole vertices.
        for (std::size_t i = blocks_.size(); i-- > 0;) {
            if (blocks_[i].vertices && blocks_[i].skinned == skinned && !blocks_[i].dedicated && take(i)) {
                break;
            }
        }
        if (block == 0xffffffff) {
            auto b = allocate_block(skinned, block_vertex, block_index, false);
            if (!b) {
                return b.error();
            }
            static_cast<void>(take(*b));
        }
    }
    const Block& b = blocks_[block];
    g.block = block;
    g.vertices_taken = vertices;
    g.indices_taken = indices;
    const std::uint32_t vertex_at = g.first_vertex * stride;
    const std::uint32_t index_at = g.first_index * static_cast<std::uint32_t>(sizeof(std::uint32_t));
    if (skinned) {
        upload_buffer(b.vertices, vertex_at, mesh.skinned_vertices.data(), vbytes, false);
    } else {
        const auto own = static_cast<std::uint32_t>(vbytes64);
        upload_buffer(b.vertices, vertex_at, mesh.vertices.data(), own, false);
        if (vbytes > own) {
            upload_buffer(b.vertices, vertex_at + own, extra.vertices.data(), vbytes - own, false);
        }
    }
    upload_buffer(b.indices, index_at, mesh.indices.data(), static_cast<std::uint32_t>(ibytes64), false);
    if (!extra.indices.empty()) {
        upload_buffer(b.indices, index_at + static_cast<std::uint32_t>(ibytes64), extra.indices.data(),
                      ibytes - static_cast<std::uint32_t>(ibytes64), false);
    }
    const std::uint32_t handle = keep_mesh(std::move(g));
    if (pending_upload_bytes_ > kFlushBytes) {
        if (auto r = flush_uploads(); !r) {
            return r.error();
        }
    }
    return handle;
}

void SdlGpuRenderer::update_vertices(std::uint32_t mesh, std::span<const render::Vertex> vertices) {
    if (mesh >= meshes_.size() || !meshes_[mesh].dynamic || vertices.size() != meshes_[mesh].vertex_count) {
        return;
    }
    upload_buffer(blocks_[meshes_[mesh].block].vertices, 0, vertices.data(),
                  static_cast<std::uint32_t>(vertices.size_bytes()), true);
}

Result<std::uint32_t> SdlGpuRenderer::allocate_bones(std::uint32_t count) {
    const auto first = static_cast<std::uint32_t>(bone_rows_.size() / 12);
    if (std::uint64_t{first} + count > (1u << 22)) {
        return make_error("too many bones");
    }
    bone_rows_.resize(bone_rows_.size() + std::size_t{count} * 12);
    for (std::uint32_t b = first; b < first + count; ++b) {
        float* r = &bone_rows_[std::size_t{b} * 12];
        r[0] = r[5] = r[10] = 1; // identity
    }
    if (bones_dirty_begin_ == bones_dirty_end_) {
        bones_dirty_begin_ = first;
    }
    bones_dirty_begin_ = std::min(bones_dirty_begin_, first);
    bones_dirty_end_ = first + count;
    return first;
}

void SdlGpuRenderer::update_bones(std::uint32_t first, std::span<const Mat4> bones) {
    const std::size_t total = bone_rows_.size() / 12;
    if (first >= total) {
        return;
    }
    const auto n = static_cast<std::uint32_t>(std::min<std::size_t>(bones.size(), total - first));
    for (std::uint32_t i = 0; i < n; ++i) {
        float* r = &bone_rows_[(std::size_t{first} + i) * 12];
        for (std::size_t row = 0; row < 3; ++row) {
            for (std::size_t c = 0; c < 4; ++c) {
                r[row * 4 + c] = bones[i].m[row][c];
            }
        }
    }
    if (bones_dirty_begin_ == bones_dirty_end_) {
        bones_dirty_begin_ = first;
        bones_dirty_end_ = first + n;
    } else {
        bones_dirty_begin_ = std::min(bones_dirty_begin_, first);
        bones_dirty_end_ = std::max(bones_dirty_end_, first + n);
    }
}

// --- Frames ---------------------------------------------------------------------

bool SdlGpuRenderer::ensure_buffer(SDL_GPUBuffer*& buffer, std::uint32_t& capacity, std::uint32_t needed,
                                   SDL_GPUBufferUsageFlags usage) {
    if (buffer && needed <= capacity) {
        return true;
    }
    if (buffer) {
        SDL_ReleaseGPUBuffer(device_, buffer);
    }
    capacity = std::max<std::uint32_t>(needed + needed / 2, 64 * 1024);
    SDL_GPUBufferCreateInfo bi{};
    bi.usage = usage;
    bi.size = capacity;
    buffer = SDL_CreateGPUBuffer(device_, &bi);
    if (!buffer) {
        capacity = 0;
    }
    return buffer != nullptr;
}

bool SdlGpuRenderer::ensure_transfer(SDL_GPUTransferBuffer*& buffer, std::uint32_t& capacity,
                                     std::uint32_t needed) {
    if (buffer && needed <= capacity) {
        return true;
    }
    if (buffer) {
        SDL_ReleaseGPUTransferBuffer(device_, buffer);
    }
    capacity = std::max<std::uint32_t>(needed + needed / 2, 64 * 1024);
    SDL_GPUTransferBufferCreateInfo ti{};
    ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    ti.size = capacity;
    buffer = SDL_CreateGPUTransferBuffer(device_, &ti);
    if (!buffer) {
        capacity = 0;
    }
    return buffer != nullptr;
}

Result<void> SdlGpuRenderer::upload_frame_data(SDL_GPUCommandBuffer* cmd, const render::DrawList& list,
                                               const render::ShadowFrame* shadows,
                                               const render::LampFrame* lamps,
                                               const render::HeroFrame* heroes,
                                               const render::EmergencyShadowFrame* vehicles,
                                               const render::DrawList* highlight) {
    // The scene's instances first, then those of every shadow render, of the lamp map's, of the
    // hero lights' and of the vehicles', then the target highlight's (one more render).
    std::size_t instance_count = list.instances.size();
    const std::size_t shadow_renders = shadows ? shadows->render_count : 0;
    const std::size_t lamp_renders = lamps ? lamps->render_count : 0;
    lamp_base_ = shadow_renders;
    hero_base_ = shadow_renders + lamp_renders;
    vehicle_base_ = hero_base_ + (heroes ? heroes->count : 0);
    highlight_base_ = vehicle_base_ + (vehicles ? vehicles->count : 0);
    const std::size_t renders = highlight_base_ + (highlight ? 1 : 0);
    if (shadow_bases_.size() < renders) {
        shadow_bases_.resize(renders);
    }
    const auto list_of = [&](std::size_t i) -> const std::vector<render::GpuInstance>& {
        return i < shadow_renders  ? shadows->renders[i].list.instances
               : i < hero_base_    ? lamps->renders[i - shadow_renders].list.instances
               : i < vehicle_base_ ? heroes->renders[i - hero_base_].list.instances
               : i < highlight_base_ ? vehicles->renders[i - vehicle_base_].list.instances
                                     : highlight->instances;
    };
    for (std::size_t i = 0; i < renders; ++i) {
        shadow_bases_[i] = static_cast<std::uint32_t>(instance_count);
        instance_count += list_of(i).size();
    }
    const auto instance_bytes = static_cast<std::uint32_t>(instance_count * sizeof(render::GpuInstance));
    const auto bone_bytes = static_cast<std::uint32_t>(bone_rows_.size() * sizeof(float));
    if (!ensure_buffer(instances_, instance_capacity_, instance_bytes, SDL_GPU_BUFFERUSAGE_VERTEX)) {
        return make_error(sdl_error("creating the instance buffer"));
    }
    if (bone_bytes > bone_capacity_ || !bones_) {
        if (!ensure_buffer(bones_, bone_capacity_, std::max<std::uint32_t>(bone_bytes, 48),
                           SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ)) {
            return make_error(sdl_error("creating the bone buffer"));
        }
        bones_reupload_ = true;
    }
    std::uint32_t bone_begin = 0, bone_end = 0; // in bytes
    if (bones_reupload_) {
        bone_end = bone_bytes;
    } else if (bones_dirty_begin_ < bones_dirty_end_) {
        bone_begin = bones_dirty_begin_ * 48;
        bone_end = bones_dirty_end_ * 48;
    }
    if (instance_bytes == 0 && bone_end == bone_begin) {
        return {};
    }
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    if (instance_bytes > 0) {
        if (!ensure_transfer(instance_transfer_, instance_transfer_capacity_, instance_bytes)) {
            SDL_EndGPUCopyPass(copy);
            return make_error(sdl_error("creating a transfer buffer"));
        }
        if (auto* p =
                static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(device_, instance_transfer_, true))) {
            const std::size_t scene_bytes = list.instances.size() * sizeof(render::GpuInstance);
            if (scene_bytes > 0) {
                std::memcpy(p, list.instances.data(), scene_bytes);
            }
            for (std::size_t i = 0; i < renders; ++i) {
                const auto& instances = list_of(i);
                if (!instances.empty()) {
                    std::memcpy(p + std::size_t{shadow_bases_[i]} * sizeof(render::GpuInstance),
                                instances.data(), instances.size() * sizeof(render::GpuInstance));
                }
            }
            SDL_UnmapGPUTransferBuffer(device_, instance_transfer_);
            SDL_GPUTransferBufferLocation src{instance_transfer_, 0};
            SDL_GPUBufferRegion dst{instances_, 0, instance_bytes};
            SDL_UploadToGPUBuffer(copy, &src, &dst, true);
        }
    }
    if (bone_end > bone_begin) {
        const std::uint32_t size = bone_end - bone_begin;
        if (ensure_transfer(bone_transfer_, bone_transfer_capacity_, size)) {
            if (void* p = SDL_MapGPUTransferBuffer(device_, bone_transfer_, true)) {
                std::memcpy(p, reinterpret_cast<const std::uint8_t*>(bone_rows_.data()) + bone_begin, size);
                SDL_UnmapGPUTransferBuffer(device_, bone_transfer_);
                SDL_GPUTransferBufferLocation src{bone_transfer_, 0};
                SDL_GPUBufferRegion dst{bones_, bone_begin, size};
                SDL_UploadToGPUBuffer(copy, &src, &dst, false);
                bones_dirty_begin_ = bones_dirty_end_ = 0;
                bones_reupload_ = false;
            }
        }
    }
    SDL_EndGPUCopyPass(copy);
    return {};
}

void SdlGpuRenderer::update_detail_sampler() {
    const auto& requested = detail_debug.sampling;
    if (requested == applied_sampling_) {
        return;
    }
    SDL_GPUSampler* next = nullptr;
    SDL_GPUSampler* next_tile = nullptr;
    if (requested != DetailDebug::Sampling{}) {
        auto info = material_sampler_info_;
        info.enable_anisotropy = requested.anisotropy > 1;
        info.max_anisotropy = static_cast<float>(requested.anisotropy);
        info.mipmap_mode = requested.linear_mips ? SDL_GPU_SAMPLERMIPMAPMODE_LINEAR
                                                 : SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
        if (requested.mip >= 0) {
            info.min_lod = info.max_lod = static_cast<float>(requested.mip);
        } else {
            info.mip_lod_bias = requested.bias;
        }
        next = SDL_CreateGPUSampler(device_, &info);
        info.address_mode_u = info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        next_tile = SDL_CreateGPUSampler(device_, &info);
    }
    for (auto* old : {detail_sampler_, detail_tile_sampler_}) {
        if (old) {
            SDL_ReleaseGPUSampler(device_, old);
        }
    }
    detail_sampler_ = next;
    detail_tile_sampler_ = next_tile;
    applied_sampling_ = requested;
    stats_.sampler_failed = !next && requested != DetailDebug::Sampling{};
}

// Splits the frame's instances by level of detail and drops those too small to see. The meshes keep
// their largest instance's level, for their dynamic shadows.
void SdlGpuRenderer::choose_detail(const render::DrawList& list, const Mat4& view, float focal, bool shadows,
                                   render::LodList& out) {
    out.clear();
    out.list.instances.reserve(list.instances.size());
    const int forced = detail_debug.mesh - 1;
    const auto thresholds = render::crowd_thresholds(detail_debug.lod, list.instances.size());
    for (const auto& range : list.ranges) {
        if (range.mesh >= meshes_.size() || range.count == 0 ||
            std::uint64_t{range.first} + range.count > list.instances.size()) {
            continue;
        }
        GpuMesh& m = meshes_[range.mesh];
        const float size =
            render::split_by_lod(list, range, m.shape, view, focal, thresholds, forced, out);
        if (shadows && size > m.diameter) {
            m.diameter = size;
            const unsigned level =
                forced >= 0 ? static_cast<unsigned>(forced) : render::mesh_lod_level(size, thresholds);
            m.level = m.shape.level[std::min(level, render::kMeshLods)];
        }
    }
}

Result<void> SdlGpuRenderer::record_scene(SDL_GPUCommandBuffer* cmd, const Target& target,
                                          const render::FrameParams& frame, const render::DrawList& all,
                                          const render::ShadowFrame* shadows) {
    upload_stream_textures(cmd);
    update_detail_sampler();
    // The full surface shaders cost GPU time even with their features off, so they are used only when needed.
    const int surfaces = surfaces_for(frame);
    if (!scene_.water_pipeline[surfaces]) {
        if (auto r = create_pipelines(surfaces); !r) {
            // A lazy build owns only its own set. Release partial results
            // before retrying, preserving the shared depth and highlight passes.
            ScenePipelines partial;
            std::swap(partial.pipelines[surfaces], scene_.pipelines[surfaces]);
            std::swap(partial.after_prepass_pipelines[surfaces], scene_.after_prepass_pipelines[surfaces]);
            std::swap(partial.dry_pipelines[surfaces], scene_.dry_pipelines[surfaces]);
            std::swap(partial.overlay_pipeline[surfaces], scene_.overlay_pipeline[surfaces]);
            std::swap(partial.detail_pipeline[surfaces], scene_.detail_pipeline[surfaces]);
            std::swap(partial.water_pipeline[surfaces], scene_.water_pipeline[surfaces]);
            partial.release(device_);
            return r;
        }
    }
    stats_.scene_width = target.width;
    stats_.scene_height = target.height;
    stats_.streamed_bytes = streamed_bytes_;
    std::fill(std::begin(stats_.lod_instances), std::end(stats_.lod_instances), 0u);
    stats_.shadow_draws = 0;
    stats_.shadow_passes = 0;
    stats_.shadow_triangles = 0;
    if (shadows && (shadows->quality == render::ShadowQuality::Off || shadows->levels == 0)) {
        shadows = nullptr;
    }
    if (shadows) {
        const std::uint32_t dynamic_resolution =
            shadows->dynamic_resolution ? shadows->dynamic_resolution : shadows->resolution;
        if (auto r = ensure_shadow_textures(cmd, shadows->resolution, dynamic_resolution, shadows->levels);
            !r) {
            return r;
        }
    }
    const render::TargetHighlightFrame* targets =
        frame.targets && !frame.targets->empty() && scene_.highlight_pipelines[0] && scene_.highlight_pipelines[1]
            ? frame.targets
            : nullptr;
    ++mesh_frame_;
    reuse_retired();
    // The detail of every instance, before their upload. Depth, colour and the highlight agree on it:
    // it depends on the instance alone.
    for (auto& m : meshes_) {
        m.diameter = 0;
        m.level = 0;
    }
    const float focal = std::abs(frame.projection.m[1][1]) * 0.5f * static_cast<float>(target.height);
    choose_detail(all, frame.view, focal, true, scene_detail_);
    if (targets) {
        choose_detail(targets->list, frame.view, focal, false, highlight_detail_);
    }
    const render::DrawList& list = scene_detail_.list;
    if (auto r = upload_frame_data(cmd, list, shadows, frame.lamps, frame.hero, frame.vehicle_shadows,
                                   targets ? &highlight_detail_.list : nullptr);
        !r) {
        return r;
    }
    upload_ground(cmd, frame.ground);
    const auto sky_image = [&](std::uint32_t texture) {
        return texture < textures_.size() ? textures_[texture] : nullptr;
    };
    SDL_GPUTexture* const sky_images[2] = {sky_image(frame.sky.image_from), sky_image(frame.sky.image_to)};
    sky_ready_ = gpu_sky_.update(cmd, frame.sky, sky_images, textures_[black_]);
    stats_.sky_bytes = gpu_sky_.memory();
    const render::ParticleFrame* particles =
        frame.particles && frame.particles->particles > 0 && particle_pipeline_ ? frame.particles : nullptr;
    stats_.particle_draws = 0;
    stats_.particles = 0;
    haze_this_frame_ = false;
    if (particles) {
        if (auto r = upload_particles(cmd, *particles); !r) {
            return r;
        }
    }
    LightCamera light_camera;
    light_camera.view_projection = gpu_matrix(render::operator*(frame.projection, frame.view));
    light_camera.eye = frame.eye;
    light_camera.right = {frame.view.m[0][0], frame.view.m[0][1], frame.view.m[0][2]};
    light_camera.up = {frame.view.m[1][0], frame.view.m[1][1], frame.view.m[1][2]};
    light_camera.fog_start = frame.fog_start;
    light_camera.fog_end = frame.fog_end;
    light_camera.width = target.width;
    light_camera.height = target.height;
    light_camera.focal = frame.projection.m[1][1] * 0.5f * static_cast<float>(target.height);
    // The fire's lights go into the light grid with the lamps.
    extra_lights_.clear();
    const bool enhanced = frame.object_lights && frame.object_lights->enhanced;
    for (std::uint32_t i = 0; enhanced && i < std::min(frame.light_count, render::kMaxLights); ++i) {
        const render::Light& l = frame.lights[i];
        if (l.type == render::Light::Type::Directional) {
            continue;
        }
        LiveLightGpu& o = extra_lights_.emplace_back();
        o = {{l.position.x, l.position.y, l.position.z},
             l.range,
             {l.direction.x, l.direction.y, l.direction.z},
             l.type == render::Light::Type::Spot ? l.cone_cos : -2.0f,
             {l.color.x, l.color.y, l.color.z},
             0.01f};
    }
    // A rotating beacon's beam shows faintly in clear air too, and strongly in fog.
    const bool beacon_beams = enhanced && frame.object_lights->beams;
    if (auto r = gpu_lights_.upload(cmd, frame.object_lights, light_camera, extra_lights_,
                                    frame.fog > 0 || beacon_beams);
        !r) {
        return r;
    }
    gpu_lights_.record_clusters(cmd, frame.ray_links, frame.headlight_fog);
    if (auto r = gpu_lamps_.upload(cmd, frame.lamps); !r) {
        return r;
    }
    record_lamp_heights(cmd);
    gpu_lamps_.record(cmd);
    if (frame.hero && frame.hero->count > 0) {
        record_hero_shadows(cmd, *frame.hero);
    }
    if (frame.vehicle_shadows && frame.vehicle_shadows->count > 0) {
        record_vehicle_shadows(cmd, *frame.vehicle_shadows);
    }
    if (shadows) {
        record_shadows(cmd, *shadows);
    }

    // Draw items in four buckets; within a bucket in mesh order, so buffers and
    // textures change rarely. Overlays and water have lists of their own.
    for (auto& b : buckets_) {
        b.clear();
    }
    for (auto& d : depth_items_) {
        d.clear();
    }
    ground_items_.clear();
    ground_overlays_.clear();
    glass_items_.clear();
    overlay_items_.clear();
    detail_items_.clear();
    water_items_.clear();
    stats_.draws = 0;
    stats_.prepass_draws = 0;
    stats_.overlay_draws = 0;
    stats_.water_draws = 0;
    stats_.highlight_draws = 0;
    stats_.instances = 0;
    stats_.triangles = 0;
    std::uint8_t overlay_layers = 0;
    for (std::size_t r = 0; r < list.ranges.size(); ++r) {
        const auto& range = list.ranges[r];
        const std::uint8_t level = scene_detail_.levels[r];
        const GpuMesh& m = meshes_[range.mesh];
        stats_.instances += range.count;
        stats_.lod_instances[level] += range.count;
        auto& depth = depth_items_[m.skinned ? 1 : 0];
        const std::size_t first_run = depth.size();
        const auto& parts = m.parts(level);
        for (std::uint32_t s = 0; s < parts.size(); ++s) {
            const auto& sm = parts[s];
            const render::Material mat =
                sm.material < m.materials.size() ? m.materials[sm.material] : render::Material{};
            const DrawItem item{range.mesh, s, range.first, range.count, level};
            if (mat.shading == render::Shading::Water && !m.skinned) {
                if (frame.water_quality == 0) {
                    continue;
                }
                water_items_.push_back(item);
            } else if (mat.shading == render::Shading::Glass && !m.skinned) {
                glass_items_.push_back(item);
            } else if (mat.alpha == render::AlphaMode::Blend && !m.skinned) {
                if (!frame.overlays) {
                    continue;
                }
                if (mat.shading == render::Shading::Detail || mat.shading == render::Shading::Modulate) {
                    detail_items_.push_back(item);
                    stats_.triangles += std::uint64_t{sm.index_count / 3} * range.count;
                    continue;
                }
                (m.ground ? ground_overlays_ : overlay_items_).push_back(item);
                overlay_layers = std::max<std::uint8_t>(
                    overlay_layers, static_cast<std::uint8_t>(std::min(mat.layer, kMaxOverlayLayers) + 1));
            } else {
                const bool alpha = mat.alpha == render::AlphaMode::Test;
                const int kind = (alpha ? kStaticAlpha : kStaticOpaque) + (m.skinned ? 1 : 0);
                auto& bucket = kind == kStaticOpaque && m.ground ? ground_items_ : buckets_[kind];
                bucket.push_back(item);
                bucket.back().order = std::uint64_t{m.block} << 32 | mat.texture;
                if (!alpha) {
                    if (depth.size() > first_run && depth.back().first_index + depth.back().index_count ==
                                                        m.first_index + sm.first_index) {
                        depth.back().index_count += sm.index_count;
                    } else {
                        depth.push_back({range.mesh, m.first_index + sm.first_index, sm.index_count,
                                         range.first, range.count});
                    }
                }
            }
            stats_.triangles += std::uint64_t{sm.index_count / 3} * range.count;
        }
    }
    // Their order does not show: the depth test sorts them. Few changes of texture save the driver work.
    const auto sort_items = [](std::vector<DrawItem>& items) {
        std::sort(items.begin(), items.end(), [](const DrawItem& x, const DrawItem& y) {
            return x.order != y.order ? x.order < y.order : x.first_instance < y.first_instance;
        });
    };
    for (auto& b : buckets_) {
        sort_items(b);
    }
    sort_items(ground_items_);
    for (auto& d : depth_items_) {
        std::stable_sort(d.begin(), d.end(), [this](const DepthItem& x, const DepthItem& y) {
            return meshes_[x.mesh].block < meshes_[y.mesh].block;
        });
    }
    sort_glass(frame, list);
    // The target highlight's items: the targets' surfaces as the scene sorts them; overlays, glass
    // and water are left untinted.
    for (auto& b : highlight_buckets_) {
        b.clear();
    }
    if (targets) {
        const std::uint32_t base = shadow_bases_[highlight_base_];
        for (std::size_t r = 0; r < highlight_detail_.list.ranges.size(); ++r) {
            const auto& range = highlight_detail_.list.ranges[r];
            const std::uint8_t level = highlight_detail_.levels[r];
            const GpuMesh& m = meshes_[range.mesh];
            const auto& parts = m.parts(level);
            for (std::uint32_t s = 0; s < parts.size(); ++s) {
                const auto& sm = parts[s];
                const render::Material mat =
                    sm.material < m.materials.size() ? m.materials[sm.material] : render::Material{};
                const bool untinted =
                    mat.shading == render::Shading::Water || mat.alpha == render::AlphaMode::Blend;
                if (untinted && !m.skinned) {
                    continue;
                }
                const bool alpha = mat.alpha == render::AlphaMode::Test;
                highlight_buckets_[(alpha ? kStaticAlpha : kStaticOpaque) + (m.skinned ? 1 : 0)].push_back(
                    {range.mesh, s, base + range.first, range.count, level});
            }
        }
    }

    SDL_GPUColorTargetInfo color{};
    color.clear_color = {frame.background.x, frame.background.y, frame.background.z, 1};
    color.load_op = SDL_GPU_LOADOP_CLEAR;
    if (target.hdr_ms) {
        color.texture = target.hdr_ms;
        color.store_op = SDL_GPU_STOREOP_RESOLVE;
        color.resolve_texture = target.hdr;
    } else {
        color.texture = target.hdr;
        color.store_op = SDL_GPU_STOREOP_STORE;
    }
    SDL_GPUColorTargetInfo colors[3] = {color, {}, {}};
    colors[1].clear_color = {kFarDistance, 0, 0, 0};
    colors[1].load_op = SDL_GPU_LOADOP_CLEAR;
    if (target.dist_ms) {
        colors[1].texture = target.dist_ms;
        colors[1].store_op = SDL_GPU_STOREOP_RESOLVE;
        colors[1].resolve_texture = target.dist;
    } else {
        colors[1].texture = target.dist;
        colors[1].store_op = SDL_GPU_STOREOP_STORE;
    }
    colors[2].clear_color = {0, 0, 0, 0}; // nothing reflects until a shader says so
    colors[2].load_op = SDL_GPU_LOADOP_CLEAR;
    if (!frame.ssr.enabled || frame.ssr.depth_only) {
        colors[2].texture = target.reflect_ms ? target.reflect_ms : target.reflect;
        colors[2].load_op = SDL_GPU_LOADOP_DONT_CARE;
        colors[2].store_op = SDL_GPU_STOREOP_DONT_CARE;
    } else if (target.reflect_ms) {
        colors[2].texture = target.reflect_ms;
        colors[2].store_op = SDL_GPU_STOREOP_RESOLVE;
        colors[2].resolve_texture = target.reflect;
    } else {
        colors[2].texture = target.reflect;
        colors[2].store_op = SDL_GPU_STOREOP_STORE;
    }
    SDL_GPUDepthStencilTargetInfo depth{};
    depth.texture = target.depth;
    depth.clear_depth = 0; // reversed depth: 0 is infinitely far
    depth.load_op = SDL_GPU_LOADOP_CLEAR;
    depth.store_op = SDL_GPU_STOREOP_DONT_CARE;
    depth.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    depth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, colors, 3, &depth);
    if (!pass) {
        return make_error(sdl_error("SDL_BeginGPURenderPass"));
    }
    SDL_GPUViewport vp{0, 0, static_cast<float>(target.width), static_cast<float>(target.height), 0, 1};
    SDL_SetGPUViewport(pass, &vp);

    VertexFrameUniforms vfu{};
    vfu.view_projection = gpu_matrix(render::operator*(frame.projection, frame.view));
    // The pull is a fraction of the distance as the usual lens would have it: a very long lens (the
    // editor's orthographic views) stands far back and would otherwise draw decals through things.
    vfu.params[0] = kOverlayPull * std::min(1.0f, kUsualLens / std::max(frame.projection.m[1][1], 1e-3f));
    LightingUniforms lu{};
    FireShapeUniforms fire{};
    set3(lu.eye, frame.eye);
    set3(lu.sky_ambient, frame.sky_ambient);
    lu.sky_ambient[3] = ray_scale_;
    lu.reflect_flags[1] = frame.ray_ao ? ray_side_ : 0;
    ray_texture_ = frame.ray_texture;
    if (ray_texture_ < textures_.size() && textures_[ray_texture_]) {
        lu.light_count[3] = 1;
        for (std::size_t row = 0; row < 4; ++row) {
            std::copy_n(frame.ray_projection.m[row].begin(), 4, lu.ray_projection[row]);
        }
    }
    lu.reflect_flags[2] = std::bit_cast<Uint32>(ray_origin_.x);
    lu.reflect_flags[3] = std::bit_cast<Uint32>(ray_origin_.y);
    set3(lu.ground_ambient, frame.ground_ambient);
    set3(lu.fog_color, frame.background);
    lu.fog_color[3] = frame.overcast;
    lu.fog_range[0] = frame.fog_start;
    lu.fog_range[1] = frame.fog_end;
    const bool photographic = frame.photographic && frame.ray_debug == 0;
    lu.fog_range[2] = photographic ? 1.0f : 0.0f;
    const std::uint32_t lights = std::min(frame.light_count, render::kMaxLights);
    lu.light_count[0] = lights;
    lu.light_count[2] = frame.ray_debug;
    lu.light_count[1] = frame.daylight_on && lights > 0 ? 1 : 0;
    for (std::uint32_t i = 0; i < render::kDaylightColumns; ++i) {
        set3(lu.daylight[i], frame.daylight[i]);
    }
    for (std::size_t r = 0; r < 3; ++r) {
        for (std::size_t c = 0; c < 3; ++c) {
            lu.view_axes[r][c] = frame.view.m[r][c];
        }
    }
    reflection_texture_ = frame.reflection_texture;
    burn_texture_ = frame.burn_texture;
    lu.reflect_flags[0] = frame.ssr.enabled ? frame.ssr.surfaces : 0u; // which surfaces write a reflectance
    lu.hero_count[1] = sky_ready_ ? frame.sky.strength * frame.sky.reflection : 0.0f;
    if (const render::HeroFrame* h = frame.hero) {
        lu.hero_count[0] = static_cast<float>(h->count);
        std::copy(h->lights.begin(), h->lights.begin() + h->count, lu.hero);
    }
    if (const render::LampFrame* l = frame.lamps; l && l->strength > 0 && l->width > 0 && l->height > 0) {
        lu.lamp_map[0] = l->origin[0];
        lu.lamp_map[1] = l->origin[1];
        lu.lamp_map[2] = 1.0f / (static_cast<float>(l->width) * l->texel);
        lu.lamp_map[3] = 1.0f / (static_cast<float>(l->height) * l->texel);
        lu.lamp_params[0] = l->strength;
        lu.lamp_params[1] = l->texel;
        lu.cluster_depth[3] = 1; // night
    }
    if (gpu_lights_.clustered()) {
        lu.cluster_grid[0] = gpu_lights_.ground_shape();
        lu.cluster_grid[3] = 1;
        lu.cluster_depth[3] = frame.object_lights->night ? 1.0f : 0.0f;
        for (std::size_t c = 0; c < 3; ++c) {
            lu.cluster_forward[c] = -frame.view.m[2][c];
        }
    }
    {
        // Wet ground, snow and slush (docs/presentation.md "Weather"): the grid's mapping, the
        // constants that replace it (--wet, --snow-cover, the editor's rain) and what is switched on.
        const render::GroundWeatherFrame& gw = frame.ground;
        const bool grid = gw.wet && gw.width > 0 && gw.height > 0 && gw.cell > 0;
        if (grid) {
            lu.ground_grid[0] = gw.origin_x;
            lu.ground_grid[1] = gw.origin_y;
            lu.ground_grid[2] = 1.0f / (static_cast<float>(gw.width) * gw.cell);
            lu.ground_grid[3] = 1.0f / (static_cast<float>(gw.height) * gw.cell);
        }
        const float wet_all = gw.wet_all >= 0 ? gw.wet_all : grid ? -1.0f : frame.wetness;
        const float snow_all = gw.snow_all >= 0 ? gw.snow_all : grid && gw.snow ? -1.0f : 0.0f;
        if (gw.water && gw.water_width > 0 && gw.water_height > 0 && gw.water_size_x > 0 && gw.water_size_y > 0) {
            lu.ground_water[0] = gw.water_origin_x;
            lu.ground_water[1] = gw.water_origin_y;
            lu.ground_water[2] = 1.0f / gw.water_size_x;
            lu.ground_water[3] = 1.0f / gw.water_size_y;
        }
        lu.ground_params[0] = wet_all;
        lu.ground_params[1] = snow_all;
        lu.ground_params[2] = gw.rain;
        const bool wet_here = wet_all > 0.0f || (wet_all < 0.0f && ground_any_wet_);
        const bool snow_here = snow_all > 0.0f || (snow_all < 0.0f && ground_any_snow_);
        lu.ground_flags[0] = wet_here ? gw.wet_quality : 0u;
        lu.ground_flags[1] = (gw.puddles ? 1u : 0u) | (gw.detailed_rain ? 2u : 0u);
        lu.ground_flags[2] = gw.snow_cover && snow_here ? 1u : 0u;
        lu.ground_flags[3] = gw.slush_on && grid && slush_any_ && snow_here ? 1u : 0u;
    }
    for (std::uint32_t i = 0; i < lights; ++i) {
        const render::Light& l = frame.lights[i];
        LightUniform& o = lu.lights[i];
        const bool directional = l.type == render::Light::Type::Directional;
        set3(o.position, directional ? l.direction : l.position, directional ? 0.0f : 1.0f);
        set3(o.color, l.color, l.range);
        set3(o.spot, l.direction, l.type == render::Light::Type::Spot ? l.cone_cos : -2.0f);
        if (directional) { // the shader expects a unit direction
            const float len = std::sqrt(l.direction.x * l.direction.x + l.direction.y * l.direction.y +
                                        l.direction.z * l.direction.z);
            for (int c = 0; c < 3 && len > 0; ++c) {
                o.position[c] /= len;
            }
        }
    }
    const std::uint32_t chars = std::min(frame.char_count, render::kMaxCharSources);
    lu.char_count[0] = chars;
    for (std::uint32_t i = 0; i < chars; ++i) {
        const render::CharSource& c = frame.char_sources[i];
        set3(fire.char_sources[2 * i], c.position, c.radius);
        fire.char_sources[2 * i + 1][0] = c.amount;
        fire.char_sources[2 * i + 1][1] = c.heat;
    }
    const std::uint32_t vents = std::min(frame.fire_vent_count, render::kMaxFireVents);
    lu.fire_params[0] = static_cast<float>(vents);
    lu.fire_params[1] = static_cast<float>(std::fmod(frame.time, 3600.0));
    for (std::uint32_t i = 0; i < vents; ++i) {
        const render::FireVent& v = frame.fire_vents[i];
        set3(fire.fire_vents[3 * i], v.center, v.half_width);
        set3(fire.fire_vents[3 * i + 1], v.normal, v.half_height);
        fire.fire_vents[3 * i + 2][0] = v.glow;
        fire.fire_vents[3 * i + 2][1] = v.soot;
    }
    render::ShadowUniforms su = shadows ? shadows->uniforms : no_shadows_;
    for (auto& set : su.sets) {
        set.basis[3][1] -= 1.5f / 65535.0f; // the cache rounds depth to 16 bits: never into shadow
    }
    auto push_frame = [&] {
        SDL_PushGPUVertexUniformData(cmd, 0, &vfu, sizeof(vfu));
        SDL_PushGPUFragmentUniformData(cmd, 0, &lu, sizeof(lu));
        SDL_PushGPUFragmentUniformData(cmd, 2, &su, sizeof(su));
        SDL_PushGPUFragmentUniformData(cmd, 3, &fire, sizeof(fire)); // water.frag's slot 3 is its own
    };

    // Depth pre-pass: depth alone, no shading; the solid surfaces first, so that they hide leaves. With
    // the full surface shaders the alpha test may read moved texture coordinates (relief, a mod's
    // shader), which the pre-pass cannot know: alpha-tested surfaces are then tested and shaded at once.
    const bool prepass = depth_prepass_;
    const bool dry =
        surfaces != kFullSurfaces && lu.ground_flags[0] == 0 && lu.ground_flags[2] == 0 &&
        frame.ground.rain <= 0 &&
        std::none_of(list.instances.begin(), list.instances.end(), [](const auto& i) { return i.snow > 0; });
    const auto in_prepass = [&](int bucket) {
        return prepass && (surfaces != kFullSurfaces || (bucket != kStaticAlpha && bucket != kSkinnedAlpha));
    };
    if (prepass) {
        for (int bucket : {kStaticOpaque, kSkinnedOpaque, kStaticAlpha, kSkinnedAlpha}) {
            const bool empty = buckets_[bucket].empty() && (bucket != kStaticOpaque || ground_items_.empty());
            if (empty || !in_prepass(bucket)) {
                continue;
            }
            SDL_BindGPUGraphicsPipeline(pass, scene_.prepass_pipelines[bucket]);
            SDL_PushGPUVertexUniformData(cmd, 0, &vfu, sizeof(vfu));
            SDL_PushGPUFragmentUniformData(cmd, 0, lu.eye,
                                           sizeof(lu.eye)); // a mod's depth_only.frag: the eye
            if (bucket == kSkinnedOpaque || bucket == kSkinnedAlpha) {
                SDL_BindGPUVertexStorageBuffers(pass, 0, &bones_, 1);
            }
            const std::uint32_t before = stats_.draws;
            const bool alpha = bucket == kStaticAlpha || bucket == kSkinnedAlpha;
            if (alpha) {
                draw_items(pass, cmd, buckets_[bucket], true, kAlphaCutoff, -1, MapBindings::None);
            } else {
                draw_depth(pass, depth_items_[bucket == kSkinnedOpaque ? 1 : 0]);
            }
            stats_.prepass_draws += stats_.draws - before;
        }
    }

    const auto draw_surfaces = [&](int bucket, const std::vector<DrawItem>& items) {
        if (items.empty()) {
            return;
        }
        const bool skinned = bucket == kSkinnedOpaque || bucket == kSkinnedAlpha;
        const bool tested = bucket == kStaticAlpha || bucket == kSkinnedAlpha;
        SDL_BindGPUGraphicsPipeline(
            pass, in_prepass(bucket) ? (dry ? scene_.dry_pipelines
                                            : scene_.after_prepass_pipelines)[surfaces][skinned ? 1 : 0]
                                     : scene_.pipelines[surfaces][bucket]);
        push_frame();
        bind_shadow_maps(pass, shadows);
        if (skinned) {
            SDL_BindGPUVertexStorageBuffers(pass, 0, &bones_, 1);
        }
        draw_items(pass, cmd, items, true, !tested ? 0 : in_prepass(bucket) ? kMatteCutoff : kAlphaCutoff);
    };
    draw_surfaces(kStaticOpaque, ground_items_);

    // The sky, on the pixels that are still empty. An orthographic camera sees none.
    if (sky_ready_ && frame.projection.m[3][3] == 0) {
        SDL_BindGPUGraphicsPipeline(pass, scene_.sky_pipeline);
        const SDL_GPUTextureSamplerBinding map{gpu_sky_.map(), gpu_sky_.sampler()};
        SDL_BindGPUFragmentSamplers(pass, 0, &map, 1);
        const SkyUniforms sky = GpuSky::uniforms(frame.sky);
        SDL_PushGPUFragmentUniformData(cmd, 0, &sky, sizeof(sky));
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
        ++stats_.draws;
    }

    // Detail polygons, multiplied onto the surfaces; then overlays, layer by layer.
    if (!detail_items_.empty()) {
        SDL_BindGPUGraphicsPipeline(pass, scene_.detail_pipeline[surfaces]);
        push_frame();
        bind_shadow_maps(pass, shadows); // the sun's, for the relief of surface maps
        const std::uint32_t before = stats_.draws;
        draw_items(pass, cmd, detail_items_, true, 0, -1, MapBindings::Detail);
        stats_.overlay_draws += stats_.draws - before;
    }
    const auto draw_overlays = [&](const std::vector<DrawItem>& items) {
        if (items.empty()) {
            return;
        }
        SDL_BindGPUGraphicsPipeline(pass, scene_.overlay_pipeline[surfaces]);
        push_frame();
        bind_shadow_maps(pass, shadows);
        const std::uint32_t before = stats_.draws;
        for (int layer = 0; layer < overlay_layers; ++layer) {
            draw_items(pass, cmd, items, true, kOverlayAlphaCutoff, layer);
        }
        stats_.overlay_draws += stats_.draws - before;
    };
    draw_overlays(ground_overlays_);

    // Ground paint never writes depth. Every object competes with the actual ground,
    // independent of the paint's authored height, depth bias and the depth pre-pass.
    for (int bucket : {kStaticOpaque, kSkinnedOpaque, kStaticAlpha, kSkinnedAlpha}) {
        draw_surfaces(bucket, buckets_[bucket]);
    }
    draw_overlays(overlay_items_); // Object overlays such as lit windows.

    if (!glass_items_.empty()) {
        SDL_BindGPUGraphicsPipeline(pass, scene_.overlay_pipeline[surfaces]);
        vfu.params[0] = 0; // glass has no decal bias
        push_frame();
        bind_shadow_maps(pass, shadows);
        draw_items(pass, cmd, glass_items_, true, kOverlayAlphaCutoff);
    }

    // Lit polygons of lamps: they light what lies under them.
    gpu_lights_.record_polygons(cmd, pass);

    // Water last: it is seen through, over everything under it.
    if (!water_items_.empty()) {
        SDL_BindGPUGraphicsPipeline(pass, scene_.water_pipeline[surfaces]);
        push_frame();
        bind_shadow_maps(pass, shadows);
        water_.params[0] = static_cast<float>(std::fmod(frame.time, 4096.0));
        water_.params[1] = static_cast<float>(frame.water_quality);
        SDL_PushGPUFragmentUniformData(cmd, 3, &water_, sizeof(water_));
        const SDL_GPUTextureSamplerBinding maps[2] = {{wave_map_, sampler_},
                                                      {terrain_heights_, clamp_linear_}};
        SDL_BindGPUFragmentSamplers(pass, 4, maps, 2);
        auto* atlas = ray_texture_ < textures_.size() ? textures_[ray_texture_] : nullptr;
        const SDL_GPUTextureSamplerBinding traced{atlas ? atlas : textures_[black_], clamp_linear_};
        SDL_BindGPUFragmentSamplers(pass, 6, &traced, 1);
        const SDL_GPUTextureSamplerBinding mirrored = sky_binding();
        SDL_BindGPUFragmentSamplers(pass, 9, &mirrored, 1);
        const std::uint32_t before = stats_.draws;
        draw_items(pass, cmd, water_items_, true, 0, -1, MapBindings::Water);
        stats_.water_draws = stats_.draws - before;
    }

    // The target highlight last (D-131): blended over what the scene drew of the targets. Its own
    // fragment uniform in slot 0 is the last push of this pass.
    if (targets) {
        const float e = std::max(frame.exposure, 1e-3f);
        const HighlightUniforms hu{{frame.eye.x, frame.eye.y, frame.eye.z, 0},
                                   {targets->colour.x / e, targets->colour.y / e, targets->colour.z / e,
                                    std::clamp(targets->strength, 0.0f, 1.0f)}};
        const std::uint32_t before = stats_.draws;
        for (int k = 0; k < 2; ++k) {
            const auto& opaque = highlight_buckets_[k == 0 ? kStaticOpaque : kSkinnedOpaque];
            const auto& tested = highlight_buckets_[k == 0 ? kStaticAlpha : kSkinnedAlpha];
            if (opaque.empty() && tested.empty()) {
                continue;
            }
            SDL_BindGPUGraphicsPipeline(pass, scene_.highlight_pipelines[k]);
            SDL_PushGPUVertexUniformData(cmd, 0, &vfu, sizeof(vfu));
            SDL_PushGPUFragmentUniformData(cmd, 0, &hu, sizeof(hu));
            if (k == 1) {
                SDL_BindGPUVertexStorageBuffers(pass, 0, &bones_, 1);
            }
            draw_items(pass, cmd, opaque, true, 0, -1, MapBindings::None); // opaque: nothing is cut out
            draw_items(pass, cmd, tested, true, kAlphaCutoff, -1,
                       MapBindings::None); // cut out as the scene does
        }
        stats_.highlight_draws = stats_.draws - before;
    }
    SDL_EndGPURenderPass(pass);
    gpu_lights_.record_glow(cmd, target.hdr, target.dist);
    if (particles) {
        record_particles(cmd, target, frame, *particles);
    }
    stats_.precip_draws = 0;
    stats_.precip_particles = 0;
    if (frame.precipitation && frame.precipitation->active()) {
        const render::PrecipFrame& precip = *frame.precipitation;
        // What the detailed rain reads besides the distance: the lights in the air, and how the ground
        // reflects (written only while the reflection pass is on).
        GpuPrecip::Surroundings around;
        around.lights = &gpu_lights_;
        around.lamps = &gpu_lamps_;
        around.light_grid_shape = lu.cluster_grid[0];
        around.light_grid = lu.cluster_grid[3] != 0;
        around.lamp_strength = lu.lamp_params[0];
        std::copy(lu.lamp_map, lu.lamp_map + 4, around.lamp_map);
        around.reflect = target.reflect;
        around.ground_known = (lu.reflect_flags[0] & 1u) != 0 && lu.ground_flags[0] != 0;
        stats_.precip_draws = gpu_precip_.record(cmd, target.hdr, target.dist, target.width, target.height,
                                                 gpu_matrix(render::operator*(frame.projection, frame.view)),
                                                 frame, precip, around);
        if (stats_.precip_draws > 0) {
            stats_.precip_particles = precip.rain_instances + precip.snow_instances + precip.splash_instances;
            stats_.draws += stats_.precip_draws;
        }
    }
    // Reflections of the lit scene (fire and smoke included), added before the fog and the bloom.
    const bool reflections =
        gpu_ssr_.run(cmd,
                     {target.hdr, target.dist, target.reflect, target.width, target.height,
                      sky_ready_ ? gpu_sky_.map() : nullptr, gpu_sky_.sampler(), lu.hero_count[1]},
                     frame);
    stats_.ssr_bytes = reflections ? gpu_ssr_.memory() : 0;
    fog_this_frame_ = false;
    const bool beams = beacon_beams && lu.cluster_grid[3] != 0;
    if ((frame.fog > 0 && (lu.cluster_grid[3] != 0 || lu.lamp_params[0] > 0)) || beams) {
        if (SDL_GPURenderPass* fog =
                gpu_fog_.begin(cmd, target.dist, target.width, target.height, frame.fog_divide)) {
            constexpr float kScatter = 5e-5f; // per world unit at fog 1
            FogUniforms fu{};
            set3(fu.eye, frame.eye, std::max(frame.fog, 0.0f) * kScatter);
            for (std::size_t c = 0; c < 3; ++c) {
                fu.forward[c] = -frame.view.m[2][c];
                fu.right[c] = frame.view.m[0][c] / frame.projection.m[0][0];
                fu.up[c] = frame.view.m[1][c] / frame.projection.m[1][1];
            }
            fu.forward[3] = static_cast<float>(lu.cluster_grid[3]);
            fu.cluster_grid[0] = gpu_lights_.tiles_x();
            fu.cluster_grid[1] = gpu_lights_.tiles_y();
            fu.cluster_grid[2] = gpu_lights_.tile_size();
            fu.cluster_depth[0] = kClusterNear;
            fu.cluster_depth[1] = kClusterScale;
            fu.screen[0] = static_cast<float>(target.width);
            fu.screen[1] = static_cast<float>(target.height);
            std::copy(lu.lamp_map, lu.lamp_map + 4, fu.lamp_map);
            std::copy(lu.lamp_params, lu.lamp_params + 4, fu.lamp_params);
            fu.right[3] = beams ? kScatter * (0.4f + 5.0f * std::max(frame.fog, 0.0f)) : 0.0f;
            if (frame.fog <= 0) {
                fu.lamp_params[0] = 0;
            }
            gpu_lamps_.bind(fog, 1);
            gpu_lights_.bind_volume(fog);
            gpu_fog_.draw(cmd, fog, fu);
            fog_this_frame_ = true;
        }
    }
    // Bloom here, not with the tone mapping, so that waiting for the scene's commands times it.
    stats_.light_draws = 0;
    bloom_strength_ = 0;
    if (frame.bloom > 0) {
        if (SDL_GPURenderPass* first = gpu_bloom_.begin(cmd, target.hdr, target.width, target.height,
                                                        frame.exposure, frame.bloom_levels)) {
            Result<void> glow =
                gpu_lights_.record_coronas(cmd, first, target.dist, gpu_bloom_.format(), true);
            SDL_EndGPURenderPass(first);
            if (!glow) {
                return glow;
            }
            gpu_bloom_.finish(cmd);
            bloom_strength_ = gpu_bloom_.strength() * frame.bloom;
        }
    }
    return {};
}

namespace {

bool same_bytes(const std::vector<std::uint8_t>& held, const std::uint8_t* given, std::size_t n) {
    if (held.size() != n) {
        return false;
    }
    if (!given) {
        return std::all_of(held.begin(), held.end(), [](std::uint8_t b) { return b == 0; });
    }
    return n == 0 || std::memcmp(held.data(), given, n) == 0;
}

} // namespace

// Renews one of the ground weather's textures when the bytes it should show are not the ones it
// holds (the sim sends new grids about every 2 s).
// Null bytes are zeros; no bytes at all make a 1 x 1 texture of zeros, which the shader never reads.
void SdlGpuRenderer::upload_ground_texture(SDL_GPUCommandBuffer* cmd, GroundTexture& t, std::uint32_t width,
                                           std::uint32_t height, const std::uint8_t* r, const std::uint8_t* g,
                                           bool& any_r, bool& any_g) {
    if (!r && !g) {
        width = height = 1;
    }
    const std::size_t n = std::size_t{width} * height;
    if (n == 0 || n > (1u << 22)) {
        return;
    }
    if (t.texture && t.width == width && t.height == height && same_bytes(t.held_r, r, n) &&
        same_bytes(t.held_g, g, n)) {
        return;
    }
    if (!t.texture || t.width != width || t.height != height) {
        SDL_GPUTextureCreateInfo ci{};
        ci.type = SDL_GPU_TEXTURETYPE_2D;
        ci.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        ci.width = width;
        ci.height = height;
        ci.layer_count_or_depth = 1;
        ci.num_levels = 1;
        SDL_GPUTexture* made = SDL_CreateGPUTexture(device_, &ci);
        if (!made) {
            return; // keeps what it had
        }
        if (t.texture) {
            SDL_ReleaseGPUTexture(device_, t.texture); // SDL keeps it alive while frames use it
        }
        t.texture = made;
        t.width = width;
        t.height = height;
    }
    SDL_GPUTransferBufferCreateInfo ti{};
    ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    ti.size = static_cast<Uint32>(n * 4);
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(device_, &ti);
    auto* p = tb ? static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(device_, tb, false)) : nullptr;
    if (!p) {
        if (tb) {
            SDL_ReleaseGPUTransferBuffer(device_, tb);
        }
        return;
    }
    any_r = any_g = false;
    for (std::size_t i = 0; i < n; ++i) {
        p[i * 4] = r ? r[i] : 0;
        p[i * 4 + 1] = g ? g[i] : 0;
        p[i * 4 + 2] = 0;
        p[i * 4 + 3] = 255;
        any_r |= p[i * 4] != 0;
        any_g |= p[i * 4 + 1] != 0;
    }
    SDL_UnmapGPUTransferBuffer(device_, tb);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureTransferInfo src{};
    src.transfer_buffer = tb;
    SDL_GPUTextureRegion dst{};
    dst.texture = t.texture;
    dst.w = width;
    dst.h = height;
    dst.d = 1;
    SDL_UploadToGPUTexture(copy, &src, &dst, true);
    SDL_EndGPUCopyPass(copy);
    SDL_ReleaseGPUTransferBuffer(device_, tb); // SDL keeps it until the copy is done
    t.held_r.assign(r ? r : nullptr, r ? r + n : nullptr);
    if (!r) {
        t.held_r.assign(n, 0);
    }
    t.held_g.assign(g ? g : nullptr, g ? g + n : nullptr);
    if (!g) {
        t.held_g.assign(n, 0);
    }
}

// An array of square RGBA8 textures that is filled once and never changes.
SDL_GPUTexture* SdlGpuRenderer::make_static_texture(SDL_GPUCommandBuffer* cmd,
                                                    const std::vector<std::uint8_t>& rgba, std::uint32_t size,
                                                    std::uint32_t layers) {
    SDL_GPUTextureCreateInfo ci{};
    ci.type = SDL_GPU_TEXTURETYPE_2D_ARRAY;
    ci.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ci.width = size;
    ci.height = size;
    ci.layer_count_or_depth = layers;
    ci.num_levels = 1;
    SDL_GPUTexture* tex = SDL_CreateGPUTexture(device_, &ci);
    SDL_GPUTransferBufferCreateInfo ti{};
    ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    ti.size = static_cast<Uint32>(rgba.size());
    SDL_GPUTransferBuffer* tb = tex ? SDL_CreateGPUTransferBuffer(device_, &ti) : nullptr;
    auto* p = tb ? static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(device_, tb, false)) : nullptr;
    if (!p) {
        if (tb) {
            SDL_ReleaseGPUTransferBuffer(device_, tb);
        }
        if (tex) {
            SDL_ReleaseGPUTexture(device_, tex);
        }
        return nullptr;
    }
    std::memcpy(p, rgba.data(), rgba.size());
    SDL_UnmapGPUTransferBuffer(device_, tb);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    for (std::uint32_t layer = 0; layer < layers; ++layer) {
        SDL_GPUTextureTransferInfo src{};
        src.transfer_buffer = tb;
        src.offset = layer * size * size * 4;
        SDL_GPUTextureRegion dst{};
        dst.texture = tex;
        dst.layer = layer;
        dst.w = size;
        dst.h = size;
        dst.d = 1;
        SDL_UploadToGPUTexture(copy, &src, &dst, false);
    }
    SDL_EndGPUCopyPass(copy);
    SDL_ReleaseGPUTransferBuffer(device_, tb);
    return tex;
}

// Keep the existing slush sampler. One R8 upload on first use, then one packed transfer
// of changed 64x64 tiles. Never cycle a partial texture update: untouched tiles must survive.
void SdlGpuRenderer::upload_tracks(SDL_GPUCommandBuffer* cmd, const render::SlushMap* map) {
    slush_any_ = false;
    if (!map || !map->any()) return;
    const bool fresh = map->generation() != slush_generation_;
    if (!fresh && slush_revision_ == map->revision()) {
        slush_any_ = true;
        return;
    }
    constexpr unsigned side = render::SlushMap::side;
    constexpr unsigned bytes = side * side;
    const unsigned columns = map->width() / side;
    const auto& tiles = map->tiles();
    slush_dirty_.clear();
    for (unsigned i = 0; i < tiles.size(); ++i) {
        if (fresh ? bool(tiles[i].pixels) : tiles[i].revision > slush_revision_) {
            slush_dirty_.push_back(i);
        }
    }
    SDL_GPUTransferBufferCreateInfo ti{};
    ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    ti.size = fresh ? map->width() * map->height() : static_cast<Uint32>(slush_dirty_.size() * bytes);
    // Reuse the normal frame's staging space. Do not retain a full-map transfer.
    const bool transient = ti.size > 1024 * 1024;
    if (!transient && !ensure_transfer(slush_transfer_, slush_capacity_, ti.size)) return;
    auto* tb = transient ? SDL_CreateGPUTransferBuffer(device_, &ti) : slush_transfer_;
    if (!tb) return;
    auto* data = static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(device_, tb, !transient));
    if (!data) {
        if (transient) SDL_ReleaseGPUTransferBuffer(device_, tb);
        return;
    }
    if (fresh) std::memset(data, 0, ti.size);
    for (unsigned i : slush_dirty_) {
        const auto& pixels = tiles[i].pixels;
        if (fresh) {
            auto* start = data + (i / columns * map->width() + i % columns) * side;
            for (unsigned y = 0; y < side; ++y) {
                std::memcpy(start + y * map->width(), pixels->data() + y * side, side);
            }
        } else {
            if (pixels) std::memcpy(data, pixels->data(), bytes);
            else std::memset(data, 0, bytes);
            data += bytes;
        }
    }
    SDL_UnmapGPUTransferBuffer(device_, tb);
    if (fresh) {
        SDL_GPUTextureCreateInfo ci{};
        ci.type = SDL_GPU_TEXTURETYPE_2D;
        ci.format = SDL_GPU_TEXTUREFORMAT_R8_UNORM;
        ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        ci.width = map->width();
        ci.height = map->height();
        ci.layer_count_or_depth = ci.num_levels = 1;
        auto* made = SDL_CreateGPUTexture(device_, &ci);
        if (!made) {
            if (transient) SDL_ReleaseGPUTransferBuffer(device_, tb);
            return;
        }
        if (slush_) SDL_ReleaseGPUTexture(device_, slush_);
        slush_ = made;
    }
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureTransferInfo src{};
    src.transfer_buffer = tb;
    SDL_GPUTextureRegion dst{};
    dst.texture = slush_;
    dst.d = 1;
    if (fresh) {
        dst.w = map->width();
        dst.h = map->height();
        SDL_UploadToGPUTexture(copy, &src, &dst, false);
    } else {
        dst.w = dst.h = side;
        for (unsigned i : slush_dirty_) {
            dst.x = i % columns * side;
            dst.y = i / columns * side;
            SDL_UploadToGPUTexture(copy, &src, &dst, false);
            src.offset += bytes;
        }
    }
    SDL_EndGPUCopyPass(copy);
    if (transient) SDL_ReleaseGPUTransferBuffer(device_, tb);
    slush_generation_ = map->generation();
    slush_revision_ = map->revision();
    slush_any_ = true;
}

void SdlGpuRenderer::upload_ground(SDL_GPUCommandBuffer* cmd, const render::GroundWeatherFrame& ground) {
    if (!weather_textures_tried_) {
        weather_textures_tried_ = true;
        // One array, for the surface shaders have no texture slot to spare: the noise, twice a side to
        // fill the rings' size, then the rings.
        constexpr std::uint32_t kSide = render::kRippleTextureSize, kNoise = render::kWeatherNoiseSize;
        static_assert(kSide == 2 * kNoise);
        const std::vector<std::uint8_t> noise = render::make_weather_noise(),
                                        rings = render::make_ripple_rings();
        std::vector<std::uint8_t> both(std::size_t{kSide} * kSide * 8);
        for (std::size_t y = 0; y < kSide; ++y) {
            for (std::size_t half = 0; half < 2; ++half) {
                std::copy_n(noise.begin() + static_cast<std::ptrdiff_t>(y % kNoise * kNoise * 4), kNoise * 4,
                            both.begin() + static_cast<std::ptrdiff_t>((y * kSide + half * kNoise) * 4));
            }
        }
        std::copy(rings.begin(), rings.end(), both.begin() + static_cast<std::ptrdiff_t>(both.size() / 2));
        weather_maps_ = make_static_texture(cmd, both, kSide, 2);
    }
    const bool grid = ground.wet && ground.width > 0 && ground.height > 0;
    upload_ground_texture(cmd, ground_grid_, grid ? ground.width : 0, grid ? ground.height : 0,
                          grid ? ground.wet : nullptr, grid ? ground.snow : nullptr, ground_any_wet_,
                          ground_any_snow_);
    upload_tracks(cmd, ground.slush);
    bool unused = false;
    const bool water = ground.water && ground.water_width > 0 && ground.water_height > 0;
    bool water_any = false;
    upload_ground_texture(cmd, water_mask_, water ? ground.water_width : 0, water ? ground.water_height : 0,
                          water ? ground.water : nullptr, nullptr, water_any, unused);
    if (!grid) {
        ground_any_wet_ = ground_any_snow_ = false;
    }
}

SDL_GPUTextureSamplerBinding SdlGpuRenderer::sky_binding() const {
    return sky_ready_ ? SDL_GPUTextureSamplerBinding{gpu_sky_.map(), gpu_sky_.sampler()}
                      : SDL_GPUTextureSamplerBinding{textures_[black_], clamp_linear_};
}

void SdlGpuRenderer::bind_shadow_maps(SDL_GPURenderPass* pass, const render::ShadowFrame* shadows) {
    if (shadows) {
        const SDL_GPUTextureSamplerBinding maps[3] = {{shadow_.cache[shadows->current_set & 1], shadow_wrap_},
                                                      {shadow_.cache[shadows->old_set & 1], shadow_wrap_},
                                                      {shadow_.dynamic, shadow_clamp_}};
        SDL_BindGPUFragmentSamplers(pass, 1, maps, 3);
    } else {
        const SDL_GPUTextureSamplerBinding maps[3] = {
            {shadow_dummy_, shadow_clamp_}, {shadow_dummy_, shadow_clamp_}, {shadow_dummy_, shadow_clamp_}};
        SDL_BindGPUFragmentSamplers(pass, 1, maps, 3);
    }
    gpu_lamps_.bind(pass, 5);
    const SDL_GPUTextureSamplerBinding atlases[2] = {{hero_atlas_, shadow_clamp_},
                                                     {vehicle_atlas_, shadow_clamp_}};
    SDL_BindGPUFragmentSamplers(pass, 6, atlases, 2);
    if (ground_grid_.texture && water_mask_.texture && weather_maps_) {
        const SDL_GPUTextureSamplerBinding ground[5] = {{ground_grid_.texture, clamp_linear_},
                                                        {slush_any_ ? slush_ : textures_[black_], clamp_linear_},
                                                        {water_mask_.texture, clamp_linear_},
                                                        {weather_maps_, weather_wrap_},
                                                        sky_binding()};
        SDL_BindGPUFragmentSamplers(pass, 8, ground, 5);
    }
    // Burn damage; the material's surface map (slot 14) is bound per draw.
    const auto burn = burn_texture_ < textures_.size() && textures_[burn_texture_] ? textures_[burn_texture_]
                                                                                  : textures_[black_];
    const SDL_GPUTextureSamplerBinding damage{burn, sampler_};
    SDL_BindGPUFragmentSamplers(pass, 13, &damage, 1);
    auto* rays = ray_texture_ < textures_.size() ? textures_[ray_texture_] : nullptr;
    const SDL_GPUTextureSamplerBinding traced{rays ? rays : textures_[black_], clamp_linear_};
    SDL_BindGPUFragmentSamplers(pass, 15, &traced, 1);
    gpu_lights_.bind_clusters(pass);
    // The shader needs a buffer bound even while there is no occlusion grid to read.
    SDL_BindGPUFragmentStorageBuffers(pass, 3, ray_side_ ? &ray_buffer_ : &ray_dummy_, 1);
}

// Glass blends without writing depth: one item for each pane, the furthest first.
void SdlGpuRenderer::sort_glass(const render::FrameParams& frame, const render::DrawList& list) {
    glass_order_.clear();
    for (const DrawItem& item : glass_items_) {
        const GpuMesh& m = meshes_[item.mesh];
        const std::size_t end = std::min<std::size_t>(std::size_t{item.first_instance} + item.instance_count,
                                                      list.instances.size());
        for (std::size_t i = item.first_instance; i < end; ++i) {
            const auto& r = list.instances[i].rows;
            const auto at = [&](int row) {
                return r[row][0] * m.center.x + r[row][1] * m.center.y + r[row][2] * m.center.z + r[row][3];
            };
            const float dx = at(0) - frame.eye.x, dy = at(1) - frame.eye.y, dz = at(2) - frame.eye.z;
            glass_order_.push_back({dx * dx + dy * dy + dz * dz,
                                    {item.mesh, item.submesh, static_cast<std::uint32_t>(i), 1, item.level}});
        }
    }
    std::sort(glass_order_.begin(), glass_order_.end(), [](const auto& a, const auto& b) {
        if (a.first != b.first) return a.first > b.first;
        if (a.second.first_instance != b.second.first_instance) {
            return a.second.first_instance < b.second.first_instance;
        }
        return a.second.submesh < b.second.submesh;
    });
    glass_items_.clear();
    for (const auto& [distance, item] : glass_order_) {
        glass_items_.push_back(item);
    }
}

void SdlGpuRenderer::draw_depth(SDL_GPURenderPass* pass, const std::vector<DepthItem>& items) {
    std::uint32_t bound_block = 0xffffffff;
    for (const DepthItem& item : items) {
        const GpuMesh& m = meshes_[item.mesh];
        if (m.block != bound_block) {
            const Block& b = blocks_[m.block];
            const SDL_GPUBufferBinding vbs[2] = {{b.vertices, 0}, {instances_, 0}};
            SDL_BindGPUVertexBuffers(pass, 0, vbs, 2);
            const SDL_GPUBufferBinding ib{b.indices, 0};
            SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
            bound_block = m.block;
        }
        SDL_DrawGPUIndexedPrimitives(pass, item.index_count, item.instance_count, item.first_index,
                                     static_cast<Sint32>(m.first_vertex), item.first_instance);
        ++stats_.draws;
    }
}

void SdlGpuRenderer::draw_items(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd,
                                const std::vector<DrawItem>& items, bool bind_materials, float alpha_cutoff,
                                int only_layer, MapBindings maps) {
    std::uint32_t bound_block = 0xffffffff;
    SDL_GPUTexture* bound_texture = nullptr;
    MaterialUniforms bound_material{{-1, -1, -1, -1}, {}, {}};
    SDL_GPUSampler* bound_sampler = nullptr;
    SDL_GPUTexture* bound_surface = nullptr;
    SDL_GPUTexture* bound_response = nullptr;
    for (const DrawItem& item : items) {
        const GpuMesh& m = meshes_[item.mesh];
        const auto& sm = m.parts(item.level)[item.submesh];
        const render::Material mat =
            sm.material < m.materials.size() ? m.materials[sm.material] : render::Material{};
        if (only_layer >= 0 && std::min(mat.layer, kMaxOverlayLayers) != only_layer) {
            continue;
        }
        if (m.block != bound_block) {
            const Block& b = blocks_[m.block];
            const SDL_GPUBufferBinding vbs[2] = {{b.vertices, 0}, {instances_, 0}};
            SDL_BindGPUVertexBuffers(pass, 0, vbs, 2);
            const SDL_GPUBufferBinding ib{b.indices, 0};
            SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
            bound_block = m.block;
        }
        if (bind_materials) {
            SDL_GPUTexture* tex = material_texture(mat.texture);
            SDL_GPUSampler* sampler =
                mat.clamp_texture ? (detail_tile_sampler_ ? detail_tile_sampler_ : tile_sampler_)
                                  : (detail_sampler_ ? detail_sampler_ : sampler_);
            if (tex != bound_texture || sampler != bound_sampler) {
                const SDL_GPUTextureSamplerBinding tsb{tex, sampler};
                bound_sampler = sampler;
                SDL_BindGPUFragmentSamplers(pass, 0, &tsb, 1);
                bound_texture = tex;
            }
            const bool matte =
                mat.matte && mat.alpha == render::AlphaMode::Opaque && maps == MapBindings::Mesh;
            MaterialUniforms mu{{mat.color.x, mat.color.y, mat.color.z, mat.color.w},
                                {matte ? kMatteCutoff : alpha_cutoff, mat.unlit ? 1.0f : 0.0f,
                                 mat.reflective ? 1.0f : 0.0f,
                                 mat.shading == render::Shading::Glass || mat.shading == render::Shading::Modulate
                                     ? 1.0f
                                     : 0.0f},
                                {mat.scroll.x, mat.scroll.y, mat.scroll.z, mat.scroll.w}};
            if (maps != MapBindings::None) {
                // Surface map and response map; where they are bound depends on the shader. A mesh's
                // response map takes the slot of the legacy shine picture, which it replaces.
                const Uint32 surface_slot = maps == MapBindings::Water    ? 7u
                                            : maps == MapBindings::Detail ? 4u
                                                                          : 14u;
                const Uint32 response_slot = maps == MapBindings::Water    ? 8u
                                             : maps == MapBindings::Detail ? 5u
                                                                           : 4u;
                const std::uint32_t response_fallback =
                    maps == MapBindings::Mesh ? reflection_texture_ : black_;
                const auto bind = [&](Uint32 slot, SDL_GPUTexture*& bound, Uint32 id, Uint32 fallback) {
                    const bool present = id < textures_.size() && textures_[id];
                    if (!present) id = fallback;
                    auto* image = id < textures_.size() && textures_[id] ? textures_[id] : textures_[black_];
                    if (image != bound) {
                        const SDL_GPUTextureSamplerBinding data{image, sampler_};
                        SDL_BindGPUFragmentSamplers(pass, slot, &data, 1);
                        bound = image;
                    }
                    return present ? 1.0f : 0.0f;
                };
                mu.map_flags[0] = bind(surface_slot, bound_surface, mat.maps.surface, black_);
                mu.map_flags[1] = bind(response_slot, bound_response, mat.maps.response, response_fallback);
                mu.map_flags[2] = mat.maps.relief;
                mu.map_flags[3] = mat.maps.clamp_uv ? 1.0f : 0.0f;
                const auto uv = mat.maps.uv;
                mu.map_uv[0] = uv.x;
                mu.map_uv[1] = uv.y;
                mu.map_uv[2] = uv.z;
                mu.map_uv[3] = uv.w;
            }
            if (detail_debug.tint && mat.shading == render::Shading::Surface &&
                mat.alpha != render::AlphaMode::Blend) {
                // From green (full) over amber to magenta (the tiniest). Keep material alpha for cutouts.
                const float t = static_cast<float>(item.level) / static_cast<float>(render::kMeshLods);
                mu.color[0] = item.level == 0 ? 0.1f : 1.0f;
                mu.color[1] = 1.0f - 0.9f * t;
                mu.color[2] = item.level == 0 ? 0.1f : t * t;
                mu.params[1] = 1;
            }
            if (!(mu == bound_material)) {
                SDL_PushGPUFragmentUniformData(cmd, 1, &mu, sizeof(mu));
                bound_material = mu;
            }
        }
        SDL_DrawGPUIndexedPrimitives(pass, sm.index_count, item.instance_count,
                                     m.first_index + sm.first_index, static_cast<Sint32>(m.first_vertex),
                                     item.first_instance);
        ++stats_.draws;
    }
}

// --- Shadows ---------------------------------------------------------------------

void SdlGpuRenderer::release_shadow_textures() {
    for (auto* t : {shadow_.cache[0], shadow_.cache[1], shadow_.dynamic}) {
        if (t) {
            SDL_ReleaseGPUTexture(device_, t);
        }
    }
    shadow_ = {};
}

void SdlGpuRenderer::clear_depth_layers(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* texture,
                                        std::uint32_t layers) {
    for (std::uint32_t l = 0; l < layers; ++l) {
        SDL_GPUDepthStencilTargetInfo d{};
        d.texture = texture;
        d.layer = static_cast<Uint8>(l);
        d.clear_depth = 1;
        d.load_op = SDL_GPU_LOADOP_CLEAR;
        d.store_op = SDL_GPU_STOREOP_STORE;
        d.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
        d.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        if (SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, nullptr, 0, &d)) {
            SDL_EndGPURenderPass(pass);
        }
    }
}

Result<void> SdlGpuRenderer::ensure_shadow_textures(SDL_GPUCommandBuffer* cmd, std::uint32_t resolution,
                                                    std::uint32_t dynamic_resolution, std::uint32_t levels) {
    if (shadow_.cache[0] && shadow_.resolution == resolution &&
        shadow_.dynamic_resolution == dynamic_resolution && shadow_.levels == levels) {
        return {};
    }
    release_shadow_textures();
    if (resolution == 0 || levels == 0 || levels > 255) {
        return make_error("invalid shadow map size");
    }
    SDL_GPUTextureCreateInfo ci{};
    ci.type = SDL_GPU_TEXTURETYPE_2D_ARRAY;
    ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
    ci.width = ci.height = resolution;
    ci.layer_count_or_depth = levels;
    ci.num_levels = 1;
    ci.format = shadow_cache_format_;
    shadow_.cache[0] = SDL_CreateGPUTexture(device_, &ci);
    shadow_.cache[1] = SDL_CreateGPUTexture(device_, &ci);
    ci.format = kShadowDynamicFormat;
    ci.width = ci.height = dynamic_resolution; // the moving casters' layer is cheaper at a lower size
    shadow_.dynamic = SDL_CreateGPUTexture(device_, &ci);
    if (!shadow_.cache[0] || !shadow_.cache[1] || !shadow_.dynamic) {
        const std::string error = sdl_error("creating the shadow maps");
        release_shadow_textures();
        return make_error(error);
    }
    // Defined contents: the cache tiles that are not rendered yet are not read
    // (the shader checks), but filters near their edges may touch them.
    for (auto* t : {shadow_.cache[0], shadow_.cache[1], shadow_.dynamic}) {
        clear_depth_layers(cmd, t, levels);
    }
    shadow_.resolution = resolution;
    shadow_.dynamic_resolution = dynamic_resolution;
    shadow_.levels = levels;
    return {};
}

void SdlGpuRenderer::draw_casters(SDL_GPURenderPass* pass, SDL_GPUCommandBuffer* cmd,
                                  const render::DrawList& list, std::uint32_t base,
                                  const Mat4& view_projection, ShadowFormat format, bool alpha_test) {
    const auto caster_level = [&](const GpuMesh& m) {
        return detail_debug.shadow_lod && format == kShadowDynamic && m.diameter > 0 ? m.level : 0u;
    };
    for (auto& b : caster_buckets_) {
        b.clear();
    }
    for (const auto& range : list.ranges) {
        if (range.mesh >= meshes_.size() || range.count == 0) {
            continue;
        }
        const GpuMesh& m = meshes_[range.mesh];
        const int skin = m.skinned ? 1 : 0;
        const unsigned level = caster_level(m);
        const auto& parts = m.parts(level);
        if (m.shadow_whole || (!alpha_test && !m.has_glass && m.shadow_contiguous && level == 0)) {
            caster_buckets_[kStaticOpaque + skin].push_back(
                {range.mesh, kWholeMesh, base + range.first, range.count});
            stats_.shadow_triangles += std::uint64_t{m.shadow_lod[level].index_count / 3} * range.count;
            continue;
        }
        for (std::uint32_t s = 0; s < m.submeshes.size(); ++s) {
            const auto& sm = parts[s];
            if (sm.material < m.materials.size() && m.materials[sm.material].shading == render::Shading::Glass) {
                continue;
            }
            const bool alpha = alpha_test && sm.material < m.materials.size() &&
                               m.materials[sm.material].alpha == render::AlphaMode::Test;
            caster_buckets_[(alpha ? kStaticAlpha : kStaticOpaque) + skin].push_back(
                {range.mesh, s, base + range.first, range.count});
            stats_.shadow_triangles += std::uint64_t{sm.index_count / 3} * range.count;
        }
    }
    for (int bucket : {kStaticOpaque, kSkinnedOpaque, kStaticAlpha, kSkinnedAlpha}) {
        const auto& items = caster_buckets_[bucket];
        if (items.empty()) {
            continue;
        }
        const bool alpha = bucket == kStaticAlpha || bucket == kSkinnedAlpha;
        SDL_BindGPUGraphicsPipeline(pass, shadow_pipelines_[format][bucket]);
        SDL_PushGPUVertexUniformData(cmd, 0, &view_projection, sizeof(view_projection));
        if (bucket == kSkinnedOpaque || bucket == kSkinnedAlpha) {
            SDL_BindGPUVertexStorageBuffers(pass, 0, &bones_, 1);
        }
        std::uint32_t bound_block = 0xffffffff;
        SDL_GPUTexture* bound_texture = nullptr;
        MaterialUniforms bound_material{{-1, -1, -1, -1}, {}, {}};
        for (const DrawItem& item : items) {
            const GpuMesh& m = meshes_[item.mesh];
            if (m.block != bound_block) {
                const Block& b = blocks_[m.block];
                const SDL_GPUBufferBinding vbs[2] = {{b.vertices, 0}, {instances_, 0}};
                SDL_BindGPUVertexBuffers(pass, 0, vbs, 2);
                const SDL_GPUBufferBinding ib{b.indices, 0};
                SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
                bound_block = m.block;
            }
            const unsigned level = caster_level(m);
            const auto& whole = m.shadow_lod[level];
            std::uint32_t first = m.first_index + whole.first_index, count = whole.index_count;
            if (item.submesh != kWholeMesh) {
                const auto& sm = m.parts(level)[item.submesh];
                first = m.first_index + sm.first_index;
                count = sm.index_count;
                if (alpha) {
                    const render::Material mat =
                        sm.material < m.materials.size() ? m.materials[sm.material] : render::Material{};
                    SDL_GPUTexture* tex = material_texture(mat.texture);
                    if (tex != bound_texture) {
                        const SDL_GPUTextureSamplerBinding tsb{tex, sampler_};
                        SDL_BindGPUFragmentSamplers(pass, 0, &tsb, 1);
                        bound_texture = tex;
                    }
                    const MaterialUniforms mu{
                        {mat.color.x, mat.color.y, mat.color.z, mat.color.w}, {kAlphaCutoff, 0, 0, 0}, {}};
                    if (!(mu == bound_material)) {
                        SDL_PushGPUFragmentUniformData(cmd, 0, &mu, sizeof(mu));
                        bound_material = mu;
                    }
                }
            }
            SDL_DrawGPUIndexedPrimitives(pass, count, item.instance_count, first,
                                         static_cast<Sint32>(m.first_vertex), item.first_instance);
            ++stats_.shadow_draws;
        }
    }
}

// The static scene seen from above, into the lamp map's heights, with the shadow casters'
// pipelines. Each rectangle is drawn once into a cleared texture (GpuLamps).
void SdlGpuRenderer::record_lamp_heights(SDL_GPUCommandBuffer* cmd) {
    const render::LampFrame* lamps = gpu_lamps_.frame();
    if (!lamps || lamps->render_count == 0) {
        return;
    }
    SDL_GPUDepthStencilTargetInfo d{};
    d.texture = gpu_lamps_.height();
    d.clear_depth = 1;
    d.load_op = SDL_GPU_LOADOP_LOAD;
    d.store_op = SDL_GPU_STOREOP_STORE;
    d.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    d.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, nullptr, 0, &d);
    if (!pass) {
        return;
    }
    for (std::size_t k = 0; k < lamps->render_count; ++k) {
        const render::ShadowRender& r = lamps->renders[k];
        const SDL_Rect scissor{static_cast<int>(r.x), static_cast<int>(r.y), static_cast<int>(r.width),
                               static_cast<int>(r.height)};
        SDL_SetGPUScissor(pass, &scissor);
        const SDL_GPUViewport viewport{static_cast<float>(r.x),
                                       static_cast<float>(r.y),
                                       static_cast<float>(r.width),
                                       static_cast<float>(r.height),
                                       0,
                                       1};
        SDL_SetGPUViewport(pass, &viewport);
        draw_casters(pass, cmd, r.list, shadow_bases_[lamp_base_ + k], gpu_matrix(r.view_projection),
                     kShadowDynamic);
    }
    SDL_EndGPURenderPass(pass);
}

// The hero lights' shadow maps, all of them again every frame: what moves changes them.
void SdlGpuRenderer::record_hero_shadows(SDL_GPUCommandBuffer* cmd, const render::HeroFrame& heroes) {
    SDL_GPUDepthStencilTargetInfo d{};
    d.texture = hero_atlas_;
    d.clear_depth = 1;
    d.load_op = SDL_GPU_LOADOP_CLEAR;
    d.store_op = SDL_GPU_STOREOP_STORE;
    d.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    d.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
    d.cycle = true;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, nullptr, 0, &d);
    if (!pass) {
        return;
    }
    for (std::uint32_t k = 0; k < heroes.count; ++k) {
        const render::ShadowRender& r = heroes.renders[k];
        const SDL_GPUViewport viewport{static_cast<float>(r.x),
                                       static_cast<float>(r.y),
                                       static_cast<float>(r.width),
                                       static_cast<float>(r.height),
                                       0,
                                       1};
        SDL_SetGPUViewport(pass, &viewport);
        const SDL_Rect scissor{static_cast<int>(r.x), static_cast<int>(r.y), static_cast<int>(r.width),
                               static_cast<int>(r.height)};
        SDL_SetGPUScissor(pass, &scissor);
        draw_casters(pass, cmd, r.list, shadow_bases_[hero_base_ + k], gpu_matrix(r.view_projection),
                     kShadowDynamic);
    }
    SDL_EndGPURenderPass(pass);
}

// The faces of the vehicles' shadow maps that changed; the others stay as they are.
void SdlGpuRenderer::record_vehicle_shadows(SDL_GPUCommandBuffer* cmd,
                                            const render::EmergencyShadowFrame& shadows) {
    SDL_GPUDepthStencilTargetInfo d{};
    d.texture = vehicle_atlas_;
    d.load_op = SDL_GPU_LOADOP_LOAD;
    d.store_op = SDL_GPU_STOREOP_STORE;
    d.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    d.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, nullptr, 0, &d);
    if (!pass) {
        return;
    }
    ++stats_.shadow_passes;
    for (std::uint32_t k = 0; k < shadows.count; ++k) {
        const render::ShadowRender& r = shadows.renders[k];
        const SDL_Rect scissor{static_cast<int>(r.x), static_cast<int>(r.y), static_cast<int>(r.width),
                               static_cast<int>(r.height)};
        SDL_SetGPUScissor(pass, &scissor);
        SDL_GPUViewport viewport{static_cast<float>(r.x),
                                 static_cast<float>(r.y),
                                 static_cast<float>(r.width),
                                 static_cast<float>(r.height),
                                 1,
                                 1};
        SDL_SetGPUViewport(pass, &viewport); // depth 1 everywhere in the face
        SDL_BindGPUGraphicsPipeline(pass, shadow_clear_);
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
        viewport.min_depth = 0;
        SDL_SetGPUViewport(pass, &viewport);
        draw_casters(pass, cmd, r.list, shadow_bases_[vehicle_base_ + k], gpu_matrix(r.view_projection),
                     kShadowCache);
    }
    SDL_EndGPURenderPass(pass);
}

void SdlGpuRenderer::record_shadows(SDL_GPUCommandBuffer* cmd, const render::ShadowFrame& shadows) {
    bool first_dynamic = true;
    std::size_t i = 0;
    while (i < shadows.render_count) {
        const render::ShadowRender& head = shadows.renders[i];
        const bool cache = head.target == render::ShadowRender::Target::Cache;
        // Consecutive renders into the same layer share a pass.
        std::size_t end = i + 1;
        while (end < shadows.render_count && shadows.renders[end].target == head.target &&
               shadows.renders[end].set == head.set && shadows.renders[end].level == head.level) {
            ++end;
        }
        SDL_GPUDepthStencilTargetInfo d{};
        d.texture = cache ? shadow_.cache[head.set & 1] : shadow_.dynamic;
        d.layer = static_cast<Uint8>(head.level);
        d.clear_depth = 1;
        d.load_op = cache ? SDL_GPU_LOADOP_LOAD : SDL_GPU_LOADOP_CLEAR;
        d.store_op = SDL_GPU_STOREOP_STORE;
        d.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
        d.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        // The dynamic layer is redrawn every frame: a fresh texture if the GPU still reads the last one.
        // Not when some level is shown unchanged from an earlier frame (dynamic_interval): a fresh texture
        // would have lost it.
        d.cycle = !cache && first_dynamic && !shadows.dynamic_retained;
        first_dynamic = first_dynamic && cache;
        SDL_GPURenderPass* pass =
            head.level < shadow_.levels ? SDL_BeginGPURenderPass(cmd, nullptr, 0, &d) : nullptr;
        if (!pass) {
            i = end;
            continue;
        }
        ++stats_.shadow_passes;
        for (std::size_t k = i; k < end; ++k) {
            const render::ShadowRender& r = shadows.renders[k];
            const SDL_Rect scissor{static_cast<int>(r.x), static_cast<int>(r.y), static_cast<int>(r.width),
                                   static_cast<int>(r.height)};
            SDL_SetGPUScissor(pass, &scissor);
            if (cache) {
                // Depth 1 everywhere in the rectangle: the viewport maps every depth to 1.
                const SDL_GPUViewport far{static_cast<float>(r.x),
                                          static_cast<float>(r.y),
                                          static_cast<float>(r.width),
                                          static_cast<float>(r.height),
                                          1,
                                          1};
                SDL_SetGPUViewport(pass, &far);
                SDL_BindGPUGraphicsPipeline(pass, shadow_clear_);
                SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
            }
            const SDL_GPUViewport vp{static_cast<float>(r.x),
                                     static_cast<float>(r.y),
                                     static_cast<float>(r.width),
                                     static_cast<float>(r.height),
                                     0,
                                     1};
            SDL_SetGPUViewport(pass, &vp);
            draw_casters(pass, cmd, r.list, shadow_bases_[k], gpu_matrix(r.view_projection),
                         cache ? kShadowCache : kShadowDynamic, cache || shadows.dynamic_alpha_test);
        }
        SDL_EndGPURenderPass(pass);
        i = end;
    }
}

// --- Particles (render::FireEffects) ----------------------------------------------

Result<void> SdlGpuRenderer::create_particle_resources() {
    // The texture array: generated once, mipmapped on the GPU.
    const auto layers = render::build_particle_textures(kParticleTextureSize);
    SDL_GPUTextureCreateInfo ci{};
    ci.type = SDL_GPU_TEXTURETYPE_2D_ARRAY;
    ci.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM; // shapes and coverage, not colours
    ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    ci.width = ci.height = kParticleTextureSize;
    ci.layer_count_or_depth = render::kParticleTextureLayers;
    ci.num_levels = static_cast<Uint32>(std::bit_width(kParticleTextureSize));
    particle_textures_ = SDL_CreateGPUTexture(device_, &ci);
    const std::uint32_t layer_bytes = kParticleTextureSize * kParticleTextureSize * 4;
    SDL_GPUTransferBufferCreateInfo ti{};
    ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    ti.size = layer_bytes * render::kParticleTextureLayers;
    SDL_GPUTransferBuffer* tb = particle_textures_ ? SDL_CreateGPUTransferBuffer(device_, &ti) : nullptr;
    if (!tb) {
        return make_error(sdl_error("creating the particle textures"));
    }
    if (auto* p = static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(device_, tb, false))) {
        for (std::uint32_t l = 0; l < layers.size(); ++l) {
            std::memcpy(p + std::size_t{l} * layer_bytes, layers[l].rgba.data(), layer_bytes);
        }
        SDL_UnmapGPUTransferBuffer(device_, tb);
    }
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device_);
    if (!cmd) {
        SDL_ReleaseGPUTransferBuffer(device_, tb);
        return make_error(sdl_error("SDL_AcquireGPUCommandBuffer"));
    }
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    for (std::uint32_t l = 0; l < render::kParticleTextureLayers; ++l) {
        SDL_GPUTextureTransferInfo src{};
        src.transfer_buffer = tb;
        src.offset = l * layer_bytes;
        SDL_GPUTextureRegion dst{};
        dst.texture = particle_textures_;
        dst.layer = l;
        dst.w = dst.h = kParticleTextureSize;
        dst.d = 1;
        SDL_UploadToGPUTexture(copy, &src, &dst, false);
    }
    SDL_EndGPUCopyPass(copy);
    SDL_GenerateMipmapsForGPUTexture(cmd, particle_textures_);
    SDL_SubmitGPUCommandBuffer(cmd);
    SDL_ReleaseGPUTransferBuffer(device_, tb);

    // The pipeline: no vertex buffers, no depth buffer, premultiplied colour and
    // added haze offsets.
    SDL_GPUShader* vs = make_shader(shaders::kParticlesVert, SDL_GPU_SHADERSTAGE_VERTEX);
    SDL_GPUShader* fs = make_shader(shaders::kParticlesFrag, SDL_GPU_SHADERSTAGE_FRAGMENT);
    if (!vs || !fs) {
        const std::string error = sdl_error("SDL_CreateGPUShader (particles)");
        for (auto* sh : {vs, fs}) {
            if (sh) {
                SDL_ReleaseGPUShader(device_, sh);
            }
        }
        return make_error(error);
    }
    SDL_GPUColorTargetDescription targets[2]{};
    targets[0].format = hdr_format_;
    targets[0].blend_state.enable_blend = true;
    targets[0].blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    targets[0].blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    targets[0].blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
    targets[0].blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
    targets[0].blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    targets[0].blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    targets[1].format = kHazeFormat;
    targets[1].blend_state.enable_blend = true;
    targets[1].blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    targets[1].blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    targets[1].blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
    targets[1].blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    targets[1].blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    targets[1].blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    SDL_GPUGraphicsPipelineCreateInfo pi{};
    pi.vertex_shader = vs;
    pi.fragment_shader = fs;
    pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pi.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
    pi.target_info.color_target_descriptions = targets;
    pi.target_info.num_color_targets = 2;
    particle_pipeline_ = create_graphics_pipeline(device_, &pi);
    SDL_ReleaseGPUShader(device_, vs);
    SDL_ReleaseGPUShader(device_, fs);
    if (!particle_pipeline_) {
        return make_error(sdl_error("SDL_CreateGPUGraphicsPipeline (particles)"));
    }
    return {};
}

Result<void> SdlGpuRenderer::upload_particles(SDL_GPUCommandBuffer* cmd,
                                              const render::ParticleFrame& particles) {
    const auto emitter_bytes =
        static_cast<std::uint32_t>(particles.emitters.size() * sizeof(render::ParticleEmitterGpu));
    const auto block_bytes = static_cast<std::uint32_t>(particles.blocks.size() * sizeof(std::uint32_t));
    if (emitter_bytes == 0 || block_bytes == 0) {
        return {};
    }
    const auto& library = particles.library;
    const auto profile_bytes = library && library != particle_library_.lock()
        ? static_cast<std::uint32_t>(library->profiles.size() * sizeof(render::ParticleProfile)) : 0u;
    if (!ensure_buffer(particle_profiles_, particle_profile_capacity_,
                       std::max<std::uint32_t>(profile_bytes, sizeof(render::ParticleProfile)),
                       SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ) ||
        !ensure_buffer(particle_emitters_, particle_emitter_capacity_, emitter_bytes,
                       SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ) ||
        !ensure_buffer(particle_blocks_, particle_block_capacity_, block_bytes,
                       SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ) ||
        !ensure_transfer(particle_transfer_, particle_transfer_capacity_, emitter_bytes + block_bytes + profile_bytes)) {
        return make_error(sdl_error("creating the particle buffers"));
    }
    auto* p = static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(device_, particle_transfer_, true));
    if (!p) {
        return make_error(sdl_error("SDL_MapGPUTransferBuffer"));
    }
    std::memcpy(p, particles.emitters.data(), emitter_bytes);
    std::memcpy(p + emitter_bytes, particles.blocks.data(), block_bytes);
    if (profile_bytes) {
        std::memcpy(p + emitter_bytes + block_bytes, library->profiles.data(), profile_bytes);
    }
    SDL_UnmapGPUTransferBuffer(device_, particle_transfer_);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTransferBufferLocation src{particle_transfer_, 0};
    SDL_GPUBufferRegion dst{particle_emitters_, 0, emitter_bytes};
    SDL_UploadToGPUBuffer(copy, &src, &dst, true);
    src.offset = emitter_bytes;
    dst = {particle_blocks_, 0, block_bytes};
    SDL_UploadToGPUBuffer(copy, &src, &dst, true);
    if (profile_bytes) {
        src.offset += block_bytes;
        dst = {particle_profiles_, 0, profile_bytes};
        SDL_UploadToGPUBuffer(copy, &src, &dst, true);
        particle_library_ = library;
    }
    SDL_EndGPUCopyPass(copy);
    return {};
}

void SdlGpuRenderer::record_particles(SDL_GPUCommandBuffer* cmd, const Target& target,
                                      const render::FrameParams& frame,
                                      const render::ParticleFrame& particles) {
    SDL_GPUColorTargetInfo colors[2]{};
    colors[0].texture = target.hdr;
    colors[0].load_op = SDL_GPU_LOADOP_LOAD;
    colors[0].store_op = SDL_GPU_STOREOP_STORE;
    colors[1].texture = target.haze;
    colors[1].clear_color = {0, 0, 0, 0};
    colors[1].load_op = SDL_GPU_LOADOP_CLEAR;
    colors[1].store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, colors, 2, nullptr);
    if (!pass) {
        return;
    }
    SDL_GPUViewport vp{0, 0, static_cast<float>(target.width), static_cast<float>(target.height), 0, 1};
    SDL_SetGPUViewport(pass, &vp);
    SDL_BindGPUGraphicsPipeline(pass, particle_pipeline_);
    ParticleCameraUniforms cu{};
    cu.view_projection = gpu_matrix(render::operator*(frame.projection, frame.view));
    set3(cu.eye, frame.eye, particles.time);
    // The camera's axes in world space: the rows of the view matrix.
    set3(cu.right, {frame.view.m[0][0], frame.view.m[0][1], frame.view.m[0][2]});
    set3(cu.up, {frame.view.m[1][0], frame.view.m[1][1], frame.view.m[1][2]});
    set3(cu.sun_dir, particles.sun_direction);
    set3(cu.sun_color, particles.sun_color);
    set3(cu.ambient, particles.ambient);
    SDL_PushGPUVertexUniformData(cmd, 0, &cu, sizeof(cu));
    ParticleScreenUniforms su{};
    su.screen[0] = 1.0f / static_cast<float>(target.width);
    su.screen[1] = 1.0f / static_cast<float>(target.height);
    // Haze offsets in pixels, scaled with the frame's height (1080p reference).
    su.screen[2] = kHazePixels * static_cast<float>(target.height) / 1080.0f;
    set3(su.eye, frame.eye);
    SDL_PushGPUFragmentUniformData(cmd, 0, &su, sizeof(su));
    SDL_GPUBuffer* storage[3] = {particle_emitters_, particle_blocks_, particle_profiles_};
    SDL_BindGPUVertexStorageBuffers(pass, 0, storage, 3);
    const auto atlas = particles.library ? particles.library->atlas : black_;
    const auto sprites = atlas < textures_.size() && textures_[atlas] ? textures_[atlas] : textures_[black_];
    const SDL_GPUTextureSamplerBinding maps[3] = {
        {particle_textures_, sampler_}, {target.dist, frame_sampler_}, {sprites, sampler_}};
    SDL_BindGPUFragmentSamplers(pass, 0, maps, 3);
    SDL_DrawGPUPrimitives(pass, 6, particles.particles, 0, 0);
    stats_.particle_draws = 1;
    stats_.particles = particles.particles;
    ++stats_.draws;
    SDL_EndGPURenderPass(pass);
    haze_this_frame_ = particles.haze;
}

Result<void> SdlGpuRenderer::record_tonemap(SDL_GPUCommandBuffer* cmd, const Target& target,
                                            SDL_GPUTexture* output, SDL_GPUTextureFormat format,
                                            std::uint32_t width, std::uint32_t height,
                                            const render::FrameParams& frame) {
    // At a render scale below 1 all of this makes a small picture; the last pass enlarges it.
    SDL_GPUTexture* const final_output = output;
    const SDL_GPUTextureFormat final_format = format;
    const std::uint32_t final_width = width, final_height = height;
    if (target.width != width || target.height != height) {
        if (SDL_GPUTexture* reduced = gpu_upscale_.color(target.width, target.height)) {
            output = reduced;
            format = GpuUpscale::color_format();
            width = target.width;
            height = target.height;
        }
    }
    const bool enlarge = output != final_output; // else: stretched by the tone mapper's sampler
    // With SMAA the tone-mapped picture goes into its own texture; SMAA writes the output, and the
    // interface is drawn over that, unsmoothed.
    SDL_GPUTexture* picture = frame.smaa.enabled ? gpu_smaa_.color(width, height, format) : nullptr;
    const SDL_GPUTextureFormat scene_format = picture ? GpuSmaa::color_format() : format;
    SDL_GPUGraphicsPipeline* pipeline = tonemap_pipeline(scene_format);
    if (!pipeline) {
        return make_error(sdl_error("creating the tone-mapping pipeline"));
    }
    stats_.smaa_bytes = picture ? gpu_smaa_.memory() : 0;
    stats_.ui_draws = 0;
    stats_.ui_vertices = 0;
    SDL_GPUGraphicsPipeline* ui = frame.ui && !frame.ui->empty() ? ui_pipeline(final_format) : nullptr;
    upload_stream_textures(cmd); // a video's new picture, before the pass that draws it
    if (ui) {
        if (auto r = upload_ui(cmd, *frame.ui); !r) {
            return r;
        }
    }
    SDL_GPUColorTargetInfo color{};
    color.texture = picture ? picture : output;
    color.load_op = SDL_GPU_LOADOP_DONT_CARE;
    color.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color, 1, nullptr);
    if (!pass) {
        return make_error(sdl_error("SDL_BeginGPURenderPass"));
    }
    SDL_GPUViewport vp{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
    SDL_SetGPUViewport(pass, &vp);
    SDL_BindGPUGraphicsPipeline(pass, pipeline);
    const auto lut = [&](std::uint32_t id) {
        SDL_GPUTexture* t = id < textures_.size() ? textures_[id] : nullptr;
        return SDL_GPUTextureSamplerBinding{t ? t : textures_[black_], clamp_linear_};
    };
    const SDL_GPUTextureSamplerBinding tsb[7] = {
        {target.hdr, clamp_linear_},
        {target.haze, frame_sampler_},
        {bloom_strength_ > 0 ? gpu_bloom_.result() : target.hdr, clamp_linear_},
        {fog_this_frame_ ? gpu_fog_.result() : target.hdr, clamp_linear_},
        {target.dist, frame_sampler_},
        lut(frame.look.lut_from),
        lut(frame.look.lut_to)};
    SDL_BindGPUFragmentSamplers(pass, 0, tsb, 7);
    struct {
        float head[8];
        std::array<std::array<float, 4>, render::kLookVectors> look;
    } params{{frame.exposure,
              (haze_this_frame_ ? 1.0f : 0.0f) + (frame.daylight_on ? 2.0f : 0.0f) +
                  (frame.look.enabled ? 4.0f : 0.0f),
                             1.0f / static_cast<float>(target.width),
                             1.0f / static_cast<float>(target.height),
                             bloom_strength_,
                             fog_this_frame_ ? 1.0f : 0.0f,
                             frame.photographic && frame.ray_debug == 0 ? 1.0f : 0.0f,
                             0.5f * static_cast<float>(target.height) * frame.projection.m[1][1]},
             frame.look.block};
    if (frame.look.lut_from >= textures_.size()) {
        params.look[5][3] = 0; // no lookup table
    }
    SDL_PushGPUFragmentUniformData(cmd, 0, &params, sizeof(params));
    if (!mods_.set.stages.empty()) { // ModFrame of a mod's tonemap.frag (docs/modding/graphics.md)
        const float mod_frame[8] = {static_cast<float>(frame.time), frame.wetness, frame.overcast, 0,
                                    static_cast<float>(width),      static_cast<float>(height), 0, 0};
        SDL_PushGPUFragmentUniformData(cmd, 1, mod_frame, sizeof(mod_frame));
    }
    SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    Result<void> coronas = gpu_lights_.record_coronas(cmd, pass, target.dist, scene_format);
    stats_.light_draws = gpu_lights_.draws();
    stats_.corona_slots = gpu_lights_.corona_slots();
    stats_.light_bytes = gpu_lights_.memory() + gpu_lamps_.memory() +
                         2 * render::kHeroAtlas * render::kHeroAtlas + // the hero atlas, D16
                         gpu_bloom_.memory() + gpu_fog_.memory();
    stats_.lamp_map_bytes = gpu_lamps_.memory();
    stats_.bloom_bytes = gpu_bloom_.memory();
    stats_.fog_bytes = gpu_fog_.memory();
    stats_.draws += gpu_lights_.draws();
    if (picture) {
        SDL_EndGPURenderPass(pass);
        pass = gpu_smaa_.finish(cmd, output, format, width, height, frame.smaa);
        if (!pass) {
            return make_error(sdl_error("SMAA"));
        }
    }
    if (enlarge) {
        SDL_EndGPURenderPass(pass);
        pass = gpu_upscale_.finish(cmd, final_output, final_format, final_width, final_height);
        if (!pass) {
            return make_error(sdl_error("enlarging the picture"));
        }
    }
    if (ui && ui_uploaded_) {
        SDL_BindGPUGraphicsPipeline(pass, ui);
        record_ui(pass, cmd, *frame.ui, final_width, final_height);
    }
    SDL_EndGPURenderPass(pass);
    return coronas;
}

Result<void> SdlGpuRenderer::draw(const render::FrameParams& frame, const render::DrawList& list,
                                  const render::ShadowFrame* shadows) {
    if (mods_.refusals_new) {
        (void)rebuild_core_pipelines(); // a pipeline made while drawing refused a mod
    }
    if (!window_) {
        return make_error("renderer has no window");
    }
    const auto t0 = std::chrono::steady_clock::now();
    {
        std::uint32_t dw = 0, dh = 0;
        drawable_size(dw, dh);
        stream_textures(frame, list, scaled(dh), 32ull << 20);
    }
    if (auto r = flush_uploads(); !r) {
        return r;
    }
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device_);
    if (!cmd) {
        return make_error(sdl_error("SDL_AcquireGPUCommandBuffer"));
    }
    // The scene is recorded before waiting for the swapchain, so the CPU works
    // while the GPU finishes earlier frames.
    std::uint32_t w = 0, h = 0;
    drawable_size(w, h);
    if (auto r = ensure_target(window_target_, w, h, false); !r) {
        SDL_CancelGPUCommandBuffer(cmd);
        return r;
    }
    if (auto r = record_scene(cmd, window_target_, frame, list, shadows); !r) {
        SDL_SubmitGPUCommandBuffer(cmd);
        return r;
    }
    double record_ms = ms_since(t0);
    if (wait_for_gpu_) {
        // Measuring: the scene (shadow passes included) is submitted and waited
        // for on its own, so the wait is the GPU's work, not the display's pacing.
        SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
        if (!fence) {
            return make_error(sdl_error("SDL_SubmitGPUCommandBufferAndAcquireFence"));
        }
        const auto tw = std::chrono::steady_clock::now();
        SDL_WaitForGPUFences(device_, true, &fence, 1);
        SDL_ReleaseGPUFence(device_, fence);
        stats_.gpu_wait_ms = ms_since(tw);
        const auto tc = std::chrono::steady_clock::now();
        cmd = SDL_AcquireGPUCommandBuffer(device_);
        if (!cmd) {
            return make_error(sdl_error("SDL_AcquireGPUCommandBuffer"));
        }
        record_ms += ms_since(tc);
    }
    const auto t1 = std::chrono::steady_clock::now();
    SDL_GPUTexture* swapchain = nullptr;
    Uint32 sw = 0, sh = 0;
    if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, window_, &swapchain, &sw, &sh)) {
        SDL_SubmitGPUCommandBuffer(cmd);
        return make_error(sdl_error("SDL_WaitAndAcquireGPUSwapchainTexture"));
    }
    stats_.acquire_ms = ms_since(t1);
    const auto t2 = std::chrono::steady_clock::now();
    ImDrawData* imgui_draw = end_ui_frame();
    if (swapchain && sw > 0 && sh > 0) { // null when minimized
        if (auto r = record_tonemap(cmd, window_target_, swapchain,
                                    SDL_GetGPUSwapchainTextureFormat(device_, window_), sw, sh, frame);
            !r) {
            SDL_SubmitGPUCommandBuffer(cmd);
            return r;
        }
        if (imgui_draw && imgui_draw->TotalVtxCount > 0) {
            record_imgui(cmd, imgui_draw, swapchain, SDL_GPU_LOADOP_LOAD);
        }
    }
    const bool ok = SDL_SubmitGPUCommandBuffer(cmd);
    stats_.record_ms = record_ms + ms_since(t2);
    if (!ok) {
        return make_error(sdl_error("SDL_SubmitGPUCommandBuffer"));
    }
    return {};
}

ImDrawData* SdlGpuRenderer::end_ui_frame() {
    debug_ui_drawn_ = debug_ui_frame_begun_;
    if (!debug_ui_frame_begun_) {
        return nullptr;
    }
    ImGui::Render();
    debug_ui_frame_begun_ = false;
    return ImGui::GetDrawData();
}

void SdlGpuRenderer::record_imgui(SDL_GPUCommandBuffer* cmd, ImDrawData* draw_data, SDL_GPUTexture* output,
                                  SDL_GPULoadOp load) {
    ImGui_ImplSDLGPU3_PrepareDrawData(draw_data, cmd);
    SDL_GPUColorTargetInfo color{};
    color.texture = output;
    color.load_op = load;
    color.store_op = SDL_GPU_STOREOP_STORE;
    color.clear_color = {0.06f, 0.06f, 0.07f, 1.0f};
    if (SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color, 1, nullptr)) {
        ImGui_ImplSDLGPU3_RenderDrawData(draw_data, cmd, pass);
        SDL_EndGPURenderPass(pass);
    }
}

Result<std::uint64_t> SdlGpuRenderer::draw_to_view(std::uint32_t view, const render::FrameParams& frame,
                                                   const render::DrawList& list, std::uint32_t width,
                                                   std::uint32_t height, const render::ShadowFrame* shadows) {
    if (mods_.refusals_new) {
        (void)rebuild_core_pipelines(); // a pipeline made while drawing refused a mod
    }
    if (view >= kViews || width == 0 || height == 0) {
        return make_error("no such view or an empty one");
    }
    const auto t0 = std::chrono::steady_clock::now();
    stream_textures(frame, list, scaled(height), 32ull << 20);
    if (auto r = flush_uploads(); !r) {
        return r.error();
    }
    Target& target = view_targets_[view];
    if (auto r = ensure_target(target, width, height, true); !r) {
        return r.error();
    }
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device_);
    if (!cmd) {
        return make_error(sdl_error("SDL_AcquireGPUCommandBuffer"));
    }
    const auto recorded = record_offscreen(cmd, target, frame, list, width, height, shadows);
    const bool submitted = SDL_SubmitGPUCommandBuffer(cmd);
    stats_.record_ms = ms_since(t0);
    if (!recorded) {
        return recorded.error();
    }
    if (!submitted) {
        return make_error(sdl_error("SDL_SubmitGPUCommandBuffer"));
    }
    return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(target.ldr));
}

Result<void> SdlGpuRenderer::draw_ui() {
    if (!debug_ui_enabled_) {
        return make_error("renderer has no user interface");
    }
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device_);
    if (!cmd) {
        return make_error(sdl_error("SDL_AcquireGPUCommandBuffer"));
    }
    SDL_GPUTexture* swapchain = nullptr;
    Uint32 sw = 0, sh = 0;
    if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, window_, &swapchain, &sw, &sh)) {
        SDL_SubmitGPUCommandBuffer(cmd);
        return make_error(sdl_error("SDL_WaitAndAcquireGPUSwapchainTexture"));
    }
    ImDrawData* draw_data = end_ui_frame();
    if (draw_data && swapchain && sw > 0 && sh > 0) {
        upload_stream_textures(cmd);
        record_imgui(cmd, draw_data, swapchain, SDL_GPU_LOADOP_CLEAR);
    }
    if (!SDL_SubmitGPUCommandBuffer(cmd)) {
        return make_error(sdl_error("SDL_SubmitGPUCommandBuffer"));
    }
    if (!swapchain) {
        SDL_Delay(50); // minimized: there is no picture to wait for, so do not spin
    }
    return {};
}

Result<model::Image> SdlGpuRenderer::ui_to_image() {
    if (!debug_ui_enabled_) {
        return make_error("renderer has no user interface");
    }
    ImDrawData* draw_data = end_ui_frame();
    if (!draw_data) {
        return make_error("no user interface frame was begun");
    }
    std::uint32_t width = 0, height = 0;
    drawable_size(width, height);
    // The interface's pipeline draws into the window's format.
    const SDL_GPUTextureFormat format = SDL_GetGPUSwapchainTextureFormat(device_, window_);
    if (!ui_picture_ || ui_picture_width_ != width || ui_picture_height_ != height) {
        if (ui_picture_) {
            SDL_ReleaseGPUTexture(device_, ui_picture_);
        }
        SDL_GPUTextureCreateInfo ci{};
        ci.type = SDL_GPU_TEXTURETYPE_2D;
        ci.format = format;
        ci.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
        ci.width = width;
        ci.height = height;
        ci.layer_count_or_depth = 1;
        ci.num_levels = 1;
        ci.sample_count = SDL_GPU_SAMPLECOUNT_1;
        ui_picture_ = SDL_CreateGPUTexture(device_, &ci);
        ui_picture_width_ = width;
        ui_picture_height_ = height;
        if (!ui_picture_) {
            return make_error(sdl_error("creating the picture of the interface"));
        }
    }
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device_);
    if (!cmd) {
        return make_error(sdl_error("SDL_AcquireGPUCommandBuffer"));
    }
    record_imgui(cmd, draw_data, ui_picture_, SDL_GPU_LOADOP_CLEAR);
    auto image = submit_and_download(cmd, ui_picture_, width, height);
    if (image && (format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM ||
                  format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB)) {
        auto& rgba = image->rgba;
        for (std::size_t i = 0; i + 3 < rgba.size(); i += 4) {
            std::swap(rgba[i], rgba[i + 2]);
        }
    }
    return image;
}

Result<void> SdlGpuRenderer::record_offscreen(SDL_GPUCommandBuffer* cmd, const Target& target,
                                              const render::FrameParams& frame, const render::DrawList& list,
                                              std::uint32_t width, std::uint32_t height,
                                              const render::ShadowFrame* shadows) {
    if (auto r = record_scene(cmd, target, frame, list, shadows); !r) {
        return r;
    }
    return record_tonemap(cmd, target, target.ldr, kImageFormat, width, height, frame);
}

Result<void> SdlGpuRenderer::draw_and_wait(const render::FrameParams& frame, const render::DrawList& list,
                                           std::uint32_t width, std::uint32_t height,
                                           const render::ShadowFrame* shadows) {
    if (mods_.refusals_new) {
        (void)rebuild_core_pipelines(); // a pipeline made while drawing refused a mod
    }
    const auto t0 = std::chrono::steady_clock::now();
    stream_textures(frame, list, scaled(height), 32ull << 20);
    if (auto r = flush_uploads(); !r) {
        return r;
    }
    if (auto r = ensure_target(image_target_, width, height, true); !r) {
        return r;
    }
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device_);
    if (!cmd) {
        return make_error(sdl_error("SDL_AcquireGPUCommandBuffer"));
    }
    if (auto r = record_offscreen(cmd, image_target_, frame, list, width, height, shadows); !r) {
        SDL_SubmitGPUCommandBuffer(cmd);
        return r;
    }
    stats_.record_ms = ms_since(t0);
    const auto t1 = std::chrono::steady_clock::now();
    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    if (!fence) {
        return make_error(sdl_error("SDL_SubmitGPUCommandBufferAndAcquireFence"));
    }
    if (pipelined_) {
        std::swap(fence, previous_fence_);
    }
    if (fence) {
        SDL_WaitForGPUFences(device_, true, &fence, 1);
        SDL_ReleaseGPUFence(device_, fence);
    }
    stats_.acquire_ms = ms_since(t1); // waiting for the GPU to finish the frame
    return {};
}

Result<model::Image> SdlGpuRenderer::draw_to_image(const render::FrameParams& frame,
                                                   const render::DrawList& list, std::uint32_t width,
                                                   std::uint32_t height, const render::ShadowFrame* shadows) {
    if (mods_.refusals_new) {
        (void)rebuild_core_pipelines(); // a pipeline made while drawing refused a mod
    }
    stream_textures(frame, list, scaled(height), ~0ull); // a picture is saved: everything it needs at once
    if (auto r = flush_uploads(); !r) {
        return r.error();
    }
    if (auto r = ensure_target(image_target_, width, height, true); !r) {
        return r.error();
    }
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device_);
    if (!cmd) {
        return make_error(sdl_error("SDL_AcquireGPUCommandBuffer"));
    }
    if (auto r = record_offscreen(cmd, image_target_, frame, list, width, height, shadows); !r) {
        SDL_SubmitGPUCommandBuffer(cmd);
        return r.error();
    }
    return submit_and_download(cmd, image_target_.ldr, width, height);
}

Result<model::Image> SdlGpuRenderer::submit_and_download(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* texture,
                                                         std::uint32_t width, std::uint32_t height) {
    const std::uint32_t bytes = width * height * 4;
    if (bytes > download_capacity_) { // the fence below is waited for: nothing still writes it
        if (download_) {
            SDL_ReleaseGPUTransferBuffer(device_, download_);
        }
        SDL_GPUTransferBufferCreateInfo ti{};
        ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
        ti.size = bytes;
        download_ = SDL_CreateGPUTransferBuffer(device_, &ti);
        download_capacity_ = download_ ? bytes : 0;
    }
    if (!download_) {
        SDL_SubmitGPUCommandBuffer(cmd);
        return make_error(sdl_error("SDL_CreateGPUTransferBuffer"));
    }
    SDL_GPUTransferBuffer* tb = download_;
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureRegion src{};
    src.texture = texture;
    src.w = width;
    src.h = height;
    src.d = 1;
    SDL_GPUTextureTransferInfo dst{};
    dst.transfer_buffer = tb;
    SDL_DownloadFromGPUTexture(copy, &src, &dst);
    SDL_EndGPUCopyPass(copy);
    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    if (!fence) {
        return make_error(sdl_error("SDL_SubmitGPUCommandBufferAndAcquireFence"));
    }
    SDL_WaitForGPUFences(device_, true, &fence, 1);
    SDL_ReleaseGPUFence(device_, fence);
    model::Image img;
    img.width = width;
    img.height = height;
    img.rgba.resize(bytes);
    if (const void* p = SDL_MapGPUTransferBuffer(device_, tb, false)) {
        std::memcpy(img.rgba.data(), p, bytes);
        SDL_UnmapGPUTransferBuffer(device_, tb);
    }
    return img;
}

} // namespace

Result<std::string> preferences_folder(std::string_view program) {
    const std::string name(program);
    char* path = SDL_GetPrefPath("OpenEmery", name.c_str());
    if (!path) {
        return make_error(sdl_error("SDL_GetPrefPath"));
    }
    std::string out = path;
    SDL_free(path);
    return out;
}

Result<std::unique_ptr<Renderer>> Renderer::create(const RendererConfig& config) {
    auto r = std::make_unique<SdlGpuRenderer>();
    if (auto ok = r->init(config); !ok) {
        return ok.error();
    }
    return std::unique_ptr<Renderer>(std::move(r));
}

} // namespace oe::drivers
