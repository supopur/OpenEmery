#include "gpu_ssr.hpp"

#include "gpu_common.hpp"

#include "oe/render/ssr.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace oe::drivers {
namespace {

constexpr SDL_GPUTextureFormat kDepthFormat = SDL_GPU_TEXTUREFORMAT_R16_FLOAT;
constexpr SDL_GPUTextureFormat kColorFormat = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
constexpr float kNearPlane = 8.0f; // world units: a ray stops this close to the camera

void set4(float* dst, float x, float y, float z, float w) {
    dst[0] = x;
    dst[1] = y;
    dst[2] = z;
    dst[3] = w;
}

SDL_GPUGraphicsPipeline* make_pipeline(SDL_GPUDevice* device, SDL_GPUShader* vs,
                                       const shaders::ShaderCode& fragment, SDL_GPUTextureFormat format,
                                       bool add) {
    SDL_GPUShader* fs = make_shader(device, fragment, SDL_GPU_SHADERSTAGE_FRAGMENT);
    if (!fs) {
        return nullptr;
    }
    SDL_GPUColorTargetDescription color{};
    color.format = format;
    if (add) {
        // scene * (1 - weight) + reflection * weight, the reflection arriving premultiplied.
        color.blend_state.enable_blend = true;
        color.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        color.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        color.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
        color.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
        color.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        color.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    }
    SDL_GPUGraphicsPipelineCreateInfo pi{};
    pi.vertex_shader = vs;
    pi.fragment_shader = fs;
    pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pi.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
    pi.target_info.color_target_descriptions = &color;
    pi.target_info.num_color_targets = 1;
    SDL_GPUGraphicsPipeline* pipeline = SDL_CreateGPUGraphicsPipeline(device, &pi);
    SDL_ReleaseGPUShader(device, fs);
    return pipeline;
}

SDL_GPUTexture* make_texture(SDL_GPUDevice* device, SDL_GPUTextureFormat format, std::uint32_t width,
                             std::uint32_t height) {
    SDL_GPUTextureCreateInfo ci{};
    ci.type = SDL_GPU_TEXTURETYPE_2D;
    ci.format = format;
    ci.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ci.width = width;
    ci.height = height;
    ci.layer_count_or_depth = 1;
    ci.num_levels = 1;
    return SDL_CreateGPUTexture(device, &ci);
}

// The camera's vectors, as fog_light.frag gets them (right and up scaled to depth 1) and as the
// projections need them (scaled the other way).
void camera(const render::FrameParams& frame, float* eye, float* forward, float* right, float* up,
            float* proj_right, float* proj_up) {
    const float px = frame.projection.m[0][0], py = frame.projection.m[1][1];
    set4(eye, frame.eye.x, frame.eye.y, frame.eye.z, 0);
    set4(forward, -frame.view.m[2][0], -frame.view.m[2][1], -frame.view.m[2][2], kNearPlane);
    set4(right, frame.view.m[0][0] / px, frame.view.m[0][1] / px, frame.view.m[0][2] / px, 0);
    set4(up, frame.view.m[1][0] / py, frame.view.m[1][1] / py, frame.view.m[1][2] / py, 0);
    set4(proj_right, frame.view.m[0][0] * px, frame.view.m[0][1] * px, frame.view.m[0][2] * px, 0);
    set4(proj_up, frame.view.m[1][0] * py, frame.view.m[1][1] * py, frame.view.m[1][2] * py, 0);
}

} // namespace

Result<void> GpuSsr::create(SDL_GPUDevice* device, SDL_GPUSampler* linear, SDL_GPUSampler* nearest,
                            SDL_GPUTextureFormat scene_format) {
    device_ = device;
    linear_ = linear;
    nearest_ = nearest;
    SDL_GPUShader* vs = make_shader(device_, shaders::kFullscreenVert, SDL_GPU_SHADERSTAGE_VERTEX);
    if (vs) {
        hiz_ = make_pipeline(device_, vs, shaders::kSsrHizFrag, kDepthFormat, false);
        trace_ = make_pipeline(device_, vs, shaders::kSsrTraceFrag, kColorFormat, false);
        resolve_ = make_pipeline(device_, vs, shaders::kSsrResolveFrag, kColorFormat, false);
        composite_ = make_pipeline(device_, vs, shaders::kSsrCompositeFrag, scene_format, true);
        SDL_ReleaseGPUShader(device_, vs);
    }
    if (!hiz_ || !trace_ || !resolve_ || !composite_) {
        return make_error(std::string("creating the reflection passes: ") + SDL_GetError());
    }
    return {};
}

void GpuSsr::release_targets() {
    for (SDL_GPUTexture* texture : pyramid_) {
        SDL_ReleaseGPUTexture(device_, texture);
    }
    pyramid_.clear();
    for (SDL_GPUTexture** texture : {&trace_texture_, &resolved_[0], &resolved_[1]}) {
        if (*texture) {
            SDL_ReleaseGPUTexture(device_, *texture);
            *texture = nullptr;
        }
    }
    trace_width_ = trace_height_ = 0;
    have_history_ = false;
}

void GpuSsr::release() {
    if (!device_) {
        return;
    }
    release_targets();
    for (SDL_GPUGraphicsPipeline** pipeline : {&hiz_, &trace_, &resolve_, &composite_}) {
        if (*pipeline) {
            SDL_ReleaseGPUGraphicsPipeline(device_, *pipeline);
            *pipeline = nullptr;
        }
    }
}

bool GpuSsr::ensure(std::uint32_t width, std::uint32_t height, std::uint32_t levels) {
    if (trace_texture_ && width == trace_width_ && height == trace_height_ && pyramid_.size() == levels) {
        return true;
    }
    release_targets();
    for (std::uint32_t level = 0; level < levels; ++level) {
        pyramid_.push_back(make_texture(device_, kDepthFormat, render::ssr_level_size(width, level),
                                        render::ssr_level_size(height, level)));
    }
    trace_texture_ = make_texture(device_, kColorFormat, width, height);
    resolved_[0] = make_texture(device_, kColorFormat, width, height);
    resolved_[1] = make_texture(device_, kColorFormat, width, height);
    bool ok = trace_texture_ && resolved_[0] && resolved_[1];
    for (SDL_GPUTexture* texture : pyramid_) {
        ok = ok && texture;
    }
    if (!ok) {
        release_targets();
        return false;
    }
    trace_width_ = width;
    trace_height_ = height;
    have_history_ = false;
    return true;
}

void GpuSsr::pass(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* target, SDL_GPUGraphicsPipeline* pipeline,
                  const SDL_GPUTextureSamplerBinding* samplers, std::uint32_t sampler_count,
                  const SsrUniforms& uniforms, std::uint32_t width, std::uint32_t height) {
    SDL_GPUColorTargetInfo color{};
    color.texture = target;
    // The composite adds to the scene; every other pass writes every texel of its target.
    color.load_op = pipeline == composite_ ? SDL_GPU_LOADOP_LOAD : SDL_GPU_LOADOP_DONT_CARE;
    color.store_op = SDL_GPU_STOREOP_STORE;
    color.cycle = pipeline != composite_; // nothing of the old contents is read (the history is the other texture)
    SDL_GPURenderPass* render_pass = SDL_BeginGPURenderPass(cmd, &color, 1, nullptr);
    if (!render_pass) {
        return;
    }
    const SDL_GPUViewport vp{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
    SDL_SetGPUViewport(render_pass, &vp);
    SDL_BindGPUGraphicsPipeline(render_pass, pipeline);
    SDL_BindGPUFragmentSamplers(render_pass, 0, samplers, sampler_count);
    SDL_PushGPUFragmentUniformData(cmd, 0, &uniforms, sizeof(uniforms));
    SDL_DrawGPUPrimitives(render_pass, 3, 1, 0, 0);
    SDL_EndGPURenderPass(render_pass);
}

bool GpuSsr::run(SDL_GPUCommandBuffer* cmd, const SsrInput& in, const render::FrameParams& frame) {
    const render::SsrParams& params = frame.ssr;
    // A perspective projection has 0 in its last element, an orthographic one 1.
    const bool perspective = std::fabs(frame.projection.m[3][3]) < 0.5f;
    if (!params.enabled || !hiz_ || !in.scene || !in.distance || !perspective || in.width == 0 ||
        in.height == 0 || (!in.reflect && !params.depth_only)) {
        return false;
    }
    const render::SsrSize size = render::ssr_size(params, in.width, in.height);
    if (!ensure(size.width, size.height, size.levels)) {
        return false;
    }
    if (in.width != last_width_ || in.height != last_height_) {
        have_history_ = false;
        last_width_ = in.width;
        last_height_ = in.height;
    }
    // New textures hold nothing defined: clear the history's pair before it is read.
    if (!have_history_) {
        for (SDL_GPUTexture* texture : resolved_) {
            SDL_GPUColorTargetInfo clear{};
            clear.texture = texture;
            clear.load_op = SDL_GPU_LOADOP_CLEAR;
            clear.store_op = SDL_GPU_STOREOP_STORE;
            if (SDL_GPURenderPass* p = SDL_BeginGPURenderPass(cmd, &clear, 1, nullptr)) {
                SDL_EndGPURenderPass(p);
            }
        }
    }

    SsrUniforms u{};
    camera(frame, u.eye, u.forward, u.right, u.up, u.proj_right, u.proj_up);
    u.eye[3] = static_cast<float>(frames_ & 3u);
    if (have_history_) {
        std::copy(previous_.eye, previous_.eye + 4, u.prev_eye);
        std::copy(previous_.forward, previous_.forward + 4, u.prev_forward);
        std::copy(previous_.proj_right, previous_.proj_right + 4, u.prev_proj_right);
        std::copy(previous_.proj_up, previous_.proj_up + 4, u.prev_proj_up);
    } else {
        std::copy(u.eye, u.eye + 4, u.prev_eye);
        std::copy(u.forward, u.forward + 4, u.prev_forward);
        std::copy(u.proj_right, u.proj_right + 4, u.prev_proj_right);
        std::copy(u.proj_up, u.proj_up + 4, u.prev_proj_up);
    }
    set4(u.sky, frame.background.x, frame.background.y, frame.background.z, params.strength);
    set4(u.sizes, static_cast<float>(in.width), static_cast<float>(in.height),
         static_cast<float>(size.width), static_cast<float>(size.height));
    set4(u.trace, static_cast<float>(params.max_steps), params.max_distance, params.thickness,
         params.thickness_relative);
    set4(u.shade, have_history_ ? std::clamp(params.history, 0.0f, 0.95f) : 0.0f, params.max_radiance,
         params.roughness_cutoff, params.edge_fade);
    set4(u.mode, static_cast<float>(size.levels), params.depth_only ? 1.0f : 0.0f,
         std::clamp(frame.wetness, 0.0f, 1.0f), 0);

    // 1. The pyramid: the first level from the distance target, each next from the one below.
    for (std::uint32_t level = 0; level < size.levels; ++level) {
        SsrUniforms pu = u;
        const std::uint32_t w = render::ssr_level_size(size.width, level);
        const std::uint32_t h = render::ssr_level_size(size.height, level);
        pu.mode[3] = level > 0 ? 1.0f : 0.0f;
        set4(pu.pass_size, static_cast<float>(w), static_cast<float>(h),
             level > 0 ? static_cast<float>(render::ssr_level_size(size.width, level - 1))
                       : static_cast<float>(in.width),
             level > 0 ? static_cast<float>(render::ssr_level_size(size.height, level - 1))
                       : static_cast<float>(in.height));
        const SDL_GPUTextureSamplerBinding source{level > 0 ? pyramid_[level - 1] : in.distance, nearest_};
        pass(cmd, pyramid_[level], hiz_, &source, 1, pu, w, h);
    }
    // 2. The trace. Levels the pyramid does not have repeat its top one.
    SDL_GPUTexture* reflect = in.reflect ? in.reflect : in.distance; // not read without a target
    SDL_GPUTextureSamplerBinding trace_maps[8] = {{in.scene, linear_}, {reflect, nearest_}, {in.distance, nearest_}};
    for (std::uint32_t level = 0; level < render::kSsrMaxHizLevels; ++level) {
        trace_maps[3 + level] = {pyramid_[std::min<std::size_t>(level, pyramid_.size() - 1)], nearest_};
    }
    pass(cmd, trace_texture_, trace_, trace_maps, 8, u, size.width, size.height);
    // 3. The resolve: this frame's result goes into current_, the last one is read from the other.
    SDL_GPUTexture* now = resolved_[current_];
    SDL_GPUTexture* before = resolved_[current_ ^ 1u];
    const SDL_GPUTextureSamplerBinding resolve_maps[3] = {
        {trace_texture_, nearest_}, {before, linear_}, {pyramid_[0], nearest_}};
    pass(cmd, now, resolve_, resolve_maps, 3, u, size.width, size.height);
    // 4. The composite: onto the scene.
    const SDL_GPUTextureSamplerBinding composite_maps[3] = {
        {now, linear_}, {reflect, nearest_}, {in.distance, nearest_}};
    pass(cmd, in.scene, composite_, composite_maps, 3, u, in.width, in.height);

    previous_ = u;
    current_ ^= 1u;
    have_history_ = true;
    ++frames_;
    return true;
}

std::uint32_t GpuSsr::memory() const {
    std::uint32_t bytes = 0;
    for (std::uint32_t level = 0; level < pyramid_.size(); ++level) {
        bytes += 2 * render::ssr_level_size(trace_width_, level) * render::ssr_level_size(trace_height_, level);
    }
    return bytes + 3 * 8 * trace_width_ * trace_height_;
}

} // namespace oe::drivers
