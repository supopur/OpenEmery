// The backend choice, what the backends share, and the PNG and WAV writer.

#include "oe/drivers/video_writer.hpp"

#include "oe/codec/image/image.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <system_error>
#include <utility>
#include <vector>

// Shared with the other video_writer_* files, which declare what they use.
namespace oe::drivers::video {

std::filesystem::path path_from_utf8(const std::string& utf8);
std::string utf8_from_path(const std::filesystem::path& path);
std::filesystem::path temporary_beside(const std::filesystem::path& target, const char* extension);
Result<void> move_over(const std::filesystem::path& from, const std::filesystem::path& to);
std::uint32_t bit_rate_for(const VideoConfig& config);
Result<void> check_picture(const VideoConfig& config, std::size_t bytes);
Result<void> check_sound(const VideoConfig& config, std::size_t values);
void append_pcm16(std::span<const float> samples, std::vector<std::uint8_t>& out);
std::array<std::uint8_t, 44> wav_header(std::uint32_t sample_rate, std::uint32_t data_bytes);

bool system_available();
Result<std::unique_ptr<VideoWriter>> open_system(const VideoConfig& config);
bool ffmpeg_available();
Result<std::unique_ptr<VideoWriter>> open_ffmpeg(const VideoConfig& config);

std::filesystem::path path_from_utf8(const std::string& utf8) {
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

std::string utf8_from_path(const std::filesystem::path& path) {
    const std::u8string u = path.u8string();
    return std::string(u.begin(), u.end());
}

// A name not in use, in the folder of `target`, which keeps the final rename on one disk.
std::filesystem::path temporary_beside(const std::filesystem::path& target, const char* extension) {
    std::random_device random;
    const auto time = static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
    std::filesystem::path result;
    std::error_code error;
    for (int attempt = 0; attempt < 16; ++attempt) {
        char name[48];
        std::snprintf(name, sizeof name, "oe-part-%08x%08x", static_cast<unsigned>(random()),
                      static_cast<unsigned>((time + static_cast<std::uint64_t>(attempt)) & 0xffffffffU));
        result = target.parent_path() / (std::string(name) + extension);
        if (!std::filesystem::exists(result, error)) {
            break;
        }
    }
    return result;
}

Result<void> move_over(const std::filesystem::path& from, const std::filesystem::path& to) {
    std::error_code error;
    std::filesystem::rename(from, to, error); // replaces an existing file
    if (error) {
        return make_error("cannot write " + utf8_from_path(to) + ": " + error.message());
    }
    return {};
}

// 0.2 bits a pixel and frame, from 2 to 120 Mbit/s: 12.4 Mbit/s for 1080p at 30 fps.
std::uint32_t bit_rate_for(const VideoConfig& config) {
    if (config.bit_rate != 0) {
        return config.bit_rate;
    }
    const std::uint64_t rate = std::uint64_t{config.width} * config.height * config.fps / 5;
    return static_cast<std::uint32_t>(std::clamp<std::uint64_t>(rate, 2'000'000, 120'000'000));
}

Result<void> check_picture(const VideoConfig& config, std::size_t bytes) {
    if (bytes != std::size_t{config.width} * config.height * 4) {
        return make_error("the picture has the wrong size");
    }
    return {};
}

Result<void> check_sound(const VideoConfig& config, std::size_t values) {
    if (config.sample_rate == 0 && values != 0) {
        return make_error("this film has no sound");
    }
    if (values % 2 != 0) {
        return make_error("the sound is not in stereo pairs");
    }
    return {};
}

// Little-endian 16 bit, clipped; not a number becomes silence.
void append_pcm16(std::span<const float> samples, std::vector<std::uint8_t>& out) {
    out.reserve(out.size() + samples.size() * 2);
    for (const float sample : samples) {
        const float clean = std::isnan(sample) ? 0.0f : std::clamp(sample, -1.0f, 1.0f);
        const auto value =
            static_cast<std::uint16_t>(static_cast<std::int16_t>(std::lround(clean * 32767.0f)));
        out.push_back(static_cast<std::uint8_t>(value & 0xffU));
        out.push_back(static_cast<std::uint8_t>(value >> 8));
    }
}

std::array<std::uint8_t, 44> wav_header(std::uint32_t sample_rate, std::uint32_t data_bytes) {
    std::array<std::uint8_t, 44> header{};
    std::size_t at = 0;
    const auto tag = [&](const char* text) {
        for (int i = 0; i < 4; ++i) {
            header[at++] = static_cast<std::uint8_t>(text[i]);
        }
    };
    const auto number = [&](std::uint32_t value, int bytes) {
        for (int i = 0; i < bytes; ++i) {
            header[at++] = static_cast<std::uint8_t>((value >> (8 * i)) & 0xffU);
        }
    };
    tag("RIFF");
    number(data_bytes + 36, 4);
    tag("WAVE");
    tag("fmt ");
    number(16, 4);
    number(1, 2); // PCM
    number(2, 2); // stereo
    number(sample_rate, 4);
    number(sample_rate * 4, 4);
    number(4, 2);
    number(16, 2);
    tag("data");
    number(data_bytes, 4);
    return header;
}

#if !defined(__APPLE__) && !defined(_WIN32)
bool system_available() {
    return false;
}

Result<std::unique_ptr<VideoWriter>> open_system(const VideoConfig&) {
    return make_error("this system has no video encoder; use ffmpeg or pictures");
}
#endif

} // namespace oe::drivers::video

namespace oe::drivers {
namespace {

namespace fs = std::filesystem;

constexpr std::uint32_t kMaxSide = 16384;
constexpr std::uint64_t kMaxWavData = 0xffffffffULL - 36;

bool holds_a_film(const fs::path& folder) {
    std::error_code error;
    for (fs::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
        const std::string name = video::utf8_from_path(it->path().filename());
        if (name == "sound.wav" || (name.starts_with("frame_") && name.ends_with(".png"))) {
            return true;
        }
    }
    return static_cast<bool>(error); // unreadable: leave it alone
}

class PictureWriter final : public VideoWriter {
  public:
    PictureWriter(VideoConfig config, fs::path target)
        : config_(std::move(config)), target_(std::move(target)) {}

    ~PictureWriter() override {
        sound_.close();
        if (finished_) {
            return;
        }
        std::error_code error;
        for (const auto& file : files_) {
            fs::remove(file, error);
        }
        if (!folder_.empty()) {
            fs::remove(folder_, error); // only if empty
        }
    }

    Result<void> start() {
        folder_ = video::temporary_beside(target_, "");
        std::error_code error;
        if (!fs::create_directory(folder_, error)) {
            folder_.clear();
            return make_error("cannot create a folder beside " + video::utf8_from_path(target_));
        }
        if (config_.sample_rate != 0) {
            files_.push_back(folder_ / "sound.wav");
            sound_.open(files_.back(), std::ios::binary | std::ios::trunc);
            write_header();
            if (!sound_) {
                return make_error("cannot write sound.wav");
            }
        }
        return {};
    }

    Result<void> picture(std::span<const std::uint8_t> rgba) override {
        if (auto ready = check_open(); !ready) {
            return ready;
        }
        if (auto size = video::check_picture(config_, rgba.size()); !size) {
            return size;
        }
        model::Image image;
        image.width = config_.width;
        image.height = config_.height;
        image.rgba.assign(rgba.begin(), rgba.end());
        const auto png = codec::image::write_png(image);
        if (!png) {
            return fail(png.error().message);
        }
        char name[32];
        std::snprintf(name, sizeof name, "frame_%06llu.png", static_cast<unsigned long long>(frames_ + 1));
        files_.push_back(folder_ / name);
        std::ofstream file(files_.back(), std::ios::binary | std::ios::trunc);
        file.write(reinterpret_cast<const char*>(png->data()), static_cast<std::streamsize>(png->size()));
        file.close();
        if (!file) {
            return fail("cannot write a picture; is the disk full?");
        }
        ++frames_;
        return {};
    }

    Result<void> sound(std::span<const float> samples) override {
        if (auto ready = check_open(); !ready) {
            return ready;
        }
        if (auto size = video::check_sound(config_, samples.size()); !size) {
            return size;
        }
        if (samples.empty()) {
            return {};
        }
        std::vector<std::uint8_t> bytes;
        video::append_pcm16(samples, bytes);
        if (data_bytes_ + bytes.size() > kMaxWavData) {
            return fail("the sound is too long for a WAV file");
        }
        sound_.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!sound_) {
            return fail("cannot write sound.wav; is the disk full?");
        }
        data_bytes_ += bytes.size();
        return {};
    }

    Result<void> finish() override {
        if (auto ready = check_open(); !ready) {
            return ready;
        }
        if (frames_ == 0) {
            return fail("the film has no pictures");
        }
        if (config_.sample_rate != 0) {
            sound_.seekp(0);
            write_header();
            sound_.close();
            if (!sound_) {
                return fail("cannot write sound.wav; is the disk full?");
            }
        }
        std::error_code error;
        if (!fs::exists(target_, error)) {
            if (auto moved = video::move_over(folder_, target_); !moved) {
                return fail(moved.error().message);
            }
        } else {
            for (auto& file : files_) {
                const fs::path to = target_ / file.filename();
                if (auto moved = video::move_over(file, to); !moved) {
                    return fail(moved.error().message);
                }
                file = to; // still ours until all are there
            }
            fs::remove(folder_, error);
        }
        finished_ = true;
        return {};
    }

  private:
    void write_header() {
        const auto header = video::wav_header(config_.sample_rate, static_cast<std::uint32_t>(data_bytes_));
        sound_.write(reinterpret_cast<const char*>(header.data()),
                     static_cast<std::streamsize>(header.size()));
    }

    Result<void> check_open() const {
        if (finished_) {
            return make_error("the film is already finished");
        }
        if (!failure_.empty()) {
            return make_error(failure_);
        }
        return {};
    }

    Error fail(const std::string& message) {
        failure_ = message;
        return make_error(message);
    }

    VideoConfig config_;
    fs::path target_;
    fs::path folder_;
    std::vector<fs::path> files_;
    std::ofstream sound_;
    std::uint64_t frames_ = 0;
    std::uint64_t data_bytes_ = 0;
    std::string failure_;
    bool finished_ = false;
};

} // namespace

bool video_backend_available(VideoBackend backend) {
    switch (backend) {
    case VideoBackend::System:
        return video::system_available();
    case VideoBackend::Ffmpeg:
        return video::ffmpeg_available();
    case VideoBackend::Pictures:
        return true;
    }
    return false;
}

Result<std::unique_ptr<VideoWriter>> open_video(VideoBackend backend, const VideoConfig& config) {
    if (config.width == 0 || config.height == 0 || config.width % 2 != 0 || config.height % 2 != 0 ||
        config.width > kMaxSide || config.height > kMaxSide) {
        return make_error("the film size must be even and at most 16384");
    }
    if (config.fps == 0 || config.fps > 240) {
        return make_error("the frame rate must be 1 to 240");
    }
    if (config.sample_rate != 0 && (config.sample_rate < 8000 || config.sample_rate > 192000)) {
        return make_error("unsupported sample rate");
    }
    if (config.path.empty()) {
        return make_error("no file name");
    }

    std::error_code error;
    fs::path target = fs::absolute(video::path_from_utf8(config.path), error);
    if (error) {
        return make_error("bad file name: " + config.path);
    }
    target = target.lexically_normal();
    if (!target.has_filename()) {
        target = target.parent_path(); // a trailing slash
    }
    if (!fs::is_directory(target.parent_path(), error)) {
        return make_error("the folder does not exist: " + video::utf8_from_path(target.parent_path()));
    }
    VideoConfig resolved = config;
    resolved.path = video::utf8_from_path(target);

    if (backend == VideoBackend::Pictures) {
        if (fs::exists(target, error)) {
            if (!fs::is_directory(target, error)) {
                return make_error("a file is in the way: " + resolved.path);
            }
            if (holds_a_film(target)) {
                return make_error("the folder already holds pictures or sound: " + resolved.path);
            }
        }
        auto writer = std::make_unique<PictureWriter>(resolved, target);
        if (auto started = writer->start(); !started) {
            return started.error();
        }
        return std::unique_ptr<VideoWriter>(std::move(writer));
    }
    if (fs::is_directory(target, error)) {
        return make_error("a folder is in the way: " + resolved.path);
    }
    if (backend == VideoBackend::System) {
        if (config.sample_rate != 0 && config.sample_rate != 44100 && config.sample_rate != 48000) {
            return make_error("AAC needs 44100 or 48000 samples a second");
        }
        return video::open_system(resolved);
    }
    return video::open_ffmpeg(resolved);
}

} // namespace oe::drivers
