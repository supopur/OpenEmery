#pragma once
// MPEG-1 video files (`.mpg`): the supervisor window's clips (docs/formats/mpeg.md). Not a format of
// the original game (it plays them through a common decoder), so not in codec/legacy.
//
// Every clip of the base game and of the target mods is an MPEG-1 system stream (pack headers
// 00 00 01 BA) with one MPEG-1 video stream (160 x 120 or 160 x 90, 25 pictures a second) and, mostly,
// one MPEG audio stream: Layer II in the base game, Layer II or III in the mods, mono or stereo. The
// video is decoded by pl_mpeg, the sound by minimp3, each over the demultiplexed packets of its own
// stream (D-137).
//
// The decoders keep their own copy of nothing: they read the file's bytes, which the caller hands
// over in a shared_ptr that they keep alive. Every buffer is made when a clip is opened; decoding a
// picture or a block of sound allocates nothing. Bad files give an error or an early end, never a
// read outside the bytes.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/sound.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>

namespace oe::codec::video {

// Larger pictures are refused (a clip is a picture in a small window; this keeps a damaged header
// from asking for a huge buffer).
inline constexpr std::uint32_t kMaxMpegWidth = 1920;
inline constexpr std::uint32_t kMaxMpegHeight = 1088;

// By the first bytes: a pack header (system stream, 00 00 01 BA) or a sequence header (a lone video
// stream, 00 00 01 B3).
bool is_mpeg(ByteView data) noexcept;

struct MpegInfo {
    std::uint32_t width = 0, height = 0; // pictures, in pixels
    double frame_rate = 0;               // pictures a second
    double duration = 0;                 // seconds; 0 if not known
    bool has_audio = false;
    int audio_layer = 0;                 // 1, 2 or 3; 0 without sound
    std::uint32_t sample_rate = 0;
    std::uint16_t channels = 0;
};

// Reads the headers (and the first sound frame).
Result<MpegInfo> probe_mpeg(ByteView data);

// The pictures of a clip, one after another.
class MpegVideo {
  public:
    static Result<std::unique_ptr<MpegVideo>> open(std::shared_ptr<const Bytes> data);
    ~MpegVideo();
    MpegVideo(const MpegVideo&) = delete;
    MpegVideo& operator=(const MpegVideo&) = delete;

    std::uint32_t width() const { return width_; }
    std::uint32_t height() const { return height_; }
    double frame_rate() const { return frame_rate_; }
    // Seconds; 0 if not known.
    double duration() const { return duration_; }
    // Bytes of one RGBA picture: width * height * 4.
    std::size_t frame_bytes() const { return std::size_t{width_} * height_ * 4; }

    // Decodes the next picture into `rgba` (frame_bytes() long, rows top to bottom, alpha 255) and
    // returns its time in seconds from the clip's start (its number over the frame rate), or nothing
    // at the end or if `rgba` is too short.
    std::optional<double> next(std::span<std::uint8_t> rgba);
    // Starts again from the first picture.
    void rewind();

  private:
    struct Impl;
    explicit MpegVideo(std::unique_ptr<Impl> impl);

    std::unique_ptr<Impl> impl_;
    std::uint32_t width_ = 0, height_ = 0;
    double frame_rate_ = 0, duration_ = 0;
    std::uint64_t decoded_ = 0;
};

// The sound of a clip as a stream that decodes on demand (the audio engine's streaming thread reads
// it). An error if the clip has no sound or its first frame cannot be decoded.
Result<std::unique_ptr<model::SoundStream>> open_mpeg_audio(std::shared_ptr<const Bytes> data);

// The whole sound of a clip (tests, tools).
Result<model::SoundClip> read_mpeg_audio(ByteView data);

} // namespace oe::codec::video
