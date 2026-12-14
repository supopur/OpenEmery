#pragma once
// Audio output device (SDL3 audio). The device calls `render` on its own
// real-time thread whenever it needs more sound; render must not allocate, lock
// or wait (oe::audio::Engine::render is written for this).

#include "oe/core/result.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace oe::drivers {

struct AudioDeviceConfig {
    std::uint32_t sample_rate = 48000; // rate of the frames render() writes; SDL converts if needed
    std::uint32_t buffer_frames = 512; // requested device buffer (latency); a hint
};

// Writes `frames` interleaved stereo float frames (left, right) into `out`.
using AudioRenderFn = std::function<void(float* out, std::size_t frames)>;

class AudioDevice {
public:
    // Opens the default output device and starts calling `render`.
    static Result<std::unique_ptr<AudioDevice>> open(const AudioDeviceConfig& config, AudioRenderFn render);

    virtual ~AudioDevice() = default; // stops the callbacks before returning

    virtual std::string name() const = 0;
    virtual std::uint32_t device_sample_rate() const = 0;
    virtual std::uint32_t device_buffer_frames() const = 0;
};

} // namespace oe::drivers
