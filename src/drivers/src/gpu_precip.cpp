#include "gpu_precip.hpp"

#include "gpu_common.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace oe::drivers {

namespace {

// As precip.vert reads it (a uniform block: 4096 bytes at most; this is 560).
struct PrecipCameraUniforms {
    Mat4 view_projection;
    float eye[4];        // w: time
    float right[4];
    float up[4];
    float cell[4];       // x: cell size, y: box height, z: box bottom, w: kind
    float grid[4];       // x, y: first cell, z: cells per side, w: particles per cell (slots)
    float focus[4];      // w: particles per cell
    float phase[4];      // w: pixel size per unit of distance
    float velocity[4];   // w: pixel size constant
    float look[4];       // x: streak seconds, y: half width or radius, z: opacity, w: colour cap
    float limits[4];     // x, y: fade start and end from the focus; z, w: near start and end from the eye
    float sun_dir[4];
    float sun_color[4];
    float ambient[4];    // w: light count
    float light_pos[render::kPrecipLights][4];
    float light_color[render::kPrecipLights][4];
};
static_assert(sizeof(PrecipCameraUniforms) <= 4096);

// As precip_splash.vert reads it.
struct SplashCameraUniforms {
    Mat4 view_projection;
    float eye[4]; // w: time
    float forward[4]; // w: count
    float right[4];   // w: tan of half the horizontal field of view
    float up[4];      // w: tan of half the vertical field of view
    float screen[4];  // xy: size, z: life, w: size of a splash
    float focus[4];   // w: half extent
    float sun_dir[4];
    float sun_color[4];
    float ambient[4]; // w: light count
    float pixel[4];   // x: pixel size per unit of distance, y: opacity
    float light_pos[render::kPrecipLights][4];
    float light_color[render::kPrecipLights][4];
};
static_assert(sizeof(SplashCameraUniforms) <= 4096);

struct PrecipScreenUniforms {
    float screen[4]; // xy: 1 / target size
    float eye[4];
};

void put3(float* dst, Vec3 v, float w = 0) {
    dst[0] = v.x;
    dst[1] = v.y;
    dst[2] = v.z;
    dst[3] = w;
}

void put_lights(const render::PrecipFrame& p, float (*pos)[4], float (*color)[4]) {
    for (std::uint32_t i = 0; i < render::kPrecipLights; ++i) {
        const render::PrecipLight& l = p.lights[i];
        const bool used = i < p.light_count;
        pos[i][0] = l.position[0];
        pos[i][1] = l.position[1];
        pos[i][2] = l.position[2];
        pos[i][3] = used ? std::max(l.range, 1.0f) : 1.0f;
        color[i][0] = used ? l.color[0] : 0.0f;
        color[i][1] = used ? l.color[1] : 0.0f;
        color[i][2] = used ? l.color[2] : 0.0f;
        color[i][3] = 0;
    }
}

SDL_GPUGraphicsPipeline* make_pipeline(SDL_GPUDevice* device, const shaders::ShaderCode& vs_code,
                                       const shaders::ShaderCode& fs_code, SDL_GPUTextureFormat format) {
    SDL_GPUShader* vs = make_shader(device, vs_code, SDL_GPU_SHADERSTAGE_VERTEX);
    SDL_GPUShader* fs = make_shader(device, fs_code, SDL_GPU_SHADERSTAGE_FRAGMENT);
    SDL_GPUGraphicsPipeline* pipeline = nullptr;
    if (vs && fs) {
        // No vertex buffers, no depth buffer; premultiplied colour, as the fire particles.
        SDL_GPUColorTargetDescription target{};
        target.format = format;
        target.blend_state.enable_blend = true;
        target.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        target.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        target.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
        target.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
        target.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        target.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        SDL_GPUGraphicsPipelineCreateInfo pi{};
        pi.vertex_shader = vs;
        pi.fragment_shader = fs;
        pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        pi.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
        pi.target_info.color_target_descriptions = &target;
        pi.target_info.num_color_targets = 1;
        pipeline = SDL_CreateGPUGraphicsPipeline(device, &pi);
    }
    for (auto* shader : {vs, fs}) {
        if (shader) {
            SDL_ReleaseGPUShader(device, shader);
        }
    }
    return pipeline;
}

} // namespace

Result<void> GpuPrecip::create(SDL_GPUDevice* device, SDL_GPUSampler* nearest, SDL_GPUTextureFormat hdr_format) {
    device_ = device;
    nearest_ = nearest;
    streaks_ = make_pipeline(device_, shaders::kPrecipVert, shaders::kPrecipFrag, hdr_format);
    splashes_ = make_pipeline(device_, shaders::kPrecipSplashVert, shaders::kPrecipSplashFrag, hdr_format);
    if (!streaks_ || !splashes_) {
        const std::string error = std::string("creating the rain and snow pipelines: ") + SDL_GetError();
        release();
        return make_error(error);
    }
    return {};
}

void GpuPrecip::release() {
    if (!device_) {
        return;
    }
    for (SDL_GPUGraphicsPipeline** p : {&streaks_, &splashes_}) {
        if (*p) {
            SDL_ReleaseGPUGraphicsPipeline(device_, *p);
            *p = nullptr;
        }
    }
}

std::uint32_t GpuPrecip::record(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* hdr, SDL_GPUTexture* distance,
                                std::uint32_t width, std::uint32_t height, const Mat4& view_projection,
                                const render::FrameParams& frame, const render::PrecipFrame& precip) {
    if (!streaks_ || !splashes_ || !precip.active() || width == 0 || height == 0) {
        return 0;
    }
    SDL_GPUColorTargetInfo color{};
    color.texture = hdr;
    color.load_op = SDL_GPU_LOADOP_LOAD;
    color.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color, 1, nullptr);
    if (!pass) {
        return 0;
    }
    const SDL_GPUViewport vp{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
    SDL_SetGPUViewport(pass, &vp);
    const SDL_GPUTextureSamplerBinding scene{distance, nearest_};
    std::uint32_t draws = 0;

    // The camera's axes in world space: the rows of the view matrix (it looks along its -Z).
    const Vec3 right{frame.view.m[0][0], frame.view.m[0][1], frame.view.m[0][2]};
    const Vec3 up{frame.view.m[1][0], frame.view.m[1][1], frame.view.m[1][2]};
    const Vec3 forward{-frame.view.m[2][0], -frame.view.m[2][1], -frame.view.m[2][2]};

    // Rain and snow: the same shader, a different kind and numbers. A particle's colour stays
    // under the bloom's threshold (1 of the exposed picture): by day and night they are never lights.
    const float colour_cap = 0.6f / std::max(frame.exposure, 0.05f);
    SDL_BindGPUGraphicsPipeline(pass, streaks_);
    PrecipScreenUniforms su{};
    su.screen[0] = 1.0f / static_cast<float>(width);
    su.screen[1] = 1.0f / static_cast<float>(height);
    put3(su.eye, frame.eye);
    SDL_PushGPUFragmentUniformData(cmd, 0, &su, sizeof(su));
    SDL_BindGPUFragmentSamplers(pass, 0, &scene, 1);
    for (const bool snow : {false, true}) {
        const std::uint32_t instances = snow ? precip.snow_instances : precip.rain_instances;
        if (instances == 0) {
            continue;
        }
        PrecipCameraUniforms cu{};
        cu.view_projection = view_projection;
        put3(cu.eye, frame.eye, precip.time);
        put3(cu.right, right);
        put3(cu.up, up);
        const std::uint32_t slots = snow ? precip.snow_per_cell_slots : precip.rain_per_cell_slots;
        cu.cell[0] = precip.cell_size;
        cu.cell[1] = precip.box_height;
        cu.cell[2] = precip.box_bottom;
        cu.cell[3] = snow ? 1.0f : 0.0f;
        cu.grid[0] = static_cast<float>(precip.grid_x);
        cu.grid[1] = static_cast<float>(precip.grid_y);
        cu.grid[2] = static_cast<float>(precip.grid_side);
        cu.grid[3] = static_cast<float>(slots);
        put3(cu.focus, precip.focus, snow ? precip.snow_per_cell : precip.rain_per_cell);
        put3(cu.phase, snow ? precip.snow_phase : precip.rain_phase, precip.pixel_per_depth);
        put3(cu.velocity, snow ? precip.snow_velocity : precip.rain_velocity, precip.pixel_constant);
        cu.look[0] = precip.streak_seconds;
        cu.look[1] = snow ? precip.snow_size : precip.rain_width;
        cu.look[2] = snow ? precip.snow_alpha : precip.rain_alpha;
        cu.look[3] = colour_cap;
        cu.limits[0] = precip.fade_start;
        cu.limits[1] = precip.fade_end;
        cu.limits[2] = precip.near_start;
        cu.limits[3] = precip.near_end;
        put3(cu.sun_dir, precip.sun_direction);
        put3(cu.sun_color, precip.sun_color);
        put3(cu.ambient, precip.ambient, static_cast<float>(precip.light_count));
        put_lights(precip, cu.light_pos, cu.light_color);
        SDL_PushGPUVertexUniformData(cmd, 0, &cu, sizeof(cu));
        SDL_DrawGPUPrimitives(pass, 6, instances, 0, 0);
        ++draws;
    }

    // Splashes of the rain, on every surface that faces up.
    if (precip.splash_instances > 0) {
        SDL_BindGPUGraphicsPipeline(pass, splashes_);
        SplashCameraUniforms cu{};
        cu.view_projection = view_projection;
        put3(cu.eye, frame.eye, precip.time);
        put3(cu.forward, forward, precip.splash_count);
        const float p00 = frame.projection.m[0][0], p11 = frame.projection.m[1][1];
        put3(cu.right, right, std::fabs(p00) > 1e-6f ? 1.0f / std::fabs(p00) : 1.0f);
        put3(cu.up, up, std::fabs(p11) > 1e-6f ? 1.0f / std::fabs(p11) : 1.0f);
        cu.screen[0] = static_cast<float>(width);
        cu.screen[1] = static_cast<float>(height);
        cu.screen[2] = precip.splash_seconds;
        cu.screen[3] = precip.splash_size;
        put3(cu.focus, precip.focus, precip.fade_end);
        put3(cu.sun_dir, precip.sun_direction);
        put3(cu.sun_color, precip.sun_color);
        put3(cu.ambient, precip.ambient, static_cast<float>(precip.light_count));
        cu.pixel[0] = precip.pixel_per_depth;
        cu.pixel[1] = precip.splash_alpha;
        cu.pixel[2] = precip.near_start;
        cu.pixel[3] = precip.near_end;
        put_lights(precip, cu.light_pos, cu.light_color);
        SDL_PushGPUVertexUniformData(cmd, 0, &cu, sizeof(cu));
        SDL_BindGPUVertexSamplers(pass, 0, &scene, 1);
        SDL_DrawGPUPrimitives(pass, 6, precip.splash_instances, 0, 0);
        ++draws;
    }
    SDL_EndGPURenderPass(pass);
    return draws;
}

} // namespace oe::drivers
