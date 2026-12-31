#include "oe/codec/image/exr.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wpedantic"
#elif defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include <openexr.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace oe::codec::image {
namespace {

constexpr std::uint32_t kMaxSide = 16384;

std::int64_t read_bytes(exr_const_context_t, void* user, void* buffer, std::uint64_t size, std::uint64_t offset,
                        exr_stream_error_func_ptr_t) {
    const ByteView& data = *static_cast<const ByteView*>(user);
    if (offset >= data.size()) {
        return 0;
    }
    const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(size, data.size() - offset));
    std::memcpy(buffer, data.data() + offset, n);
    return static_cast<std::int64_t>(n);
}

std::int64_t size_of(exr_const_context_t, void* user) {
    return static_cast<std::int64_t>(static_cast<const ByteView*>(user)->size());
}

void quiet(exr_const_context_t, exr_result_t, const char*) {} // the caller gets our own message

struct File {
    exr_context_t context = nullptr;
    exr_attr_box2i_t window{};
    std::uint32_t width = 0, height = 0;
    ~File() {
        if (context) {
            exr_finish(&context);
        }
    }
};

Result<void> open(ByteView& data, File& file) {
    exr_context_initializer_t init = EXR_DEFAULT_CONTEXT_INITIALIZER;
    init.error_handler_fn = quiet;
    init.read_fn = read_bytes;
    init.size_fn = size_of;
    init.user_data = &data;
    init.max_image_width = init.max_image_height = static_cast<int>(kMaxSide);
    if (exr_start_read(&file.context, "picture.exr", &init) != EXR_ERR_SUCCESS) {
        file.context = nullptr;
        return make_error("not an OpenEXR picture of up to 16384 pixels a side");
    }
    if (exr_get_data_window(file.context, 0, &file.window) != EXR_ERR_SUCCESS) {
        return make_error("EXR without a data window");
    }
    const std::int64_t w = std::int64_t{file.window.max.x} - file.window.min.x + 1;
    const std::int64_t h = std::int64_t{file.window.max.y} - file.window.min.y + 1;
    if (w <= 0 || h <= 0 || w > kMaxSide || h > kMaxSide) {
        return make_error("EXR size out of range");
    }
    file.width = static_cast<std::uint32_t>(w);
    file.height = static_cast<std::uint32_t>(h);
    return {};
}

std::uint8_t to_byte(float v, bool colour) {
    if (!(v > 0)) { // also not a number
        return 0;
    }
    v = std::min(v, 1.0f);
    if (colour) {
        v = v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
    }
    return static_cast<std::uint8_t>(v * 255.0f + 0.5f);
}

} // namespace

bool is_exr(ByteView data) noexcept {
    return data.size() >= 4 && data[0] == 0x76 && data[1] == 0x2f && data[2] == 0x31 && data[3] == 0x01;
}

Result<ImageSize> exr_size(ByteView data) {
    File file;
    if (auto r = open(data, file); !r) {
        return r.error();
    }
    return ImageSize{file.width, file.height};
}

Result<model::Image> read_exr(ByteView data, bool colour, std::uint32_t max_side) {
    File file;
    if (auto r = open(data, file); !r) {
        return r.error();
    }
    exr_storage_t storage{};
    std::int32_t lines = 0;
    const exr_attr_chlist_t* list = nullptr;
    if (exr_get_storage(file.context, 0, &storage) != EXR_ERR_SUCCESS || storage != EXR_STORAGE_SCANLINE) {
        return make_error("only flat scanline EXR pictures are read (save it without tiles or depth samples)");
    }
    if (exr_get_scanlines_per_chunk(file.context, 0, &lines) != EXR_ERR_SUCCESS || lines <= 0 || lines > 4096 ||
        exr_get_channels(file.context, 0, &list) != EXR_ERR_SUCCESS || !list || list->num_channels <= 0) {
        return make_error("damaged EXR header");
    }
    // Which of red, green, blue, alpha a channel is, or -1; without any of them the first one is grey.
    const auto part = [](std::string_view name) {
        if (const auto dot = name.rfind('.'); dot != std::string_view::npos) {
            name.remove_prefix(dot + 1);
        }
        return name == "R" || name == "r" ? 0 : name == "G" || name == "g" ? 1 : name == "B" || name == "b" ? 2
               : name == "A" || name == "a"                                                              ? 3
                                                                                                         : -1;
    };
    bool has[4] = {};
    for (int c = 0; c < list->num_channels; ++c) {
        const exr_attr_chlist_entry_t& e = list->entries[c];
        if (e.x_sampling != 1 || e.y_sampling != 1) {
            return make_error("EXR with channels of different resolution is not read");
        }
        if (const int p = part(e.name.str); p >= 0) {
            has[p] = true;
        }
    }
    const bool grey = !has[1] && !has[2];
    std::uint32_t step = 1;
    while (std::max(file.width, file.height) / step > std::max(max_side, 1u)) {
        step *= 2;
    }
    model::Image out{std::max(1u, file.width / step), std::max(1u, file.height / step), {}};
    out.rgba.assign(std::size_t{out.width} * out.height * 4, 255);
    const std::size_t w = file.width;
    std::vector<float> chunk(w * static_cast<std::size_t>(lines) * 4);
    std::vector<float> sum(std::size_t{out.width} * 4);
    std::uint32_t summed = 0, row_out = 0;

    exr_decode_pipeline_t decoder{};
    bool ready = false, failed = false;
    std::string first_channel;
    for (std::uint32_t y = 0; y < file.height && !failed; y += static_cast<std::uint32_t>(lines)) {
        exr_chunk_info_t info;
        const int at = file.window.min.y + static_cast<int>(y);
        failed = exr_read_scanline_chunk_info(file.context, 0, at, &info) != EXR_ERR_SUCCESS ||
                 (ready ? exr_decoding_update(file.context, 0, &info, &decoder)
                        : exr_decoding_initialize(file.context, 0, &info, &decoder)) != EXR_ERR_SUCCESS;
        if (failed) {
            break;
        }
        bool taken = false;
        for (int c = 0; c < decoder.channel_count; ++c) {
            exr_coding_channel_info_t& ch = decoder.channels[c];
            int p = part(ch.channel_name);
            if (grey && p != 3) { // Y, R or anything else: the first one
                p = !taken && (!has[0] || p == 0) ? 0 : -1;
                taken = taken || p == 0;
            }
            ch.decode_to_ptr = p < 0 ? nullptr : reinterpret_cast<std::uint8_t*>(chunk.data() + p);
            ch.user_pixel_stride = 16;
            ch.user_line_stride = static_cast<std::int32_t>(w * 16);
            ch.user_bytes_per_element = 4;
            ch.user_data_type = EXR_PIXEL_FLOAT;
        }
        if (!ready) {
            failed = exr_decoding_choose_default_routines(file.context, 0, &decoder) != EXR_ERR_SUCCESS;
            ready = true;
        }
        if (failed || exr_decoding_run(file.context, 0, &decoder) != EXR_ERR_SUCCESS) {
            failed = true;
            break;
        }
        const std::uint32_t rows = std::min(static_cast<std::uint32_t>(lines), file.height - y);
        for (std::uint32_t r = 0; r < rows && row_out < out.height; ++r) {
            const float* from = chunk.data() + std::size_t{r} * w * 4;
            for (std::size_t x = 0; x < std::size_t{out.width} * step && x < w; ++x) {
                float* to = sum.data() + x / step * 4;
                for (std::size_t c = 0; c < 4; ++c) {
                    const float v = from[x * 4 + c];
                    to[c] += std::isfinite(v) ? v : 0.0f;
                }
            }
            if (++summed < step && !(y + r + 1 == file.height)) {
                continue;
            }
            const float share = 1.0f / (static_cast<float>(summed) * static_cast<float>(std::min<std::size_t>(step, w)));
            std::uint8_t* px = out.rgba.data() + std::size_t{row_out} * out.width * 4;
            for (std::size_t x = 0; x < out.width; ++x) {
                for (std::size_t c = 0; c < 3; ++c) {
                    px[x * 4 + c] = to_byte(sum[x * 4 + (grey ? 0 : c)] * share, colour);
                }
                px[x * 4 + 3] = has[3] ? to_byte(sum[x * 4 + 3] * share, false) : std::uint8_t{255};
            }
            std::fill(sum.begin(), sum.end(), 0.0f);
            summed = 0;
            ++row_out;
        }
    }
    if (decoder.context) {
        exr_decoding_destroy(file.context, &decoder);
    }
    if (failed) {
        return make_error("damaged EXR picture");
    }
    return out;
}

} // namespace oe::codec::image
