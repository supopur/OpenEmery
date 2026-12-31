// MP4 through an installed ffmpeg: found on PATH, started without a shell. Raw pictures go to its
// standard input, sound to a temporary WAV that is joined afterwards without encoding the video again.

#include "oe/drivers/video_writer.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <sstream>
#include <system_error>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <signal.h>
#include <unistd.h>
#endif

namespace oe::drivers::video {

// Defined in video_writer.cpp.
std::filesystem::path path_from_utf8(const std::string& utf8);
std::string utf8_from_path(const std::filesystem::path& path);
std::filesystem::path temporary_beside(const std::filesystem::path& target, const char* extension);
Result<void> move_over(const std::filesystem::path& from, const std::filesystem::path& to);
std::uint32_t bit_rate_for(const VideoConfig& config);
Result<void> check_picture(const VideoConfig& config, std::size_t bytes);
Result<void> check_sound(const VideoConfig& config, std::size_t values);
void append_pcm16(std::span<const float> samples, std::vector<std::uint8_t>& out);
std::array<std::uint8_t, 44> wav_header(std::uint32_t sample_rate, std::uint32_t data_bytes);

bool ffmpeg_available();
Result<std::unique_ptr<VideoWriter>> open_ffmpeg(const VideoConfig& config);

namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

constexpr auto kStallLimit = std::chrono::minutes(5);
constexpr auto kFinishLimit = std::chrono::minutes(15);
constexpr auto kProbeLimit = std::chrono::seconds(20);
#ifdef _WIN32
constexpr std::size_t kChunk = 4096; // a write larger than the pipe's buffer may never go through
#else
constexpr std::size_t kChunk = 65536;
#endif

// One run of a program with pipes; killed if it still runs when this goes.
class Process {
  public:
    static Result<std::unique_ptr<Process>> start(const std::vector<std::string>& arguments, bool input,
                                                  bool read_output) {
        std::vector<const char*> args;
        args.reserve(arguments.size() + 1);
        for (const auto& argument : arguments) {
            args.push_back(argument.c_str());
        }
        args.push_back(nullptr);
        const SDL_PropertiesID props = SDL_CreateProperties();
        if (!props) {
            return make_error(SDL_GetError());
        }
        SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, args.data());
        SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER,
                              input ? SDL_PROCESS_STDIO_APP : SDL_PROCESS_STDIO_NULL);
        SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER,
                              read_output ? SDL_PROCESS_STDIO_APP : SDL_PROCESS_STDIO_NULL);
        SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_APP);
#ifdef _WIN32
        SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true); // no console
#endif
        SDL_Process* process = SDL_CreateProcessWithProperties(props);
        SDL_DestroyProperties(props);
        if (!process) {
            return make_error(std::string("could not start ffmpeg: ") + SDL_GetError());
        }
        return std::unique_ptr<Process>(new Process(process, input, read_output));
    }

    ~Process() {
        if (!code_) {
            SDL_KillProcess(process_, true);
            SDL_WaitProcess(process_, true, nullptr);
        }
        SDL_DestroyProcess(process_);
    }

    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;

    // All of `data` to the program's input. Its messages are read meanwhile, so it cannot block on them.
    Result<void> write(const std::uint8_t* data, std::size_t size) {
        auto progress = Clock::now();
        while (size != 0) {
            if (!input_) {
                return make_error("ffmpeg takes no more input");
            }
            const std::size_t written = SDL_WriteIO(input_, data, std::min(size, kChunk));
            if (written != 0) {
                data += written;
                size -= written;
                progress = Clock::now();
                continue;
            }
            const bool full = SDL_GetIOStatus(input_) == SDL_IO_STATUS_NOT_READY;
            drain();
            if (poll() || !full) {
                return make_error(failure());
            }
            if (Clock::now() - progress > kStallLimit) {
                return make_error("ffmpeg stopped taking pictures");
            }
            SDL_DelayNS(100'000);
        }
        drain();
        return {};
    }

    void close_input() {
        if (input_) {
            // Taken out of the process first, so that destroying it cannot close it again.
            SDL_ClearProperty(SDL_GetProcessProperties(process_), SDL_PROP_PROCESS_STDIN_POINTER);
            SDL_CloseIO(input_);
            input_ = nullptr;
        }
    }

    // The exit code.
    Result<int> wait(Clock::duration limit) {
        close_input();
        const auto start_time = Clock::now();
        while (!poll()) {
            drain();
            if (Clock::now() - start_time > limit) {
                return make_error("ffmpeg did not finish in time");
            }
            SDL_Delay(2);
        }
        drain();
        return *code_;
    }

    const std::string& output() const { return output_text_; }

    // What went wrong: the last lines ffmpeg said.
    std::string failure() {
        const auto start_time = Clock::now();
        while (!poll() && Clock::now() - start_time < std::chrono::seconds(2)) {
            drain();
            SDL_Delay(5);
        }
        drain();
        std::string message = "ffmpeg failed";
        if (code_) {
            message += " (exit " + std::to_string(*code_) + ")";
        }
        std::size_t begin = errors_.size();
        for (int lines = 0; begin != 0 && lines < 7; --begin) {
            if (errors_[begin - 1] == '\n') {
                ++lines;
            }
        }
        if (begin != errors_.size()) {
            message += ": " + errors_.substr(begin);
        }
        return message;
    }

  private:
    Process(SDL_Process* process, bool input, bool read_output) : process_(process) {
        const SDL_PropertiesID props = SDL_GetProcessProperties(process);
        if (input) {
            input_ = SDL_GetProcessInput(process);
        }
        if (read_output) {
            output_ = SDL_GetProcessOutput(process);
        }
        error_ = static_cast<SDL_IOStream*>(
            SDL_GetPointerProperty(props, SDL_PROP_PROCESS_STDERR_POINTER, nullptr));
    }

    bool poll() {
        int code = 0;
        if (!code_ && SDL_WaitProcess(process_, false, &code)) {
            code_ = code;
        }
        return code_.has_value();
    }

    static void read(SDL_IOStream* stream, std::string& into, std::size_t keep) {
        if (!stream) {
            return;
        }
        std::array<char, 4096> buffer;
        for (int round = 0; round < 64; ++round) {
            const std::size_t count = SDL_ReadIO(stream, buffer.data(), buffer.size());
            if (count == 0) {
                break;
            }
            into.append(buffer.data(), count);
            if (into.size() > keep) {
                into.erase(0, into.size() - keep);
            }
        }
    }

    void drain() {
        read(output_, output_text_, std::size_t{1} << 20);
        read(error_, errors_, 4096);
    }

    SDL_Process* process_;
    SDL_IOStream* input_ = nullptr;
    SDL_IOStream* output_ = nullptr;
    SDL_IOStream* error_ = nullptr;
    std::string output_text_;
    std::string errors_;
    std::optional<int> code_;
};

// Runs to the end; the standard output on success.
Result<std::string> run(const std::vector<std::string>& arguments, Clock::duration limit) {
    auto process = Process::start(arguments, false, true);
    if (!process) {
        return process.error();
    }
    const auto code = (*process)->wait(limit);
    if (!code) {
        return code.error();
    }
    if (*code != 0) {
        return make_error((*process)->failure());
    }
    return std::string((*process)->output());
}

std::string find_program() {
    const char* path = SDL_GetEnvironmentVariable(SDL_GetEnvironment(), "PATH");
    if (!path) {
        return {};
    }
#ifdef _WIN32
    constexpr char kSeparator = ';';
    const char* name = "ffmpeg.exe";
#else
    constexpr char kSeparator = ':';
    const char* name = "ffmpeg";
#endif
    std::istringstream folders(path);
    std::string folder;
    while (std::getline(folders, folder, kSeparator)) {
        const fs::path base = path_from_utf8(folder);
        if (!base.is_absolute()) {
            continue; // never from the current folder
        }
        const fs::path candidate = base / name;
        std::error_code error;
        if (!fs::is_regular_file(candidate, error)) {
            continue;
        }
#ifndef _WIN32
        if (::access(candidate.c_str(), X_OK) != 0) {
            continue;
        }
#endif
        return utf8_from_path(candidate);
    }
    return {};
}

struct Tools {
    std::string program;               // empty: none
    std::vector<std::string> encoders; // H.264 ones it lists, best first
};

Tools find_tools() {
    Tools tools;
    tools.program = find_program();
    if (tools.program.empty()) {
        return tools;
    }
    const auto listing = run({tools.program, "-hide_banner", "-encoders"}, kProbeLimit);
    if (!listing) {
        return tools;
    }
    std::vector<std::string> names;
    std::istringstream lines(*listing);
    std::string line;
    while (std::getline(lines, line)) {
        std::istringstream words(line);
        std::string flags;
        std::string name;
        if (words >> flags >> name) {
            names.push_back(name);
        }
    }
    const auto has = [&](const char* name) {
        return std::find(names.begin(), names.end(), name) != names.end();
    };
    if (!has("aac")) {
        return tools;
    }
    for (const char* name : {"libx264", "h264_videotoolbox", "h264_nvenc", "h264_qsv", "h264_amf", "h264_mf",
                             "h264_v4l2m2m", "libopenh264"}) {
        if (has(name)) {
            tools.encoders.emplace_back(name);
        }
    }
    return tools;
}

const Tools& tools() {
    static const Tools found = find_tools();
    return found;
}

const char* pixel_format(const std::string& encoder) {
    return encoder == "h264_qsv" ? "nv12" : "yuv420p";
}

// A listed hardware encoder need not work on this machine, so all but libx264 get a short trial.
std::string choose_encoder(const VideoConfig& config) {
    const auto& found = tools();
    const std::string size = std::to_string(config.width) + "x" + std::to_string(config.height);
    for (const auto& encoder : found.encoders) {
        if (encoder == "libx264") {
            return encoder;
        }
        const auto trial = run({found.program, "-hide_banner", "-loglevel", "error", "-nostdin", "-f",
                                "lavfi", "-i", "color=size=" + size + ":rate=30", "-frames:v", "3",
                                "-pix_fmt", pixel_format(encoder), "-c:v", encoder, "-f", "null", "-"},
                               kProbeLimit);
        if (trial) {
            return encoder;
        }
    }
    return found.encoders.front(); // lavfi may be missing; a real failure then speaks for itself
}

// The "file:" keeps a name from being read as an option or a protocol.
std::string file_argument(const fs::path& path) {
    return "file:" + utf8_from_path(path);
}

void ignore_broken_pipes() {
#ifndef _WIN32
    static std::once_flag once;
    std::call_once(once, [] {
        struct sigaction current{};
        if (::sigaction(SIGPIPE, nullptr, &current) == 0 && current.sa_handler == SIG_DFL) {
            struct sigaction ignore{};
            ignore.sa_handler = SIG_IGN;
            ::sigaction(SIGPIPE, &ignore, nullptr);
        }
    });
#endif
}

class FfmpegWriter final : public VideoWriter {
  public:
    explicit FfmpegWriter(VideoConfig config) : config_(std::move(config)) {}

    ~FfmpegWriter() override {
        process_.reset(); // first, so that no file is in use
        sound_.close();
        std::error_code error;
        for (const auto* file : {&video_path_, &sound_path_, &joined_path_}) {
            if (!file->empty()) {
                fs::remove(*file, error);
            }
        }
    }

    Result<void> start() {
        target_ = path_from_utf8(config_.path);
        video_path_ = temporary_beside(target_, ".mp4");
        if (config_.sample_rate != 0) {
            sound_path_ = temporary_beside(target_, ".wav");
            sound_.open(sound_path_, std::ios::binary | std::ios::trunc);
            write_header();
            if (!sound_) {
                return make_error("cannot write beside " + config_.path);
            }
        }
        ignore_broken_pipes();
        const std::string encoder = choose_encoder(config_);
        const std::uint64_t rate = bit_rate_for(config_);
        std::vector<std::string> arguments = {
            tools().program,
            "-hide_banner",
            "-loglevel",
            "error",
            "-f",
            "rawvideo",
            "-pixel_format",
            "rgba",
            "-video_size",
            std::to_string(config_.width) + "x" + std::to_string(config_.height),
            "-framerate",
            std::to_string(config_.fps),
            "-i",
            "pipe:0",
            "-an",
            "-vf",
            std::string("scale=out_color_matrix=bt709:out_range=tv,format=") + pixel_format(encoder) +
                ",setparams=range=tv:color_primaries=bt709:color_trc=bt709:colorspace=bt709",
            "-c:v",
            encoder,
            "-b:v",
            std::to_string(rate),
            "-maxrate",
            std::to_string(rate + rate / 2),
            "-bufsize",
            std::to_string(rate * 2),
            "-color_primaries",
            "bt709",
            "-color_trc",
            "bt709",
            "-colorspace",
            "bt709",
            "-color_range",
            "tv",
            "-movflags",
            "+faststart",
            "-f",
            "mp4",
            "-y",
            file_argument(video_path_),
        };
        auto process = Process::start(arguments, true, false);
        if (!process) {
            return process.error();
        }
        process_ = std::move(*process);
        return {};
    }

    Result<void> picture(std::span<const std::uint8_t> rgba) override {
        if (auto ready = check_open(); !ready) {
            return ready;
        }
        if (auto size = check_picture(config_, rgba.size()); !size) {
            return size;
        }
        if (auto written = process_->write(rgba.data(), rgba.size()); !written) {
            return fail(written.error().message);
        }
        ++frames_;
        return {};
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
        std::vector<std::uint8_t> bytes;
        append_pcm16(samples, bytes);
        if (data_bytes_ + bytes.size() > 0xffffffffULL - 36) {
            return fail("the sound is too long");
        }
        sound_.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!sound_) {
            return fail("cannot write the sound; is the disk full?");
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
        const auto code = process_->wait(kFinishLimit);
        if (!code) {
            return fail(code.error().message);
        }
        if (*code != 0) {
            return fail(process_->failure());
        }
        process_.reset();
        if (data_bytes_ == 0) {
            if (auto moved = move_over(video_path_, target_); !moved) {
                return fail(moved.error().message);
            }
        } else {
            sound_.seekp(0);
            write_header();
            sound_.close();
            if (!sound_) {
                return fail("cannot write the sound; is the disk full?");
            }
            joined_path_ = temporary_beside(target_, ".mp4");
            const auto joined = run({tools().program,
                                     "-hide_banner",
                                     "-loglevel",
                                     "error",
                                     "-nostdin",
                                     "-i",
                                     file_argument(video_path_),
                                     "-i",
                                     file_argument(sound_path_),
                                     "-map",
                                     "0:v:0",
                                     "-map",
                                     "1:a:0",
                                     "-c:v",
                                     "copy",
                                     "-c:a",
                                     "aac",
                                     "-b:a",
                                     "192k",
                                     "-movflags",
                                     "+faststart",
                                     "-f",
                                     "mp4",
                                     "-y",
                                     file_argument(joined_path_)},
                                    kFinishLimit);
            if (!joined) {
                return fail(joined.error().message);
            }
            if (auto moved = move_over(joined_path_, target_); !moved) {
                return fail(moved.error().message);
            }
        }
        finished_ = true; // the destructor removes what is left of the temporaries
        return {};
    }

  private:
    void write_header() {
        const auto header = wav_header(config_.sample_rate, static_cast<std::uint32_t>(data_bytes_));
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
        process_.reset();
        return make_error(message);
    }

    VideoConfig config_;
    fs::path target_;
    fs::path video_path_;
    fs::path sound_path_;
    fs::path joined_path_;
    std::unique_ptr<Process> process_;
    std::ofstream sound_;
    std::uint64_t frames_ = 0;
    std::uint64_t data_bytes_ = 0;
    std::string failure_;
    bool finished_ = false;
};

} // namespace

bool ffmpeg_available() {
    return !tools().encoders.empty();
}

Result<std::unique_ptr<VideoWriter>> open_ffmpeg(const VideoConfig& config) {
    if (!ffmpeg_available()) {
        return make_error("no ffmpeg with an H.264 and an AAC encoder is on the PATH");
    }
    auto writer = std::make_unique<FfmpegWriter>(config);
    if (auto started = writer->start(); !started) {
        return started.error();
    }
    return std::unique_ptr<VideoWriter>(std::move(writer));
}

} // namespace oe::drivers::video
