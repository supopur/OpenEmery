// Ogg Vorbis decoding through stb_vorbis (public domain or MIT, part of the stb
// dependency, D-020), and format detection for all sound codecs.

#include "oe/codec/audio/sound.hpp"

#include <algorithm>
#include <climits>
#include <cstring>
#include <memory>
#include <string>

// The decoder itself is compiled in stb_vorbis_impl.cpp; only its declarations here.
#define STB_VORBIS_HEADER_ONLY
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#include <stb_vorbis.c>

namespace oe::codec::audio {
namespace {

std::string vorbis_error(int code) {
    switch (code) {
    case VORBIS_outofmem: return "out of memory";
    case VORBIS_invalid_first_page:
    case VORBIS_invalid_stream_structure_version:
    case VORBIS_missing_capture_pattern: return "not an Ogg stream";
    case VORBIS_invalid_setup: return "invalid Vorbis setup header";
    case VORBIS_invalid_stream: return "invalid Vorbis stream";
    case VORBIS_unexpected_eof: return "Ogg stream ends early";
    case VORBIS_continued_packet_flag_invalid:
    case VORBIS_incorrect_stream_serial_number:
    case VORBIS_invalid_api_mixing:
    case VORBIS_cant_find_last_page:
    case VORBIS_seek_without_length:
    case VORBIS_seek_invalid:
    case VORBIS_seek_failed:
    case VORBIS_bad_packet_type: return "damaged Ogg stream (error " + std::to_string(code) + ")";
    default: return "Vorbis error " + std::to_string(code);
    }
}

struct Closer {
    void operator()(stb_vorbis* v) const noexcept { stb_vorbis_close(v); }
};
using Handle = std::unique_ptr<stb_vorbis, Closer>;

bool is_opus(ByteView data) {
    // The first packet of the first page starts at 27 + segment count.
    if (data.size() < 28) {
        return false;
    }
    const std::size_t body = 27u + data[26];
    return data.size() >= body + 8 && std::memcmp(data.data() + body, "OpusHead", 8) == 0;
}

Result<Handle> open(ByteView data) {
    if (data.size() > static_cast<std::size_t>(INT_MAX)) {
        return make_error("Ogg file too large");
    }
    if (is_opus(data)) {
        return make_error("Ogg Opus is not supported (only Vorbis)");
    }
    int error = 0;
    Handle v(stb_vorbis_open_memory(data.data(), static_cast<int>(data.size()), &error, nullptr));
    if (!v) {
        return make_error(vorbis_error(error));
    }
    const stb_vorbis_info info = stb_vorbis_get_info(v.get());
    if (info.channels < 1 || info.channels > 2) {
        return make_error(std::to_string(info.channels) + " channels are not supported (only mono and stereo)");
    }
    if (info.sample_rate < 1000 || info.sample_rate > 384000) {
        return make_error("sample rate " + std::to_string(info.sample_rate) + " Hz is out of range");
    }
    return v;
}

class VorbisStream final : public model::SoundStream {
public:
    VorbisStream(std::shared_ptr<const Bytes> data, Handle v) : data_(std::move(data)), v_(std::move(v)) {
        const stb_vorbis_info info = stb_vorbis_get_info(v_.get());
        rate_ = info.sample_rate;
        channels_ = static_cast<std::uint16_t>(info.channels);
        const auto length = stb_vorbis_stream_length_in_samples64(v_.get());
        frames_ = length > 0 ? static_cast<std::uint64_t>(length) : 0;
    }

    std::uint32_t sample_rate() const override { return rate_; }
    std::uint16_t channels() const override { return channels_; }
    std::uint64_t frames() const override { return frames_; }

    std::size_t read(std::int16_t* out, std::size_t frames) override {
        std::size_t done = 0;
        while (done < frames && error_.empty()) {
            const std::size_t want = std::min<std::size_t>(frames - done, 1u << 16);
            const int got = stb_vorbis_get_samples_short_interleaved(
                v_.get(), channels_, out + done * channels_, static_cast<int>(want * channels_));
            if (got <= 0) {
                const int e = stb_vorbis_get_error(v_.get());
                if (e != VORBIS__no_error && e != VORBIS_unexpected_eof) {
                    error_ = vorbis_error(e);
                }
                break;
            }
            done += static_cast<std::size_t>(got);
        }
        return done;
    }

    bool rewind() override { return error_.empty() && stb_vorbis_seek_start(v_.get()) != 0; }
    const std::string& error() const override { return error_; }

private:
    std::shared_ptr<const Bytes> data_; // stb_vorbis reads from these bytes
    Handle v_;
    std::uint32_t rate_ = 0;
    std::uint16_t channels_ = 0;
    std::uint64_t frames_ = 0;
    std::string error_;
};

class ClipStream final : public model::SoundStream {
public:
    explicit ClipStream(model::SoundClip clip) : clip_(std::move(clip)) {}

    std::uint32_t sample_rate() const override { return clip_.sample_rate; }
    std::uint16_t channels() const override { return clip_.channels; }
    std::uint64_t frames() const override { return clip_.frames(); }
    std::size_t read(std::int16_t* out, std::size_t frames) override {
        const std::size_t n = std::min(frames, clip_.frames() - position_);
        std::memcpy(out, clip_.samples.data() + position_ * clip_.channels, n * clip_.channels * sizeof(std::int16_t));
        position_ += n;
        return n;
    }
    bool rewind() override {
        position_ = 0;
        return true;
    }
    const std::string& error() const override { return error_; }

private:
    model::SoundClip clip_;
    std::size_t position_ = 0;
    std::string error_;
};

} // namespace

SoundFormat detect_sound_format(ByteView data) noexcept {
    if (data.size() >= 12 && std::memcmp(data.data(), "RIFF", 4) == 0 && std::memcmp(data.data() + 8, "WAVE", 4) == 0) {
        return SoundFormat::Wav;
    }
    if (data.size() >= 4 && std::memcmp(data.data(), "OggS", 4) == 0) {
        return SoundFormat::OggVorbis;
    }
    return SoundFormat::Unknown;
}

Result<SoundInfo> probe_vorbis(ByteView data) {
    auto v = open(data);
    if (!v) {
        return v.error();
    }
    const stb_vorbis_info i = stb_vorbis_get_info(v->get());
    SoundInfo info;
    info.format = SoundFormat::OggVorbis;
    info.encoding = "Vorbis";
    info.sample_rate = i.sample_rate;
    info.channels = static_cast<std::uint16_t>(i.channels);
    const auto length = stb_vorbis_stream_length_in_samples64(v->get());
    info.frames = length > 0 ? static_cast<std::uint64_t>(length) : 0;
    return info;
}

Result<model::SoundClip> read_vorbis(ByteView data) {
    auto v = open(data);
    if (!v) {
        return v.error();
    }
    const stb_vorbis_info i = stb_vorbis_get_info(v->get());
    model::SoundClip clip;
    clip.sample_rate = i.sample_rate;
    clip.channels = static_cast<std::uint16_t>(i.channels);
    const auto length = stb_vorbis_stream_length_in_samples64(v->get());
    // The stated length comes from the last page; trust it only as a reservation hint.
    if (length > 0 && length < (1ll << 31)) {
        clip.samples.reserve(static_cast<std::size_t>(length) * clip.channels);
    }
    constexpr std::size_t kChunk = 4096;
    std::size_t frames = 0;
    for (;;) {
        clip.samples.resize((frames + kChunk) * clip.channels);
        const int got = stb_vorbis_get_samples_short_interleaved(
            v->get(), clip.channels, clip.samples.data() + frames * clip.channels,
            static_cast<int>(kChunk * clip.channels));
        if (got <= 0) {
            const int e = stb_vorbis_get_error(v->get());
            if (e != VORBIS__no_error && e != VORBIS_unexpected_eof) {
                return make_error(vorbis_error(e));
            }
            break;
        }
        frames += static_cast<std::size_t>(got);
    }
    clip.samples.resize(frames * clip.channels);
    return clip;
}

Result<std::unique_ptr<model::SoundStream>> open_vorbis_stream(std::shared_ptr<const Bytes> data) {
    if (!data) {
        return make_error("no data");
    }
    auto v = open(*data);
    if (!v) {
        return v.error();
    }
    return std::unique_ptr<model::SoundStream>(std::make_unique<VorbisStream>(std::move(data), std::move(*v)));
}

std::unique_ptr<model::SoundStream> make_clip_stream(model::SoundClip clip) {
    return std::make_unique<ClipStream>(std::move(clip));
}

Result<SoundInfo> probe_sound(ByteView data) {
    switch (detect_sound_format(data)) {
    case SoundFormat::Wav: return probe_wav(data);
    case SoundFormat::OggVorbis: return probe_vorbis(data);
    case SoundFormat::Unknown: break;
    }
    return make_error("not a WAV or Ogg file");
}

Result<model::SoundClip> read_sound(ByteView data) {
    switch (detect_sound_format(data)) {
    case SoundFormat::Wav: return read_wav(data);
    case SoundFormat::OggVorbis: return read_vorbis(data);
    case SoundFormat::Unknown: break;
    }
    return make_error("not a WAV or Ogg file");
}

Result<std::unique_ptr<model::SoundStream>> open_sound_stream(std::shared_ptr<const Bytes> data) {
    if (!data) {
        return make_error("no data");
    }
    switch (detect_sound_format(*data)) {
    case SoundFormat::Wav: {
        auto clip = read_wav(*data);
        if (!clip) {
            return clip.error();
        }
        return make_clip_stream(std::move(*clip));
    }
    case SoundFormat::OggVorbis: return open_vorbis_stream(std::move(data));
    case SoundFormat::Unknown: break;
    }
    return make_error("not a WAV or Ogg file");
}

} // namespace oe::codec::audio
