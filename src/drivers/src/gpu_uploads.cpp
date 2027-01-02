#include "sdl_gpu_renderer.hpp"

namespace oe::drivers::sdl_gpu {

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
        dead_ui_images_.push_back(*it); // widgets of this frame may show it still: debug_ui_begin() frees it
        ui_images_.erase(it);
    }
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
        material_maps_used_ |= m.maps.used();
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
    const std::uint32_t next_capacity = std::max<std::uint32_t>(needed + needed / 2, 64 * 1024);
    SDL_GPUBufferCreateInfo bi{};
    bi.usage = usage;
    bi.size = next_capacity;
    SDL_GPUBuffer* made = SDL_CreateGPUBuffer(device_, &bi);
    if (!made) {
        return false;
    }
    if (buffer) {
        SDL_ReleaseGPUBuffer(device_, buffer);
    }
    buffer = made;
    capacity = next_capacity;
    return true;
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

} // namespace oe::drivers::sdl_gpu
