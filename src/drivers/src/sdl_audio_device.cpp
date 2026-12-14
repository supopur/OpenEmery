// AudioDevice on SDL3: one audio stream bound to the default playback device; SDL
// calls us from its audio thread and converts our float stereo to the device format.

#include "oe/drivers/audio_device.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <string>

namespace oe::drivers {
namespace {

constexpr std::size_t kChunkFrames = 2048;

class SdlAudioDevice final : public AudioDevice {
public:
    explicit SdlAudioDevice(AudioRenderFn render) : render_(std::move(render)) {}

    ~SdlAudioDevice() override {
        if (stream_) {
            SDL_DestroyAudioStream(stream_); // closes the device; no callback runs after this
        }
        if (initialized_) {
            SDL_QuitSubSystem(SDL_INIT_AUDIO);
        }
    }

    Result<void> init(const AudioDeviceConfig& config) {
        if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
            return make_error(std::string("SDL_InitSubSystem(audio): ") + SDL_GetError());
        }
        initialized_ = true;
        const std::string frames = std::to_string(std::clamp<std::uint32_t>(config.buffer_frames, 64, 8192));
        SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, frames.c_str());
        SDL_AudioSpec spec{};
        spec.format = SDL_AUDIO_F32;
        spec.channels = 2;
        spec.freq = static_cast<int>(config.sample_rate);
        stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, &SdlAudioDevice::callback, this);
        if (!stream_) {
            return make_error(std::string("SDL_OpenAudioDeviceStream: ") + SDL_GetError());
        }
        const SDL_AudioDeviceID device = SDL_GetAudioStreamDevice(stream_);
        if (const char* n = SDL_GetAudioDeviceName(device)) {
            name_ = n;
        }
        SDL_AudioSpec device_spec{};
        int device_frames = 0;
        if (SDL_GetAudioDeviceFormat(device, &device_spec, &device_frames)) {
            device_rate_ = static_cast<std::uint32_t>(device_spec.freq);
            device_frames_ = static_cast<std::uint32_t>(std::max(device_frames, 0));
        }
        if (!SDL_ResumeAudioStreamDevice(stream_)) {
            return make_error(std::string("SDL_ResumeAudioStreamDevice: ") + SDL_GetError());
        }
        return {};
    }

    std::string name() const override { return name_; }
    std::uint32_t device_sample_rate() const override { return device_rate_; }
    std::uint32_t device_buffer_frames() const override { return device_frames_; }

private:
    static void SDLCALL callback(void* user, SDL_AudioStream* stream, int additional, int /*total*/) {
        auto* self = static_cast<SdlAudioDevice*>(user);
        std::size_t frames = additional > 0 ? static_cast<std::size_t>(additional) / (2 * sizeof(float)) : 0;
        while (frames > 0) {
            const std::size_t n = std::min(frames, kChunkFrames);
            self->render_(self->buffer_, n);
            SDL_PutAudioStreamData(stream, self->buffer_, static_cast<int>(n * 2 * sizeof(float)));
            frames -= n;
        }
    }

    AudioRenderFn render_;
    SDL_AudioStream* stream_ = nullptr;
    bool initialized_ = false;
    std::string name_ = "default";
    std::uint32_t device_rate_ = 0;
    std::uint32_t device_frames_ = 0;
    float buffer_[kChunkFrames * 2] = {};
};

} // namespace

Result<std::unique_ptr<AudioDevice>> AudioDevice::open(const AudioDeviceConfig& config, AudioRenderFn render) {
    if (!render) {
        return make_error("no render function");
    }
    auto device = std::make_unique<SdlAudioDevice>(std::move(render));
    if (auto r = device->init(config); !r) {
        return r.error();
    }
    return std::unique_ptr<AudioDevice>(std::move(device));
}

} // namespace oe::drivers
