#include "gpu_precip.hpp"

#include "gpu_common.hpp"
#include "gpu_lamps.hpp"
#include "gpu_lights.hpp"

#include "oe/render/snowflakes.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>
#include <span>
#include <string>

namespace oe::drivers {

namespace {

// The composite samples coverage from alpha. Packed RGB scene targets would read
// back 1 even where the precipitation layer was cleared to transparent black.
constexpr auto kFarFormat = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;

// As precip.vert reads it (a uniform block: 4096 bytes at most; this is about 3.2 KB).
struct PrecipCameraUniforms {
    Mat4 view_projection;
    float eye[4];        // w: time
    float right[4];
    float up[4];
    float cell[4];       // x: cell size, y: box height, z: box bottom, w: kind
    float counts[4];     // x: cells in the list, y: particles per cell at full density, zw: screen size
    float focus[4];      // w: pixels across from which a flake shows its shape
    float phase[4];      // w: pixel size per unit of distance
    float velocity[4];   // w: pixel size constant
    float look[4];       // x: streak seconds, y: half width or radius, z: opacity, w: colour cap
    float limits[4];     // x, y: fade start and end from the focus; z, w: near start and end from the eye
    float sun_dir[4];
    float sun_color[4];
    float ambient[4];    // w: light count
    float light_pos[render::kPrecipLights][4];
    float light_color[render::kPrecipLights][4];
    render::PrecipCell cells[render::kPrecipMaxCells];
    float detail[4]; // x: detailed rain, y: light grid, z: strength of the lamp map
    float lamp_map[4];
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
    float detail[4]; // x: the reflection target tells the ground, y: light grid, z: lamp map, w: colour cap
    float lamp_map[4];
};
static_assert(sizeof(SplashCameraUniforms) <= 4096);

// As precip_far.frag reads it.
struct FarUniforms {
    float eye[4];      // w: kind (0 rain, 1 snow)
    float forward[4];  // w: how much falls
    float right[4];    // w: tan of half the horizontal field of view
    float up[4];       // w: tan of half the vertical field of view
    float screen[4];   // xy: size, z: pixel size per unit of distance, w: bands
    float phase[4];    // w: opacity of a drop
    float velocity[4]; // w: streak seconds
    float colour[4];   // w: share of the background a drop covers
    float detail[4];   // x: detailed rain, y: share of the nearer bands, z: ground known, w: time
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
                                       const shaders::ShaderCode& fs_code, SDL_GPUTextureFormat format,
                                       bool keep_cover = false) {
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
        // Into the picture the alpha stays as it is; into the far target (keep_cover) it gathers the
        // cover, premultiplied, for the composite.
        target.blend_state.src_alpha_blendfactor = keep_cover ? SDL_GPU_BLENDFACTOR_ONE : SDL_GPU_BLENDFACTOR_ZERO;
        target.blend_state.dst_alpha_blendfactor =
            keep_cover ? SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA : SDL_GPU_BLENDFACTOR_ONE;
        target.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        SDL_GPUGraphicsPipelineCreateInfo pi{};
        pi.vertex_shader = vs;
        pi.fragment_shader = fs;
        pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP; // four vertices a quad
        pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        pi.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
        pi.target_info.color_target_descriptions = &target;
        pi.target_info.num_color_targets = 1;
        pipeline = create_graphics_pipeline(device, &pi);
    }
    for (auto* shader : {vs, fs}) {
        if (shader) {
            SDL_ReleaseGPUShader(device, shader);
        }
    }
    return pipeline;
}

} // namespace

SDL_GPUTexture* GpuPrecip::upload_atlas() {
    // Mip levels down to 4 pixels a cell, each a 2x2 box filter of the one above (the cells are a
    // power of two, so they never mix). Without them a flake drawn at 6 to 20 pixels from 32-pixel
    // cells loses its thin arms and reads as a round blob.
    const std::span<const std::uint8_t> base = render::snowflake_atlas();
    const std::uint32_t size = render::kSnowflakeAtlasPixels;
    constexpr std::uint32_t kLevels = 4;
    std::vector<std::uint8_t> atlas(base.begin(), base.end());
    std::uint32_t level_offset[kLevels]{};
    for (std::uint32_t level = 1, prev = 0, s = size; level < kLevels; ++level, s /= 2) {
        const std::uint32_t half = s / 2;
        level_offset[level] = static_cast<std::uint32_t>(atlas.size());
        atlas.resize(atlas.size() + half * half);
        for (std::uint32_t y = 0; y < half; ++y) {
            for (std::uint32_t x = 0; x < half; ++x) {
                const std::uint8_t* a = atlas.data() + prev + (2 * y) * s + 2 * x;
                const std::uint32_t sum = a[0] + a[1] + a[s] + a[s + 1];
                atlas[level_offset[level] + y * half + x] = static_cast<std::uint8_t>((sum + 2) / 4);
            }
        }
        prev = level_offset[level];
    }
    SDL_GPUTextureCreateInfo ci{};
    ci.type = SDL_GPU_TEXTURETYPE_2D;
    ci.format = SDL_GPU_TEXTUREFORMAT_R8_UNORM;
    ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ci.width = ci.height = size;
    ci.layer_count_or_depth = 1;
    ci.num_levels = kLevels;
    SDL_GPUTexture* texture = SDL_CreateGPUTexture(device_, &ci);
    SDL_GPUTransferBufferCreateInfo ti{};
    ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    ti.size = static_cast<Uint32>(atlas.size());
    SDL_GPUTransferBuffer* tb = texture ? SDL_CreateGPUTransferBuffer(device_, &ti) : nullptr;
    auto* mapped = tb ? static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(device_, tb, false)) : nullptr;
    SDL_GPUCommandBuffer* cmd = mapped ? SDL_AcquireGPUCommandBuffer(device_) : nullptr;
    if (!cmd) {
        if (mapped) {
            SDL_UnmapGPUTransferBuffer(device_, tb);
        }
        if (tb) {
            SDL_ReleaseGPUTransferBuffer(device_, tb);
        }
        if (texture) {
            SDL_ReleaseGPUTexture(device_, texture);
        }
        return nullptr;
    }
    std::memcpy(mapped, atlas.data(), atlas.size());
    SDL_UnmapGPUTransferBuffer(device_, tb);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    for (std::uint32_t level = 0; level < kLevels; ++level) {
        SDL_GPUTextureTransferInfo src{};
        src.transfer_buffer = tb;
        src.offset = level_offset[level];
        SDL_GPUTextureRegion dst{};
        dst.texture = texture;
        dst.mip_level = level;
        dst.w = dst.h = size >> level;
        dst.d = 1;
        SDL_UploadToGPUTexture(copy, &src, &dst, false);
    }
    SDL_EndGPUCopyPass(copy);
    SDL_SubmitGPUCommandBuffer(cmd);
    SDL_ReleaseGPUTransferBuffer(device_, tb);
    return texture;
}

Result<void> GpuPrecip::create(SDL_GPUDevice* device, SDL_GPUSampler* nearest, SDL_GPUSampler* linear,
                               SDL_GPUTextureFormat hdr_format) {
    device_ = device;
    nearest_ = nearest;
    linear_ = linear;
    SDL_GPUSamplerCreateInfo si{};
    si.min_filter = SDL_GPU_FILTER_LINEAR;
    si.mag_filter = SDL_GPU_FILTER_LINEAR;
    si.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
    si.address_mode_u = si.address_mode_v = si.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    si.max_lod = 16;
    atlas_sampler_ = SDL_CreateGPUSampler(device_, &si);
    atlas_ = upload_atlas();
    streaks_ = make_pipeline(device_, shaders::kPrecipVert, shaders::kPrecipFrag, hdr_format);
    splashes_ = make_pipeline(device_, shaders::kPrecipSplashVert, shaders::kPrecipSplashFrag, hdr_format);
    crowns_ = make_pipeline(device_, shaders::kPrecipCrownVert, shaders::kPrecipCrownFrag, hdr_format);
    far_ = make_pipeline(device_, shaders::kFullscreenVert, shaders::kPrecipFarFrag, kFarFormat, true);
    far_composite_ = make_pipeline(device_, shaders::kFullscreenVert, shaders::kPrecipFarCompositeFrag, hdr_format);
    if (!streaks_ || !splashes_ || !crowns_ || !far_ || !far_composite_ || !atlas_ || !atlas_sampler_) {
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
    if (atlas_) {
        SDL_ReleaseGPUTexture(device_, atlas_);
        atlas_ = nullptr;
    }
    if (atlas_sampler_) {
        SDL_ReleaseGPUSampler(device_, atlas_sampler_);
        atlas_sampler_ = nullptr;
    }
    if (far_target_) {
        SDL_ReleaseGPUTexture(device_, far_target_);
        far_target_ = nullptr;
        far_w_ = far_h_ = 0;
    }
    for (SDL_GPUGraphicsPipeline** p : {&streaks_, &splashes_, &crowns_, &far_, &far_composite_}) {
        if (*p) {
            SDL_ReleaseGPUGraphicsPipeline(device_, *p);
            *p = nullptr;
        }
    }
}

std::uint32_t GpuPrecip::record(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* hdr, SDL_GPUTexture* distance,
                                std::uint32_t width, std::uint32_t height, const Mat4& view_projection,
                                const render::FrameParams& frame, const render::PrecipFrame& precip,
                                const Surroundings& around) {
    if (!streaks_ || !splashes_ || !crowns_ || !around.lights || !around.lamps || !around.reflect || !far_ ||
        !far_composite_ || !precip.active() || width == 0 || height == 0) {
        return 0;
    }
    // Far rain and snow first, at half the width and height into their own target (a quarter of
    // the pixels: the bands' loop is the expensive part), laid over the picture below.
    const bool far = precip.far_layers > 0 && (precip.rain_level > 0 || precip.snow_level > 0) &&
                     record_far(cmd, distance, width, height, frame, precip, around);
    std::uint32_t draws = far ? 2 : 0;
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

    // The camera's axes in world space: the rows of the view matrix (it looks along its -Z).
    const Vec3 right{frame.view.m[0][0], frame.view.m[0][1], frame.view.m[0][2]};
    const Vec3 up{frame.view.m[1][0], frame.view.m[1][1], frame.view.m[1][2]};
    const Vec3 forward{-frame.view.m[2][0], -frame.view.m[2][1], -frame.view.m[2][2]};

    // Rain and snow: the same shader, a different kind and numbers. A particle's colour stays
    // under the bloom's threshold (1 of the exposed picture): by day and night they are never lights.
    const float colour_cap = 0.6f / std::max(frame.exposure, 0.05f);
    SDL_BindGPUGraphicsPipeline(pass, streaks_);
    const SDL_GPUTextureSamplerBinding flake_atlas{atlas_, atlas_sampler_};
    SDL_BindGPUFragmentSamplers(pass, 0, &flake_atlas, 1);
    SDL_BindGPUVertexSamplers(pass, 0, &scene, 1);
    around.lamps->bind_vertex(pass, 1);
    around.lights->bind_clusters_vertex(pass);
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
        cu.cell[0] = precip.cell_size;
        cu.cell[1] = precip.box_height;
        cu.cell[2] = precip.box_bottom;
        cu.cell[3] = snow ? 1.0f : 0.0f;
        const std::uint32_t cells = snow ? precip.snow_cell_count : precip.rain_cell_count;
        const auto& list = snow ? precip.snow_cells : precip.rain_cells;
        cu.counts[0] = static_cast<float>(cells);
        cu.counts[1] = snow ? precip.snow_per_cell : precip.rain_per_cell;
        cu.counts[2] = static_cast<float>(width);
        cu.counts[3] = static_cast<float>(height);
        put3(cu.focus, precip.focus, precip.shape_pixels);
        std::copy(list.begin(), list.begin() + cells, cu.cells);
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
        cu.detail[0] = precip.detailed ? 1.0f : 0.0f;
        cu.detail[1] = around.light_grid ? 1.0f : 0.0f;
        cu.detail[2] = around.lamp_strength;
        std::copy(around.lamp_map, around.lamp_map + 4, cu.lamp_map);
        SDL_PushGPUVertexUniformData(cmd, 0, &cu, sizeof(cu));
        SDL_DrawGPUPrimitives(pass, 4, instances, 0, 0);
        ++draws;
    }

    if (far) { // the far rain and snow, drawn above at half size
        SDL_BindGPUGraphicsPipeline(pass, far_composite_);
        const SDL_GPUTextureSamplerBinding far_rain{far_target_, linear_};
        SDL_BindGPUFragmentSamplers(pass, 0, &far_rain, 1);
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    }

    // Splashes of the rain, on every surface that faces up.
    if (precip.splash_instances > 0) {
        SDL_BindGPUGraphicsPipeline(pass, precip.detailed ? crowns_ : splashes_);
        SplashCameraUniforms cu{};
        cu.view_projection = view_projection;
        put3(cu.eye, frame.eye, precip.time);
        put3(cu.forward, forward, precip.splash_chance);
        const float p00 = frame.projection.m[0][0], p11 = frame.projection.m[1][1];
        put3(cu.right, right, std::fabs(p00) > 1e-6f ? 1.0f / std::fabs(p00) : 1.0f);
        put3(cu.up, up, std::fabs(p11) > 1e-6f ? 1.0f / std::fabs(p11) : 1.0f);
        cu.screen[0] = static_cast<float>(width);
        cu.screen[1] = static_cast<float>(height);
        cu.screen[2] = precip.splash_seconds;
        cu.screen[3] = precip.splash_size;
        put3(cu.focus, precip.focus, precip.fade_end);
        put3(cu.sun_dir, precip.sun_direction, precip.splash_cell);
        put3(cu.sun_color, precip.sun_color, static_cast<float>(precip.splash_side));
        put3(cu.ambient, precip.ambient, static_cast<float>(precip.light_count));
        cu.pixel[0] = precip.pixel_per_depth;
        cu.pixel[1] = precip.splash_alpha;
        cu.pixel[2] = precip.near_start;
        cu.pixel[3] = precip.near_end;
        put_lights(precip, cu.light_pos, cu.light_color);
        cu.detail[0] = around.ground_known ? 1.0f : 0.0f;
        cu.detail[1] = around.light_grid ? 1.0f : 0.0f;
        cu.detail[2] = around.lamp_strength;
        cu.detail[3] = colour_cap;
        std::copy(around.lamp_map, around.lamp_map + 4, cu.lamp_map);
        SDL_PushGPUVertexUniformData(cmd, 0, &cu, sizeof(cu));
        SDL_BindGPUVertexSamplers(pass, 0, &scene, 1);
        if (precip.detailed) {
            const SDL_GPUTextureSamplerBinding ground{around.reflect, nearest_};
            SDL_BindGPUVertexSamplers(pass, 1, &ground, 1);
            around.lamps->bind_vertex(pass, 2);
            around.lights->bind_clusters_vertex(pass);
        }
        SDL_DrawGPUPrimitives(pass, 4, precip.splash_instances, 0, 0);
        ++draws;
    }
    SDL_EndGPURenderPass(pass);
    return draws;
}

bool GpuPrecip::record_far(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* distance, std::uint32_t width,
                           std::uint32_t height, const render::FrameParams& frame,
                           const render::PrecipFrame& precip, const Surroundings& around) {
    const std::uint32_t w = std::max(width / 2, 1u), h = std::max(height / 2, 1u);
    if (!far_target_ || far_w_ != w || far_h_ != h) {
        if (far_target_) {
            SDL_ReleaseGPUTexture(device_, far_target_);
        }
        SDL_GPUTextureCreateInfo ci{};
        ci.type = SDL_GPU_TEXTURETYPE_2D;
        ci.format = kFarFormat;
        ci.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
        ci.width = w;
        ci.height = h;
        ci.layer_count_or_depth = 1;
        ci.num_levels = 1;
        far_target_ = SDL_CreateGPUTexture(device_, &ci);
        far_w_ = far_target_ ? w : 0;
        far_h_ = far_target_ ? h : 0;
        if (!far_target_) {
            return false;
        }
    }
    SDL_GPUColorTargetInfo color{};
    color.texture = far_target_;
    color.load_op = SDL_GPU_LOADOP_CLEAR;
    color.clear_color = {0, 0, 0, 0};
    color.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color, 1, nullptr);
    if (!pass) {
        return false;
    }
    const SDL_GPUViewport vp{0, 0, static_cast<float>(w), static_cast<float>(h), 0, 1};
    SDL_SetGPUViewport(pass, &vp);
    const SDL_GPUTextureSamplerBinding scene{distance, nearest_};
    const Vec3 right{frame.view.m[0][0], frame.view.m[0][1], frame.view.m[0][2]};
    const Vec3 up{frame.view.m[1][0], frame.view.m[1][1], frame.view.m[1][2]};
    const Vec3 forward{-frame.view.m[2][0], -frame.view.m[2][1], -frame.view.m[2][2]};
    const float colour_cap = 0.6f / std::max(frame.exposure, 0.05f);
    // Far rain and snow: one full-screen triangle per kind, world-fixed drops in depth bands
    // (precip_far.frag), so it falls over the whole view and not only in the box around the focus.
    {
        SDL_BindGPUGraphicsPipeline(pass, far_);
        const SDL_GPUTextureSamplerBinding maps[2] = {scene, {around.reflect, nearest_}};
        SDL_BindGPUFragmentSamplers(pass, 0, maps, 2);
        const float p00 = frame.projection.m[0][0], p11 = frame.projection.m[1][1];
        const float sun_up = std::clamp(-precip.sun_direction.z * 2.0f, 0.0f, 1.0f);
        for (const bool snow : {false, true}) {
            const float level = snow ? precip.snow_level : precip.rain_level;
            if (level <= 0) {
                continue;
            }
            FarUniforms fu{};
            put3(fu.eye, frame.eye, snow ? 1.0f : 0.0f);
            put3(fu.forward, forward, level);
            put3(fu.right, right, std::fabs(p00) > 1e-6f ? 1.0f / std::fabs(p00) : 1.0f);
            put3(fu.up, up, std::fabs(p11) > 1e-6f ? 1.0f / std::fabs(p11) : 1.0f);
            fu.screen[0] = static_cast<float>(far_w_);
            fu.screen[1] = static_cast<float>(far_h_);
            fu.screen[2] = precip.pixel_per_depth * static_cast<float>(height) / static_cast<float>(far_h_);
            fu.screen[3] = static_cast<float>(precip.far_layers);
            put3(fu.phase, snow ? precip.snow_phase : precip.rain_phase,
                 snow              ? 0.5f
                 : precip.detailed ? 0.2f
                                   : 0.28f);
            put3(fu.velocity, snow ? precip.snow_velocity : precip.rain_velocity, precip.streak_seconds);
            // Lit like the near particles (precip.vert), without the lamps: far drops are many and faint.
            Vec3 lit;
            if (snow) {
                lit = {0.8f * (precip.ambient.x + precip.sun_color.x * sun_up * 0.75f),
                       0.8f * (precip.ambient.y + precip.sun_color.y * sun_up * 0.75f),
                       0.8f * (precip.ambient.z + precip.sun_color.z * sun_up * 0.75f)};
            } else {
                lit = {precip.ambient.x * 1.1f + precip.sun_color.x * sun_up * 0.45f + 0.012f,
                       precip.ambient.y * 1.1f + precip.sun_color.y * sun_up * 0.45f + 0.012f,
                       precip.ambient.z * 1.1f + precip.sun_color.z * sun_up * 0.45f + 0.012f};
            }
            lit = {std::min(lit.x, colour_cap), std::min(lit.y, colour_cap), std::min(lit.z, colour_cap)};
            put3(fu.colour, lit, snow ? 0.85f : 0.5f);
            if (precip.detailed && !snow) {
                fu.detail[0] = 1;
                fu.detail[1] = precip.near_bands;
                fu.detail[2] = around.ground_known ? 1.0f : 0.0f;
                fu.detail[3] = precip.time;
            }
            SDL_PushGPUFragmentUniformData(cmd, 0, &fu, sizeof(fu));
            SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
        }
    }

    SDL_EndGPURenderPass(pass);
    return true;
}

} // namespace oe::drivers
