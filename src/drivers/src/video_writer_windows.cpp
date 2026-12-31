// MP4 (H.264, AAC) through Media Foundation's sink writer. mfplat.dll and mfreadwrite.dll are loaded
// at run time, so that Windows N without them still starts the program. Link ole32 and mfuuid only.
// A writer is used and destroyed on the thread that opened it (COM).

#ifdef _WIN32

#include "oe/drivers/video_writer.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <objbase.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <system_error>
#include <utility>
#include <vector>

namespace oe::drivers::video {

// Defined in video_writer.cpp.
std::filesystem::path path_from_utf8(const std::string& utf8);
std::filesystem::path temporary_beside(const std::filesystem::path& target, const char* extension);
Result<void> move_over(const std::filesystem::path& from, const std::filesystem::path& to);
std::uint32_t bit_rate_for(const VideoConfig& config);
Result<void> check_picture(const VideoConfig& config, std::size_t bytes);
Result<void> check_sound(const VideoConfig& config, std::size_t values);
void append_pcm16(std::span<const float> samples, std::vector<std::uint8_t>& out);

bool system_available();
Result<std::unique_ptr<VideoWriter>> open_system(const VideoConfig& config);

namespace {

using Microsoft::WRL::ComPtr;

constexpr std::uint64_t kSecond = 10'000'000; // Media Foundation times are in 100 ns
constexpr UINT32 kProfileHigh = 100;          // eAVEncH264VProfile_High

struct Library {
    decltype(&::MFStartup) startup = nullptr;
    decltype(&::MFShutdown) shutdown = nullptr;
    decltype(&::MFCreateAttributes) create_attributes = nullptr;
    decltype(&::MFCreateMediaType) create_media_type = nullptr;
    decltype(&::MFCreateMemoryBuffer) create_memory_buffer = nullptr;
    decltype(&::MFCreateSample) create_sample = nullptr;
    decltype(&::MFCreateSinkWriterFromURL) create_sink_writer = nullptr;

    bool complete() const {
        return startup && shutdown && create_attributes && create_media_type && create_memory_buffer &&
               create_sample && create_sink_writer;
    }
};

template <class F> void resolve(HMODULE module, const char* name, F& function) {
    function =
        module ? reinterpret_cast<F>(reinterpret_cast<void*>(::GetProcAddress(module, name))) : nullptr;
}

// Loaded once and kept.
const Library& library() {
    static const Library loaded = [] {
        Library result;
        const HMODULE platform = ::LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        const HMODULE writer = ::LoadLibraryExW(L"mfreadwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        resolve(platform, "MFStartup", result.startup);
        resolve(platform, "MFShutdown", result.shutdown);
        resolve(platform, "MFCreateAttributes", result.create_attributes);
        resolve(platform, "MFCreateMediaType", result.create_media_type);
        resolve(platform, "MFCreateMemoryBuffer", result.create_memory_buffer);
        resolve(platform, "MFCreateSample", result.create_sample);
        resolve(writer, "MFCreateSinkWriterFromURL", result.create_sink_writer);
        return result;
    }();
    return loaded;
}

std::string describe(const char* what, HRESULT result) {
    char code[16];
    std::snprintf(code, sizeof code, "0x%08lX", static_cast<unsigned long>(result));
    std::string message = std::string(what) + " (" + code + ")";
    if (result == HRESULT_FROM_WIN32(ERROR_DISK_FULL)) {
        message += ": the disk is full";
    }
    return message;
}

// BT.709, limited range, from RGBA with the top row first: a Y plane, then U and V interleaved.
void to_nv12(const std::uint8_t* rgba, std::size_t width, std::size_t height,
             std::vector<std::uint8_t>& out) {
    out.resize(width * height * 3 / 2);
    std::uint8_t* luma = out.data();
    std::uint8_t* chroma = out.data() + width * height;
    for (std::size_t y = 0; y < height; y += 2) {
        for (std::size_t x = 0; x < width; x += 2) {
            int red = 0;
            int green = 0;
            int blue = 0;
            for (std::size_t j = 0; j < 2; ++j) {
                for (std::size_t i = 0; i < 2; ++i) {
                    const std::uint8_t* p = rgba + ((y + j) * width + x + i) * 4;
                    const int r = p[0];
                    const int g = p[1];
                    const int b = p[2];
                    red += r;
                    green += g;
                    blue += b;
                    luma[(y + j) * width + x + i] =
                        static_cast<std::uint8_t>(16 + ((11966 * r + 40254 * g + 4064 * b + 32768) >> 16));
                }
            }
            std::uint8_t* uv = chroma + (y / 2) * width + x;
            uv[0] = static_cast<std::uint8_t>(128 +
                                              ((-6596 * red - 22188 * green + 28784 * blue + 131072) >> 18));
            uv[1] =
                static_cast<std::uint8_t>(128 + ((28784 * red - 26145 * green - 2639 * blue + 131072) >> 18));
        }
    }
}

struct Piece {
    std::vector<std::uint8_t> data;
    std::uint64_t time = 0;
    std::uint64_t duration = 0;
};

// Picture and sound are written in the order of their times, so that the sink writer, which holds
// back a stream that runs ahead, never blocks on one the caller has not brought yet.
class SinkWriter final : public VideoWriter {
  public:
    explicit SinkWriter(VideoConfig config) : config_(std::move(config)) {
        const std::size_t frame = std::size_t{config_.width} * config_.height * 3 / 2;
        picture_limit_ = std::clamp<std::size_t>((std::size_t{512} << 20) / frame, 16, 600);
    }

    ~SinkWriter() override {
        if (writer_ && begun_ && !finished_) {
            static_cast<void>(writer_->Finalize()); // releases the file
        }
        writer_.Reset();
        if (started_) {
            static_cast<void>(library().shutdown());
        }
        if (com_) {
            ::CoUninitialize();
        }
        if (!temporary_.empty()) {
            std::error_code error;
            std::filesystem::remove(temporary_, error);
        }
    }

    Result<void> start() {
        const HRESULT com = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        com_ = SUCCEEDED(com);
        if (FAILED(com) && com != RPC_E_CHANGED_MODE) {
            return make_error(describe("cannot start COM", com));
        }
        HRESULT result = library().startup(MF_VERSION, MFSTARTUP_FULL);
        if (FAILED(result)) {
            return make_error(describe("cannot start Media Foundation", result));
        }
        started_ = true;

        target_ = path_from_utf8(config_.path);
        temporary_ = temporary_beside(target_, ".mp4");

        ComPtr<IMFAttributes> attributes;
        result = library().create_attributes(&attributes, 1);
        if (SUCCEEDED(result)) {
            result = attributes->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4);
        }
        if (SUCCEEDED(result)) {
            result = library().create_sink_writer(temporary_.c_str(), nullptr, attributes.Get(), &writer_);
        }
        if (FAILED(result)) {
            return make_error(describe("cannot create the video", result));
        }
        if (FAILED(result = add_video())) {
            return make_error(describe("the system cannot encode this video", result));
        }
        if (config_.sample_rate != 0 && FAILED(result = add_audio())) {
            return make_error(describe("the system cannot encode this sound", result));
        }
        if (FAILED(result = writer_->BeginWriting())) {
            return make_error(describe("cannot start the video", result));
        }
        begun_ = true;
        return {};
    }

    Result<void> picture(std::span<const std::uint8_t> rgba) override {
        if (auto ready = check_open(); !ready) {
            return ready;
        }
        if (auto size = check_picture(config_, rgba.size()); !size) {
            return size;
        }
        Piece piece;
        to_nv12(rgba.data(), config_.width, config_.height, piece.data);
        piece.time = fed_pictures_ * kSecond / config_.fps;
        piece.duration = (fed_pictures_ + 1) * kSecond / config_.fps - piece.time;
        ++fed_pictures_;
        picture_end_ = piece.time + piece.duration;
        pictures_.push_back(std::move(piece));
        return write_queued(false);
    }

    Result<void> sound(std::span<const float> samples) override {
        if (auto ready = check_open(); !ready) {
            return ready;
        }
        if (auto size = check_sound(config_, samples.size()); !size) {
            return size;
        }
        if (samples.empty()) {
            return {};
        }
        Piece piece;
        append_pcm16(samples, piece.data);
        piece.time = fed_samples_ * kSecond / config_.sample_rate;
        fed_samples_ += samples.size() / 2;
        sound_end_ = fed_samples_ * kSecond / config_.sample_rate;
        piece.duration = sound_end_ - piece.time;
        queued_sound_ += piece.duration;
        sounds_.push_back(std::move(piece));
        return write_queued(false);
    }

    Result<void> finish() override {
        if (auto ready = check_open(); !ready) {
            return ready;
        }
        if (fed_pictures_ == 0) {
            return fail("the film has no pictures");
        }
        if (auto written = write_queued(true); !written) {
            return written;
        }
        const HRESULT result = writer_->Finalize();
        begun_ = false;
        if (FAILED(result)) {
            return fail(describe("cannot finish the video", result));
        }
        writer_.Reset();
        if (auto moved = move_over(temporary_, target_); !moved) {
            return fail(moved.error().message);
        }
        temporary_.clear();
        finished_ = true;
        return {};
    }

  private:
    HRESULT video_type(const GUID& subtype, ComPtr<IMFMediaType>& type) const {
        HRESULT result = library().create_media_type(&type);
        if (SUCCEEDED(result)) {
            result = type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        }
        if (SUCCEEDED(result)) {
            result = type->SetGUID(MF_MT_SUBTYPE, subtype);
        }
        const std::pair<GUID, UINT32> values[] = {
            {MF_MT_INTERLACE_MODE, static_cast<UINT32>(MFVideoInterlace_Progressive)},
            {MF_MT_VIDEO_PRIMARIES, static_cast<UINT32>(MFVideoPrimaries_BT709)},
            {MF_MT_TRANSFER_FUNCTION, static_cast<UINT32>(MFVideoTransFunc_709)},
            {MF_MT_YUV_MATRIX, static_cast<UINT32>(MFVideoTransferMatrix_BT709)},
            {MF_MT_VIDEO_NOMINAL_RANGE, static_cast<UINT32>(MFNominalRange_16_235)},
        };
        for (const auto& [key, value] : values) {
            if (SUCCEEDED(result)) {
                result = type->SetUINT32(key, value);
            }
        }
        if (SUCCEEDED(result)) {
            result = ::MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, config_.width, config_.height);
        }
        if (SUCCEEDED(result)) {
            result = ::MFSetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, config_.fps, 1);
        }
        if (SUCCEEDED(result)) {
            result = ::MFSetAttributeRatio(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        }
        return result;
    }

    HRESULT add_video() {
        ComPtr<IMFMediaType> output;
        HRESULT result = video_type(MFVideoFormat_H264, output);
        if (SUCCEEDED(result)) {
            result = output->SetUINT32(MF_MT_AVG_BITRATE, bit_rate_for(config_));
        }
        if (SUCCEEDED(result)) {
            result = output->SetUINT32(MF_MT_MPEG2_PROFILE, kProfileHigh);
        }
        if (SUCCEEDED(result)) {
            result = writer_->AddStream(output.Get(), &video_stream_);
        }
        ComPtr<IMFMediaType> input;
        if (SUCCEEDED(result)) {
            result = video_type(MFVideoFormat_NV12, input);
        }
        if (SUCCEEDED(result)) {
            result = input->SetUINT32(MF_MT_DEFAULT_STRIDE, config_.width); // positive: top row first
        }
        if (SUCCEEDED(result)) {
            result = writer_->SetInputMediaType(video_stream_, input.Get(), nullptr);
        }
        return result;
    }

    HRESULT audio_type(const GUID& subtype, UINT32 bytes_a_second, ComPtr<IMFMediaType>& type) const {
        HRESULT result = library().create_media_type(&type);
        if (SUCCEEDED(result)) {
            result = type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        }
        if (SUCCEEDED(result)) {
            result = type->SetGUID(MF_MT_SUBTYPE, subtype);
        }
        const std::pair<GUID, UINT32> values[] = {
            {MF_MT_AUDIO_BITS_PER_SAMPLE, 16},
            {MF_MT_AUDIO_SAMPLES_PER_SECOND, config_.sample_rate},
            {MF_MT_AUDIO_NUM_CHANNELS, 2},
            {MF_MT_AUDIO_AVG_BYTES_PER_SECOND, bytes_a_second},
        };
        for (const auto& [key, value] : values) {
            if (SUCCEEDED(result)) {
                result = type->SetUINT32(key, value);
            }
        }
        return result;
    }

    HRESULT add_audio() {
        ComPtr<IMFMediaType> output;
        HRESULT result = audio_type(MFAudioFormat_AAC, 24000, output); // 192 kbit/s
        if (SUCCEEDED(result)) {
            result = writer_->AddStream(output.Get(), &audio_stream_);
        }
        ComPtr<IMFMediaType> input;
        if (SUCCEEDED(result)) {
            result = audio_type(MFAudioFormat_PCM, config_.sample_rate * 4, input);
        }
        if (SUCCEEDED(result)) {
            result = input->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
        }
        if (SUCCEEDED(result)) {
            result = writer_->SetInputMediaType(audio_stream_, input.Get(), nullptr);
        }
        return result;
    }

    HRESULT write(DWORD stream, const Piece& piece) {
        const auto size = static_cast<DWORD>(piece.data.size());
        ComPtr<IMFMediaBuffer> buffer;
        HRESULT result = library().create_memory_buffer(size, &buffer);
        BYTE* target = nullptr;
        if (SUCCEEDED(result)) {
            result = buffer->Lock(&target, nullptr, nullptr);
        }
        if (SUCCEEDED(result)) {
            std::memcpy(target, piece.data.data(), piece.data.size());
            result = buffer->Unlock();
        }
        if (SUCCEEDED(result)) {
            result = buffer->SetCurrentLength(size);
        }
        ComPtr<IMFSample> sample;
        if (SUCCEEDED(result)) {
            result = library().create_sample(&sample);
        }
        if (SUCCEEDED(result)) {
            result = sample->AddBuffer(buffer.Get());
        }
        if (SUCCEEDED(result)) {
            result = sample->SetSampleTime(static_cast<LONGLONG>(piece.time));
        }
        if (SUCCEEDED(result)) {
            result = sample->SetSampleDuration(static_cast<LONGLONG>(piece.duration));
        }
        if (SUCCEEDED(result)) {
            result = writer_->WriteSample(stream, sample.Get());
        }
        return result;
    }

    // A piece goes once the other stream has reached its time, or `all`.
    Result<void> write_queued(bool all) {
        const bool with_sound = config_.sample_rate != 0;
        for (;;) {
            bool video = false;
            if (!pictures_.empty() && !sounds_.empty()) {
                video = pictures_.front().time <= sounds_.front().time;
            } else if (!pictures_.empty()) {
                if (!all && with_sound && pictures_.front().time >= sound_end_) {
                    break;
                }
                video = true;
            } else if (!sounds_.empty()) {
                if (!all && sounds_.front().time >= picture_end_) {
                    break;
                }
            } else {
                break;
            }
            auto& queue = video ? pictures_ : sounds_;
            const HRESULT result = write(video ? video_stream_ : audio_stream_, queue.front());
            if (FAILED(result)) {
                return fail(describe("cannot write the video", result));
            }
            if (!video) {
                queued_sound_ -= queue.front().duration;
            }
            queue.pop_front();
        }
        if (pictures_.size() > picture_limit_ || queued_sound_ > 120 * kSecond) {
            return fail("picture and sound are too far apart");
        }
        return {};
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
    std::filesystem::path target_;
    std::filesystem::path temporary_;
    ComPtr<IMFSinkWriter> writer_;
    DWORD video_stream_ = 0;
    DWORD audio_stream_ = 0;
    std::deque<Piece> pictures_;
    std::deque<Piece> sounds_;
    std::size_t picture_limit_ = 16;
    std::uint64_t fed_pictures_ = 0;
    std::uint64_t fed_samples_ = 0;
    std::uint64_t picture_end_ = 0;
    std::uint64_t sound_end_ = 0;
    std::uint64_t queued_sound_ = 0;
    std::string failure_;
    bool com_ = false;
    bool started_ = false;
    bool begun_ = false;
    bool finished_ = false;
};

} // namespace

bool system_available() {
    return library().complete();
}

Result<std::unique_ptr<VideoWriter>> open_system(const VideoConfig& config) {
    if (!system_available()) {
        return make_error("this Windows has no Media Foundation (add the Media Feature Pack), "
                          "use ffmpeg or pictures");
    }
    auto writer = std::make_unique<SinkWriter>(config);
    if (auto started = writer->start(); !started) {
        return started.error();
    }
    return std::unique_ptr<VideoWriter>(std::move(writer));
}

} // namespace oe::drivers::video

#endif // _WIN32
