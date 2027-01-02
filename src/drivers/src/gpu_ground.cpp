#include "sdl_gpu_renderer.hpp"

namespace oe::drivers::sdl_gpu {

namespace {

bool same_bytes(const std::vector<std::uint8_t>& held, const std::uint8_t* given, std::size_t n) {
    if (held.size() != n) {
        return false;
    }
    if (!given) {
        return std::all_of(held.begin(), held.end(), [](std::uint8_t b) { return b == 0; });
    }
    return n == 0 || std::memcmp(held.data(), given, n) == 0;
}

} // namespace

// Renews one of the ground weather's textures when the bytes it should show are not the ones it
// holds (the sim sends new grids about every 2 s).
// Null bytes are zeros; no bytes at all make a 1 x 1 texture of zeros, which the shader never reads.
void SdlGpuRenderer::upload_ground_texture(SDL_GPUCommandBuffer* cmd, GroundTexture& t, std::uint32_t width,
                                           std::uint32_t height, const std::uint8_t* r, const std::uint8_t* g,
                                           bool& any_r, bool& any_g, const std::uint8_t* b) {
    if (!r && !g && !b) {
        width = height = 1;
    }
    const std::size_t n = std::size_t{width} * height;
    if (n == 0 || n > (1u << 22)) {
        return;
    }
    if (t.texture && t.width == width && t.height == height && same_bytes(t.held_r, r, n) &&
        same_bytes(t.held_g, g, n) && same_bytes(t.held_b, b, n)) {
        return;
    }
    if (!t.texture || t.width != width || t.height != height) {
        SDL_GPUTextureCreateInfo ci{};
        ci.type = SDL_GPU_TEXTURETYPE_2D;
        ci.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        ci.width = width;
        ci.height = height;
        ci.layer_count_or_depth = 1;
        ci.num_levels = 1;
        SDL_GPUTexture* made = SDL_CreateGPUTexture(device_, &ci);
        if (!made) {
            return; // keeps what it had
        }
        if (t.texture) {
            SDL_ReleaseGPUTexture(device_, t.texture); // SDL keeps it alive while frames use it
        }
        t.texture = made;
        t.width = width;
        t.height = height;
    }
    SDL_GPUTransferBufferCreateInfo ti{};
    ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    ti.size = static_cast<Uint32>(n * 4);
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(device_, &ti);
    auto* p = tb ? static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(device_, tb, false)) : nullptr;
    if (!p) {
        if (tb) {
            SDL_ReleaseGPUTransferBuffer(device_, tb);
        }
        return;
    }
    any_r = any_g = false;
    for (std::size_t i = 0; i < n; ++i) {
        p[i * 4] = r ? r[i] : 0;
        p[i * 4 + 1] = g ? g[i] : 0;
        p[i * 4 + 2] = b ? b[i] : 0;
        p[i * 4 + 3] = 255;
        any_r |= p[i * 4] != 0;
        any_g |= p[i * 4 + 1] != 0;
    }
    SDL_UnmapGPUTransferBuffer(device_, tb);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureTransferInfo src{};
    src.transfer_buffer = tb;
    SDL_GPUTextureRegion dst{};
    dst.texture = t.texture;
    dst.w = width;
    dst.h = height;
    dst.d = 1;
    SDL_UploadToGPUTexture(copy, &src, &dst, true);
    SDL_EndGPUCopyPass(copy);
    SDL_ReleaseGPUTransferBuffer(device_, tb); // SDL keeps it until the copy is done
    t.held_r.assign(r ? r : nullptr, r ? r + n : nullptr);
    if (!r) {
        t.held_r.assign(n, 0);
    }
    t.held_g.assign(g ? g : nullptr, g ? g + n : nullptr);
    if (!g) {
        t.held_g.assign(n, 0);
    }
    t.held_b.assign(b ? b : nullptr, b ? b + n : nullptr);
    if (!b) {
        t.held_b.assign(n, 0);
    }
}

// An array of square RGBA8 textures that is filled once and never changes.
SDL_GPUTexture* SdlGpuRenderer::make_static_texture(SDL_GPUCommandBuffer* cmd,
                                                    const std::vector<std::uint8_t>& rgba, std::uint32_t size,
                                                    std::uint32_t layers) {
    SDL_GPUTextureCreateInfo ci{};
    ci.type = SDL_GPU_TEXTURETYPE_2D_ARRAY;
    ci.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ci.width = size;
    ci.height = size;
    ci.layer_count_or_depth = layers;
    ci.num_levels = 1;
    SDL_GPUTexture* tex = SDL_CreateGPUTexture(device_, &ci);
    SDL_GPUTransferBufferCreateInfo ti{};
    ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    ti.size = static_cast<Uint32>(rgba.size());
    SDL_GPUTransferBuffer* tb = tex ? SDL_CreateGPUTransferBuffer(device_, &ti) : nullptr;
    auto* p = tb ? static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(device_, tb, false)) : nullptr;
    if (!p) {
        if (tb) {
            SDL_ReleaseGPUTransferBuffer(device_, tb);
        }
        if (tex) {
            SDL_ReleaseGPUTexture(device_, tex);
        }
        return nullptr;
    }
    std::memcpy(p, rgba.data(), rgba.size());
    SDL_UnmapGPUTransferBuffer(device_, tb);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    for (std::uint32_t layer = 0; layer < layers; ++layer) {
        SDL_GPUTextureTransferInfo src{};
        src.transfer_buffer = tb;
        src.offset = layer * size * size * 4;
        SDL_GPUTextureRegion dst{};
        dst.texture = tex;
        dst.layer = layer;
        dst.w = size;
        dst.h = size;
        dst.d = 1;
        SDL_UploadToGPUTexture(copy, &src, &dst, false);
    }
    SDL_EndGPUCopyPass(copy);
    SDL_ReleaseGPUTransferBuffer(device_, tb);
    return tex;
}

// Keep the existing slush sampler. One R8 upload on first use, then one packed transfer
// of changed 64x64 tiles. Never cycle a partial texture update: untouched tiles must survive.
void SdlGpuRenderer::upload_tracks(SDL_GPUCommandBuffer* cmd, const render::SlushMap* map) {
    slush_any_ = false;
    if (!map || !map->any()) return;
    const bool fresh = map->generation() != slush_generation_;
    if (!fresh && slush_revision_ == map->revision()) {
        slush_any_ = true;
        return;
    }
    constexpr unsigned side = render::SlushMap::side;
    constexpr unsigned bytes = side * side;
    const unsigned columns = map->width() / side;
    const auto& tiles = map->tiles();
    slush_dirty_.clear();
    for (unsigned i = 0; i < tiles.size(); ++i) {
        if (fresh ? bool(tiles[i].pixels) : tiles[i].revision > slush_revision_) {
            slush_dirty_.push_back(i);
        }
    }
    SDL_GPUTransferBufferCreateInfo ti{};
    ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    ti.size = fresh ? map->width() * map->height() : static_cast<Uint32>(slush_dirty_.size() * bytes);
    // Reuse the normal frame's staging space. Do not retain a full-map transfer.
    const bool transient = ti.size > 1024 * 1024;
    if (!transient && !ensure_transfer(slush_transfer_, slush_capacity_, ti.size)) return;
    auto* tb = transient ? SDL_CreateGPUTransferBuffer(device_, &ti) : slush_transfer_;
    if (!tb) return;
    auto* data = static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(device_, tb, !transient));
    if (!data) {
        if (transient) SDL_ReleaseGPUTransferBuffer(device_, tb);
        return;
    }
    if (fresh) std::memset(data, 0, ti.size);
    for (unsigned i : slush_dirty_) {
        const auto& pixels = tiles[i].pixels;
        if (fresh) {
            auto* start = data + (i / columns * map->width() + i % columns) * side;
            for (unsigned y = 0; y < side; ++y) {
                std::memcpy(start + y * map->width(), pixels->data() + y * side, side);
            }
        } else {
            if (pixels) std::memcpy(data, pixels->data(), bytes);
            else std::memset(data, 0, bytes);
            data += bytes;
        }
    }
    SDL_UnmapGPUTransferBuffer(device_, tb);
    if (fresh) {
        SDL_GPUTextureCreateInfo ci{};
        ci.type = SDL_GPU_TEXTURETYPE_2D;
        ci.format = SDL_GPU_TEXTUREFORMAT_R8_UNORM;
        ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        ci.width = map->width();
        ci.height = map->height();
        ci.layer_count_or_depth = ci.num_levels = 1;
        auto* made = SDL_CreateGPUTexture(device_, &ci);
        if (!made) {
            if (transient) SDL_ReleaseGPUTransferBuffer(device_, tb);
            return;
        }
        if (slush_) SDL_ReleaseGPUTexture(device_, slush_);
        slush_ = made;
    }
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureTransferInfo src{};
    src.transfer_buffer = tb;
    SDL_GPUTextureRegion dst{};
    dst.texture = slush_;
    dst.d = 1;
    if (fresh) {
        dst.w = map->width();
        dst.h = map->height();
        SDL_UploadToGPUTexture(copy, &src, &dst, false);
    } else {
        dst.w = dst.h = side;
        for (unsigned i : slush_dirty_) {
            dst.x = i % columns * side;
            dst.y = i / columns * side;
            SDL_UploadToGPUTexture(copy, &src, &dst, false);
            src.offset += bytes;
        }
    }
    SDL_EndGPUCopyPass(copy);
    if (transient) SDL_ReleaseGPUTransferBuffer(device_, tb);
    slush_generation_ = map->generation();
    slush_revision_ = map->revision();
    slush_any_ = true;
}

void SdlGpuRenderer::upload_ground(SDL_GPUCommandBuffer* cmd, const render::GroundWeatherFrame& ground) {
    if (!weather_textures_tried_) {
        weather_textures_tried_ = true;
        // One array, for the surface shaders have no texture slot to spare: the noise, twice a side to
        // fill the rings' size, then the rings.
        constexpr std::uint32_t kSide = render::kRippleTextureSize, kNoise = render::kWeatherNoiseSize;
        static_assert(kSide == 2 * kNoise);
        const std::vector<std::uint8_t> noise = render::make_weather_noise(),
                                        rings = render::make_ripple_rings();
        std::vector<std::uint8_t> both(std::size_t{kSide} * kSide * 8);
        for (std::size_t y = 0; y < kSide; ++y) {
            for (std::size_t half = 0; half < 2; ++half) {
                std::copy_n(noise.begin() + static_cast<std::ptrdiff_t>(y % kNoise * kNoise * 4), kNoise * 4,
                            both.begin() + static_cast<std::ptrdiff_t>((y * kSide + half * kNoise) * 4));
            }
        }
        std::copy(rings.begin(), rings.end(), both.begin() + static_cast<std::ptrdiff_t>(both.size() / 2));
        weather_maps_ = make_static_texture(cmd, both, kSide, 2);
    }
    const bool grid = ground.wet && ground.width > 0 && ground.height > 0;
    upload_ground_texture(cmd, ground_grid_, grid ? ground.width : 0, grid ? ground.height : 0,
                          grid ? ground.wet : nullptr, grid ? ground.snow : nullptr, ground_any_wet_,
                          ground_any_snow_);
    upload_tracks(cmd, ground.slush);
    bool unused = false;
    const bool mask = (ground.water || ground.water_shelter) && ground.water_width > 0 && ground.water_height > 0;
    bool water_any = false;
    upload_ground_texture(cmd, water_mask_, mask ? ground.water_width : 0, mask ? ground.water_height : 0,
                          mask ? ground.water : nullptr, mask ? ground.water_z : nullptr, water_any, unused,
                          mask ? ground.water_shelter : nullptr);
    if (!grid) {
        ground_any_wet_ = ground_any_snow_ = false;
    }
}

} // namespace oe::drivers::sdl_gpu
