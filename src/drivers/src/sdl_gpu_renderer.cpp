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
// shaders.generated.hpp and shaders.generated.cpp.

#include "sdl_gpu_renderer.hpp"

#include "oe/crash/crash.hpp"

#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlgpu3.h"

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

namespace sdl_gpu {

SdlGpuRenderer::~SdlGpuRenderer() {
    if (cursor_id_) SDL_SetCursor(SDL_GetDefaultCursor());
    for (auto* cursor : cursors_) SDL_DestroyCursor(cursor);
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
        gpu_lens_.release();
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
        for (auto* t : dead_ui_images_) {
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
        for (auto* s : {detail_sampler_, detail_tile_sampler_, sampler_, tile_sampler_, frame_sampler_, shadow_wrap_, shadow_clamp_, clamp_linear_, ui_sampler_, weather_wrap_}) {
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
    std::string gpu = SDL_GetGPUDeviceDriver(device_);
#ifdef SDL_PROP_GPU_DEVICE_NAME_STRING
    const auto about = SDL_GetGPUDeviceProperties(device_);
    for (const char* key : {SDL_PROP_GPU_DEVICE_NAME_STRING, SDL_PROP_GPU_DEVICE_DRIVER_NAME_STRING,
                            SDL_PROP_GPU_DEVICE_DRIVER_VERSION_STRING, SDL_PROP_GPU_DEVICE_DRIVER_INFO_STRING}) {
        if (const char* value = SDL_GetStringProperty(about, key, nullptr); value && *value) {
            gpu += std::string(", ") + value;
        }
    }
#endif
    crash::context("Graphics", gpu);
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
    // With a stencil if there is one; without it a ground material is drawn over the ground it hides.
    for (const auto format : {SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT, SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT,
                              SDL_GPU_TEXTUREFORMAT_D32_FLOAT, SDL_GPU_TEXTUREFORMAT_D24_UNORM}) {
        depth_format_ = format;
        stencil_ = format == SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT ||
                   format == SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT;
        if (SDL_GPUTextureSupportsFormat(device_, format, SDL_GPU_TEXTURETYPE_2D,
                                         SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET)) {
            break;
        }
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
    li.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR; // pictures of the interface drawn smaller than they are
    li.max_lod = 1000;
    ui_sampler_ = SDL_CreateGPUSampler(device_, &li);
    SDL_GPUSamplerCreateInfo wi = li;
    wi.address_mode_u = wi.address_mode_v = wi.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
    weather_wrap_ = SDL_CreateGPUSampler(device_, &wi);
    if (!sampler_ || !tile_sampler_ || !frame_sampler_ || !shadow_wrap_ || !shadow_clamp_ || !clamp_linear_ || !ui_sampler_ || !weather_wrap_) {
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
    // And photo mode's lens.
    if (auto r = gpu_lens_.create(device_, clamp_linear_, frame_sampler_, hdr_format_); !r) {
        SDL_Log("The lens is off: %s", r.error().message.c_str());
        gpu_lens_.release();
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
        const auto view = b.texture - view_texture(0);
        if (view < kViews && view_targets_[view].ldr) {
            tex = view_targets_[view].ldr;
        }
        const SDL_GPUTextureSamplerBinding tsb{tex, b.repeat ? sampler_ : ui_sampler_};
        SDL_BindGPUFragmentSamplers(pass, 0, &tsb, 1);
        SDL_DrawGPUIndexedPrimitives(pass, b.index_count, 1, b.first_index, 0, 0);
        ++stats_.ui_draws;
    }
    stats_.ui_vertices = static_cast<std::uint32_t>(ui.vertices.size());
}

Result<void> SdlGpuRenderer::record_tonemap(SDL_GPUCommandBuffer* cmd, const Target& target,
                                            SDL_GPUTexture* output, SDL_GPUTextureFormat format,
                                            std::uint32_t width, std::uint32_t height,
                                            const render::FrameParams& frame) {
    // At a render scale below 1 all of this makes a small picture; the last pass enlarges it.
    SDL_GPUTexture* const final_output = output;
    const SDL_GPUTextureFormat final_format = format;
    const std::uint32_t final_width = width, final_height = height;
    if (target.width != width || target.height != height || frame.part.width > 0) {
        if (SDL_GPUTexture* reduced = gpu_upscale_.color(target.width, target.height)) {
            output = reduced;
            format = GpuUpscale::color_format();
            width = target.width;
            height = target.height;
        }
    }
    const bool enlarge = output != final_output; // else: stretched by the tone mapper's sampler
    // The lens's distortion, fringes and peaking work on the finished picture: it goes into a texture
    // of the lens first.
    SDL_GPUTexture* optics = frame.lens && GpuLens::works_on_output(*frame.lens)
                                 ? gpu_lens_.output_color(width, height, format)
                                 : nullptr;
    SDL_GPUTexture* const smoothed = optics ? optics : output;
    const SDL_GPUTextureFormat smoothed_format = optics ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM : format;
    // With SMAA the tone-mapped picture goes into its own texture; SMAA writes the output, and the
    // interface is drawn over that, unsmoothed.
    SDL_GPUTexture* picture =
        frame.smaa.enabled ? gpu_smaa_.color(width, height, smoothed_format) : nullptr;
    const SDL_GPUTextureFormat scene_format = picture ? GpuSmaa::color_format() : smoothed_format;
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
    color.texture = picture ? picture : smoothed;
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
        {lens_picture_ ? lens_picture_ : target.hdr, clamp_linear_},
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
        float detail[4];
    } params{{frame.exposure,
              (haze_this_frame_ ? 1.0f : 0.0f) + (frame.daylight_on ? 2.0f : 0.0f) +
                  (frame.look.enabled ? 4.0f : 0.0f),
                             1.0f / static_cast<float>(target.width),
                             1.0f / static_cast<float>(target.height),
                             bloom_strength_,
                             fog_this_frame_ ? 1.0f : 0.0f,
                             frame.photographic && frame.ray_debug == 0 ? (lens_picture_ ? 2.0f : 1.0f) : 0.0f,
                             0.5f * static_cast<float>(target.height) * frame.projection.m[1][1]},
             frame.look.block,
             {std::clamp(frame.detail_scale, 0.25f, 8.0f), 0, 0, 0}};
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
    Result<void> coronas;
    if (!lens_coronas_) {
        coronas = gpu_lights_.record_coronas(cmd, pass, target.dist, scene_format);
    }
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
        pass = gpu_smaa_.finish(cmd, smoothed, smoothed_format, width, height, frame.smaa);
        if (!pass) {
            return make_error(sdl_error("SMAA"));
        }
    }
    if (optics) {
        SDL_EndGPURenderPass(pass);
        LensView view = lens_view(target, frame);
        view.width = width;
        view.height = height;
        pass = gpu_lens_.finish_output(cmd, output, format, target.dist, view, *frame.lens);
        if (!pass) {
            return make_error(sdl_error("the lens's last pass"));
        }
    }
    if (enlarge) {
        SDL_EndGPURenderPass(pass);
        pass = gpu_upscale_.finish(cmd, final_output, final_format, final_width, final_height,
                                   frame.part);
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

LensView SdlGpuRenderer::lens_view(const Target& target, const render::FrameParams& frame) {
    return {target.width,
            target.height,
            frame.projection.m[0][0],
            frame.projection.m[1][1],
            frame.projection.m[2][3],
            frame.exposure};
}

Result<void> SdlGpuRenderer::record_lens(SDL_GPUCommandBuffer* cmd, const Target& target,
                                         const render::FrameParams& frame) {
    lens_picture_ = nullptr;
    lens_coronas_ = false;
    const bool enabled = frame.lens && frame.lens->enabled;
    gpu_lens_.tick(enabled);
    if (!enabled || !GpuLens::works_on_scene(*frame.lens)) {
        return {};
    }
    // Coronas are blurred with the scene: drawn here, and neither into the bloom nor at tone mapping.
    bool coronas = false;
    if (GpuLens::wants_coronas(*frame.lens)) {
        if (SDL_GPURenderPass* pass = gpu_lens_.begin_coronas(cmd, target.width, target.height)) {
            Result<void> drawn = gpu_lights_.record_coronas(cmd, pass, target.dist, hdr_format_, true);
            SDL_EndGPURenderPass(pass);
            if (!drawn) {
                return drawn;
            }
            coronas = true;
        }
    }
    lens_picture_ = gpu_lens_.run(cmd, target.hdr, target.dist, lens_view(target, frame), *frame.lens, coronas);
    lens_coronas_ = coronas && lens_picture_;
    return {};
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
        stream_textures(frame, list, scaled(frame.part.width > 0 ? frame.part.height : dh), 32ull << 20);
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
    if (frame.part.width > 0) {
        w = frame.part.width;
        h = frame.part.height;
    }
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
    auto result = submit_and_download(cmd, image_target_.ldr, width, height);
    // Do not keep huge photo targets (4K/8K) and their transfer buffers allocated after a one-shot capture.
    if (std::uint64_t{width} * height > std::uint64_t{2048} * 2048) {
        release_target(image_target_);
        if (download_) {
            SDL_ReleaseGPUTransferBuffer(device_, download_);
            download_ = nullptr;
            download_capacity_ = 0;
        }
    }
    return result;
}

Result<model::Image> SdlGpuRenderer::submit_and_download(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* texture,
                                                         std::uint32_t width, std::uint32_t height) {
    const std::uint64_t total = std::uint64_t{width} * height * 4;
    if (width == 0 || height == 0 || total > UINT32_MAX) {
        SDL_SubmitGPUCommandBuffer(cmd);
        return make_error("picture size is invalid");
    }
    const auto bytes = static_cast<std::uint32_t>(total);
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
    try {
        img.rgba.resize(bytes);
    } catch (const std::bad_alloc&) {
        return make_error("not enough memory for the picture");
    }
    if (const void* p = SDL_MapGPUTransferBuffer(device_, tb, false)) {
        std::memcpy(img.rgba.data(), p, bytes);
        SDL_UnmapGPUTransferBuffer(device_, tb);
    }
    return img;
}

} // namespace sdl_gpu

Result<std::string> preferences_folder(std::string_view program) {
    const std::string name(program);
    // Isolate test preferences without redirecting the OS profile or graphics driver caches.
    if (const char* root = SDL_getenv("OE_PREFS_DIR"); root && *root) {
        std::string dir(root);
        if (dir.back() != '/' && dir.back() != '\\') dir += '/';
        dir += name;
        if (!SDL_CreateDirectory(dir.c_str())) return make_error(sdl_gpu::sdl_error("SDL_CreateDirectory"));
        return dir + '/';
    }
    char* path = SDL_GetPrefPath("OpenEmery", name.c_str());
    if (!path) {
        return make_error(sdl_gpu::sdl_error("SDL_GetPrefPath"));
    }
    std::string out = path;
    SDL_free(path);
    return out;
}

namespace {
Result<std::string> media_folder(SDL_Folder kind, const char* usual, const char* fallback) {
    // Tests keep to their own folder.
    if (const char* root = SDL_getenv("OE_PREFS_DIR"); !root || !*root) {
        std::string dir;
        if (const char* media = SDL_GetUserFolder(kind)) {
            dir = media;
        } else if (const char* home = SDL_GetUserFolder(SDL_FOLDER_HOME)) { // Linux without xdg-user-dirs
            dir = std::string(home) + usual + '/';
        }
        if (!dir.empty()) {
            dir += "OpenEmery";
            if (SDL_CreateDirectory(dir.c_str())) return dir + '/';
        }
    }
    return preferences_folder(fallback);
}
} // namespace

Result<std::string> videos_folder() {
    return media_folder(SDL_FOLDER_VIDEOS, "Videos", "videos");
}

Result<std::string> pictures_folder() {
    return media_folder(SDL_FOLDER_PICTURES, "Pictures", "photos");
}

Result<std::unique_ptr<Renderer>> Renderer::create(const RendererConfig& config) {
    auto r = std::make_unique<sdl_gpu::SdlGpuRenderer>();
    if (auto ok = r->init(config); !ok) {
        return ok.error();
    }
    return std::unique_ptr<Renderer>(std::move(r));
}

} // namespace oe::drivers
