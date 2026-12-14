// Renderer backed by SDL3 and SDL_GPU. See oe/drivers/renderer.hpp.
//
// Frames are drawn into an offscreen target (multisampled if possible, resolved
// into an RGBA8 texture). Windows get that texture blitted to their swapchain;
// screenshots download it. Shaders: src/drivers/shaders, compiled by
// tools/compile_shaders.py into shaders.generated.hpp.

#include "oe/drivers/renderer.hpp"

#include "shaders.generated.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <bit>
#include <cstring>
#include <vector>

namespace oe::drivers {
namespace {

// Fragment shader uniforms, laid out as the Shading block of mesh.frag.
struct ShadingUniforms {
    float material_color[4];
    float sun_direction[4];
    float sun_color[4];
    float ambient[4];
    float eye[4];
    float fog[4];
};
static_assert(sizeof(ShadingUniforms) == 96);

std::string sdl_error(const char* what) {
    return std::string(what) + ": " + SDL_GetError();
}

struct Target {
    SDL_GPUTexture* color_ms = nullptr; // multisampled color, or null without MSAA
    SDL_GPUTexture* color = nullptr;    // resolved (or only) color, RGBA8
    SDL_GPUTexture* depth = nullptr;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

struct GpuMesh {
    SDL_GPUBuffer* vertices = nullptr;
    SDL_GPUBuffer* indices = nullptr;
    std::uint32_t vertex_count = 0;
    std::vector<render::Submesh> submeshes;
    std::vector<render::Material> materials;
};

class SdlGpuRenderer final : public Renderer {
  public:
    ~SdlGpuRenderer() override;

    Result<void> init(const RendererConfig& config);

    std::string backend() const override { return SDL_GetGPUDeviceDriver(device_); }
    void poll_input(InputFrame& input) override;
    void set_title(const std::string& title) override {
        if (window_) {
            SDL_SetWindowTitle(window_, title.c_str());
        }
    }
    void drawable_size(std::uint32_t& width, std::uint32_t& height) const override;

    Result<std::uint32_t> create_texture(const model::Texture& texture) override;
    Result<std::uint32_t> create_texture(const model::Image& image) override;
    Result<std::uint32_t> create_mesh(const render::RenderMesh& mesh, bool dynamic) override;
    void update_vertices(std::uint32_t mesh, std::span<const render::Vertex> vertices) override;

    Result<void> draw(const render::FrameParams& frame, std::span<const DrawBatch> batches) override;
    Result<model::Image> draw_to_image(const render::FrameParams& frame, std::span<const DrawBatch> batches,
                                       std::uint32_t width, std::uint32_t height) override;

  private:
    Result<void> create_pipeline();
    Result<void> ensure_target(Target& target, std::uint32_t width, std::uint32_t height);
    void release_target(Target& target);
    SDL_GPUCopyPass* upload_pass();
    void upload(SDL_GPUCopyPass* pass, SDL_GPUBuffer* buffer, std::uint32_t offset, const void* data,
                std::uint32_t size, bool cycle);
    Result<void> flush_uploads();
    Result<std::uint32_t> upload_texture(const model::Texture& texture, SDL_GPUTextureFormat format,
                                         std::uint32_t levels, SDL_GPUTextureUsageFlags usage);
    Result<void> record_scene(SDL_GPUCommandBuffer* cmd, const Target& target,
                              const render::FrameParams& frame, std::span<const DrawBatch> batches);

    SDL_Window* window_ = nullptr;
    SDL_GPUDevice* device_ = nullptr;
    SDL_GPUGraphicsPipeline* pipeline_ = nullptr;
    SDL_GPUSampler* sampler_ = nullptr;
    SDL_GPUTextureFormat depth_format_ = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
    SDL_GPUSampleCount samples_ = SDL_GPU_SAMPLECOUNT_1;
    Target window_target_;
    Target image_target_;
    std::vector<SDL_GPUTexture*> textures_; // handle = index; 0 is plain white
    std::vector<GpuMesh> meshes_;
    SDL_GPUBuffer* instances_ = nullptr;
    std::uint32_t instance_capacity_ = 0; // bytes
    SDL_GPUCommandBuffer* upload_cmd_ = nullptr;
    SDL_GPUCopyPass* upload_pass_ = nullptr;
    std::size_t pending_upload_bytes_ = 0;
    std::vector<SDL_GPUTexture*> pending_mipmaps_;
};

SdlGpuRenderer::~SdlGpuRenderer() {
    if (device_) {
        if (upload_cmd_) {
            (void)flush_uploads();
        }
        SDL_WaitForGPUIdle(device_);
        release_target(window_target_);
        release_target(image_target_);
        for (auto* t : textures_) {
            SDL_ReleaseGPUTexture(device_, t);
        }
        for (auto& m : meshes_) {
            SDL_ReleaseGPUBuffer(device_, m.vertices);
            SDL_ReleaseGPUBuffer(device_, m.indices);
        }
        if (instances_) {
            SDL_ReleaseGPUBuffer(device_, instances_);
        }
        if (sampler_) {
            SDL_ReleaseGPUSampler(device_, sampler_);
        }
        if (pipeline_) {
            SDL_ReleaseGPUGraphicsPipeline(device_, pipeline_);
        }
        if (window_) {
            SDL_ReleaseWindowFromGPUDevice(device_, window_);
        }
        SDL_DestroyGPUDevice(device_);
    }
    if (window_) {
        SDL_DestroyWindow(window_);
    }
    SDL_Quit();
}

Result<void> SdlGpuRenderer::init(const RendererConfig& config) {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        return make_error(sdl_error("SDL_Init"));
    }
    const bool debug = SDL_getenv("OE_GPU_DEBUG") != nullptr;
    device_ = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_MSL, debug, nullptr);
    if (!device_) {
        return make_error(sdl_error("SDL_CreateGPUDevice"));
    }
    if (config.window) {
        window_ = SDL_CreateWindow(config.title.c_str(), static_cast<int>(config.width),
                                   static_cast<int>(config.height),
                                   SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
        if (!window_) {
            return make_error(sdl_error("SDL_CreateWindow"));
        }
        if (!SDL_ClaimWindowForGPUDevice(device_, window_)) {
            return make_error(sdl_error("SDL_ClaimWindowForGPUDevice"));
        }
    }
    if (!SDL_GPUTextureSupportsFormat(device_, depth_format_, SDL_GPU_TEXTURETYPE_2D,
                                      SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET)) {
        depth_format_ = SDL_GPU_TEXTUREFORMAT_D24_UNORM;
    }
    const SDL_GPUSampleCount wanted = config.msaa_samples >= 8   ? SDL_GPU_SAMPLECOUNT_8
                                      : config.msaa_samples >= 4 ? SDL_GPU_SAMPLECOUNT_4
                                      : config.msaa_samples >= 2 ? SDL_GPU_SAMPLECOUNT_2
                                                                 : SDL_GPU_SAMPLECOUNT_1;
    for (auto s : {wanted, SDL_GPU_SAMPLECOUNT_4, SDL_GPU_SAMPLECOUNT_2, SDL_GPU_SAMPLECOUNT_1}) {
        if (s <= wanted &&
            SDL_GPUTextureSupportsSampleCount(device_, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, s) &&
            SDL_GPUTextureSupportsSampleCount(device_, depth_format_, s)) {
            samples_ = s;
            break;
        }
    }
    if (auto r = create_pipeline(); !r) {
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
    sampler_ = SDL_CreateGPUSampler(device_, &si);
    if (!sampler_) {
        return make_error(sdl_error("SDL_CreateGPUSampler"));
    }
    model::Image white{1, 1, {255, 255, 255, 255}};
    if (auto t = create_texture(white); !t) {
        return t.error();
    }
    return {};
}

Result<void> SdlGpuRenderer::create_pipeline() {
    const SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(device_);
    const bool msl = (formats & SDL_GPU_SHADERFORMAT_MSL) != 0;
    if (!msl && !(formats & SDL_GPU_SHADERFORMAT_SPIRV)) {
        return make_error("the GPU backend takes neither SPIR-V nor MSL shaders");
    }
    auto make_shader = [&](SDL_GPUShaderStage stage, const std::uint8_t* spirv, std::size_t spirv_size,
                           const char* msl_source, std::uint32_t samplers) {
        SDL_GPUShaderCreateInfo info{};
        if (msl) {
            info.code = reinterpret_cast<const Uint8*>(msl_source);
            info.code_size = std::strlen(msl_source);
            info.entrypoint = "main0";
            info.format = SDL_GPU_SHADERFORMAT_MSL;
        } else {
            info.code = spirv;
            info.code_size = spirv_size;
            info.entrypoint = "main";
            info.format = SDL_GPU_SHADERFORMAT_SPIRV;
        }
        info.stage = stage;
        info.num_samplers = samplers;
        info.num_uniform_buffers = 1;
        return SDL_CreateGPUShader(device_, &info);
    };
    SDL_GPUShader* vs = make_shader(SDL_GPU_SHADERSTAGE_VERTEX, shaders::kMeshVertSpirv,
                                    sizeof(shaders::kMeshVertSpirv), shaders::kMeshVertMsl, 0);
    SDL_GPUShader* fs = make_shader(SDL_GPU_SHADERSTAGE_FRAGMENT, shaders::kMeshFragSpirv,
                                    sizeof(shaders::kMeshFragSpirv), shaders::kMeshFragMsl, 1);
    if (!vs || !fs) {
        return make_error(sdl_error("SDL_CreateGPUShader"));
    }

    SDL_GPUVertexBufferDescription buffers[2]{};
    buffers[0].slot = 0;
    buffers[0].pitch = sizeof(render::Vertex);
    buffers[0].input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
    buffers[1].slot = 1;
    buffers[1].pitch = 12 * sizeof(float);
    buffers[1].input_rate = SDL_GPU_VERTEXINPUTRATE_INSTANCE;
    SDL_GPUVertexAttribute attrs[7]{};
    attrs[0] = {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(render::Vertex, position)};
    attrs[1] = {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(render::Vertex, normal)};
    attrs[2] = {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(render::Vertex, uv)};
    attrs[3] = {3, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, offsetof(render::Vertex, color)};
    for (std::uint32_t i = 0; i < 3; ++i) {
        attrs[4 + i] = {4 + i, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4,
                        i * 4 * static_cast<std::uint32_t>(sizeof(float))};
    }

    SDL_GPUColorTargetDescription color{};
    color.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;

    SDL_GPUGraphicsPipelineCreateInfo pi{};
    pi.vertex_shader = vs;
    pi.fragment_shader = fs;
    pi.vertex_input_state.vertex_buffer_descriptions = buffers;
    pi.vertex_input_state.num_vertex_buffers = 2;
    pi.vertex_input_state.vertex_attributes = attrs;
    pi.vertex_input_state.num_vertex_attributes = 7;
    pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE; // winding is not consistent in the data
    pi.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
    pi.rasterizer_state.enable_depth_clip = true;
    pi.multisample_state.sample_count = samples_;
    pi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_GREATER_OR_EQUAL; // reversed depth
    pi.depth_stencil_state.enable_depth_test = true;
    pi.depth_stencil_state.enable_depth_write = true;
    pi.target_info.color_target_descriptions = &color;
    pi.target_info.num_color_targets = 1;
    pi.target_info.depth_stencil_format = depth_format_;
    pi.target_info.has_depth_stencil_target = true;
    pipeline_ = SDL_CreateGPUGraphicsPipeline(device_, &pi);
    SDL_ReleaseGPUShader(device_, vs);
    SDL_ReleaseGPUShader(device_, fs);
    if (!pipeline_) {
        return make_error(sdl_error("SDL_CreateGPUGraphicsPipeline"));
    }
    return {};
}

void SdlGpuRenderer::release_target(Target& t) {
    for (auto* tex : {t.color_ms, t.color, t.depth}) {
        if (tex) {
            SDL_ReleaseGPUTexture(device_, tex);
        }
    }
    t = {};
}

Result<void> SdlGpuRenderer::ensure_target(Target& t, std::uint32_t width, std::uint32_t height) {
    if (t.color && t.width == width && t.height == height) {
        return {};
    }
    release_target(t);
    SDL_GPUTextureCreateInfo ci{};
    ci.type = SDL_GPU_TEXTURETYPE_2D;
    ci.width = width;
    ci.height = height;
    ci.layer_count_or_depth = 1;
    ci.num_levels = 1;
    ci.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    ci.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ci.sample_count = SDL_GPU_SAMPLECOUNT_1;
    t.color = SDL_CreateGPUTexture(device_, &ci);
    if (samples_ != SDL_GPU_SAMPLECOUNT_1) {
        ci.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
        ci.sample_count = samples_;
        t.color_ms = SDL_CreateGPUTexture(device_, &ci);
    }
    ci.format = depth_format_;
    ci.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
    ci.sample_count = samples_;
    t.depth = SDL_CreateGPUTexture(device_, &ci);
    if (!t.color || !t.depth || (samples_ != SDL_GPU_SAMPLECOUNT_1 && !t.color_ms)) {
        release_target(t);
        return make_error(sdl_error("creating the render target"));
    }
    t.width = width;
    t.height = height;
    return {};
}

void SdlGpuRenderer::poll_input(InputFrame& input) {
    input = {};
    static constexpr SDL_Scancode kScancodes[] = {
        SDL_SCANCODE_W,      SDL_SCANCODE_A,        SDL_SCANCODE_S,     SDL_SCANCODE_D,
        SDL_SCANCODE_Q,      SDL_SCANCODE_E,        SDL_SCANCODE_R,     SDL_SCANCODE_F,
        SDL_SCANCODE_UP,     SDL_SCANCODE_DOWN,     SDL_SCANCODE_LEFT,  SDL_SCANCODE_RIGHT,
        SDL_SCANCODE_PAGEUP, SDL_SCANCODE_PAGEDOWN, SDL_SCANCODE_SPACE, SDL_SCANCODE_LSHIFT,
        SDL_SCANCODE_ESCAPE, SDL_SCANCODE_N,        SDL_SCANCODE_P};
    static_assert(std::size(kScancodes) == static_cast<std::size_t>(Key::Count));
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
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
            input.wheel += e.wheel.y;
            break;
        case SDL_EVENT_KEY_DOWN:
            if (!e.key.repeat) {
                for (std::size_t k = 0; k < std::size(kScancodes); ++k) {
                    if (e.key.scancode == kScancodes[k]) {
                        input.pressed[k] = true;
                    }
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
    const SDL_MouseButtonFlags buttons = SDL_GetMouseState(nullptr, nullptr);
    input.left_button = (buttons & SDL_BUTTON_LMASK) != 0;
    input.right_button = (buttons & SDL_BUTTON_RMASK) != 0;
    input.middle_button = (buttons & SDL_BUTTON_MMASK) != 0;
}

void SdlGpuRenderer::drawable_size(std::uint32_t& width, std::uint32_t& height) const {
    int w = 0, h = 0;
    if (window_) {
        SDL_GetWindowSizeInPixels(window_, &w, &h);
    }
    width = static_cast<std::uint32_t>(std::max(w, 1));
    height = static_cast<std::uint32_t>(std::max(h, 1));
}

SDL_GPUCopyPass* SdlGpuRenderer::upload_pass() {
    if (!upload_cmd_) {
        upload_cmd_ = SDL_AcquireGPUCommandBuffer(device_);
    }
    if (upload_cmd_ && !upload_pass_) {
        upload_pass_ = SDL_BeginGPUCopyPass(upload_cmd_);
    }
    return upload_pass_;
}

void SdlGpuRenderer::upload(SDL_GPUCopyPass* pass, SDL_GPUBuffer* buffer, std::uint32_t offset,
                            const void* data, std::uint32_t size, bool cycle) {
    SDL_GPUTransferBufferCreateInfo ti{};
    ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    ti.size = size;
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(device_, &ti);
    if (!tb) {
        return;
    }
    if (void* p = SDL_MapGPUTransferBuffer(device_, tb, false)) {
        std::memcpy(p, data, size);
        SDL_UnmapGPUTransferBuffer(device_, tb);
        SDL_GPUTransferBufferLocation src{tb, 0};
        SDL_GPUBufferRegion dst{buffer, offset, size};
        SDL_UploadToGPUBuffer(pass, &src, &dst, cycle);
    }
    SDL_ReleaseGPUTransferBuffer(device_, tb);
    pending_upload_bytes_ += size;
}

Result<void> SdlGpuRenderer::flush_uploads() {
    if (!upload_cmd_) {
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
    if (!ok) {
        return make_error(sdl_error("SDL_SubmitGPUCommandBuffer"));
    }
    return {};
}

Result<std::uint32_t> SdlGpuRenderer::create_texture(const model::Texture& texture) {
    SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    switch (texture.format) {
    case model::PixelFormat::Rgba8:
        format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        break;
    case model::PixelFormat::Bc1:
        format = SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM;
        break;
    case model::PixelFormat::Bc2:
        format = SDL_GPU_TEXTUREFORMAT_BC2_RGBA_UNORM;
        break;
    case model::PixelFormat::Bc3:
        format = SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM;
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

Result<std::uint32_t> SdlGpuRenderer::create_texture(const model::Image& image) {
    if (!image.valid() || image.width == 0 || image.height == 0) {
        return make_error("invalid image");
    }
    // Level 0 from the image; the GPU fills the other levels.
    const model::Texture t{model::PixelFormat::Rgba8, image.width, image.height, image.rgba};
    const auto levels = static_cast<std::uint32_t>(std::bit_width(std::max(image.width, image.height)));
    auto handle = upload_texture(t, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, levels,
                                 SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET);
    if (handle && levels > 1) {
        pending_mipmaps_.push_back(textures_[*handle]);
    }
    return handle;
}

Result<std::uint32_t> SdlGpuRenderer::upload_texture(const model::Texture& texture,
                                                     SDL_GPUTextureFormat format, std::uint32_t levels,
                                                     SDL_GPUTextureUsageFlags usage) {
    if (texture.width == 0 || texture.height == 0 || texture.mip_levels == 0) {
        return make_error("empty texture");
    }
    // Sizes of the levels present in the data.
    std::vector<std::size_t> level_sizes;
    std::size_t total = 0;
    for (std::uint32_t l = 0; l < texture.mip_levels; ++l) {
        const std::size_t n = model::texture_level_size(texture.format, std::max(1u, texture.width >> l),
                                                        std::max(1u, texture.height >> l));
        level_sizes.push_back(n);
        total += n;
    }
    if (total > texture.data.size()) {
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
    SDL_GPUTransferBufferCreateInfo ti{};
    ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    ti.size = static_cast<Uint32>(total);
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(device_, &ti);
    void* p = tb ? SDL_MapGPUTransferBuffer(device_, tb, false) : nullptr;
    if (!p) {
        if (tb) {
            SDL_ReleaseGPUTransferBuffer(device_, tb);
        }
        SDL_ReleaseGPUTexture(device_, tex);
        return make_error(sdl_error("creating a transfer buffer"));
    }
    std::memcpy(p, texture.data.data(), total);
    SDL_UnmapGPUTransferBuffer(device_, tb);
    SDL_GPUCopyPass* pass = upload_pass();
    std::size_t offset = 0;
    for (std::uint32_t l = 0; l < texture.mip_levels; ++l) {
        SDL_GPUTextureTransferInfo src{};
        src.transfer_buffer = tb;
        src.offset = static_cast<Uint32>(offset);
        SDL_GPUTextureRegion dst{};
        dst.texture = tex;
        dst.mip_level = l;
        dst.w = std::max(1u, texture.width >> l);
        dst.h = std::max(1u, texture.height >> l);
        dst.d = 1;
        SDL_UploadToGPUTexture(pass, &src, &dst, false);
        offset += level_sizes[l];
    }
    SDL_ReleaseGPUTransferBuffer(device_, tb);
    pending_upload_bytes_ += total;
    textures_.push_back(tex);
    if (pending_upload_bytes_ > (std::size_t{256} << 20)) {
        if (auto r = flush_uploads(); !r) {
            return r.error();
        }
    }
    return static_cast<std::uint32_t>(textures_.size() - 1);
}

Result<std::uint32_t> SdlGpuRenderer::create_mesh(const render::RenderMesh& mesh, bool dynamic) {
    (void)dynamic;
    GpuMesh g;
    g.vertex_count = static_cast<std::uint32_t>(mesh.vertices.size());
    g.submeshes = mesh.submeshes;
    g.materials = mesh.materials;
    if (!mesh.vertices.empty() && !mesh.indices.empty()) {
        const auto vbytes = static_cast<std::uint32_t>(mesh.vertices.size() * sizeof(render::Vertex));
        const auto ibytes = static_cast<std::uint32_t>(mesh.indices.size() * sizeof(std::uint32_t));
        SDL_GPUBufferCreateInfo bi{};
        bi.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
        bi.size = vbytes;
        g.vertices = SDL_CreateGPUBuffer(device_, &bi);
        bi.usage = SDL_GPU_BUFFERUSAGE_INDEX;
        bi.size = ibytes;
        g.indices = SDL_CreateGPUBuffer(device_, &bi);
        if (!g.vertices || !g.indices) {
            SDL_ReleaseGPUBuffer(device_, g.vertices);
            SDL_ReleaseGPUBuffer(device_, g.indices);
            return make_error(sdl_error("SDL_CreateGPUBuffer"));
        }
        SDL_GPUCopyPass* pass = upload_pass();
        upload(pass, g.vertices, 0, mesh.vertices.data(), vbytes, false);
        upload(pass, g.indices, 0, mesh.indices.data(), ibytes, false);
    } else {
        g.submeshes.clear();
    }
    meshes_.push_back(std::move(g));
    return static_cast<std::uint32_t>(meshes_.size() - 1);
}

void SdlGpuRenderer::update_vertices(std::uint32_t mesh, std::span<const render::Vertex> vertices) {
    if (mesh >= meshes_.size() || !meshes_[mesh].vertices || vertices.size() != meshes_[mesh].vertex_count) {
        return;
    }
    upload(upload_pass(), meshes_[mesh].vertices, 0, vertices.data(),
           static_cast<std::uint32_t>(vertices.size_bytes()), true);
}

Result<void> SdlGpuRenderer::record_scene(SDL_GPUCommandBuffer* cmd, const Target& target,
                                          const render::FrameParams& frame,
                                          std::span<const DrawBatch> batches) {
    // Instance transforms: three rows per instance, all batches in one buffer.
    std::vector<float> rows;
    std::vector<std::uint32_t> first_instance;
    for (const auto& b : batches) {
        first_instance.push_back(static_cast<std::uint32_t>(rows.size() / 12));
        for (const Mat4& m : b.instances) {
            for (int r = 0; r < 3; ++r) {
                rows.insert(rows.end(), m.m[r].begin(), m.m[r].end());
            }
        }
    }
    const auto instance_bytes = static_cast<std::uint32_t>(rows.size() * sizeof(float));
    if (instance_bytes > instance_capacity_) {
        if (instances_) {
            SDL_ReleaseGPUBuffer(device_, instances_);
        }
        instance_capacity_ = std::max<std::uint32_t>(instance_bytes * 2, 4096);
        SDL_GPUBufferCreateInfo bi{};
        bi.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
        bi.size = instance_capacity_;
        instances_ = SDL_CreateGPUBuffer(device_, &bi);
        if (!instances_) {
            instance_capacity_ = 0;
            return make_error(sdl_error("SDL_CreateGPUBuffer"));
        }
    }
    if (instance_bytes > 0) {
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        upload(copy, instances_, 0, rows.data(), instance_bytes, true);
        SDL_EndGPUCopyPass(copy);
    }

    SDL_GPUColorTargetInfo color{};
    color.clear_color = {frame.clear_color.x, frame.clear_color.y, frame.clear_color.z, frame.clear_color.w};
    color.load_op = SDL_GPU_LOADOP_CLEAR;
    if (target.color_ms) {
        color.texture = target.color_ms;
        color.store_op = SDL_GPU_STOREOP_RESOLVE;
        color.resolve_texture = target.color;
    } else {
        color.texture = target.color;
        color.store_op = SDL_GPU_STOREOP_STORE;
    }
    SDL_GPUDepthStencilTargetInfo depth{};
    depth.texture = target.depth;
    depth.clear_depth = 0; // reversed depth: 0 is infinitely far
    depth.load_op = SDL_GPU_LOADOP_CLEAR;
    depth.store_op = SDL_GPU_STOREOP_DONT_CARE;
    depth.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    depth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color, 1, &depth);
    if (!pass) {
        return make_error(sdl_error("SDL_BeginGPURenderPass"));
    }
    SDL_BindGPUGraphicsPipeline(pass, pipeline_);
    SDL_GPUViewport vp{0, 0, static_cast<float>(target.width), static_cast<float>(target.height), 0, 1};
    SDL_SetGPUViewport(pass, &vp);

    // GLSL matrices are column-major: upload the transpose of our row-major matrix.
    Mat4 vp_matrix;
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            float s = 0;
            for (int k = 0; k < 4; ++k) {
                s += frame.projection.m[i][k] * frame.view.m[k][j];
            }
            vp_matrix.m[j][i] = s;
        }
    }
    SDL_PushGPUVertexUniformData(cmd, 0, &vp_matrix, sizeof(vp_matrix));

    ShadingUniforms u{};
    u.sun_direction[0] = frame.sun_direction.x;
    u.sun_direction[1] = frame.sun_direction.y;
    u.sun_direction[2] = frame.sun_direction.z;
    u.sun_color[0] = frame.sun_color.x;
    u.sun_color[1] = frame.sun_color.y;
    u.sun_color[2] = frame.sun_color.z;
    u.sun_color[3] = 1;
    u.ambient[0] = frame.ambient.x;
    u.ambient[1] = frame.ambient.y;
    u.ambient[2] = frame.ambient.z;
    u.eye[0] = frame.eye.x;
    u.eye[1] = frame.eye.y;
    u.eye[2] = frame.eye.z;
    u.eye[3] = frame.fog_start;
    u.fog[0] = frame.clear_color.x;
    u.fog[1] = frame.clear_color.y;
    u.fog[2] = frame.clear_color.z;
    u.fog[3] = frame.fog_end;

    for (std::size_t bi = 0; bi < batches.size(); ++bi) {
        const DrawBatch& b = batches[bi];
        if (b.mesh >= meshes_.size() || b.instances.empty()) {
            continue;
        }
        const GpuMesh& m = meshes_[b.mesh];
        if (!m.vertices) {
            continue;
        }
        SDL_GPUBufferBinding vbs[2] = {{m.vertices, 0}, {instances_, first_instance[bi] * 48}};
        SDL_BindGPUVertexBuffers(pass, 0, vbs, 2);
        SDL_GPUBufferBinding ib{m.indices, 0};
        SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
        for (const auto& sm : m.submeshes) {
            const render::Material mat =
                sm.material < m.materials.size() ? m.materials[sm.material] : render::Material{};
            SDL_GPUTexture* tex = mat.texture < textures_.size() ? textures_[mat.texture] : textures_[0];
            SDL_GPUTextureSamplerBinding tsb{tex, sampler_};
            SDL_BindGPUFragmentSamplers(pass, 0, &tsb, 1);
            u.material_color[0] = mat.color.x;
            u.material_color[1] = mat.color.y;
            u.material_color[2] = mat.color.z;
            u.material_color[3] = mat.color.w;
            u.sun_direction[3] = mat.alpha == render::AlphaMode::Test ? 0.5f : 0.0f;
            SDL_PushGPUFragmentUniformData(cmd, 0, &u, sizeof(u));
            SDL_DrawGPUIndexedPrimitives(pass, sm.index_count, static_cast<Uint32>(b.instances.size()),
                                         sm.first_index, 0, 0);
        }
    }
    SDL_EndGPURenderPass(pass);
    return {};
}

Result<void> SdlGpuRenderer::draw(const render::FrameParams& frame, std::span<const DrawBatch> batches) {
    if (!window_) {
        return make_error("renderer has no window");
    }
    if (auto r = flush_uploads(); !r) {
        return r;
    }
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device_);
    if (!cmd) {
        return make_error(sdl_error("SDL_AcquireGPUCommandBuffer"));
    }
    SDL_GPUTexture* swapchain = nullptr;
    Uint32 sw = 0, sh = 0;
    if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, window_, &swapchain, &sw, &sh)) {
        SDL_CancelGPUCommandBuffer(cmd);
        return make_error(sdl_error("SDL_WaitAndAcquireGPUSwapchainTexture"));
    }
    if (!swapchain || sw == 0 || sh == 0) { // minimized
        SDL_SubmitGPUCommandBuffer(cmd);
        return {};
    }
    if (auto r = ensure_target(window_target_, sw, sh); !r) {
        SDL_CancelGPUCommandBuffer(cmd);
        return r;
    }
    if (auto r = record_scene(cmd, window_target_, frame, batches); !r) {
        SDL_SubmitGPUCommandBuffer(cmd);
        return r;
    }
    SDL_GPUBlitInfo blit{};
    blit.source.texture = window_target_.color;
    blit.source.w = sw;
    blit.source.h = sh;
    blit.destination.texture = swapchain;
    blit.destination.w = sw;
    blit.destination.h = sh;
    blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
    blit.filter = SDL_GPU_FILTER_NEAREST;
    SDL_BlitGPUTexture(cmd, &blit);
    if (!SDL_SubmitGPUCommandBuffer(cmd)) {
        return make_error(sdl_error("SDL_SubmitGPUCommandBuffer"));
    }
    return {};
}

Result<model::Image> SdlGpuRenderer::draw_to_image(const render::FrameParams& frame,
                                                   std::span<const DrawBatch> batches, std::uint32_t width,
                                                   std::uint32_t height) {
    if (auto r = flush_uploads(); !r) {
        return r.error();
    }
    if (auto r = ensure_target(image_target_, width, height); !r) {
        return r.error();
    }
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device_);
    if (!cmd) {
        return make_error(sdl_error("SDL_AcquireGPUCommandBuffer"));
    }
    if (auto r = record_scene(cmd, image_target_, frame, batches); !r) {
        SDL_SubmitGPUCommandBuffer(cmd);
        return r.error();
    }
    const std::uint32_t bytes = width * height * 4;
    SDL_GPUTransferBufferCreateInfo ti{};
    ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    ti.size = bytes;
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(device_, &ti);
    if (!tb) {
        SDL_SubmitGPUCommandBuffer(cmd);
        return make_error(sdl_error("SDL_CreateGPUTransferBuffer"));
    }
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureRegion src{};
    src.texture = image_target_.color;
    src.w = width;
    src.h = height;
    src.d = 1;
    SDL_GPUTextureTransferInfo dst{};
    dst.transfer_buffer = tb;
    SDL_DownloadFromGPUTexture(copy, &src, &dst);
    SDL_EndGPUCopyPass(copy);
    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    if (!fence) {
        SDL_ReleaseGPUTransferBuffer(device_, tb);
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
    SDL_ReleaseGPUTransferBuffer(device_, tb);
    return img;
}

} // namespace

Result<std::unique_ptr<Renderer>> Renderer::create(const RendererConfig& config) {
    auto r = std::make_unique<SdlGpuRenderer>();
    if (auto ok = r->init(config); !ok) {
        return ok.error();
    }
    return std::unique_ptr<Renderer>(std::move(r));
}

} // namespace oe::drivers
