#include "gpu_lights.hpp"

#include "gpu_common.hpp"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstring>
#include <string>

namespace oe::drivers {
// The light shaders' camera and clock (light_common.glsl LightView).
struct LightViewUniforms {
    Mat4 view_projection;
    float eye[4], cam_right[4], cam_up[4], clock[4], pull[4], fog_range[4], screen[4];
};

namespace {

// The original draws its polygons a little in front of what they lie on (depthoffset).
constexpr float kPolygonPull = 0.0015f; // fraction of the distance
constexpr float kPolygonPullUnits = 1.0f;

// Uniform blocks, laid out as in the light shaders (std140).
struct PixelUniforms {
    float eye[4], fog_range[4], screen[4];
};

enum Kind { kBrighten, kEmissive, kWash, kDarken, kGlow };
constexpr std::uint32_t kQuadTexels = 32; // lighting.glsl QUAD_TEXELS
constexpr float kEmissivePeakRadiance = 4.0f; // linear, of a lit lamp polygon in the enhanced look
// A second, diffuse contribution in linear light. Unlike the lens pass this
// uses DST_COLOR, keeping black lettering and shadows black on large panels.
constexpr float kWashGain = 4.0f;

std::string sdl_error(const char* what) {
    return std::string(what) + ": " + SDL_GetError();
}

void set3(float* dst, Vec3 v, float w = 0) {
    dst[0] = v.x;
    dst[1] = v.y;
    dst[2] = v.z;
    dst[3] = w;
}

std::uint32_t layer_bytes(std::uint32_t size) {
    return size * size * 4;
}

} // namespace

Result<void> GpuLights::create_polygons(const Formats& formats) {
    SDL_GPUShader* vs = make_shader(device_, shaders::kLightPolyVert, SDL_GPU_SHADERSTAGE_VERTEX);
    SDL_GPUShader* poly_fs = make_shader(device_, shaders::kLightPolyFrag, SDL_GPU_SHADERSTAGE_FRAGMENT);
    SDL_GPUShader* glow_fs =
        glow_ ? nullptr : make_shader(device_, shaders::kLightGlowFrag, SDL_GPU_SHADERSTAGE_FRAGMENT);
    auto release_shaders = [&] {
        for (auto* s : {vs, poly_fs, glow_fs}) {
            if (s) {
                SDL_ReleaseGPUShader(device_, s);
            }
        }
    };
    if (!vs || !poly_fs || (!glow_ && !glow_fs)) {
        const std::string error = sdl_error("SDL_CreateGPUShader (lights)");
        release_shaders();
        return make_error(error);
    }

    const SDL_GPUVertexBufferDescription buffer{0, sizeof(render::LightVertexGpu),
                                                SDL_GPU_VERTEXINPUTRATE_VERTEX, 0};
    using V = render::LightVertexGpu;
    const SDL_GPUVertexAttribute attributes[] = {
        {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(V, position)},
        {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_UINT, offsetof(V, light)},
        {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, offsetof(V, color)},
        {3, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(V, uv)},
        {4, 0, SDL_GPU_VERTEXELEMENTFORMAT_UINT, offsetof(V, layer)},
    };
    // result = source x what is there + what is there: what is there times (1 + source).
    SDL_GPUColorTargetDescription targets[3]{};
    targets[0].format = formats.hdr;
    targets[0].blend_state.enable_blend = true;
    targets[0].blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_DST_COLOR;
    targets[0].blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    targets[0].blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
    targets[0].blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
    targets[0].blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    targets[0].blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    targets[1].format = formats.distance;
    targets[1].blend_state.enable_color_write_mask = true;
    targets[1].blend_state.color_write_mask = 0;
    targets[2].format = formats.reflect; // lit polygons do not change what a surface reflects
    targets[2].blend_state.enable_color_write_mask = true;
    targets[2].blend_state.color_write_mask = 0;

    SDL_GPUGraphicsPipelineCreateInfo pi{};
    pi.vertex_shader = vs;
    pi.fragment_shader = poly_fs;
    pi.vertex_input_state.vertex_buffer_descriptions = &buffer;
    pi.vertex_input_state.num_vertex_buffers = 1;
    pi.vertex_input_state.vertex_attributes = attributes;
    pi.vertex_input_state.num_vertex_attributes = static_cast<Uint32>(std::size(attributes));
    pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pi.rasterizer_state.enable_depth_clip = true;
    pi.multisample_state.sample_count = formats.samples;
    pi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_GREATER_OR_EQUAL; // reversed depth
    pi.depth_stencil_state.enable_depth_test = true;
    pi.target_info.color_target_descriptions = targets;
    pi.target_info.num_color_targets = 3;
    pi.target_info.depth_stencil_format = formats.depth;
    pi.target_info.has_depth_stencil_target = true;
    auto* brighten = create_graphics_pipeline(device_, &pi);
    // Add the same flash directly to HDR, even over a completely black lens.
    targets[0].blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    auto* emissive = create_graphics_pipeline(device_, &pi);
    targets[0].blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_DST_COLOR;
    // result = source x what is there.
    targets[0].blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
    auto* darken = create_graphics_pipeline(device_, &pi);
    if (!glow_) {
        // Radiation quads: the resolved image only, no depth.
        targets[0].blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        pi.fragment_shader = glow_fs;
        pi.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
        pi.depth_stencil_state.enable_depth_test = false;
        pi.target_info.num_color_targets = 1;
        pi.target_info.has_depth_stencil_target = false;
        glow_ = create_graphics_pipeline(device_, &pi);
    }
    release_shaders();
    if (!brighten || !emissive || !darken || !glow_) {
        const auto error = make_error(sdl_error("SDL_CreateGPUGraphicsPipeline (lights)"));
        for (auto* pipeline : {brighten, emissive, darken}) {
            if (pipeline) SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
        }
        return error;
    }
    for (auto* pipeline : {brighten_, emissive_, darken_}) {
        if (pipeline) SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
    }
    brighten_ = brighten;
    emissive_ = emissive;
    darken_ = darken;
    return {};
}

Result<void> GpuLights::create(SDL_GPUDevice* device, const Formats& formats) {
    device_ = device;
    corona_vs_ = make_shader(device_, shaders::kCoronaVert, SDL_GPU_SHADERSTAGE_VERTEX);
    corona_fs_ = make_shader(device_, shaders::kCoronaFrag, SDL_GPU_SHADERSTAGE_FRAGMENT);
    corona_bloom_fs_ = make_shader(device_, shaders::kCoronaBloomFrag, SDL_GPU_SHADERSTAGE_FRAGMENT);
    if (!corona_vs_ || !corona_fs_ || !corona_bloom_fs_) {
        const std::string err = sdl_error("SDL_CreateGPUShader (coronas)");
        release();
        return make_error(err);
    }
    if (auto r = create_polygons(formats); !r) {
        release();
        return r;
    }

    SDL_GPUSamplerCreateInfo si{};
    si.min_filter = SDL_GPU_FILTER_LINEAR;
    si.mag_filter = SDL_GPU_FILTER_LINEAR;
    si.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
    si.address_mode_u = si.address_mode_v = si.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    si.max_lod = 1000;
    linear_ = SDL_CreateGPUSampler(device_, &si);
    si.min_filter = si.mag_filter = SDL_GPU_FILTER_NEAREST;
    si.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    si.max_lod = 0;
    nearest_ = SDL_CreateGPUSampler(device_, &si);

    corona_textures_.size = render::kCoronaTextureSize;
    corona_textures_.layers = render::kCoronaTextureLayers;
    lightmaps_.size = render::kLightmapTextureSize;
    lightmaps_.layers = render::kLightmapTextureLayers;
    for (Textures* t : {&corona_textures_, &lightmaps_}) {
        SDL_GPUTextureCreateInfo ci{};
        ci.type = SDL_GPU_TEXTURETYPE_2D_ARRAY;
        ci.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM; // display values, as the original blends
        ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
        ci.width = ci.height = t->size;
        ci.layer_count_or_depth = t->layers;
        ci.num_levels = static_cast<Uint32>(std::bit_width(t->size));
        t->array = SDL_CreateGPUTexture(device_, &ci);
        if (!t->array) {
            const std::string err = sdl_error("creating the light textures");
            release();
            return make_error(err);
        }
    }
    if (!ensure(texels_, render::kLightmapTextureLayers * kQuadTexels * kQuadTexels * 4,
                SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ, true)) {
        const std::string err = sdl_error("creating the lightmap buffer");
        release();
        return make_error(err);
    }
    if (!linear_ || !nearest_) {
        const std::string err = sdl_error("SDL_CreateGPUSampler (lights)");
        release();
        return make_error(err);
    }
    if (auto r = create_compute(); !r) {
        release();
        return r;
    }
    return {};
}

Result<void> GpuLights::create_compute() {
    expand_ = make_compute(device_, shaders::kClusterExpandComp);
    bin_ = make_compute(device_, shaders::kClusterBinComp);
    ground_ = make_compute(device_, shaders::kGroundBinComp);
    // The mesh shaders always have the grid's buffers bound, on or off.
    constexpr SDL_GPUBufferUsageFlags kGrid = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ |
                                              SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ |
                                              SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
    if (!expand_ || !bin_ || !ground_ || !ensure(live_, sizeof(LiveLightGpu), kGrid) ||
        !ensure(ground_counts_, 4, kGrid) || !ensure(ground_indices_, 4, kGrid)) {
        return make_error(sdl_error("creating the light grid"));
    }
    return {};
}

void GpuLights::release() {
    if (!device_) {
        return;
    }
    for (auto* p : {expand_, bin_, ground_}) {
        if (p) {
            SDL_ReleaseGPUComputePipeline(device_, p);
        }
    }
    expand_ = bin_ = ground_ = nullptr;
    for (auto* p : {brighten_, emissive_, darken_, glow_}) {
        if (p) {
            SDL_ReleaseGPUGraphicsPipeline(device_, p);
        }
    }
    for (auto& [format, p] : coronas_) {
        SDL_ReleaseGPUGraphicsPipeline(device_, p);
    }
    coronas_.clear();
    if (readback_fence_) {
        SDL_ReleaseGPUFence(device_, readback_fence_);
        readback_fence_ = nullptr;
    }
    if (readback_) {
        SDL_ReleaseGPUTransferBuffer(device_, readback_);
        readback_ = nullptr;
        readback_size_ = 0;
    }
    for (auto* s : {corona_vs_, corona_fs_, corona_bloom_fs_}) {
        if (s) {
            SDL_ReleaseGPUShader(device_, s);
        }
    }
    for (auto* s : {linear_, nearest_}) {
        if (s) {
            SDL_ReleaseGPUSampler(device_, s);
        }
    }
    for (auto* b :
         {&records_, &vertices_, &surfaces_, &rules_, &objects_, &blocks_, &surface_refs_, &extras_, &live_,
          &bounds_, &cluster_counts_, &cluster_indices_, &ground_counts_, &ground_indices_, &texels_}) {
        if (b->buffer) {
            SDL_ReleaseGPUBuffer(device_, b->buffer);
        }
        *b = {};
    }
    for (auto* t : {library_transfer_, transfer_}) {
        if (t) {
            SDL_ReleaseGPUTransferBuffer(device_, t);
        }
    }
    for (auto* t : {&corona_textures_, &lightmaps_}) {
        if (t->array) {
            SDL_ReleaseGPUTexture(device_, t->array);
        }
        *t = {};
    }
    device_ = nullptr;
}

bool GpuLights::ensure(Buffer& b, std::uint32_t bytes, SDL_GPUBufferUsageFlags usage, bool exact) {
    if (b.buffer && bytes <= b.capacity) {
        return true;
    }
    const std::uint32_t next_capacity = exact ? bytes : std::max<std::uint32_t>(bytes + bytes / 2, 64 * 1024);
    SDL_GPUBufferCreateInfo bi{};
    bi.usage = usage;
    bi.size = next_capacity;
    SDL_GPUBuffer* made = SDL_CreateGPUBuffer(device_, &bi);
    if (!made) {
        return false; // keep the previous buffer valid so later binds never pass null
    }
    if (b.buffer) {
        SDL_ReleaseGPUBuffer(device_, b.buffer);
    }
    b.buffer = made;
    b.capacity = next_capacity;
    return true;
}

namespace {
bool ensure_transfer(SDL_GPUDevice* device, SDL_GPUTransferBuffer*& buffer, std::uint32_t& capacity,
                     std::uint32_t needed) {
    if (buffer && needed <= capacity) {
        return true;
    }
    if (buffer) {
        SDL_ReleaseGPUTransferBuffer(device, buffer);
    }
    capacity = std::max<std::uint32_t>(needed + needed / 2, 64 * 1024);
    SDL_GPUTransferBufferCreateInfo ti{};
    ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    ti.size = capacity;
    buffer = SDL_CreateGPUTransferBuffer(device, &ti);
    if (!buffer) {
        capacity = 0;
    }
    return buffer != nullptr;
}
} // namespace

// The whole light table and vertex list, and the texture layers not uploaded yet. Happens when
// a prototype's lights are first seen.
Result<void> GpuLights::upload_library(SDL_GPUCommandBuffer* cmd, const render::LightLibrary& library) {
    const auto record_bytes =
        static_cast<std::uint32_t>(library.records().size() * sizeof(render::LightRecordGpu));
    const auto vertex_bytes =
        static_cast<std::uint32_t>(library.vertices().size() * sizeof(render::LightVertexGpu));
    struct Layers {
        Textures* textures;
        const std::vector<model::Image>* images;
        std::uint32_t count;
    };
    Layers layers[2] = {{&corona_textures_, &library.corona_images(), 0},
                        {&lightmaps_, &library.lightmap_images(), 0}};
    const auto surface_bytes =
        static_cast<std::uint32_t>(library.surfaces().size() * sizeof(render::SurfaceLightGpu));
    const auto rule_bytes =
        static_cast<std::uint32_t>(library.rules().size() * sizeof(render::LightRuleGpu));
    std::uint32_t bytes = record_bytes + vertex_bytes + surface_bytes + rule_bytes;
    for (Layers& l : layers) {
        const auto have = std::min(static_cast<std::uint32_t>(l.images->size()), l.textures->layers);
        l.count = have > l.textures->uploaded ? have - l.textures->uploaded : 0;
        bytes += l.count * layer_bytes(l.textures->size);
    }
    if (record_bytes == 0) {
        return {};
    }
    const std::uint32_t texel_layers = layers[1].count;
    const std::uint32_t texel_layer_bytes = kQuadTexels * kQuadTexels * 4;
    const std::uint32_t texel_bytes = texel_layers * texel_layer_bytes;
    bytes += texel_bytes;
    constexpr SDL_GPUBufferUsageFlags kTable =
        SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
    if (!ensure(records_, record_bytes, kTable) ||
        !ensure(surfaces_, std::max(surface_bytes, 1u), SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ) ||
        !ensure(vertices_, std::max(vertex_bytes, 1u), SDL_GPU_BUFFERUSAGE_VERTEX) ||
        !ensure(rules_, std::max(rule_bytes, 1u), kTable) ||
        !ensure_transfer(device_, library_transfer_, library_transfer_capacity_, bytes)) {
        return make_error(sdl_error("creating the light buffers"));
    }
    auto* p = static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(device_, library_transfer_, true));
    if (!p) {
        return make_error(sdl_error("SDL_MapGPUTransferBuffer"));
    }
    std::memcpy(p, library.records().data(), record_bytes);
    if (vertex_bytes) {
        std::memcpy(p + record_bytes, library.vertices().data(), vertex_bytes);
    }
    if (surface_bytes) {
        std::memcpy(p + record_bytes + vertex_bytes, library.surfaces().data(), surface_bytes);
    }
    if (rule_bytes) {
        std::memcpy(p + record_bytes + vertex_bytes + surface_bytes, library.rules().data(), rule_bytes);
    }
    std::uint32_t at = record_bytes + vertex_bytes + surface_bytes + rule_bytes;
    for (const Layers& l : layers) {
        for (std::uint32_t i = 0; i < l.count; ++i, at += layer_bytes(l.textures->size)) {
            const model::Image& image = (*l.images)[l.textures->uploaded + i];
            if (image.rgba.size() == layer_bytes(l.textures->size)) {
                std::memcpy(p + at, image.rgba.data(), image.rgba.size());
            }
        }
    }
    const std::uint32_t texel_at = at;
    static_assert(render::kLightmapTextureSize == 2 * kQuadTexels);
    for (std::uint32_t i = 0; i < texel_layers; ++i) {
        const model::Image& image = library.lightmap_images()[lightmaps_.uploaded + i];
        if (image.rgba.size() != layer_bytes(lightmaps_.size)) {
            continue;
        }
        std::uint8_t* out = p + texel_at + i * texel_layer_bytes;
        for (std::uint32_t y = 0; y < kQuadTexels; ++y) {
            for (std::uint32_t x = 0; x < kQuadTexels; ++x) {
                for (std::uint32_t c = 0; c < 4; ++c) {
                    const auto from = [&](std::uint32_t dx, std::uint32_t dy) {
                        return std::uint32_t{image.rgba[((2 * y + dy) * lightmaps_.size + 2 * x + dx) * 4 + c]};
                    };
                    out[(y * kQuadTexels + x) * 4 + c] =
                        static_cast<std::uint8_t>((from(0, 0) + from(1, 0) + from(0, 1) + from(1, 1) + 2) / 4);
                }
            }
        }
    }
    SDL_UnmapGPUTransferBuffer(device_, library_transfer_);

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    if (texel_bytes) {
        // Before the loop below moves `uploaded`.
        const SDL_GPUTransferBufferLocation from{library_transfer_, texel_at};
        const SDL_GPUBufferRegion to{texels_.buffer, lightmaps_.uploaded * texel_layer_bytes, texel_bytes};
        SDL_UploadToGPUBuffer(copy, &from, &to, false);
    }
    SDL_GPUTransferBufferLocation src{library_transfer_, 0};
    SDL_GPUBufferRegion dst{records_.buffer, 0, record_bytes};
    SDL_UploadToGPUBuffer(copy, &src, &dst, true);
    if (vertex_bytes) {
        src.offset = record_bytes;
        dst = {vertices_.buffer, 0, vertex_bytes};
        SDL_UploadToGPUBuffer(copy, &src, &dst, true);
    }
    if (surface_bytes) {
        src.offset = record_bytes + vertex_bytes;
        dst = {surfaces_.buffer, 0, surface_bytes};
        SDL_UploadToGPUBuffer(copy, &src, &dst, true);
    }
    if (rule_bytes) {
        src.offset = record_bytes + vertex_bytes + surface_bytes;
        dst = {rules_.buffer, 0, rule_bytes};
        SDL_UploadToGPUBuffer(copy, &src, &dst, true);
    }
    at = record_bytes + vertex_bytes + surface_bytes + rule_bytes;
    for (Layers& l : layers) {
        for (std::uint32_t i = 0; i < l.count; ++i, at += layer_bytes(l.textures->size)) {
            SDL_GPUTextureTransferInfo from{};
            from.transfer_buffer = library_transfer_;
            from.offset = at;
            SDL_GPUTextureRegion to{};
            to.texture = l.textures->array;
            to.layer = l.textures->uploaded + i;
            to.w = to.h = l.textures->size;
            to.d = 1;
            SDL_UploadToGPUTexture(copy, &from, &to, false);
        }
        l.textures->uploaded += l.count;
        l.textures->dirty = l.textures->dirty || l.count > 0;
    }
    SDL_EndGPUCopyPass(copy);
    for (const Layers& l : layers) {
        if (l.textures->dirty) {
            SDL_GenerateMipmapsForGPUTexture(cmd, l.textures->array);
            l.textures->dirty = false;
        }
    }
    return {};
}

Result<void> GpuLights::upload(SDL_GPUCommandBuffer* cmd, const render::LightFrame* frame,
                               const LightCamera& camera, std::span<const LiveLightGpu> extras, bool volume) {
    frame_ = nullptr;
    clustered_ = volume_ = false;
    draws_ = corona_slots_ = 0;
    if (!device_ || !frame || frame->empty()) {
        return {};
    }
    const render::LightLibrary& library = *frame->library;
    if (library.id() != library_id_) {
        library_id_ = library.id();
        version_ = 0;
        corona_textures_.uploaded = lightmaps_.uploaded = 0;
    }
    if (version_ != library.version()) {
        if (auto r = upload_library(cmd, library); !r) {
            return r;
        }
        version_ = library.version();
    }
    const bool grid = frame->enhanced && !frame->surface_lights.empty();
    const auto bytes_of = [](const auto& v) {
        return static_cast<std::uint32_t>(v.size() * sizeof(*v.data()));
    };
    struct Part {
        Buffer* buffer;
        const void* data;
        std::uint32_t bytes;
        SDL_GPUBufferUsageFlags usage;
    };
    constexpr SDL_GPUBufferUsageFlags kBoth =
        SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
    const Part parts[] = {
        {&objects_, frame->objects.data(), bytes_of(frame->objects), kBoth},
        {&blocks_, frame->blocks.data(), bytes_of(frame->blocks), SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ},
        {&surface_refs_, frame->surface_lights.data(), grid ? bytes_of(frame->surface_lights) : 0,
         SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ},
        {&extras_, extras.data(), grid ? bytes_of(extras) : 0, SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ}};
    std::uint32_t total = 0;
    for (const Part& part : parts) {
        total += part.bytes;
        if (!ensure(*part.buffer, std::max(part.bytes, 1u), part.usage)) {
            return make_error(sdl_error("creating the light frame buffers"));
        }
    }
    if (!ensure_transfer(device_, transfer_, transfer_capacity_, total)) {
        return make_error(sdl_error("creating the light frame buffers"));
    }
    auto* p = static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(device_, transfer_, true));
    if (!p) {
        return make_error(sdl_error("SDL_MapGPUTransferBuffer"));
    }
    std::uint32_t at = 0;
    for (const Part& part : parts) {
        if (part.bytes) {
            std::memcpy(p + at, part.data, part.bytes);
            at += part.bytes;
        }
    }
    SDL_UnmapGPUTransferBuffer(device_, transfer_);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    at = 0;
    for (const Part& part : parts) {
        if (part.bytes) {
            const SDL_GPUTransferBufferLocation src{transfer_, at};
            const SDL_GPUBufferRegion dst{part.buffer->buffer, 0, part.bytes};
            SDL_UploadToGPUBuffer(copy, &src, &dst, true);
            at += part.bytes;
        }
    }
    SDL_EndGPUCopyPass(copy);
    frame_ = frame;
    camera_ = camera;

    if (grid) {
        surface_threads_ = static_cast<std::uint32_t>(frame->surface_lights.size());
        // The lists hold 16-bit numbers.
        threads_ = std::min(surface_threads_ + static_cast<std::uint32_t>(extras.size()), 65536u);
        constexpr SDL_GPUBufferUsageFlags kGrid = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ |
                                                  SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ |
                                                  SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
        ground_shape_ = render::ground_grid_shape(frame->objects);
        if (!ensure(live_, threads_ * static_cast<std::uint32_t>(sizeof(LiveLightGpu)), kGrid) ||
            !ensure(bounds_, threads_ * kLightBoundsBytes, kGrid) ||
            !ensure(ground_counts_, ground_shape_.cells() * 4, kGrid, true) ||
            !ensure(ground_indices_, ground_shape_.cells() * kGroundCapacity * 2, kGrid, true)) {
            return make_error(sdl_error("creating the light grid"));
        }
        clustered_ = true;
    }
    if (grid && volume) {
        // Stay within 8 MB for counts and indices even at very large resolutions.
        constexpr auto max_tiles = 8'000'000u / (kClusterSlices * (1 + kClusterCapacity) * 4);
        // Find the smallest tile within budget instead of doubling both axes
        // when a resolution is only just over the limit.
        const auto tiles = [](std::uint32_t extent, std::uint32_t size) {
            return extent / size + (extent % size != 0 ? 1u : 0u);
        };
        const auto fits = [&](std::uint32_t size) {
            return std::uint64_t{tiles(camera.width, size)} * tiles(camera.height, size) <= max_tiles;
        };
        tile_size_ = 64;
        if (!fits(tile_size_)) {
            auto upper = std::max(camera.width, camera.height);
            while (tile_size_ < upper) {
                const auto mid = tile_size_ + (upper - tile_size_) / 2;
                if (fits(mid)) upper = mid;
                else tile_size_ = mid + 1;
            }
        }
        tiles_x_ = tiles(camera.width, tile_size_);
        tiles_y_ = tiles(camera.height, tile_size_);
        const std::uint32_t clusters = tiles_x_ * tiles_y_ * kClusterSlices;
        constexpr SDL_GPUBufferUsageFlags kGrid = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ |
                                                  SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
        if (!ensure(cluster_counts_, clusters * 4, kGrid, true) || // as large as the screen needs
            !ensure(cluster_indices_, clusters * kClusterCapacity * 4, kGrid, true)) {
            return make_error(sdl_error("creating the fog's light grid"));
        }
        volume_ = true;
    }
    return {};
}

static_assert(render::kRayVehicles == 12, "RAY_VEHICLES in shaders/cluster_common.glsl");

void GpuLights::record_clusters(SDL_GPUCommandBuffer* cmd,
                                const std::array<Vec4, render::kRayVehicles>& links, float headlight_fog) {
    if (!clustered_) {
        return;
    }
    const auto written_to = [](SDL_GPUBuffer* buffer) {
        SDL_GPUStorageBufferReadWriteBinding b{};
        b.buffer = buffer;
        b.cycle = false; // only the GPU touches them, in order: one copy, not one per frame under way
        return b;
    };
    struct {
        std::uint32_t tiles[4];
        float slices[4];
        float pixels[4];
        std::array<Vec4, render::kRayVehicles> ray_links;
    } grid{{tiles_x_, tiles_y_, surface_threads_, threads_},
           {kClusterNear, kClusterScale, camera_.focal, static_cast<float>(tile_size_)},
           {static_cast<float>(camera_.width), static_cast<float>(camera_.height),
            static_cast<float>(ground_shape_.packed()),
            frame_->original_headlights ? -1.0f : headlight_fog}, links};
    const SDL_GPUStorageBufferReadWriteBinding lit[2] = {written_to(live_.buffer),
                                                         written_to(bounds_.buffer)};
    if (SDL_GPUComputePass* pass = SDL_BeginGPUComputePass(cmd, nullptr, 0, lit, 2)) {
        SDL_BindGPUComputePipeline(pass, expand_);
        SDL_GPUBuffer* read[6] = {objects_.buffer,  records_.buffer,        rules_.buffer,
                                  surfaces_.buffer, surface_refs_.buffer, extras_.buffer};
        SDL_BindGPUComputeStorageBuffers(pass, 0, read, 6);
        const LightViewUniforms view = view_uniforms();
        SDL_PushGPUComputeUniformData(cmd, 0, &view, sizeof(view));
        SDL_PushGPUComputeUniformData(cmd, 1, &grid, sizeof(grid));
        SDL_DispatchGPUCompute(pass, (threads_ + 63) / 64, 1, 1);
        SDL_EndGPUComputePass(pass);
    }
    // Passes of their own: the bounds must be written before they are read.
    const auto fill = [&](SDL_GPUComputePipeline* pipeline, const Buffer& counts, const Buffer& indices,
                          std::uint32_t across, std::uint32_t down) {
        const SDL_GPUStorageBufferReadWriteBinding lists[2] = {written_to(counts.buffer),
                                                               written_to(indices.buffer)};
        if (SDL_GPUComputePass* pass = SDL_BeginGPUComputePass(cmd, nullptr, 0, lists, 2)) {
            SDL_BindGPUComputePipeline(pass, pipeline);
            SDL_BindGPUComputeStorageBuffers(pass, 0, &bounds_.buffer, 1);
            SDL_PushGPUComputeUniformData(cmd, 0, &grid, sizeof(grid));
            SDL_DispatchGPUCompute(pass, across, down, 1);
            SDL_EndGPUComputePass(pass);
        }
    };
    fill(ground_, ground_counts_, ground_indices_, ground_shape_.across() / kGroundBlock,
         ground_shape_.down() / kGroundBlock);
    if (volume_) {
        fill(bin_, cluster_counts_, cluster_indices_, tiles_x_, tiles_y_);
    }
}

ClusterStats GpuLights::read_clusters() {
    if (readback_fence_) {
        if (!SDL_QueryGPUFence(device_, readback_fence_)) {
            return cluster_stats_;
        }
        SDL_ReleaseGPUFence(device_, readback_fence_);
        readback_fence_ = nullptr;
        if (const auto* counts =
                static_cast<const std::uint32_t*>(SDL_MapGPUTransferBuffer(device_, readback_, false))) {
            ClusterStats s;
            s.clusters = readback_counts_;
            s.capacity = kGroundCapacity;
            for (std::uint32_t i = 0; i < readback_counts_; ++i) {
                s.lit += counts[i] > 0 ? 1 : 0;
                s.full += counts[i] > kGroundCapacity ? 1 : 0;
                s.most = std::max(s.most, counts[i]);
            }
            cluster_stats_ = s;
            SDL_UnmapGPUTransferBuffer(device_, readback_);
        }
    }
    if (!clustered_) {
        cluster_stats_ = {};
        return cluster_stats_;
    }
    const std::uint32_t bytes = ground_shape_.cells() * 4;
    if (bytes > readback_size_) {
        if (readback_) {
            SDL_ReleaseGPUTransferBuffer(device_, readback_);
        }
        SDL_GPUTransferBufferCreateInfo ti{};
        ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
        ti.size = bytes;
        readback_ = SDL_CreateGPUTransferBuffer(device_, &ti);
        readback_size_ = readback_ ? bytes : 0;
    }
    SDL_GPUCommandBuffer* cmd = readback_ ? SDL_AcquireGPUCommandBuffer(device_) : nullptr;
    if (!cmd) {
        return cluster_stats_;
    }
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    const SDL_GPUBufferRegion from{ground_counts_.buffer, 0, bytes};
    const SDL_GPUTransferBufferLocation to{readback_, 0};
    SDL_DownloadFromGPUBuffer(copy, &from, &to);
    SDL_EndGPUCopyPass(copy);
    readback_fence_ = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    readback_counts_ = bytes / 4;
    return cluster_stats_;
}

void GpuLights::bind_clusters(SDL_GPURenderPass* pass) const {
    SDL_GPUBuffer* grid[3] = {live_.buffer, ground_counts_.buffer, ground_indices_.buffer};
    SDL_BindGPUFragmentStorageBuffers(pass, 0, grid, 3);
    // After lighting.glsl's ray occlusion, slot 3.
    SDL_BindGPUFragmentStorageBuffers(pass, 4, &texels_.buffer, 1);
}

void GpuLights::bind_clusters_vertex(SDL_GPURenderPass* pass) const {
    SDL_GPUBuffer* grid[3] = {live_.buffer, ground_counts_.buffer, ground_indices_.buffer};
    SDL_BindGPUVertexStorageBuffers(pass, 0, grid, 3);
}

void GpuLights::bind_volume(SDL_GPURenderPass* pass) const {
    // Without the grid the fog reads none of it, but its slots must be bound.
    SDL_GPUBuffer* grid[3] = {live_.buffer, volume_ ? cluster_counts_.buffer : ground_counts_.buffer,
                              volume_ ? cluster_indices_.buffer : ground_indices_.buffer};
    SDL_BindGPUFragmentStorageBuffers(pass, 0, grid, 3);
}

void GpuLights::push_view(SDL_GPUCommandBuffer* cmd) const {
    const LightViewUniforms u = view_uniforms();
    SDL_PushGPUVertexUniformData(cmd, 0, &u, sizeof(u));
}

LightViewUniforms GpuLights::view_uniforms() const {
    LightViewUniforms u{};
    u.view_projection = camera_.view_projection;
    set3(u.eye, camera_.eye);
    set3(u.cam_right, camera_.right);
    set3(u.cam_up, camera_.up);
    u.clock[0] = frame_->time;
    u.clock[1] = frame_->frame_time;
    u.clock[2] = frame_->night ? (frame_->windows_replaced ? 2.0f : 1.0f) : 0.0f; // 2: no random windows
    u.clock[3] = frame_->flash_speed;
    u.pull[0] = kPolygonPull;
    u.pull[1] = kPolygonPullUnits;
    u.pull[2] = frame_->beacons_on ? 1.0f : 0.0f;
    u.fog_range[0] = camera_.fog_start;
    u.fog_range[1] = camera_.fog_end;
    u.screen[0] = 1.0f / static_cast<float>(std::max(camera_.width, 1u));
    u.screen[1] = 1.0f / static_cast<float>(std::max(camera_.height, 1u));
    return u;
}

void GpuLights::push_pixel(SDL_GPUCommandBuffer* cmd, int kind) const {
    PixelUniforms u{};
    set3(u.eye, camera_.eye);
    u.fog_range[0] = camera_.fog_start;
    u.fog_range[1] = camera_.fog_end;
    u.screen[0] = 1.0f / static_cast<float>(std::max(camera_.width, 1u));
    u.screen[1] = 1.0f / static_cast<float>(std::max(camera_.height, 1u));
    u.screen[2] = kind == kDarken ? 1.0f : 0.0f;
    u.screen[3] = kind == kEmissive ? kEmissivePeakRadiance : kind == kWash ? kWashGain : 0.0f;
    SDL_PushGPUFragmentUniformData(cmd, 0, &u, sizeof(u));
}

// One instanced draw per prototype whose set has vertices of `kind`.
void GpuLights::draw_ranges(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass, int kind) {
    for (const render::LightDraw& d : frame_->draws) {
        const render::LightSetRange& s = frame_->library->set(d.set);
        const std::uint32_t emit = frame_->enhanced ? s.emissive_count : 0;
        const std::uint32_t first = kind == kBrighten || kind == kWash ? s.brighten_first + emit
                                    : kind == kEmissive ? s.brighten_first
                                    : kind == kDarken   ? s.darken_first
                                                        : s.glow_first;
        const std::uint32_t count = kind == kBrighten   ? s.brighten_count - emit
                                    : kind == kEmissive ? emit
                                    : kind == kWash     ? s.wash_count
                                    : kind == kDarken   ? s.darken_count
                                    : frame_->enhanced
                                        ? s.glow_kept + (frame_->original_headlights ? s.glow_head : 0)
                                        : s.glow_count;
        const bool far = kind == kGlow && d.far && s.far_count > 0;
        if (count == 0 && !far) {
            continue;
        }
        const std::uint32_t uniform[4] = {d.first_object, kind == kGlow ? 1u : 0u, 0, 0};
        SDL_PushGPUVertexUniformData(cmd, 1, uniform, sizeof(uniform));
        if (count > 0) {
            SDL_DrawGPUPrimitives(pass, count, d.count, first, 0);
            ++draws_;
        }
        if (far) { // too small for surface lights: the lamps' glow on the ground
            SDL_DrawGPUPrimitives(pass, s.far_count, d.count, s.far_first, 0);
            ++draws_;
        }
    }
}

void GpuLights::record_polygons(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass) {
    if (!frame_ || !(frame_->parts & render::kLightPolygons)) {
        return;
    }
    SDL_GPUGraphicsPipeline* pipelines[] = {brighten_, emissive_, brighten_, darken_};
    bool any[kGlow] = {};
    for (const render::LightDraw& d : frame_->draws) {
        const render::LightSetRange& s = frame_->library->set(d.set);
        const std::uint32_t emit = frame_->enhanced ? s.emissive_count : 0;
        any[kBrighten] |= s.brighten_count > emit;
        any[kEmissive] |= emit > 0;
        any[kWash] |= frame_->enhanced && s.wash_count > 0;
        any[kDarken] |= s.darken_count > 0;
    }
    for (int kind : {kBrighten, kEmissive, kWash, kDarken}) {
        if (!any[kind]) {
            continue;
        }
        SDL_BindGPUGraphicsPipeline(pass, pipelines[kind]);
        push_view(cmd);
        push_pixel(cmd, kind);
        const SDL_GPUBufferBinding vb{vertices_.buffer, 0};
        SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
        SDL_GPUBuffer* storage[3] = {objects_.buffer, records_.buffer, rules_.buffer};
        SDL_BindGPUVertexStorageBuffers(pass, 0, storage, 3);
        const SDL_GPUTextureSamplerBinding maps{lightmaps_.array, linear_};
        SDL_BindGPUFragmentSamplers(pass, 0, &maps, 1);
        draw_ranges(cmd, pass, kind);
    }
}

void GpuLights::record_glow(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* hdr, SDL_GPUTexture* distance) {
    if (!frame_ || !(frame_->parts & render::kLightRadiation) ||
        std::none_of(frame_->draws.begin(), frame_->draws.end(), [&](const render::LightDraw& d) {
            const render::LightSetRange& set = frame_->library->set(d.set);
            const std::uint32_t head = frame_->original_headlights ? set.glow_head : 0;
            return (frame_->enhanced ? set.glow_kept + head : set.glow_count) > 0 ||
                   (d.far && set.far_count > 0);
        })) {
        return;
    }
    SDL_GPUColorTargetInfo color{};
    color.texture = hdr;
    color.load_op = SDL_GPU_LOADOP_LOAD;
    color.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color, 1, nullptr);
    if (!pass) {
        return;
    }
    const SDL_GPUViewport vp{0, 0, static_cast<float>(camera_.width), static_cast<float>(camera_.height),
                             0, 1};
    SDL_SetGPUViewport(pass, &vp);
    SDL_BindGPUGraphicsPipeline(pass, glow_);
    push_view(cmd);
    push_pixel(cmd, kGlow);
    const SDL_GPUBufferBinding vb{vertices_.buffer, 0};
    SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
    SDL_GPUBuffer* storage[3] = {objects_.buffer, records_.buffer, rules_.buffer};
    SDL_BindGPUVertexStorageBuffers(pass, 0, storage, 3);
    const SDL_GPUTextureSamplerBinding maps[2] = {{lightmaps_.array, linear_}, {distance, nearest_}};
    SDL_BindGPUFragmentSamplers(pass, 0, maps, 2);
    draw_ranges(cmd, pass, kGlow);
    SDL_EndGPURenderPass(pass);
}

SDL_GPUGraphicsPipeline* GpuLights::corona_pipeline(SDL_GPUTextureFormat format, bool bloom) {
    // The bloom's format is none a picture is drawn in, so the format tells the two apart.
    for (auto& [f, p] : coronas_) {
        if (f == format) {
            return p;
        }
    }
    // Added to the picture: the shader has applied the texture's alpha.
    SDL_GPUColorTargetDescription color{};
    color.format = format;
    color.blend_state.enable_blend = true;
    color.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    color.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    color.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
    color.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
    color.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    color.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    SDL_GPUGraphicsPipelineCreateInfo pi{};
    pi.vertex_shader = corona_vs_;
    pi.fragment_shader = bloom ? corona_bloom_fs_ : corona_fs_;
    pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pi.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
    pi.target_info.color_target_descriptions = &color;
    pi.target_info.num_color_targets = 1;
    SDL_GPUGraphicsPipeline* p = create_graphics_pipeline(device_, &pi);
    if (p) {
        coronas_.emplace_back(format, p);
    }
    return p;
}

Result<void> GpuLights::record_coronas(SDL_GPUCommandBuffer* cmd, SDL_GPURenderPass* pass,
                                       SDL_GPUTexture* distance, SDL_GPUTextureFormat format, bool bloom) {
    if (!frame_ || !(frame_->parts & render::kLightCoronas) || frame_->blocks.empty()) {
        return {};
    }
    SDL_GPUGraphicsPipeline* pipeline = corona_pipeline(format, bloom);
    if (!pipeline) {
        return make_error(sdl_error("creating the corona pipeline"));
    }
    SDL_BindGPUGraphicsPipeline(pass, pipeline);
    push_view(cmd);
    const SDL_GPUTextureSamplerBinding scene{distance, nearest_};
    SDL_BindGPUVertexSamplers(pass, 0, &scene, 1);
    SDL_GPUBuffer* storage[4] = {objects_.buffer, records_.buffer, rules_.buffer, blocks_.buffer};
    SDL_BindGPUVertexStorageBuffers(pass, 0, storage, 4);
    const SDL_GPUTextureSamplerBinding maps{corona_textures_.array, linear_};
    SDL_BindGPUFragmentSamplers(pass, 0, &maps, 1);
    const auto slots = static_cast<std::uint32_t>(frame_->blocks.size()) * render::kLightBlock;
    SDL_DrawGPUPrimitives(pass, 6, slots, 0, 0);
    corona_slots_ = slots;
    ++draws_;
    return {};
}

std::uint32_t GpuLights::memory() const {
    std::uint32_t bytes = 0;
    for (const Buffer* b :
         {&records_, &vertices_, &surfaces_, &rules_, &objects_, &blocks_, &surface_refs_, &extras_, &live_,
          &bounds_, &cluster_counts_, &cluster_indices_, &ground_counts_, &ground_indices_, &texels_}) {
        bytes += b->capacity;
    }
    for (const Textures* t : {&corona_textures_, &lightmaps_}) {
        bytes += layer_bytes(t->size) * t->layers / 3 * 4; // with mipmaps
    }
    return bytes;
}

} // namespace oe::drivers
