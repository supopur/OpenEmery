#include "oe/codec/image/dds.hpp"
#include "oe/codec/image/image.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

namespace {

std::filesystem::path utf8(const std::string& path) {
    return std::filesystem::path(std::u8string(path.begin(), path.end()));
}

std::optional<float> scalar(const std::string& text) {
    float number = 0;
    const auto* end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, number);
    if (result.ec != std::errc{} || result.ptr != end || !std::isfinite(number)) return {};
    return number;
}

constexpr std::uint32_t kMaxSide = 8192; // the engine refuses larger maps
constexpr std::uintmax_t kMaxFile = std::uintmax_t{256} << 20;

// `gray16`, if given, gets the samples of a 16-bit PNG, which the 8-bit picture would round away.
oe::Result<oe::model::Image> read_map(const std::string& file, std::vector<std::uint16_t>* gray16) {
    std::error_code ec;
    const auto length = std::filesystem::file_size(utf8(file), ec);
    if (ec || length > kMaxFile) return oe::make_error("cannot open image, or larger than 256 MB");
    std::ifstream in(utf8(file), std::ios::binary);
    if (!in) return oe::make_error("cannot open image");
    const oe::Bytes bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto too_large = [](std::uint32_t w, std::uint32_t h) { return !w || !h || w > kMaxSide || h > kMaxSide; };
    if (oe::codec::image::is_dds(bytes)) {
        auto tex = oe::codec::image::read_dds(bytes);
        if (!tex) return tex.error();
        if (too_large(tex->width, tex->height)) return oe::make_error("expected dimensions from 1 to 8192");
        return oe::codec::image::decode_level(*tex, std::max(tex->width, tex->height));
    }
    // The size from the header, before anything is decoded.
    const auto size = oe::codec::image::image_size(bytes);
    if (!size) return size.error();
    if (too_large(size->width, size->height)) return oe::make_error("expected dimensions from 1 to 8192");
    if (gray16 && bytes.size() > 24 && bytes[0] == 0x89 && bytes[24] == 16) {
        auto gray = oe::codec::image::read_gray_png(bytes, 16);
        if (!gray) return gray.error();
        *gray16 = std::move(gray->samples);
    }
    return oe::codec::image::read_image(bytes);
}

bool write_map(const std::filesystem::path& path, const oe::model::Image& image) {
    auto png = oe::codec::image::write_png(image);
    if (!png) return false;
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) return false;
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(png->data()), static_cast<std::streamsize>(png->size()));
    out.close();
    return out.good();
}

std::uint8_t channel(float v) {
    return static_cast<std::uint8_t>(std::lround(255 * std::clamp(v, 0.0f, 1.0f)));
}

} // namespace

int cmd_material_pack(const std::vector<std::string>& args, const std::string& out) {
    if (args.size() != 7 || out.empty()) {
        std::fprintf(stderr, "material-pack --out <base> <normal or strength> <height> <roughness> "
                             "<metallic> <occlusion> <emission> <f0>\n");
        return 2;
    }
    const auto fail = [](const std::string& message) {
        std::fprintf(stderr, "material-pack: %s\n", message.c_str());
        return 1;
    };
    // Each input is an image or an explicit constant. Do not select defaults by asset name.
    std::array<oe::model::Image, 7> inputs;
    std::array<float, 7> values{};
    std::uint32_t w = 0, h = 0;
    std::vector<std::uint16_t> fine_height;
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        std::error_code ec;
        const bool is_file = std::filesystem::is_regular_file(utf8(args[i]), ec); // a file named "1" is a file
        if (const auto value = scalar(args[i]); value && !is_file) {
            if (i != 0 && (*value < 0 || *value > 1)) return fail("expected channel in [0,1]");
            values[i] = *value;
            continue;
        }
        auto img = read_map(args[i], i == 1 ? &fine_height : nullptr);
        if (!img) return fail(args[i] + ": " + img.error().message);
        if (w && (img->width != w || img->height != h)) return fail("image sizes must match");
        w = img->width;
        h = img->height;
        inputs[i] = std::move(*img);
    }
    if (!w) w = h = 1;
    const auto sample = [&](std::size_t i, std::size_t pixel) {
        return inputs[i].width ? inputs[i].rgba[pixel * 4] / 255.0f : values[i];
    };
    const auto height = [&](std::uint32_t x, std::uint32_t y) {
        const std::size_t i = std::size_t{y % h} * w + (x % w);
        return fine_height.empty() ? sample(1, i) : static_cast<float>(fine_height[i]) / 65535.0f;
    };
    oe::model::Image surface{w, h, oe::Bytes(std::size_t{w} * h * 4)};
    oe::model::Image response = surface;
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            const auto i = y * w + x;
            auto* p = surface.rgba.data() + i * 4;
            if (inputs[0].width) {
                p[0] = inputs[0].rgba[i * 4];
                p[1] = inputs[0].rgba[i * 4 + 1];
            } else {
                const float dx = (height(x + w - 1, y) - height(x + 1, y)) * (0.5f * values[0]);
                const float dy = (height(x, y + h - 1) - height(x, y + 1)) * (0.5f * values[0]);
                const float len = std::hypot(dx, dy, 1.0f);
                p[0] = channel(0.5f + 0.5f * dx / len);
                p[1] = channel(0.5f + 0.5f * dy / len);
            }
            p[2] = channel(sample(1, i));
            p[3] = channel(sample(2, i));
            for (std::size_t k = 0; k < 4; ++k) response.rgba[i * 4 + k] = channel(sample(k + 3, i));
        }
    }
    // Both or neither: written beside, then renamed, so a failure does not leave half a pair.
    const std::filesystem::path targets[] = {utf8(out + ".surface.png"), utf8(out + ".response.png")};
    std::filesystem::path temporary[] = {targets[0], targets[1]};
    for (auto& path : temporary) path += ".tmp";
    std::error_code ec;
    bool written = write_map(temporary[0], surface) && write_map(temporary[1], response);
    for (std::size_t i = 0; written && i < 2; ++i) {
        std::filesystem::rename(temporary[i], targets[i], ec);
        written = !ec;
    }
    if (!written) {
        for (const auto& path : temporary) std::filesystem::remove(path, ec);
        return fail("could not write maps for " + out);
    }
    std::printf("%s: %u x %u surface and response maps\n", out.c_str(), w, h);
    return 0;
}
