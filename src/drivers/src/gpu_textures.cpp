#include "sdl_gpu_renderer.hpp"

namespace oe::drivers::sdl_gpu {

namespace {

constexpr std::uint32_t kStreamFrom = 256; // smaller textures stay whole
constexpr std::uint32_t kStreamStart = 64; // the size a streamed texture starts with

std::optional<SDL_GPUTextureFormat> gpu_format(model::PixelFormat format, bool srgb) {
    switch (format) {
    case model::PixelFormat::Rgba8:
        return srgb ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    case model::PixelFormat::Bc1:
        return srgb ? SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM_SRGB : SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM;
    case model::PixelFormat::Bc2:
        return srgb ? SDL_GPU_TEXTUREFORMAT_BC2_RGBA_UNORM_SRGB : SDL_GPU_TEXTUREFORMAT_BC2_RGBA_UNORM;
    case model::PixelFormat::Bc3:
        return srgb ? SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM_SRGB : SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM;
    case model::PixelFormat::Bc5:
        return SDL_GPU_TEXTUREFORMAT_BC5_RG_UNORM; // data, never sRGB
    case model::PixelFormat::Bc7:
        return srgb ? SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM_SRGB : SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM;
    case model::PixelFormat::R16:
        break;
    }
    return std::nullopt;
}

} // namespace

Result<std::uint32_t> SdlGpuRenderer::create_streamed_texture(std::shared_ptr<render::TextureSource> source,
                                                              bool srgb) {
    const model::Texture& shape = source->shape();
    const std::uint32_t size = std::max(shape.width, shape.height);
    const auto small = source->small();
    if (size < kStreamFrom || shape.mip_levels < 2 || !small ||
        render::texture_bytes_from(*small, 0) > small->data.size()) {
        const auto all = source->fetch(true);
        return all ? create_texture(*all, srgb) : Result<std::uint32_t>(make_error("texture cannot be read"));
    }
    std::uint32_t start = 0;
    while ((size >> start) > kStreamStart) {
        ++start;
    }
    const std::uint32_t kept = shape.mip_levels - small->mip_levels; // the first level always in memory
    start = std::max(render::usable_texture_level(shape, start), kept);
    auto handle = create_texture(render::texture_from_level(small, start - kept), srgb);
    if (!handle) {
        return handle;
    }
    StreamedTexture s;
    s.handle = *handle;
    s.format = *gpu_format(shape.format, srgb);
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
            if (mat >= m.materials.size()) {
                continue;
            }
            const render::Material& used = m.materials[mat];
            const float repeat = k < m.texture_size.size() ? m.texture_size[k] : 0.0f;
            // The data maps are seen as large as the colour, unless their UVs are scaled.
            const float across = std::max({std::abs(used.maps.uv.x), std::abs(used.maps.uv.y), 1e-3f});
            const std::pair<std::uint32_t, float> bound[] = {
                {used.texture, 1.0f}, {used.maps.surface, 1.0f / across}, {used.maps.response, 1.0f / across}};
            for (const auto& [handle, uv_scale] : bound) {
                if (handle >= streamed_of_.size() || streamed_of_[handle] < 0) {
                    continue;
                }
                StreamedTexture& s = streamed_[static_cast<std::size_t>(streamed_of_[handle])];
                // Twice the pixels: surfaces seen at a slant and detail in part of the texture.
                const std::uint32_t level =
                    repeat > 0 ? render::wanted_texture_level(std::max(s.source->shape().width, s.source->shape().height),
                                                              repeat * best * 2.0f * uv_scale)
                               : 0;
                if (s.used != stream_frame_) {
                    s.used = stream_frame_;
                    s.wanted = s.lowest;
                }
                s.wanted = std::min(s.wanted, render::usable_texture_level(s.source->shape(), level));
            }
        }
    }
    const bool wait = upload_limit == UINT64_MAX;
    // Few at a time are read in advance, so that a fast camera leaves no long queue of old wishes
    // and a high-resolution photo does not hold every full-size texture in RAM at once.
    constexpr std::size_t kFetchAtOnce = 24;
    std::size_t fetching = 0;
    for (StreamedTexture& s : streamed_) {
        const bool wanted = s.used == stream_frame_ && s.wanted < s.resident;
        if (s.fetching && !wanted) {
            s.fetching = !s.source->fetch(false); // no longer needed: takes and drops what was read
        }
        fetching += s.fetching;
    }
    std::size_t next_prepare = 0;
    std::size_t prepared = 0;
    const auto prepare_ahead = [&](std::size_t from) {
        if (next_prepare < from) {
            next_prepare = from;
        }
        while (prepared < kFetchAtOnce && next_prepare < streamed_.size()) {
            StreamedTexture& t = streamed_[next_prepare++];
            if (t.used == stream_frame_ && t.wanted < t.resident) {
                t.source->prepare();
                ++prepared;
            }
        }
    };
    std::uint64_t uploaded = 0;
    for (std::size_t i = 0; i < streamed_.size(); ++i) {
        StreamedTexture& s = streamed_[i];
        if (s.used != stream_frame_ || s.wanted >= s.resident || uploaded >= upload_limit ||
            (!wait && !s.fetching && fetching >= kFetchAtOnce)) {
            continue;
        }
        if (wait) {
            prepare_ahead(i);
            if (prepared > 0) {
                --prepared;
            }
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
        } else if (wait) {
            // Do not leave a prepared full-size texture stranded in RAM when it did not fit.
            s.fetching = !s.source->fetch(false);
        }
        if (s.fetching && !was_fetching) {
            ++fetching;
        }
    }
    stream_settled_ = uploaded == 0 && fetching == 0;
}

Result<std::uint32_t> SdlGpuRenderer::create_texture(const model::Texture& texture, bool srgb) {
    const auto known = gpu_format(texture.format, srgb);
    if (!known) {
        return make_error("unsupported texture format");
    }
    const SDL_GPUTextureFormat format = *known;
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

} // namespace oe::drivers::sdl_gpu
