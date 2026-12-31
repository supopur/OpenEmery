#include "sdl_gpu_renderer.hpp"

namespace oe::drivers::sdl_gpu {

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
    drop(material_pipeline);
    for (auto& p : cover_pipeline) drop(p);
    for (auto& p : cover_dry_pipeline) drop(p);
    for (auto& p : edge_pipeline) drop(p);
    for (auto& p : edge_dry_pipeline) drop(p);
    for (auto& p : detail_pipeline) drop(p);
    for (auto& p : water_pipeline) drop(p);
}

SDL_GPUShader* SdlGpuRenderer::make_shader(const shaders::ShaderCode& code, SDL_GPUShaderStage stage) {
    return drivers::make_shader(device_, code, stage);
}

int SdlGpuRenderer::surfaces_for(const render::FrameParams& frame) const {
    // A mod's shaders replace the full stages only.
    const bool full = !mods_.set.stages.empty() || frame.ray_debug != 0 ||
                      (frame.ray_ao && ray_side_ != 0) ||
                      (frame.ray_texture < textures_.size() && textures_[frame.ray_texture]);
    return full ? kFullSurfaces : frame.photographic ? kPhotoSurfaces : kPlainSurfaces;
}

Result<void> SdlGpuRenderer::create_pipelines(int surfaces) {
    // Draws where the stencil holds no more than the reference: no material of a higher rank lies there.
    const auto uncovered = [this](SDL_GPUDepthStencilState state) {
        state.enable_stencil_test = stencil_;
        state.compare_mask = 0xff;
        state.write_mask = 0;
        state.front_stencil_state = {SDL_GPU_STENCILOP_KEEP, SDL_GPU_STENCILOP_KEEP, SDL_GPU_STENCILOP_KEEP,
                                     SDL_GPU_COMPAREOP_GREATER_OR_EQUAL};
        state.back_stencil_state = state.front_stencil_state;
        return state;
    };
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
        pi.depth_stencil_state = uncovered(pi.depth_stencil_state); // the ground beneath a material stays dark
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
        pi.depth_stencil_state.enable_stencil_test = false;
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
    pi.depth_stencil_state = uncovered(pi.depth_stencil_state);
    scene_.overlay_pipeline[surfaces] = create_graphics_pipeline(device_, &pi);
    if (full) {
        overlay_targets[2] = reflect_write;
        scene_.material_pipeline = create_graphics_pipeline(device_, &pi);
        overlay_targets[2] = reflect_masked;
        if (!scene_.material_pipeline) {
            return failed();
        }
    }
    SDL_GPUColorTargetDescription multiply = blended;
    multiply.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_DST_COLOR;
    multiply.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_COLOR;
    overlay_targets[0] = multiply;
    pi.fragment_shader = detail_fs;
    scene_.detail_pipeline[surfaces] = create_graphics_pipeline(device_, &pi);
    pi.depth_stencil_state.enable_stencil_test = false;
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

// Ground materials that cover: overlays of the slim lighting that draw only where nothing of their rank or
// above has been drawn, and leave their rank in the stencil. Depth is tested, not written, as for all paint.
Result<void> SdlGpuRenderer::create_cover_pipelines(int surfaces) {
    const auto shader = [&](const shaders::ShaderCode& code) {
        return make_shader(code, SDL_GPU_SHADERSTAGE_FRAGMENT);
    };
    const bool full = surfaces == kFullSurfaces, photo = surfaces == kPhotoSurfaces;
    SDL_GPUShader* vs = make_shader(shaders::kOverlayVert, SDL_GPU_SHADERSTAGE_VERTEX);
    SDL_GPUShader* fs = shader(full    ? shaders::kGroundFrag
                               : photo ? shaders::kGroundPhotoFrag
                                       : shaders::kGroundPlainFrag);
    SDL_GPUShader* dry = full ? nullptr : shader(photo ? shaders::kGroundPhotoDryFrag : shaders::kGroundDryFrag);

    const SDL_GPUVertexBufferDescription buffers[2] = {
        {0, sizeof(render::Vertex), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0},
        {1, sizeof(render::GpuInstance), SDL_GPU_VERTEXINPUTRATE_INSTANCE, 0}};
    const auto row = [](std::uint32_t r) { return r * 4 * static_cast<std::uint32_t>(sizeof(float)); };
    const SDL_GPUVertexAttribute attributes[] = {
        {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(render::Vertex, position)},
        {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(render::Vertex, normal)},
        {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(render::Vertex, uv)},
        {3, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, offsetof(render::Vertex, color)},
        {4, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, row(0)},
        {5, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, row(1)},
        {6, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, row(2)},
        {7, 1, SDL_GPU_VERTEXELEMENTFORMAT_UINT4, offsetof(render::GpuInstance, bone_base)},
    };
    SDL_GPUColorTargetDescription targets[3]{};
    targets[0].format = hdr_format_;
    targets[1].format = dist_format_; // the ground beneath is not shaded: this is the surface
    targets[2].format = kReflectFormat;
    SDL_GPUGraphicsPipelineCreateInfo pi{};
    pi.vertex_shader = vs;
    pi.vertex_input_state.vertex_buffer_descriptions = buffers;
    pi.vertex_input_state.num_vertex_buffers = 2;
    pi.vertex_input_state.vertex_attributes = attributes;
    pi.vertex_input_state.num_vertex_attributes = static_cast<Uint32>(std::size(attributes));
    pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pi.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
    pi.rasterizer_state.enable_depth_clip = true;
    pi.multisample_state.sample_count = samples_;
    pi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_GREATER_OR_EQUAL; // reversed depth
    pi.depth_stencil_state.enable_depth_test = true;
    pi.depth_stencil_state.enable_stencil_test = true;
    pi.depth_stencil_state.compare_mask = 0xff;
    pi.depth_stencil_state.write_mask = 0xff;
    pi.depth_stencil_state.front_stencil_state = {SDL_GPU_STENCILOP_KEEP, SDL_GPU_STENCILOP_REPLACE,
                                                  SDL_GPU_STENCILOP_KEEP, SDL_GPU_COMPAREOP_GREATER};
    pi.depth_stencil_state.back_stencil_state = pi.depth_stencil_state.front_stencil_state;
    pi.target_info.color_target_descriptions = targets;
    pi.target_info.num_color_targets = 3;
    pi.target_info.depth_stencil_format = depth_format_;
    pi.target_info.has_depth_stencil_target = true;
    if (vs && fs) {
        pi.fragment_shader = fs;
        scene_.cover_pipeline[surfaces] = create_graphics_pipeline(device_, &pi);
    }
    if (vs && dry) {
        pi.fragment_shader = dry;
        scene_.cover_dry_pipeline[surfaces] = create_graphics_pipeline(device_, &pi);
    }
    SDL_GPUShader* edge = full ? nullptr : shader(photo ? shaders::kGroundBlendPhotoFrag : shaders::kGroundBlendPlainFrag);
    SDL_GPUShader* edge_dry =
        full ? nullptr : shader(photo ? shaders::kGroundBlendPhotoDryFrag : shaders::kGroundBlendDryFrag);
    if (vs && edge && edge_dry) {
        // As the overlays: blended colour, the surface's own reflection data, the distance of what is below.
        auto& blend = targets[0].blend_state;
        blend.enable_blend = true;
        blend.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
        blend.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        blend.color_blend_op = SDL_GPU_BLENDOP_ADD;
        blend.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
        blend.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        blend.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        targets[1].blend_state.enable_color_write_mask = true;
        targets[1].blend_state.color_write_mask = 0;
        pi.depth_stencil_state.write_mask = 0;
        pi.depth_stencil_state.front_stencil_state = {SDL_GPU_STENCILOP_KEEP, SDL_GPU_STENCILOP_KEEP,
                                                      SDL_GPU_STENCILOP_KEEP, SDL_GPU_COMPAREOP_GREATER_OR_EQUAL};
        pi.depth_stencil_state.back_stencil_state = pi.depth_stencil_state.front_stencil_state;
        pi.fragment_shader = edge;
        scene_.edge_pipeline[surfaces] = create_graphics_pipeline(device_, &pi);
        pi.fragment_shader = edge_dry;
        scene_.edge_dry_pipeline[surfaces] = create_graphics_pipeline(device_, &pi);
    }
    const bool ok = scene_.cover_pipeline[surfaces] &&
                    (full || (scene_.cover_dry_pipeline[surfaces] && scene_.edge_pipeline[surfaces] &&
                              scene_.edge_dry_pipeline[surfaces]));
    const std::string error = ok ? std::string() : sdl_error("ground material pipelines");
    for (auto* s : {vs, fs, dry, edge, edge_dry}) {
        if (s) SDL_ReleaseGPUShader(device_, s);
    }
    if (!ok) return make_error(error);
    return {};
}

} // namespace oe::drivers::sdl_gpu
