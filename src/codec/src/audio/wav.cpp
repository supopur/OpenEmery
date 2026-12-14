// RIFF/WAVE reading and writing. Layout notes: docs/formats/audio.md.

#include "oe/codec/audio/sound.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>

namespace oe::codec::audio {
namespace {

constexpr std::uint16_t kTagPcm = 0x0001;
constexpr std::uint16_t kTagFloat = 0x0003;
constexpr std::uint16_t kTagExtensible = 0xFFFE;
constexpr std::uint32_t kMinRate = 1000;
constexpr std::uint32_t kMaxRate = 384000;

bool id_is(ByteView id, const char* name) {
    return id.size() == 4 && std::memcmp(id.data(), name, 4) == 0;
}

std::string tag_name(std::uint16_t tag) {
    switch (tag) {
    case 0x0002: return "MS ADPCM";
    case 0x0011: return "IMA ADPCM";
    case 0x0006: return "A-law";
    case 0x0007: return "mu-law";
    case 0x0055: return "MP3";
    default: {
        char buf[16];
        std::snprintf(buf, sizeof buf, "0x%04X", tag);
        return buf;
    }
    }
}

// What the chunks of a WAV file say. `data` may be shorter than the data chunk
// claims (a truncated file): then it holds what is there.
struct WavLayout {
    std::uint16_t tag = 0; // PCM or float, after resolving WAVE_FORMAT_EXTENSIBLE
    std::uint16_t channels = 0;
    std::uint32_t sample_rate = 0;
    std::uint16_t bits = 0; // container bits per sample
    ByteView data;
    std::size_t frame_bytes = 0;
};

Result<WavLayout> parse(ByteView bytes) {
    ByteReader r(bytes);
    auto riff = r.bytes(4);
    const auto riff_size = r.u32();
    auto wave = r.bytes(4);
    if (!riff || !riff_size || !wave || !id_is(*riff, "RIFF") || !id_is(*wave, "WAVE")) {
        return make_error("not a RIFF/WAVE file");
    }
    // The RIFF size is not trusted (some tools write it wrong); chunks are read
    // until the end of the bytes.
    WavLayout w;
    bool have_fmt = false, have_data = false;
    while (r.remaining() >= 8) {
        const auto id = r.bytes(4);
        const auto size = r.u32();
        if (!id || !size) {
            break;
        }
        const std::size_t available = std::min<std::size_t>(*size, r.remaining());
        const ByteView body = *r.bytes(available);
        if (id_is(*id, "fmt ")) {
            if (have_fmt) {
                return make_error("more than one fmt chunk");
            }
            ByteReader f(body);
            const auto tag = f.u16();
            const auto channels = f.u16();
            const auto rate = f.u32();
            const auto byte_rate = f.u32();
            const auto align = f.u16();
            const auto bits = f.u16();
            if (!tag || !channels || !rate || !byte_rate || !align || !bits) {
                return make_error("fmt chunk too short");
            }
            w.tag = *tag;
            w.channels = *channels;
            w.sample_rate = *rate;
            w.bits = *bits;
            if (w.tag == kTagExtensible) {
                // cbSize, valid bits, channel mask, then a sub-format GUID whose
                // first two bytes are the actual format tag.
                const auto cb_size = f.u16();
                const auto valid_bits = f.u16();
                const auto mask = f.u32();
                const auto sub = f.u16();
                if (!cb_size || !valid_bits || !mask || !sub || *cb_size < 22) {
                    return make_error("WAVE_FORMAT_EXTENSIBLE without its extension");
                }
                w.tag = *sub;
            }
            have_fmt = true;
        } else if (id_is(*id, "data")) {
            if (!have_data) { // a second data chunk is ignored
                w.data = body;
                have_data = true;
            }
        }
        if (available < *size) {
            break; // truncated chunk: nothing follows
        }
        if (*size & 1u) {
            r.skip(1); // chunks are padded to even sizes
        }
    }
    if (!have_fmt) {
        return make_error("no fmt chunk");
    }
    if (!have_data) {
        return make_error("no data chunk");
    }
    if (w.tag != kTagPcm && w.tag != kTagFloat) {
        return make_error("unsupported WAV encoding " + tag_name(w.tag));
    }
    if (w.channels < 1 || w.channels > 2) {
        return make_error(std::to_string(w.channels) + " channels are not supported (only mono and stereo)");
    }
    if (w.sample_rate < kMinRate || w.sample_rate > kMaxRate) {
        return make_error("sample rate " + std::to_string(w.sample_rate) + " Hz is out of range");
    }
    const bool pcm_ok = w.tag == kTagPcm && (w.bits == 8 || w.bits == 16 || w.bits == 24 || w.bits == 32);
    const bool float_ok = w.tag == kTagFloat && (w.bits == 32 || w.bits == 64);
    if (!pcm_ok && !float_ok) {
        return make_error(std::to_string(w.bits) + "-bit " + (w.tag == kTagPcm ? "PCM" : "float") +
                          " samples are not supported");
    }
    w.frame_bytes = std::size_t{w.channels} * (w.bits / 8u);
    return w;
}

std::int16_t from_float(double v) {
    v = std::clamp(v, -1.0, 1.0) * 32767.0;
    return static_cast<std::int16_t>(std::lround(v));
}

} // namespace

Result<SoundInfo> probe_wav(ByteView data) {
    auto w = parse(data);
    if (!w) {
        return w.error();
    }
    SoundInfo info;
    info.format = SoundFormat::Wav;
    info.encoding = (w->tag == kTagPcm ? "PCM " : "IEEE float ") + std::to_string(w->bits) + "-bit";
    info.sample_rate = w->sample_rate;
    info.channels = w->channels;
    info.frames = w->data.size() / w->frame_bytes;
    return info;
}

Result<model::SoundClip> read_wav(ByteView data) {
    auto parsed = parse(data);
    if (!parsed) {
        return parsed.error();
    }
    const WavLayout& w = *parsed;
    const std::size_t frames = w.data.size() / w.frame_bytes; // a partial last frame is dropped
    const std::size_t count = frames * w.channels;
    model::SoundClip clip;
    clip.sample_rate = w.sample_rate;
    clip.channels = w.channels;
    clip.samples.resize(count);
    const std::uint8_t* p = w.data.data();
    std::int16_t* out = clip.samples.data();
    if (w.tag == kTagPcm) {
        switch (w.bits) {
        case 8: // unsigned, centred on 128
            for (std::size_t i = 0; i < count; ++i) {
                out[i] = static_cast<std::int16_t>((static_cast<int>(p[i]) - 128) * 256);
            }
            break;
        case 16:
            for (std::size_t i = 0; i < count; ++i) {
                out[i] = static_cast<std::int16_t>(static_cast<std::uint16_t>(p[2 * i] | (p[2 * i + 1] << 8)));
            }
            break;
        case 24: // the top 16 bits
            for (std::size_t i = 0; i < count; ++i) {
                out[i] = static_cast<std::int16_t>(static_cast<std::uint16_t>(p[3 * i + 1] | (p[3 * i + 2] << 8)));
            }
            break;
        case 32:
            for (std::size_t i = 0; i < count; ++i) {
                out[i] = static_cast<std::int16_t>(static_cast<std::uint16_t>(p[4 * i + 2] | (p[4 * i + 3] << 8)));
            }
            break;
        }
    } else if (w.bits == 32) {
        for (std::size_t i = 0; i < count; ++i) {
            std::uint32_t u = 0;
            for (int b = 0; b < 4; ++b) {
                u |= static_cast<std::uint32_t>(p[4 * i + static_cast<std::size_t>(b)]) << (8 * b);
            }
            float f;
            std::memcpy(&f, &u, sizeof f);
            out[i] = from_float(std::isfinite(f) ? f : 0.0f);
        }
    } else {
        for (std::size_t i = 0; i < count; ++i) {
            std::uint64_t u = 0;
            for (int b = 0; b < 8; ++b) {
                u |= static_cast<std::uint64_t>(p[8 * i + static_cast<std::size_t>(b)]) << (8 * b);
            }
            double d;
            std::memcpy(&d, &u, sizeof d);
            out[i] = from_float(std::isfinite(d) ? d : 0.0);
        }
    }
    return clip;
}

Bytes write_wav(const model::SoundClip& clip) {
    const std::uint16_t channels = clip.channels ? clip.channels : 1;
    const std::size_t data_bytes = clip.frames() * channels * 2;
    Bytes out;
    out.reserve(44 + data_bytes);
    auto put = [&](std::uint64_t v, int bytes) {
        for (int i = 0; i < bytes; ++i) {
            out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
        }
    };
    auto id = [&](const char* s) { out.insert(out.end(), s, s + 4); };
    id("RIFF");
    put(36 + data_bytes, 4);
    id("WAVE");
    id("fmt ");
    put(16, 4);
    put(kTagPcm, 2);
    put(channels, 2);
    put(clip.sample_rate, 4);
    put(std::uint64_t{clip.sample_rate} * channels * 2, 4);
    put(channels * 2u, 2);
    put(16, 2);
    id("data");
    put(data_bytes, 4);
    for (std::size_t i = 0; i < clip.frames() * channels; ++i) {
        put(static_cast<std::uint16_t>(clip.samples[i]), 2);
    }
    return out;
}

} // namespace oe::codec::audio
