// PNG decoding for the common case: 8 bits a channel, not interlaced. Inflates with zlib into one
// buffer of known size and undoes the filters with loops made for each pixel size. The result is
// byte for byte what stb_image gives; whatever this does not take on (16, 4, 2 or 1 bit,
// interlaced, Apple's CgBI, anything damaged) is left to stb, which also reports the errors.
#include "oe/codec/image/image.hpp"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <optional>
#include <vector>

#if defined(__ARM_NEON) || defined(_M_ARM64)
#define OE_PNG_NEON 1
#include <arm_neon.h>
#elif defined(__SSE2__) || defined(_M_X64)
#define OE_PNG_SSE2 1
#include <emmintrin.h>
#endif

namespace oe::codec::image {
namespace {

constexpr std::uint32_t kMaxDimension = 1u << 24; // stb's

std::uint32_t big32(const std::uint8_t* p) {
    return std::uint32_t{p[0]} << 24 | std::uint32_t{p[1]} << 16 | std::uint32_t{p[2]} << 8 | p[3];
}

constexpr std::uint32_t tag(char a, char b, char c, char d) {
    return std::uint32_t(static_cast<unsigned char>(a)) << 24 |
           std::uint32_t(static_cast<unsigned char>(b)) << 16 |
           std::uint32_t(static_cast<unsigned char>(c)) << 8 |
           std::uint32_t(static_cast<unsigned char>(d));
}

struct Span {
    const std::uint8_t* data;
    std::uint32_t size;
};

struct Header {
    std::uint32_t width = 0, height = 0;
    unsigned color = 0, channels = 0; // channels in the file: 1 for a palette
    bool transparent = false;         // tRNS on a grey or RGB picture
    std::array<std::uint8_t, 3> key{};
    std::array<std::uint8_t, 256 * 4> palette{};
    std::vector<Span> idat;
};

// The chunks, with stb's rules; false: leave the file to stb.
bool parse(ByteView data, Header& h) {
    static constexpr std::uint8_t kSignature[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    if (data.size() < 8 || std::memcmp(data.data(), kSignature, 8) != 0) {
        return false;
    }
    std::size_t at = 8;
    bool first = true;
    std::size_t palette_entries = 0;
    for (;;) {
        if (data.size() - at < 8) {
            return false;
        }
        const std::uint32_t length = big32(data.data() + at), type = big32(data.data() + at + 4);
        at += 8;
        if (first && type != tag('I', 'H', 'D', 'R')) {
            return false;
        }
        if (type == tag('I', 'E', 'N', 'D')) {
            return !h.idat.empty();
        }
        if (length > data.size() - at) {
            return false;
        }
        const std::uint8_t* body = data.data() + at;
        if (type == tag('I', 'H', 'D', 'R')) {
            if (!first || length != 13) {
                return false;
            }
            first = false;
            h.width = big32(body);
            h.height = big32(body + 4);
            const unsigned depth = body[8];
            h.color = body[9];
            if (depth != 8 || body[10] != 0 || body[11] != 0 || body[12] != 0 || h.width == 0 ||
                h.height == 0 || h.width > kMaxDimension || h.height > kMaxDimension) {
                return false;
            }
            switch (h.color) {
            case 0:
                h.channels = 1;
                break;
            case 2:
                h.channels = 3;
                break;
            case 3:
                h.channels = 1;
                break;
            case 4:
                h.channels = 2;
                break;
            case 6:
                h.channels = 4;
                break;
            default:
                return false;
            }
            // stb holds the result in an int.
            if (std::uint64_t{h.width} * h.height > static_cast<std::uint64_t>(INT_MAX) / 4) {
                return false;
            }
        } else if (type == tag('P', 'L', 'T', 'E')) {
            if (length > 256 * 3 || length % 3 != 0) {
                return false;
            }
            palette_entries = length / 3;
            for (std::size_t i = 0; i < palette_entries; ++i) {
                h.palette[i * 4] = body[i * 3];
                h.palette[i * 4 + 1] = body[i * 3 + 1];
                h.palette[i * 4 + 2] = body[i * 3 + 2];
                h.palette[i * 4 + 3] = 255;
            }
        } else if (type == tag('t', 'R', 'N', 'S')) {
            if (!h.idat.empty()) {
                return false;
            }
            if (h.color == 3) {
                if (palette_entries == 0 || length > palette_entries) {
                    return false;
                }
                for (std::size_t i = 0; i < length; ++i) {
                    h.palette[i * 4 + 3] = body[i];
                }
            } else {
                if (!(h.channels & 1) || length != h.channels * 2) {
                    return false;
                }
                h.transparent = true;
                for (std::size_t i = 0; i < h.channels; ++i) {
                    h.key[i] = body[i * 2 + 1]; // the low byte, as stb takes it
                }
            }
        } else if (type == tag('I', 'D', 'A', 'T')) {
            if ((h.color == 3 && palette_entries == 0) || length > (1u << 30)) {
                return false;
            }
            h.idat.push_back({body, length});
        } else if ((type & (1u << 29)) == 0) {
            return false; // a critical chunk we do not know (or Apple's CgBI)
        }
        at += length;
        if (data.size() - at < 4) {
            return false;
        }
        at += 4; // CRC, not checked (stb does not either)
    }
}

// Exactly `size` bytes out of the zlib stream the IDAT chunks hold.
bool inflate_all(const std::vector<Span>& parts, std::uint8_t* out, std::size_t size) {
    z_stream z{};
    if (inflateInit(&z) != Z_OK) {
        return false;
    }
    z.next_out = out;
    z.avail_out = static_cast<uInt>(size);
    int result = Z_OK;
    for (const Span& part : parts) {
        z.next_in = const_cast<Bytef*>(part.data);
        z.avail_in = part.size;
        while (z.avail_in != 0 && result == Z_OK) {
            result = inflate(&z, Z_NO_FLUSH);
        }
        if (result != Z_OK) {
            break;
        }
    }
    const bool whole = result == Z_STREAM_END && z.avail_out == 0;
    inflateEnd(&z);
    return whole;
}

// --- Filters --------------------------------------------------------------------
// `src` is a filtered row, `dst` receives the pixels (it may be `src`), `prior` is the row above
// as pixels (zeros for the first row).

#if defined(OE_PNG_NEON) || defined(OE_PNG_SSE2)
template <unsigned Bpp> std::uint32_t load_pixel(const std::uint8_t* p) {
    std::uint32_t v = 0;
    std::memcpy(&v, p, Bpp);
    return v;
}
#endif

#if defined(OE_PNG_NEON)
using Pixel = uint8x8_t;
template <unsigned Bpp> Pixel load(const std::uint8_t* p) {
    return vreinterpret_u8_u32(vdup_n_u32(load_pixel<Bpp>(p)));
}
template <unsigned Bpp> void store(std::uint8_t* p, Pixel x) {
    const std::uint32_t v = vget_lane_u32(vreinterpret_u32_u8(x), 0);
    std::memcpy(p, &v, Bpp);
}
Pixel zero_pixel() { return vdup_n_u8(0); }
Pixel add(Pixel a, Pixel b) { return vadd_u8(a, b); }
Pixel mean_down(Pixel a, Pixel b) { return vhadd_u8(a, b); }
Pixel paeth(Pixel a, Pixel b, Pixel c) {
    const int16x8_t a16 = vreinterpretq_s16_u16(vmovl_u8(a)), b16 = vreinterpretq_s16_u16(vmovl_u8(b)),
                    c16 = vreinterpretq_s16_u16(vmovl_u8(c));
    int16x8_t pa = vsubq_s16(b16, c16), pb = vsubq_s16(a16, c16);
    const int16x8_t pc = vabsq_s16(vaddq_s16(pa, pb));
    pa = vabsq_s16(pa);
    pb = vabsq_s16(pb);
    const int16x8_t least = vminq_s16(pc, vminq_s16(pa, pb));
    const int16x8_t pick =
        vbslq_s16(vceqq_s16(least, pa), a16, vbslq_s16(vceqq_s16(least, pb), b16, c16));
    return vmovn_u16(vreinterpretq_u16_s16(pick));
}
#elif defined(OE_PNG_SSE2)
using Pixel = __m128i;
template <unsigned Bpp> Pixel load(const std::uint8_t* p) {
    return _mm_cvtsi32_si128(static_cast<int>(load_pixel<Bpp>(p)));
}
template <unsigned Bpp> void store(std::uint8_t* p, Pixel x) {
    const auto v = static_cast<std::uint32_t>(_mm_cvtsi128_si32(x));
    std::memcpy(p, &v, Bpp);
}
Pixel zero_pixel() { return _mm_setzero_si128(); }
Pixel add(Pixel a, Pixel b) { return _mm_add_epi8(a, b); }
Pixel mean_down(Pixel a, Pixel b) { // _mm_avg_epu8 rounds up
    return _mm_sub_epi8(_mm_avg_epu8(a, b), _mm_and_si128(_mm_xor_si128(a, b), _mm_set1_epi8(1)));
}
Pixel blend(Pixel mask, Pixel yes, Pixel no) {
    return _mm_or_si128(_mm_and_si128(mask, yes), _mm_andnot_si128(mask, no));
}
Pixel magnitude(Pixel x) { return _mm_max_epi16(x, _mm_sub_epi16(_mm_setzero_si128(), x)); }
Pixel paeth(Pixel a, Pixel b, Pixel c) {
    const Pixel zero = _mm_setzero_si128();
    const Pixel a16 = _mm_unpacklo_epi8(a, zero), b16 = _mm_unpacklo_epi8(b, zero),
                c16 = _mm_unpacklo_epi8(c, zero);
    Pixel pa = _mm_sub_epi16(b16, c16), pb = _mm_sub_epi16(a16, c16);
    const Pixel pc = magnitude(_mm_add_epi16(pa, pb));
    pa = magnitude(pa);
    pb = magnitude(pb);
    const Pixel least = _mm_min_epi16(pc, _mm_min_epi16(pa, pb));
    const Pixel pick = blend(_mm_cmpeq_epi16(least, pa), a16, blend(_mm_cmpeq_epi16(least, pb), b16, c16));
    return _mm_packus_epi16(pick, pick);
}
#endif

std::uint8_t paeth_byte(int a, int b, int c) {
    const int pa = b > c ? b - c : c - b;
    const int pb = a > c ? a - c : c - a;
    const int sum = a + b - 2 * c;
    const int pc = sum < 0 ? -sum : sum;
    return static_cast<std::uint8_t>(pa <= pb && pa <= pc ? a : pb <= pc ? b : c);
}

// Sub, average and Paeth depend on the pixel to the left: one pixel at a time, its channels kept in
// registers (at once, for three and four of them).
template <unsigned Bpp>
void unfilter_left_bytes(unsigned filter, const std::uint8_t* src, std::uint8_t* dst,
                         const std::uint8_t* prior, std::size_t bytes) {
    std::array<std::uint8_t, Bpp> a{}, c{}; // the pixels to the left and above left
    if (filter == 1) {
        for (std::size_t i = 0; i < bytes; i += Bpp) {
            for (unsigned k = 0; k < Bpp; ++k) {
                a[k] = static_cast<std::uint8_t>(src[i + k] + a[k]);
                dst[i + k] = a[k];
            }
        }
    } else if (filter == 3) {
        for (std::size_t i = 0; i < bytes; i += Bpp) {
            for (unsigned k = 0; k < Bpp; ++k) {
                a[k] = static_cast<std::uint8_t>(src[i + k] + ((a[k] + prior[i + k]) >> 1));
                dst[i + k] = a[k];
            }
        }
    } else {
        for (std::size_t i = 0; i < bytes; i += Bpp) {
            for (unsigned k = 0; k < Bpp; ++k) {
                const std::uint8_t b = prior[i + k];
                a[k] = static_cast<std::uint8_t>(src[i + k] + paeth_byte(a[k], b, c[k]));
                dst[i + k] = a[k];
                c[k] = b;
            }
        }
    }
}

#if defined(OE_PNG_NEON) || defined(OE_PNG_SSE2)
template <unsigned Bpp>
void unfilter_left_pixels(unsigned filter, const std::uint8_t* src, std::uint8_t* dst,
                          const std::uint8_t* prior, std::size_t bytes) {
    Pixel a = zero_pixel(), c = zero_pixel();
    if (filter == 1) {
        for (std::size_t i = 0; i < bytes; i += Bpp) {
            a = add(load<Bpp>(src + i), a);
            store<Bpp>(dst + i, a);
        }
    } else if (filter == 3) {
        for (std::size_t i = 0; i < bytes; i += Bpp) {
            a = add(load<Bpp>(src + i), mean_down(a, load<Bpp>(prior + i)));
            store<Bpp>(dst + i, a);
        }
    } else {
        for (std::size_t i = 0; i < bytes; i += Bpp) {
            const Pixel b = load<Bpp>(prior + i);
            a = add(load<Bpp>(src + i), paeth(a, b, c));
            store<Bpp>(dst + i, a);
            c = b;
        }
    }
}
#endif

template <unsigned Bpp>
void unfilter_left(unsigned filter, const std::uint8_t* src, std::uint8_t* dst, const std::uint8_t* prior,
                   std::size_t bytes) {
#if defined(OE_PNG_NEON) || defined(OE_PNG_SSE2)
    if constexpr (Bpp >= 3) {
        unfilter_left_pixels<Bpp>(filter, src, dst, prior, bytes);
    } else {
        unfilter_left_bytes<Bpp>(filter, src, dst, prior, bytes);
    }
#else
    unfilter_left_bytes<Bpp>(filter, src, dst, prior, bytes);
#endif
}

template <unsigned Bpp>
bool unfilter(std::uint8_t* raw, std::size_t width, std::size_t height, std::uint8_t* out,
              std::size_t out_stride) {
    const std::size_t bytes = width * Bpp;
    const std::vector<std::uint8_t> zeros(bytes);
    const std::uint8_t* prior = zeros.data();
    for (std::size_t y = 0; y < height; ++y) {
        std::uint8_t* row = raw + y * (bytes + 1);
        const unsigned filter = row[0];
        const std::uint8_t* src = row + 1;
        std::uint8_t* dst = out ? out + y * out_stride : row + 1;
        switch (filter) {
        case 0:
            if (dst != src) {
                std::memcpy(dst, src, bytes);
            }
            break;
        case 2:
            for (std::size_t i = 0; i < bytes; ++i) {
                dst[i] = static_cast<std::uint8_t>(src[i] + prior[i]);
            }
            break;
        case 1:
        case 3:
        case 4:
            unfilter_left<Bpp>(filter, src, dst, prior, bytes);
            break;
        default:
            return false;
        }
        prior = dst;
    }
    return true;
}

void expand_rgb(const std::uint8_t* src, std::uint8_t* dst, std::size_t pixels) {
    std::size_t i = 0;
#if defined(OE_PNG_NEON)
    for (; i + 16 <= pixels; i += 16) {
        const uint8x16x3_t in = vld3q_u8(src + i * 3);
        uint8x16x4_t four;
        four.val[0] = in.val[0];
        four.val[1] = in.val[1];
        four.val[2] = in.val[2];
        four.val[3] = vdupq_n_u8(255);
        vst4q_u8(dst + i * 4, four);
    }
#endif
    for (; i < pixels; ++i) {
        dst[i * 4] = src[i * 3];
        dst[i * 4 + 1] = src[i * 3 + 1];
        dst[i * 4 + 2] = src[i * 3 + 2];
        dst[i * 4 + 3] = 255;
    }
}

} // namespace

std::optional<model::Image> read_png_fast(ByteView data) {
    Header h;
    if (!parse(data, h)) {
        return std::nullopt;
    }
    const std::size_t width = h.width, height = h.height, bytes = width * h.channels;
    const std::size_t size = (bytes + 1) * height;
    if (size > static_cast<std::size_t>(INT_MAX)) {
        return std::nullopt;
    }
    const std::unique_ptr<std::uint8_t[]> raw(new (std::nothrow) std::uint8_t[size]); // not zeroed
    if (!raw || !inflate_all(h.idat, raw.get(), size)) {
        return std::nullopt;
    }
    model::Image image;
    image.width = h.width;
    image.height = h.height;
    image.rgba.resize(width * height * 4);
    std::uint8_t* out = image.rgba.data();

    if (h.color == 6) { // straight into the result
        if (!unfilter<4>(raw.get(), width, height, out, width * 4)) {
            return std::nullopt;
        }
        return image;
    }
    const bool ok = h.channels == 3   ? unfilter<3>(raw.get(), width, height, nullptr, 0)
                    : h.channels == 2 ? unfilter<2>(raw.get(), width, height, nullptr, 0)
                                      : unfilter<1>(raw.get(), width, height, nullptr, 0);
    if (!ok) {
        return std::nullopt;
    }
    for (std::size_t y = 0; y < height; ++y) {
        const std::uint8_t* src = raw.get() + y * (bytes + 1) + 1;
        std::uint8_t* dst = out + y * width * 4;
        if (h.color == 2) {
            expand_rgb(src, dst, width);
            if (h.transparent) {
                for (std::size_t x = 0; x < width; ++x) {
                    if (src[x * 3] == h.key[0] && src[x * 3 + 1] == h.key[1] && src[x * 3 + 2] == h.key[2]) {
                        dst[x * 4 + 3] = 0;
                    }
                }
            }
        } else if (h.color == 3) {
            for (std::size_t x = 0; x < width; ++x) {
                std::memcpy(dst + x * 4, h.palette.data() + std::size_t{src[x]} * 4, 4);
            }
        } else if (h.color == 4) {
            for (std::size_t x = 0; x < width; ++x) {
                dst[x * 4] = dst[x * 4 + 1] = dst[x * 4 + 2] = src[x * 2];
                dst[x * 4 + 3] = src[x * 2 + 1];
            }
        } else {
            for (std::size_t x = 0; x < width; ++x) {
                dst[x * 4] = dst[x * 4 + 1] = dst[x * 4 + 2] = src[x];
                dst[x * 4 + 3] = h.transparent && src[x] == h.key[0] ? 0 : 255;
            }
        }
    }
    return image;
}

} // namespace oe::codec::image
