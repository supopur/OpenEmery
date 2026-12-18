// MPEG-1 clips: pictures through pl_mpeg, sound through minimp3 over pl_mpeg's demultiplexer
// (oe/codec/video/mpeg.hpp, docs/formats/mpeg.md, D-137).
#include "oe/codec/video/mpeg.hpp"

#include <pl_mpeg.h>
#include <minimp3.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

namespace oe::codec::video {
namespace {

// pl_mpeg reads memory through a non-const pointer; with free_when_done = 0 it never writes or frees it.
std::uint8_t* writable(ByteView data) { return const_cast<std::uint8_t*>(data.data()); }

// Compressed sound kept ahead of the decoder: more than the longest MPEG audio frame (Layer II at
// 384 kbit/s and 32 kHz: 1728 bytes), so that a frame is always whole when it is decoded.
constexpr std::size_t kAhead = 4096;
// A PES packet holds at most 65535 bytes: the buffer never grows past this after opening.
constexpr std::size_t kPending = kAhead + 65536 + 1024;
// read_mpeg_audio stops here (a clip is seconds long; a damaged file must not fill the memory).
constexpr std::size_t kMaxClipSamples = std::size_t{48000} * 2 * 60 * 10;

// The first audio stream of a system stream, decoded frame by frame.
class MpegAudioStream final : public model::SoundStream {
  public:
    MpegAudioStream(ByteView view, std::shared_ptr<const Bytes> owner)
        : owner_(std::move(owner)), view_(view), pcm_(MINIMP3_MAX_SAMPLES_PER_FRAME) {
        pending_.reserve(kPending);
    }
    ~MpegAudioStream() override {
        if (demux_) {
            plm_demux_destroy(demux_);
        }
    }
    MpegAudioStream(const MpegAudioStream&) = delete;
    MpegAudioStream& operator=(const MpegAudioStream&) = delete;

    // Finds the stream and decodes its first frame, which fixes the rate and channels.
    Result<void> open() {
        if (view_.size() < 4 || view_.size() > 0x7fffffffu) {
            return make_error("not an MPEG system stream");
        }
        plm_buffer_t* buffer = plm_buffer_create_with_memory(writable(view_), view_.size(), 0);
        if (!buffer) {
            return make_error("out of memory");
        }
        demux_ = plm_demux_create(buffer, 1);
        if (!demux_) {
            plm_buffer_destroy(buffer);
            return make_error("out of memory");
        }
        if (!plm_demux_has_headers(demux_)) {
            return make_error("not an MPEG system stream (no system header)");
        }
        if (plm_demux_get_num_audio_streams(demux_) <= 0) {
            return make_error("the clip has no sound");
        }
        mp3dec_init(&decoder_);
        if (!decode_frame(true)) {
            return make_error("no MPEG audio frame could be decoded");
        }
        return {};
    }

    int layer() const { return layer_; }

    std::uint32_t sample_rate() const override { return rate_; }
    std::uint16_t channels() const override { return channels_; }
    std::uint64_t frames() const override { return 0; }

    std::size_t read(std::int16_t* out, std::size_t frames) override {
        std::size_t done = 0;
        while (done < frames) {
            if (pcm_pos_ >= pcm_len_ && !decode_frame(false)) {
                break;
            }
            const std::size_t have = (pcm_len_ - pcm_pos_) / channels_;
            const std::size_t take = std::min(have, frames - done);
            std::memcpy(out + done * channels_, pcm_.data() + pcm_pos_, take * channels_ * sizeof(std::int16_t));
            pcm_pos_ += take * channels_;
            done += take;
        }
        return done;
    }

    bool rewind() override {
        if (!demux_) {
            return false;
        }
        plm_demux_rewind(demux_);
        mp3dec_init(&decoder_);
        pending_.clear();
        pending_pos_ = 0;
        pcm_pos_ = pcm_len_ = 0;
        demux_ended_ = false;
        return true;
    }

    const std::string& error() const override { return error_; }

  private:
    // Moves the demultiplexer on until kAhead bytes of sound wait or the file ends.
    void fill() {
        if (pending_pos_ > 0) {
            const std::size_t left = pending_.size() - pending_pos_;
            std::memmove(pending_.data(), pending_.data() + pending_pos_, left);
            pending_.resize(left);
            pending_pos_ = 0;
        }
        while (!demux_ended_ && pending_.size() < kAhead) {
            const plm_packet_t* p = plm_demux_decode(demux_);
            if (!p) {
                demux_ended_ = true;
                break;
            }
            if (p->type == PLM_DEMUX_PACKET_AUDIO_1 && p->data && p->length > 0 && p->length <= 65535) {
                pending_.insert(pending_.end(), p->data, p->data + p->length);
            }
        }
    }

    // Decodes the next frame into pcm_; false at the end. `first`: the frame that sets the format.
    bool decode_frame(bool first) {
        for (int guard = 0; guard < 1 << 20; ++guard) {
            if (pending_.size() - pending_pos_ < kAhead && !demux_ended_) {
                fill();
            }
            const std::size_t avail = pending_.size() - pending_pos_;
            if (avail == 0) {
                return false;
            }
            mp3dec_frame_info_t info{};
            const int samples = mp3dec_decode_frame(&decoder_, pending_.data() + pending_pos_, static_cast<int>(avail),
                                                    pcm_.data(), &info);
            if (info.frame_bytes <= 0 || static_cast<std::size_t>(info.frame_bytes) > avail) {
                if (demux_ended_) {
                    return false; // nothing more to find
                }
                pending_pos_ += 1; // no progress: should not happen with kAhead bytes waiting
                continue;
            }
            pending_pos_ += static_cast<std::size_t>(info.frame_bytes);
            if (samples <= 0 || (info.channels != 1 && info.channels != 2) || info.hz <= 0) {
                continue; // garbage, a damaged frame or the bit reservoir filling
            }
            if (first) {
                rate_ = static_cast<std::uint32_t>(info.hz);
                channels_ = static_cast<std::uint16_t>(info.channels);
                layer_ = info.layer;
                first = false;
            } else if (static_cast<std::uint32_t>(info.hz) != rate_ || info.channels != channels_) {
                continue; // another format mid-stream: not played
            }
            pcm_pos_ = 0;
            pcm_len_ = static_cast<std::size_t>(samples) * channels_;
            return true;
        }
        error_ = "MPEG audio: no frame found";
        return false;
    }

    std::shared_ptr<const Bytes> owner_;
    ByteView view_;
    plm_demux_t* demux_ = nullptr; // owns its buffer
    bool demux_ended_ = false;
    mp3dec_t decoder_{};
    std::vector<std::uint8_t> pending_; // compressed sound not decoded yet, from pending_pos_
    std::size_t pending_pos_ = 0;
    std::vector<std::int16_t> pcm_;     // the last frame decoded, from pcm_pos_ to pcm_len_
    std::size_t pcm_pos_ = 0, pcm_len_ = 0;
    std::uint32_t rate_ = 0;
    std::uint16_t channels_ = 0;
    int layer_ = 0;
    std::string error_;
};

} // namespace

bool is_mpeg(ByteView data) noexcept {
    return data.size() >= 4 && data[0] == 0 && data[1] == 0 && data[2] == 1 && (data[3] == 0xBA || data[3] == 0xB3);
}

struct MpegVideo::Impl {
    std::shared_ptr<const Bytes> data;
    plm_t* plm = nullptr;
    ~Impl() {
        if (plm) {
            plm_destroy(plm);
        }
    }
};

MpegVideo::MpegVideo(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
MpegVideo::~MpegVideo() = default;

Result<std::unique_ptr<MpegVideo>> MpegVideo::open(std::shared_ptr<const Bytes> data) {
    if (!data || !is_mpeg(*data) || data->size() > 0x7fffffffu) {
        return make_error("not an MPEG-1 file");
    }
    auto impl = std::make_unique<Impl>();
    impl->data = data;
    impl->plm = plm_create_with_memory(writable(*data), data->size(), 0);
    if (!impl->plm) {
        return make_error("out of memory");
    }
    plm_set_audio_enabled(impl->plm, 0);
    if (!plm_has_headers(impl->plm) && !plm_probe(impl->plm, data->size())) {
        return make_error("no MPEG-1 headers found");
    }
    if (plm_get_num_video_streams(impl->plm) <= 0) {
        return make_error("the file has no video stream");
    }
    const int w = plm_get_width(impl->plm), h = plm_get_height(impl->plm);
    const double rate = plm_get_framerate(impl->plm);
    if (w <= 0 || h <= 0 || static_cast<std::uint32_t>(w) > kMaxMpegWidth ||
        static_cast<std::uint32_t>(h) > kMaxMpegHeight) {
        return make_error("bad picture size " + std::to_string(w) + " x " + std::to_string(h));
    }
    if (!std::isfinite(rate) || rate <= 0 || rate > 120) {
        return make_error("bad frame rate");
    }
    std::unique_ptr<MpegVideo> out(new MpegVideo(std::move(impl)));
    out->width_ = static_cast<std::uint32_t>(w);
    out->height_ = static_cast<std::uint32_t>(h);
    out->frame_rate_ = rate;
    const double d = plm_get_duration(out->impl_->plm);
    out->duration_ = std::isfinite(d) && d > 0 ? d : 0;
    plm_rewind(out->impl_->plm); // the duration was found by reading the end
    return out;
}

std::optional<double> MpegVideo::next(std::span<std::uint8_t> rgba) {
    if (rgba.size() < frame_bytes()) {
        return std::nullopt;
    }
    plm_frame_t* f = plm_decode_video(impl_->plm);
    if (!f || f->width != width_ || f->height != height_) {
        return std::nullopt; // the end, or a new size mid-stream (not played)
    }
    plm_frame_to_rgba(f, rgba.data(), static_cast<int>(width_ * 4));
    // pl_mpeg leaves the fourth byte as it is.
    const std::size_t n = std::size_t{width_} * height_;
    for (std::size_t i = 0; i < n; ++i) {
        rgba[i * 4 + 3] = 255;
    }
    return static_cast<double>(decoded_++) / frame_rate_;
}

void MpegVideo::rewind() {
    plm_rewind(impl_->plm);
    decoded_ = 0;
}

Result<MpegInfo> probe_mpeg(ByteView data) {
    if (!is_mpeg(data) || data.size() > 0x7fffffffu) {
        return make_error("not an MPEG-1 file");
    }
    MpegInfo info;
    plm_t* plm = plm_create_with_memory(writable(data), data.size(), 0);
    if (!plm) {
        return make_error("out of memory");
    }
    const bool headers = plm_has_headers(plm) || plm_probe(plm, data.size());
    if (headers && plm_get_num_video_streams(plm) > 0) {
        info.width = static_cast<std::uint32_t>(std::max(plm_get_width(plm), 0));
        info.height = static_cast<std::uint32_t>(std::max(plm_get_height(plm), 0));
        const double rate = plm_get_framerate(plm);
        info.frame_rate = std::isfinite(rate) && rate > 0 ? rate : 0;
        const double d = plm_get_duration(plm);
        info.duration = std::isfinite(d) && d > 0 ? d : 0;
    }
    plm_destroy(plm);
    if (!headers) {
        return make_error("no MPEG-1 headers found");
    }
    if (data[3] == 0xBA) {
        MpegAudioStream audio(data, nullptr);
        if (audio.open()) {
            info.has_audio = true;
            info.audio_layer = audio.layer();
            info.sample_rate = audio.sample_rate();
            info.channels = audio.channels();
        }
    }
    return info;
}

Result<std::unique_ptr<model::SoundStream>> open_mpeg_audio(std::shared_ptr<const Bytes> data) {
    if (!data || data->size() < 4 || (*data)[3] != 0xBA || !is_mpeg(*data)) {
        return make_error("not an MPEG system stream");
    }
    const ByteView view(*data);
    auto stream = std::make_unique<MpegAudioStream>(view, std::move(data));
    if (auto r = stream->open(); !r) {
        return r.error();
    }
    return std::unique_ptr<model::SoundStream>(std::move(stream));
}

Result<model::SoundClip> read_mpeg_audio(ByteView data) {
    if (!is_mpeg(data) || data[3] != 0xBA) {
        return make_error("not an MPEG system stream");
    }
    MpegAudioStream stream(data, nullptr);
    if (auto r = stream.open(); !r) {
        return r.error();
    }
    model::SoundClip clip;
    clip.sample_rate = stream.sample_rate();
    clip.channels = stream.channels();
    std::int16_t block[4096];
    const std::size_t frames = sizeof(block) / sizeof(block[0]) / clip.channels;
    for (;;) {
        const std::size_t n = stream.read(block, frames);
        clip.samples.insert(clip.samples.end(), block, block + n * clip.channels);
        if (n < frames || clip.samples.size() >= kMaxClipSamples) {
            break;
        }
    }
    if (clip.samples.empty()) {
        return make_error("the clip's sound is empty");
    }
    return clip;
}

} // namespace oe::codec::video
