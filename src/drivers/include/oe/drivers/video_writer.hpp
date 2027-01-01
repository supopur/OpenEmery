#pragma once
// Writes a film (docs/studio-plan.md "Export"): pictures and sound in, one file out. The encoder is the
// system's (AVFoundation, Media Foundation) or an installed ffmpeg; none is shipped.

#include "oe/core/result.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <string>

namespace oe::drivers {

enum class VideoBackend : std::uint8_t {
    System,   // MP4, H.264 and AAC, by the operating system
    Ffmpeg,   // the same through an installed ffmpeg
    Pictures, // a folder of PNG files and sound.wav
};

struct VideoConfig {
    std::string path; // UTF-8: the .mp4, or the folder
    std::uint32_t width = 1920, height = 1080; // even
    std::uint32_t fps = 30;
    std::uint32_t bit_rate = 0; // a second; 0: from size and rate
    std::uint32_t sample_rate = 48000; // stereo; 0: no sound
};

class VideoWriter {
  public:
    virtual ~VideoWriter() = default; // unfinished: what was written is removed
    // The next picture, RGBA8 sRGB, width * height * 4 bytes, top row first.
    virtual Result<void> picture(std::span<const std::uint8_t> rgba) = 0;
    // The next sound, interleaved stereo.
    virtual Result<void> sound(std::span<const float> samples) = 0;
    virtual Result<void> finish() = 0; // only now does the file have its name
};

bool video_backend_available(VideoBackend backend);
Result<std::unique_ptr<VideoWriter>> open_video(VideoBackend backend, const VideoConfig& config);

} // namespace oe::drivers
