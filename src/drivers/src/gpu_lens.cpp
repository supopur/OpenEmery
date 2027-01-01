#include "gpu_lens.hpp"

#include "gpu_common.hpp"

#include <algorithm>
#include <string>

namespace oe::drivers {
namespace {

constexpr SDL_GPUTextureFormat kLinearFormat = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
constexpr SDL_GPUTextureFormat kTileFormat = SDL_GPU_TEXTUREFORMAT_R16_FLOAT;
constexpr SDL_GPUTextureFormat kOutputFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM; // as SMAA's picture
constexpr std::uint32_t kIdleFrames = 120;
constexpr float kMaxBlurShare = 0.03f; // render/src/shot.cpp: max_blur of a picture's height

// lens_common.glsl's block (std140).
struct LensUniforms {
    float coc[4];
    float proj[4];
    float size[4];
    float aperture[4];
    float tilt[4];
    float extra[4];
    float optics[4];
    float reproject[4][4]; // column by column
};
static_assert(sizeof(LensUniforms) == 176);

bool depth_blur(const render::LensFrame& lens) {
    return lens.max_blur > 0 && (lens.blur_scale > 0 || lens.tilt_shift > 0);
}

LensUniforms uniforms(const LensView& view, const render::LensFrame& lens, bool coronas) {
    // The frame's radii are for the height given to lens_frame; the picture may be drawn smaller.
    const float scale = lens.max_blur > 0
                            ? static_cast<float>(view.height) * kMaxBlurShare / lens.max_blur
                            : 1.0f;
    const float most = lens.max_blur * scale;
    const float side = std::max(8.0f, static_cast<float>(static_cast<int>(most * 0.5f) + 1));
    LensUniforms u{{lens.blur_scale * scale, lens.focus > 0 ? 1.0f / lens.focus : 0.0f, most, view.exposure},
                   {1.0f / view.p00, 1.0f / view.p11, view.near_plane, 0},
                   {static_cast<float>(view.width), static_cast<float>(view.height),
                    static_cast<float>((view.width + 1) / 2), static_cast<float>((view.height + 1) / 2)},
                   {lens.blades, lens.blade_turn, std::max(lens.squeeze, 0.1f), lens.cat_eye},
                   {lens.tilt_shift, lens.tilt_centre, lens.tilt_width, coronas ? 1.0f : 0.0f},
                   {lens.motion, lens.flare, side, lens.peaking ? 1.0f : 0.0f},
                   {lens.aberration, lens.distortion, depth_blur(lens) ? 1.0f : 0.0f, 0},
                   {}};
    for (std::size_t i = 0; i < 4; ++i) {
        for (std::size_t j = 0; j < 4; ++j) {
            u.reproject[i][j] = lens.reproject.m[j][i];
        }
    }
    return u;
}

SDL_GPUGraphicsPipeline* make_pipeline(SDL_GPUDevice* device, const shaders::ShaderCode& fragment,
                                       SDL_GPUTextureFormat format, std::uint32_t targets = 1) {
    SDL_GPUShader* vs = make_shader(device, shaders::kFullscreenVert, SDL_GPU_SHADERSTAGE_VERTEX);
    SDL_GPUShader* fs = make_shader(device, fragment, SDL_GPU_SHADERSTAGE_FRAGMENT);
    SDL_GPUGraphicsPipeline* pipeline = nullptr;
    if (vs && fs) {
        SDL_GPUColorTargetDescription color[2]{};
        color[0].format = format;
        color[1].format = format;
        SDL_GPUGraphicsPipelineCreateInfo pi{};
        pi.vertex_shader = vs;
        pi.fragment_shader = fs;
        pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        pi.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
        pi.target_info.color_target_descriptions = color;
        pi.target_info.num_color_targets = targets;
        pipeline = create_graphics_pipeline(device, &pi);
    }
    for (auto* shader : {vs, fs}) {
        if (shader) {
            SDL_ReleaseGPUShader(device, shader);
        }
    }
    return pipeline;
}

// A full-screen triangle into one or two targets; the pass is returned open.
SDL_GPURenderPass* begin_draw(SDL_GPUCommandBuffer* cmd, SDL_GPUGraphicsPipeline* pipeline,
                              SDL_GPUTexture* first, SDL_GPUTexture* second, std::uint32_t width,
                              std::uint32_t height, const SDL_GPUTextureSamplerBinding* sources,
                              std::uint32_t count, const LensUniforms& u) {
    SDL_GPUColorTargetInfo color[2]{};
    color[0].texture = first;
    color[1].texture = second;
    for (auto& c : color) {
        c.load_op = SDL_GPU_LOADOP_DONT_CARE;
        c.store_op = SDL_GPU_STOREOP_STORE;
    }
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, color, second ? 2u : 1u, nullptr);
    if (!pass) {
        return nullptr;
    }
    const SDL_GPUViewport vp{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
    SDL_SetGPUViewport(pass, &vp);
    SDL_BindGPUGraphicsPipeline(pass, pipeline);
    SDL_BindGPUFragmentSamplers(pass, 0, sources, count);
    SDL_PushGPUFragmentUniformData(cmd, 0, &u, sizeof(u));
    SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    return pass;
}

bool draw(SDL_GPUCommandBuffer* cmd, SDL_GPUGraphicsPipeline* pipeline, SDL_GPUTexture* first,
          SDL_GPUTexture* second, std::uint32_t width, std::uint32_t height,
          const SDL_GPUTextureSamplerBinding* sources, std::uint32_t count, const LensUniforms& u) {
    SDL_GPURenderPass* pass = begin_draw(cmd, pipeline, first, second, width, height, sources, count, u);
    if (!pass) {
        return false;
    }
    SDL_EndGPURenderPass(pass);
    return true;
}

} // namespace

Result<void> GpuLens::create(SDL_GPUDevice* device, SDL_GPUSampler* linear, SDL_GPUSampler* nearest,
                             SDL_GPUTextureFormat scene_format) {
    device_ = device;
    linear_ = linear;
    nearest_ = nearest;
    scene_format_ = scene_format;
    half_ = make_pipeline(device_, shaders::kLensHalfFrag, kLinearFormat);
    tile_ = make_pipeline(device_, shaders::kLensTileFrag, kTileFormat);
    gather_ = make_pipeline(device_, shaders::kLensGatherFrag, kLinearFormat, 2);
    fill_ = make_pipeline(device_, shaders::kLensFillFrag, kLinearFormat, 2);
    bright_ = make_pipeline(device_, shaders::kLensBrightFrag, kLinearFormat);
    flare_ = make_pipeline(device_, shaders::kLensFlareFrag, kLinearFormat);
    composite_ = make_pipeline(device_, shaders::kLensCompositeFrag, kLinearFormat);
    motion_ = make_pipeline(device_, shaders::kLensMotionFrag, kLinearFormat);
    if (!half_ || !tile_ || !gather_ || !fill_ || !bright_ || !flare_ || !composite_ || !motion_) {
        const std::string err = std::string("creating the lens pipelines: ") + SDL_GetError();
        release();
        return make_error(err);
    }
    return {};
}

void GpuLens::release() {
    if (!device_) {
        return;
    }
    release_textures();
    for (auto** pipeline : {&half_, &tile_, &gather_, &fill_, &bright_, &flare_, &composite_, &motion_}) {
        if (*pipeline) {
            SDL_ReleaseGPUGraphicsPipeline(device_, *pipeline);
            *pipeline = nullptr;
        }
    }
    for (auto& [format, pipeline] : outputs_) {
        SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
    }
    outputs_.clear();
    device_ = nullptr;
}

void GpuLens::release_textures() {
    for (Slot& slot : textures_) {
        if (slot.texture) {
            SDL_ReleaseGPUTexture(device_, slot.texture);
        }
        slot = {};
    }
}

void GpuLens::tick(bool used) {
    if (used) {
        idle_ = 0;
    } else if (idle_ < kIdleFrames && ++idle_ == kIdleFrames && device_) {
        release_textures();
    }
}

SDL_GPUTexture* GpuLens::ensure(Texture which, std::uint32_t width, std::uint32_t height,
                                SDL_GPUTextureFormat format) {
    Slot& slot = textures_[static_cast<std::size_t>(which)];
    if (slot.texture && slot.width == width && slot.height == height) {
        return slot.texture;
    }
    if (slot.texture) {
        SDL_ReleaseGPUTexture(device_, slot.texture);
        slot = {};
    }
    SDL_GPUTextureCreateInfo ci{};
    ci.type = SDL_GPU_TEXTURETYPE_2D;
    ci.format = format;
    ci.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ci.width = width;
    ci.height = height;
    ci.layer_count_or_depth = 1;
    ci.num_levels = 1;
    slot.texture = SDL_CreateGPUTexture(device_, &ci);
    if (slot.texture) {
        slot.width = width;
        slot.height = height;
    }
    return slot.texture;
}

bool GpuLens::works_on_scene(const render::LensFrame& lens) {
    return lens.enabled && (depth_blur(lens) || lens.motion > 0 || lens.flare > 0);
}

SDL_GPURenderPass* GpuLens::begin_coronas(SDL_GPUCommandBuffer* cmd, std::uint32_t width,
                                          std::uint32_t height) {
    if (!composite_) {
        return nullptr;
    }
    SDL_GPUTexture* texture = ensure(kCoronas, width, height, scene_format_);
    if (!texture) {
        return nullptr;
    }
    SDL_GPUColorTargetInfo color{};
    color.texture = texture;
    color.load_op = SDL_GPU_LOADOP_CLEAR;
    color.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color, 1, nullptr);
    if (pass) {
        const SDL_GPUViewport vp{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
        SDL_SetGPUViewport(pass, &vp);
    }
    return pass;
}

SDL_GPUTexture* GpuLens::run(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* picture, SDL_GPUTexture* distance,
                             const LensView& view, const render::LensFrame& lens, bool coronas) {
    if (!composite_ || !works_on_scene(lens) || view.width == 0 || view.height == 0) {
        return nullptr;
    }
    const LensUniforms u = uniforms(view, lens, coronas);
    const std::uint32_t w = view.width, h = view.height;
    const std::uint32_t hw = (w + 1) / 2, hh = (h + 1) / 2;
    const std::uint32_t qw = (w + 3) / 4, qh = (h + 3) / 4;
    SDL_GPUTexture* lamps = coronas ? textures_[kCoronas].texture : nullptr;
    const SDL_GPUTextureSamplerBinding corona_map{lamps ? lamps : picture, linear_};
    // Stand-ins for what a feature that is off would have made; the shader does not read them.
    SDL_GPUTexture* near_layer = picture;
    SDL_GPUTexture* far_layer = picture;
    SDL_GPUTexture* flare = picture;

    if (depth_blur(lens)) {
        const auto side = static_cast<std::uint32_t>(u.extra[2]);
        const std::uint32_t tw = (hw + side - 1) / side, th = (hh + side - 1) / side;
        SDL_GPUTexture* half = ensure(kHalf, hw, hh, kLinearFormat);
        SDL_GPUTexture* tiles = ensure(kTile, tw, th, kTileFormat);
        SDL_GPUTexture* near_gathered = ensure(kNear, hw, hh, kLinearFormat);
        SDL_GPUTexture* far_gathered = ensure(kFar, hw, hh, kLinearFormat);
        near_layer = ensure(kNearFilled, hw, hh, kLinearFormat);
        far_layer = ensure(kFarFilled, hw, hh, kLinearFormat);
        if (!half || !tiles || !near_gathered || !far_gathered || !near_layer || !far_layer) {
            return nullptr;
        }
        const SDL_GPUTextureSamplerBinding to_half[3] = {{picture, nearest_}, {distance, nearest_}, corona_map};
        const SDL_GPUTextureSamplerBinding to_tiles{half, nearest_};
        const SDL_GPUTextureSamplerBinding to_gather[2] = {{half, linear_}, {tiles, nearest_}};
        const SDL_GPUTextureSamplerBinding to_fill[4] = {
            {half, linear_}, {tiles, nearest_}, {near_gathered, linear_}, {far_gathered, linear_}};
        if (!draw(cmd, half_, half, nullptr, hw, hh, to_half, 3, u) ||
            !draw(cmd, tile_, tiles, nullptr, tw, th, &to_tiles, 1, u) ||
            !draw(cmd, gather_, near_gathered, far_gathered, hw, hh, to_gather, 2, u) ||
            !draw(cmd, fill_, near_layer, far_layer, hw, hh, to_fill, 4, u)) {
            return nullptr;
        }
    }
    if (lens.flare > 0) {
        SDL_GPUTexture* bright = ensure(kBright, qw, qh, kLinearFormat);
        flare = ensure(kFlare, qw, qh, kLinearFormat);
        if (!bright || !flare) {
            return nullptr;
        }
        const SDL_GPUTextureSamplerBinding to_bright[2] = {{picture, linear_}, corona_map};
        const SDL_GPUTextureSamplerBinding to_flare{bright, linear_};
        if (!draw(cmd, bright_, bright, nullptr, qw, qh, to_bright, 2, u) ||
            !draw(cmd, flare_, flare, nullptr, qw, qh, &to_flare, 1, u)) {
            return nullptr;
        }
    }
    SDL_GPUTexture* result = ensure(kComposite, w, h, kLinearFormat);
    if (!result) {
        return nullptr;
    }
    const SDL_GPUTextureSamplerBinding to_composite[6] = {{picture, nearest_},    {distance, nearest_},
                                                          corona_map,             {near_layer, linear_},
                                                          {far_layer, linear_},   {flare, linear_}};
    if (!draw(cmd, composite_, result, nullptr, w, h, to_composite, 6, u)) {
        return nullptr;
    }
    if (lens.motion > 0) {
        SDL_GPUTexture* moved = ensure(kMotion, w, h, kLinearFormat);
        const SDL_GPUTextureSamplerBinding to_motion[2] = {{result, linear_}, {distance, nearest_}};
        if (moved && draw(cmd, motion_, moved, nullptr, w, h, to_motion, 2, u)) {
            result = moved;
        }
    }
    return result;
}

SDL_GPUGraphicsPipeline* GpuLens::output_pipeline(SDL_GPUTextureFormat format) {
    for (auto& [f, p] : outputs_) {
        if (f == format) {
            return p;
        }
    }
    SDL_GPUGraphicsPipeline* pipeline = make_pipeline(device_, shaders::kLensOpticsFrag, format);
    if (pipeline) {
        outputs_.emplace_back(format, pipeline);
    }
    return pipeline;
}

SDL_GPUTexture* GpuLens::output_color(std::uint32_t width, std::uint32_t height,
                                      SDL_GPUTextureFormat output_format) {
    if (!composite_ || !output_pipeline(output_format)) {
        return nullptr;
    }
    return ensure(kOutput, width, height, kOutputFormat);
}

SDL_GPURenderPass* GpuLens::finish_output(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* output,
                                          SDL_GPUTextureFormat format, SDL_GPUTexture* distance,
                                          const LensView& view, const render::LensFrame& lens) {
    SDL_GPUGraphicsPipeline* pipeline = output_pipeline(format);
    SDL_GPUTexture* source = textures_[kOutput].texture;
    if (!pipeline || !source) {
        return nullptr;
    }
    const SDL_GPUTextureSamplerBinding maps[2] = {{source, linear_}, {distance, nearest_}};
    return begin_draw(cmd, pipeline, output, nullptr, view.width, view.height, maps, 2,
                      uniforms(view, lens, false));
}

} // namespace oe::drivers
