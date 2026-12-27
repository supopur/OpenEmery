#include "oe/render/texture_streaming.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>

namespace oe::render {
namespace {

struct SrgbTables {
    std::array<float, 256> linear{};
    std::array<std::uint8_t, 4096> srgb{};
    SrgbTables() {
        for (std::size_t i = 0; i < linear.size(); ++i) {
            const float c = static_cast<float>(i) / 255.0f;
            linear[i] = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
        }
        for (std::size_t i = 0; i < srgb.size(); ++i) {
            const float l = static_cast<float>(i) / 4095.0f;
            const float c = l <= 0.0031308f ? l * 12.92f : 1.055f * std::pow(l, 1.0f / 2.4f) - 0.055f;
            srgb[i] = static_cast<std::uint8_t>(c * 255.0f + 0.5f);
        }
    }
};

} // namespace

std::uint32_t usable_texture_level(const model::Texture& texture, std::uint32_t level) {
    level = std::min(level, std::max(texture.mip_levels, 1u) - 1);
    if (texture.format != model::PixelFormat::Rgba8) {
        while (level > 0 && (((texture.width >> level) % 4) != 0 || ((texture.height >> level) % 4) != 0)) {
            --level;
        }
    }
    return level;
}

std::uint64_t texture_bytes_from(const model::Texture& texture, std::uint32_t first) {
    std::uint64_t total = 0;
    for (std::uint32_t l = first; l < texture.mip_levels; ++l) {
        total += model::texture_level_size(texture.format, std::max(1u, texture.width >> l),
                                           std::max(1u, texture.height >> l));
    }
    return total;
}

model::Texture texture_from_level(const std::shared_ptr<const model::Texture>& texture, std::uint32_t first) {
    model::Texture out{texture->format, std::max(1u, texture->width >> first),
                       std::max(1u, texture->height >> first), {}, texture->mip_levels - first};
    const std::uint64_t all = texture_bytes_from(*texture, 0), bytes = texture_bytes_from(*texture, first);
    if (all <= texture->data.size()) {
        const std::span<const std::uint8_t> data(texture->data.begin(), texture->data.size());
        out.data = {data.subspan(static_cast<std::size_t>(all - bytes), static_cast<std::size_t>(bytes)), texture};
    }
    return out;
}

namespace {

class KeptTexture final : public TextureSource {
public:
    explicit KeptTexture(std::shared_ptr<const model::Texture> texture) : texture_(std::move(texture)) {
        shape_ = {texture_->format, texture_->width, texture_->height, {}, texture_->mip_levels};
    }
    const model::Texture& shape() const override { return shape_; }
    std::shared_ptr<const model::Texture> small() const override { return texture_; }
    void prepare() override {}
    std::shared_ptr<const model::Texture> fetch(bool) override { return texture_; }

private:
    std::shared_ptr<const model::Texture> texture_;
    model::Texture shape_;
};

} // namespace

std::shared_ptr<TextureSource> keep_texture(std::shared_ptr<const model::Texture> texture) {
    return std::make_shared<KeptTexture>(std::move(texture));
}

model::Texture with_mips(const model::Image& image) {
    model::Texture out{model::PixelFormat::Rgba8, 0, 0, {}, 1};
    if (!image.valid() || image.width == 0 || image.height == 0) {
        return out;
    }
    static const SrgbTables tables;
    out.width = image.width;
    out.height = image.height;
    out.mip_levels = static_cast<std::uint32_t>(std::bit_width(std::max(image.width, image.height)));
    std::size_t total = 0;
    for (std::uint32_t l = 0; l < out.mip_levels; ++l) {
        total += std::size_t{std::max(1u, image.width >> l)} * std::max(1u, image.height >> l) * 4;
    }
    std::vector<std::uint8_t>& pixels = out.data.edit();
    pixels.reserve(total);
    pixels.insert(pixels.end(), image.rgba.begin(), image.rgba.end()); // level 0, not zeroed first
    pixels.resize(total);
    const float* linear = tables.linear.data();
    const std::uint8_t* srgb = tables.srgb.data();
    std::uint8_t* from = pixels.data();
    std::uint32_t w = image.width, h = image.height;
    for (std::uint32_t l = 1; l < out.mip_levels; ++l) {
        const std::size_t row = std::size_t{w} * 4;
        std::uint8_t* to = from + row * h;
        const std::uint32_t nw = std::max(1u, w / 2), nh = std::max(1u, h / 2);
        // Halving rounds down, so both pixels of a pair are there unless the side is one pixel.
        const std::size_t right = w > 1 ? 4 : 0, below = h > 1 ? row : 0;
        std::uint8_t* px = to;
        for (std::uint32_t y = 0; y < nh; ++y) {
            const std::uint8_t* top = from + row * 2 * y;
            const std::uint8_t* bottom = top + below;
            for (std::uint32_t x = 0; x < nw; ++x, px += 4, top += 8, bottom += 8) {
                for (std::size_t c = 0; c < 3; ++c) {
                    const float mean = (linear[top[c]] + linear[top[right + c]] + linear[bottom[c]] +
                                        linear[bottom[right + c]]) *
                                       0.25f;
                    px[c] = srgb[static_cast<std::size_t>(mean * 4095.0f + 0.5f)];
                }
                px[3] = static_cast<std::uint8_t>((top[3] + top[right + 3] + bottom[3] + bottom[right + 3] + 2) / 4);
            }
        }
        from = to;
        w = nw;
        h = nh;
    }
    return out;
}

bool samples_translucency(const RenderMesh& mesh, const Submesh& sm, const model::Texture& t) {
    if (t.format != model::PixelFormat::Rgba8 || !t.width || !t.height ||
        t.data.size() / 4 / t.width < t.height || sm.first_index > mesh.indices.size() ||
        sm.index_count > mesh.indices.size() - sm.first_index) {
        return false;
    }
    // Sample triangle centres, with repeat addressing. Ignore near-binary alpha
    // and require a majority so padding and cutout edges don't turn a solid part into glass.
    const auto texel = [](double uv, std::uint32_t size) {
        return std::min(static_cast<std::uint32_t>((uv - std::floor(uv)) * size), size - 1);
    };
    const std::size_t count = sm.index_count / 3;
    std::size_t translucent = 0;
    for (std::size_t i = 0; i < count; ++i) {
        double u = 0, v = 0;
        for (std::size_t j = 0; j < 3; ++j) {
            const auto index = mesh.indices[sm.first_index + 3 * i + j];
            if (index >= mesh.vertices.size()) return false;
            u += mesh.vertices[index].uv.x;
            v += mesh.vertices[index].uv.y;
        }
        if (!std::isfinite(u) || !std::isfinite(v)) return false;
        const std::size_t row = texel(v / 3, t.height);
        const auto alpha = t.data[4 * (row * t.width + texel(u / 3, t.width)) + 3];
        if (alpha >= 16 && alpha <= 239) ++translucent;
        if (translucent > count / 2) return true;
        if (translucent + (count - i - 1) <= count / 2) return false;
    }
    return false;
}

bool has_cutouts(const model::Texture& t) {
    constexpr unsigned kHalf = 128; // alpha below 0.5
    const auto& d = t.data;
    switch (t.format) {
    case model::PixelFormat::Rgba8: {
        // A block of pixels at a time: the top bit of every alpha byte must be set. Written so that
        // the compiler can vectorise it.
        constexpr std::size_t kBlock = 1024;
        constexpr std::uint8_t kTopBit[4] = {0, 0, 0, 0x80};
        std::uint32_t mask = 0;
        std::memcpy(&mask, kTopBit, 4);
        const std::size_t pixels = d.size() / 4;
        for (std::size_t first = 0; first < pixels; first += kBlock) {
            const std::size_t end = std::min(pixels, first + kBlock);
            std::uint32_t all = mask;
            for (std::size_t i = first; i < end; ++i) {
                std::uint32_t pixel = 0;
                std::memcpy(&pixel, d.data() + i * 4, 4);
                all &= pixel;
            }
            if (all != mask)
                return true;
        }
        return false;
    }
    case model::PixelFormat::Bc1: // the first colour not above the second: index 3 is transparent
        for (std::size_t at = 0; at + 8 <= d.size(); at += 8) {
            if ((d[at] | d[at + 1] << 8) > (d[at + 2] | d[at + 3] << 8))
                continue;
            for (std::size_t i = 4; i < 8; ++i) {
                if (d[at + i] & (d[at + i] >> 1) & 0x55)
                    return true;
            }
        }
        return false;
    case model::PixelFormat::Bc2: // 4-bit alpha
        for (std::size_t at = 0; at + 16 <= d.size(); at += 16) {
            for (std::size_t i = 0; i < 8; ++i) {
                if ((d[at + i] & 0xf) < 8 || (d[at + i] >> 4) < 8)
                    return true;
            }
        }
        return false;
    case model::PixelFormat::Bc3: // two ends and 3-bit indices into the steps between them
        for (std::size_t at = 0; at + 16 <= d.size(); at += 16) {
            const unsigned a = d[at], b = d[at + 1];
            if (std::min(a, b) >= kHalf && a > b)
                continue;
            unsigned steps[8] = {a, b};
            const unsigned n = a > b ? 7 : 5;
            for (unsigned i = 1; i < n; ++i)
                steps[i + 1] = ((n - i) * a + i * b) / n;
            if (a <= b) {
                steps[6] = 0;
                steps[7] = 255;
            }
            std::uint64_t bits = 0;
            for (std::size_t i = 0; i < 6; ++i)
                bits |= std::uint64_t{d[at + 2 + i]} << (8 * i);
            for (std::size_t i = 0; i < 16; ++i) {
                if (steps[(bits >> (3 * i)) & 7] < kHalf)
                    return true;
            }
        }
        return false;
    default:
        return true;
    }
}

bool carries_shine_mask(const model::Texture& x) {
    const std::size_t level = std::min(x.data.size(), model::texture_level_size(x.format, x.width, x.height));
    switch (x.format) {
    case model::PixelFormat::Rgba8:
        for (std::size_t at = 3; at < level; at += 4) {
            if (x.data[at] != 255) {
                return true;
            }
        }
        return false;
    case model::PixelFormat::Bc2: // 8 bytes of 4-bit alpha, then the colours
        for (std::size_t at = 0; at + 16 <= level; at += 16) {
            for (std::size_t i = 0; i < 8; ++i) {
                if (x.data[at + i] != 0xff) {
                    return true;
                }
            }
        }
        return false;
    case model::PixelFormat::Bc3: // two alpha ends and 3-bit indices, then the colours
        for (std::size_t at = 0; at + 16 <= level; at += 16) {
            if (x.data[at] != 255 || x.data[at + 1] != 255) {
                return true;
            }
            std::uint64_t indices = 0;
            for (std::size_t i = 0; i < 6; ++i) {
                indices |= std::uint64_t{x.data[at + 2 + i]} << (8 * i);
            }
            for (std::size_t i = 0; i < 16; ++i) {
                if (((indices >> (3 * i)) & 7) == 6) { // with equal ends, 6 is transparent
                    return true;
                }
            }
        }
        return false;
    default:
        return false; // DXT1 has no alpha channel
    }
}

float texture_world_size(const RenderMesh& mesh, const Submesh& submesh) {
    double world = 0, uv = 0;
    const std::size_t end = std::min<std::size_t>(std::size_t{submesh.first_index} + submesh.index_count,
                                                  mesh.indices.size());
    for (std::size_t i = submesh.first_index; i + 2 < end; i += 3) {
        const std::uint32_t ia = mesh.indices[i], ib = mesh.indices[i + 1], ic = mesh.indices[i + 2];
        if (ia >= mesh.vertices.size() || ib >= mesh.vertices.size() || ic >= mesh.vertices.size()) {
            continue;
        }
        const Vertex &a = mesh.vertices[ia], &b = mesh.vertices[ib], &c = mesh.vertices[ic];
        const float ux = b.position.x - a.position.x, uy = b.position.y - a.position.y,
                    uz = b.position.z - a.position.z, vx = c.position.x - a.position.x,
                    vy = c.position.y - a.position.y, vz = c.position.z - a.position.z;
        const double cx = double{uy} * vz - double{uz} * vy, cy = double{uz} * vx - double{ux} * vz,
                     cz = double{ux} * vy - double{uy} * vx;
        const double area = std::sqrt(cx * cx + cy * cy + cz * cz);
        const double uv_area = std::abs(double{b.uv.x - a.uv.x} * (c.uv.y - a.uv.y) -
                                        double{c.uv.x - a.uv.x} * (b.uv.y - a.uv.y));
        if (std::isfinite(area) && std::isfinite(uv_area)) {
            world += area;
            uv += uv_area;
        }
    }
    return world > 0 && uv > 0 ? static_cast<float>(std::sqrt(world / uv)) : 0.0f;
}

std::uint32_t wanted_texture_level(std::uint32_t size, float pixels) {
    std::uint32_t level = 0;
    while ((size >> (level + 1)) >= 1 && static_cast<float>(size >> (level + 1)) >= pixels) {
        ++level;
    }
    return level;
}

} // namespace oe::render
