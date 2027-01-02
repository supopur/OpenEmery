#include "oe/codec/image/image.hpp"

#include <algorithm>
#include <climits>
#include <cstring>
#include <new>
#include <string>

// stb is third-party code: compile it here only, without our warning flags.
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#elif defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_NO_STDIO
#define STBI_FAILURE_USERMSG
#include <stb_image.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#define STBI_WRITE_NO_STDIO
#include <stb_image_write.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace oe::codec::image {

Result<model::Image> read_image(ByteView data) {
    if (data.size() > static_cast<std::size_t>(INT_MAX)) {
        return make_error("image file too large");
    }
    if (auto png = read_png_fast(data)) {
        return std::move(*png);
    }
    int w = 0, h = 0, comp = 0;
    stbi_uc* px = stbi_load_from_memory(data.data(), static_cast<int>(data.size()), &w, &h, &comp, 4);
    if (!px) {
        return make_error(std::string("cannot decode image: ") + stbi_failure_reason());
    }
    model::Image img;
    img.width = static_cast<std::uint32_t>(w);
    img.height = static_cast<std::uint32_t>(h);
    img.rgba.assign(px, px + std::size_t(img.width) * img.height * 4);
    stbi_image_free(px);
    return img;
}

Result<model::FloatImage> read_float_image(ByteView data) {
    if (data.size() > static_cast<std::size_t>(INT_MAX)) {
        return make_error("image file too large");
    }
    int w = 0, h = 0, comp = 0;
    float* px = stbi_loadf_from_memory(data.data(), static_cast<int>(data.size()), &w, &h, &comp, 3);
    if (!px) {
        return make_error(std::string("cannot decode image: ") + stbi_failure_reason());
    }
    model::FloatImage img;
    img.width = static_cast<std::uint32_t>(w);
    img.height = static_cast<std::uint32_t>(h);
    img.rgb.assign(px, px + std::size_t(img.width) * img.height * 3);
    stbi_image_free(px);
    return img;
}

Result<ImageSize> image_size(ByteView data) {
    int w = 0, h = 0, comp = 0;
    if (data.size() > static_cast<std::size_t>(INT_MAX) ||
        !stbi_info_from_memory(data.data(), static_cast<int>(data.size()), &w, &h, &comp) || w <= 0 || h <= 0) {
        return make_error("not a picture");
    }
    return ImageSize{static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h)};
}

namespace {
struct AppendState {
    Bytes* out = nullptr;
    bool failed = false;
};

void append(void* context, void* bytes, int size) {
    auto* state = static_cast<AppendState*>(context);
    if (state->failed || size <= 0) {
        return;
    }
    const auto* p = static_cast<const std::uint8_t*>(bytes);
    try {
        state->out->insert(state->out->end(), p, p + size);
    } catch (const std::bad_alloc&) {
        state->out->clear();
        state->failed = true;
    }
}
} // namespace

namespace {

constexpr std::uint32_t kMaxGraySide = 8192;

void big(Bytes& out, std::uint32_t v) {
    for (int shift = 24; shift >= 0; shift -= 8) {
        out.push_back(static_cast<std::uint8_t>(v >> shift));
    }
}

std::uint32_t crc32_of(const std::uint8_t* data, std::size_t size) {
    std::uint32_t crc = 0xffffffffu;
    for (std::size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (int k = 0; k < 8; ++k) {
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

void chunk(Bytes& out, const char (&type)[5], const Bytes& data) {
    big(out, static_cast<std::uint32_t>(data.size()));
    const std::size_t from = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), data.begin(), data.end());
    big(out, crc32_of(out.data() + from, out.size() - from));
}

} // namespace

Result<Bytes> write_gray_png(const GrayImage& image) {
    const std::size_t count = std::size_t{image.width} * image.height;
    if ((image.bits != 8 && image.bits != 16) || image.width == 0 || image.height == 0 ||
        image.width > kMaxGraySide || image.height > kMaxGraySide || image.samples.size() != count) {
        return make_error("invalid gray image");
    }
    Bytes raw;
    raw.reserve(count * (image.bits / 8) + image.height);
    for (std::uint32_t y = 0; y < image.height; ++y) {
        raw.push_back(0); // no filter
        for (std::uint32_t x = 0; x < image.width; ++x) {
            const std::uint16_t v = image.samples[std::size_t{y} * image.width + x];
            if (image.bits == 16) {
                raw.push_back(static_cast<std::uint8_t>(v >> 8));
            }
            raw.push_back(static_cast<std::uint8_t>(v));
        }
    }
    // A zlib stream of stored blocks.
    Bytes z{0x78, 0x01};
    for (std::size_t at = 0; at < raw.size();) {
        const std::size_t n = std::min<std::size_t>(raw.size() - at, 65535);
        z.push_back(at + n == raw.size() ? 1 : 0);
        z.push_back(static_cast<std::uint8_t>(n));
        z.push_back(static_cast<std::uint8_t>(n >> 8));
        z.push_back(static_cast<std::uint8_t>(~n));
        z.push_back(static_cast<std::uint8_t>(~n >> 8));
        z.insert(z.end(), raw.begin() + static_cast<std::ptrdiff_t>(at),
                 raw.begin() + static_cast<std::ptrdiff_t>(at + n));
        at += n;
    }
    std::uint32_t a = 1, b = 0; // Adler-32
    for (const std::uint8_t v : raw) {
        a = (a + v) % 65521;
        b = (b + a) % 65521;
    }
    big(z, (b << 16) | a);

    Bytes out{0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    Bytes header;
    big(header, image.width);
    big(header, image.height);
    header.push_back(static_cast<std::uint8_t>(image.bits));
    header.insert(header.end(), {0, 0, 0, 0}); // gray; deflate, adaptive filters, not interlaced
    chunk(out, "IHDR", header);
    chunk(out, "IDAT", z);
    chunk(out, "IEND", {});
    return out;
}

Result<GrayImage> read_gray_png(ByteView data, int bits) {
    if ((bits != 8 && bits != 16) || data.size() > static_cast<std::size_t>(INT_MAX)) {
        return make_error("invalid gray image");
    }
    const int size = static_cast<int>(data.size());
    int w = 0, h = 0, comp = 0;
    if (!stbi_info_from_memory(data.data(), size, &w, &h, &comp) || w <= 0 || h <= 0 ||
        static_cast<std::uint32_t>(w) > kMaxGraySide || static_cast<std::uint32_t>(h) > kMaxGraySide) {
        return make_error("not a picture, or larger than 8192 on a side");
    }
    GrayImage out;
    out.bits = bits;
    out.width = static_cast<std::uint32_t>(w);
    out.height = static_cast<std::uint32_t>(h);
    const std::size_t count = std::size_t{out.width} * out.height;
    if (bits == 16) {
        stbi_us* px = stbi_load_16_from_memory(data.data(), size, &w, &h, &comp, 1);
        if (!px) {
            return make_error(std::string("cannot decode image: ") + stbi_failure_reason());
        }
        out.samples.assign(px, px + count);
        stbi_image_free(px);
    } else {
        stbi_uc* px = stbi_load_from_memory(data.data(), size, &w, &h, &comp, 1);
        if (!px) {
            return make_error(std::string("cannot decode image: ") + stbi_failure_reason());
        }
        out.samples.assign(px, px + count);
        stbi_image_free(px);
    }
    return out;
}

Result<Bytes> write_png(const model::Image& image) {
    if (!image.valid() || image.width == 0 || image.height == 0 ||
        image.width > static_cast<std::uint32_t>(INT_MAX / 4) ||
        image.height > static_cast<std::uint32_t>(INT_MAX)) {
        return make_error("invalid image");
    }
    Bytes out;
    AppendState state{&out, false};
    const int ok =
        stbi_write_png_to_func(append, &state, static_cast<int>(image.width), static_cast<int>(image.height), 4,
                               image.rgba.data(), static_cast<int>(image.width * 4));
    if (state.failed) {
        return make_error("not enough memory to encode PNG");
    }
    if (!ok) {
        return make_error("PNG encoding failed");
    }
    return out;
}

Result<Bytes> write_jpeg(const model::Image& image, int quality) {
    if (!image.valid() || image.width == 0 || image.height == 0 ||
        image.width > static_cast<std::uint32_t>(INT_MAX) ||
        image.height > static_cast<std::uint32_t>(INT_MAX)) {
        return make_error("invalid image");
    }
    Bytes out;
    AppendState state{&out, false};
    if (!stbi_write_jpg_to_func(append, &state, static_cast<int>(image.width), static_cast<int>(image.height), 4,
                                image.rgba.data(), quality)) {
        return make_error(state.failed ? "not enough memory to encode JPEG" : "JPEG encoding failed");
    }
    if (state.failed) {
        return make_error("not enough memory to encode JPEG");
    }
    return out;
}

model::Image shrink(model::Image in, std::uint32_t width, std::uint32_t height) {
    if (!in.valid() || in.width == 0 || in.height == 0 || width == 0 || height == 0) {
        return in;
    }
    const double by = std::max(static_cast<double>(in.width) / width, static_cast<double>(in.height) / height);
    if (by <= 1) {
        return in;
    }
    const auto side = [&](std::uint32_t of, std::uint32_t most) {
        return std::clamp(static_cast<std::uint32_t>(of / by + 0.5), 1u, most);
    };
    model::Image out{side(in.width, width), side(in.height, height), {}};
    out.rgba.reserve(std::size_t{out.width} * out.height * 4);
    const auto from = [&](std::uint32_t at, std::uint32_t of) {
        return std::min(static_cast<std::uint32_t>(at * by), of);
    };
    for (std::uint32_t y = 0; y < out.height; ++y) {
        const std::uint32_t y0 = from(y, in.height - 1), y1 = std::max(y0 + 1, from(y + 1, in.height));
        for (std::uint32_t x = 0; x < out.width; ++x) {
            const std::uint32_t x0 = from(x, in.width - 1), x1 = std::max(x0 + 1, from(x + 1, in.width));
            std::uint32_t sum[4] = {};
            for (std::uint32_t sy = y0; sy < y1; ++sy) {
                for (std::uint32_t sx = x0; sx < x1; ++sx) {
                    for (std::size_t c = 0; c < 4; ++c) {
                        sum[c] += in.rgba[(std::size_t{sy} * in.width + sx) * 4 + c];
                    }
                }
            }
            const std::uint32_t n = (y1 - y0) * (x1 - x0);
            for (const std::uint32_t s : sum) {
                out.rgba.push_back(static_cast<std::uint8_t>((s + n / 2) / n));
            }
        }
    }
    return out;
}

} // namespace oe::codec::image
