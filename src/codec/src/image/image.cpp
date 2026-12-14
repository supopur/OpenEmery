#include "oe/codec/image/image.hpp"

#include <climits>
#include <cstring>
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

namespace {
void append(void* context, void* bytes, int size) {
    auto* out = static_cast<Bytes*>(context);
    const auto* p = static_cast<const std::uint8_t*>(bytes);
    out->insert(out->end(), p, p + size);
}
} // namespace

Result<Bytes> write_png(const model::Image& image) {
    if (!image.valid() || image.width == 0 || image.height == 0) {
        return make_error("invalid image");
    }
    Bytes out;
    const int ok =
        stbi_write_png_to_func(append, &out, static_cast<int>(image.width), static_cast<int>(image.height), 4,
                               image.rgba.data(), static_cast<int>(image.width * 4));
    if (!ok) {
        return make_error("PNG encoding failed");
    }
    return out;
}

} // namespace oe::codec::image
