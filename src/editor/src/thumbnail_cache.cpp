#include "oe/editor/thumbnail_cache.hpp"

#include "oe/codec/image/image.hpp"
#include "oe/editor/file_io.hpp"

#include <algorithm>
#include <cstdio>
#include <string>
#include <system_error>

namespace oe::editor {
namespace {

constexpr std::uint64_t kVersion = 1; // raise when thumbnails are drawn differently

void mix(std::uint64_t& h, std::uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        h = (h ^ ((v >> (8 * i)) & 0xff)) * 1099511628211ull;
    }
}

void mix(std::uint64_t& h, const AssetIndex& index, std::size_t asset, int depth) {
    const Asset& a = index.assets()[asset];
    for (const char c : a.path) {
        mix(h, static_cast<unsigned char>(c));
    }
    mix(h, a.size);
    mix(h, static_cast<std::uint64_t>(a.modified));
    mix(h, a.mod ? 1 : 0);
    if (depth > 0) { // a prototype's model, and the model's textures
        for (const std::uint32_t used : a.uses) {
            mix(h, index, used, depth - 1);
        }
    }
}

} // namespace

model::Image fit_thumbnail(const model::Image& image, std::uint32_t size) {
    model::Image out{size, size, std::vector<std::uint8_t>(std::size_t{size} * size * 4, 0)};
    if (!image.valid() || image.width == 0 || image.height == 0 || size == 0) {
        return out;
    }
    const std::uint32_t longer = std::max(image.width, image.height);
    const std::uint32_t scale = std::max(longer, size); // small pictures are not blown up
    const std::uint32_t w =
        std::max(1u, static_cast<std::uint32_t>(std::uint64_t{image.width} * size / scale));
    const std::uint32_t h =
        std::max(1u, static_cast<std::uint32_t>(std::uint64_t{image.height} * size / scale));
    for (std::uint32_t y = 0; y < h; ++y) {
        const std::uint32_t y0 = static_cast<std::uint32_t>(std::uint64_t{y} * image.height / h);
        const std::uint32_t y1 =
            std::max(y0 + 1, static_cast<std::uint32_t>(std::uint64_t{y + 1} * image.height / h));
        for (std::uint32_t x = 0; x < w; ++x) {
            const std::uint32_t x0 = static_cast<std::uint32_t>(std::uint64_t{x} * image.width / w);
            const std::uint32_t x1 =
                std::max(x0 + 1, static_cast<std::uint32_t>(std::uint64_t{x + 1} * image.width / w));
            std::uint64_t sum[4] = {};
            for (std::uint32_t sy = y0; sy < y1; ++sy) {
                for (std::uint32_t sx = x0; sx < x1; ++sx) {
                    const std::uint8_t* p = &image.rgba[(std::size_t{sy} * image.width + sx) * 4];
                    for (int c = 0; c < 4; ++c) {
                        sum[c] += p[c];
                    }
                }
            }
            const std::uint64_t count = std::uint64_t{y1 - y0} * (x1 - x0);
            std::uint8_t* to = &out.rgba[(std::size_t{y + (size - h) / 2} * size + x + (size - w) / 2) * 4];
            for (int c = 0; c < 4; ++c) {
                to[c] = static_cast<std::uint8_t>(sum[c] / count);
            }
        }
    }
    return out;
}

std::filesystem::path ThumbnailCache::file_for(const AssetIndex& index, std::size_t asset) const {
    if (folder_.empty() || asset >= index.size()) {
        return {};
    }
    std::uint64_t h = 14695981039346656037ull;
    mix(h, kVersion);
    mix(h, index, asset, 2);
    char name[32];
    std::snprintf(name, sizeof name, "%016llx.png", static_cast<unsigned long long>(h));
    return folder_ / name;
}

std::optional<model::Image> load_thumbnail(const std::filesystem::path& file) {
    if (file.empty()) {
        return std::nullopt;
    }
    const auto data = read_file(file, 1 << 20);
    if (!data) {
        return std::nullopt;
    }
    auto image = codec::image::read_image(*data);
    if (!image || image->width != kThumbnailSize || image->height != kThumbnailSize) {
        return std::nullopt;
    }
    return std::move(*image);
}

void store_thumbnail(const std::filesystem::path& file, const model::Image& image) {
    if (file.empty()) {
        return;
    }
    if (const auto png = codec::image::write_png(image)) {
        std::error_code ignored;
        std::filesystem::create_directories(file.parent_path(), ignored);
        static_cast<void>(write_file_atomic(file, *png));
    }
}

} // namespace oe::editor
