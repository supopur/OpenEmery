#include "oe/codec/image/image.hpp"
#include "oe/drivers/video_writer.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

using namespace oe;

namespace {

namespace fs = std::filesystem;

struct Folder {
    fs::path path;
    explicit Folder(const char* name) {
        path = fs::temp_directory_path() /
               (std::string("oe-video-") + name + "-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(path);
    }
    ~Folder() {
        std::error_code error;
        fs::remove_all(path, error);
    }
    Folder(const Folder&) = delete;
    Folder& operator=(const Folder&) = delete;
};

std::string utf8(const fs::path& path) {
    const auto u = path.u8string();
    return std::string(u.begin(), u.end());
}

Bytes read_file(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return Bytes(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

std::size_t entries(const fs::path& folder) {
    return static_cast<std::size_t>(std::distance(fs::directory_iterator(folder), fs::directory_iterator()));
}

std::uint32_t little(const Bytes& data, std::size_t at) {
    return std::uint32_t{data[at]} | (std::uint32_t{data[at + 1]} << 8) |
           (std::uint32_t{data[at + 2]} << 16) | (std::uint32_t{data[at + 3]} << 24);
}

std::uint32_t big(const Bytes& data, std::size_t at) {
    return (std::uint32_t{data[at]} << 24) | (std::uint32_t{data[at + 1]} << 16) |
           (std::uint32_t{data[at + 2]} << 8) | std::uint32_t{data[at + 3]};
}

// What the test needs of an MP4's video track.
struct Mp4 {
    std::uint32_t width = 0, height = 0, frames = 0;
    double seconds = 0;
    bool sound = false;
    bool index_first = false; // moov before mdat
};

struct Track {
    std::uint32_t width = 0, height = 0, frames = 0;
    double seconds = 0;
    std::string kind;
};

void walk(const Bytes& data, std::size_t begin, std::size_t end, Mp4& movie, Track& track) {
    bool seen_media = false;
    while (begin + 8 <= end) {
        std::size_t size = big(data, begin);
        const std::string name(data.begin() + static_cast<std::ptrdiff_t>(begin + 4),
                               data.begin() + static_cast<std::ptrdiff_t>(begin + 8));
        std::size_t header = 8;
        if (size == 1 && begin + 16 <= end) {
            size = (std::size_t{big(data, begin + 8)} << 32) | big(data, begin + 12);
            header = 16;
        } else if (size == 0) {
            size = end - begin;
        }
        if (size < header || size > end - begin) {
            return;
        }
        const std::size_t body = begin + header;
        if (name == "mdat") {
            seen_media = true;
        } else if (name == "moov") {
            movie.index_first = !seen_media;
            walk(data, body, begin + size, movie, track);
        } else if (name == "trak") {
            Track next;
            walk(data, body, begin + size, movie, next);
            if (next.kind == "vide") {
                movie.width = next.width;
                movie.height = next.height;
                movie.frames = next.frames;
                movie.seconds = next.seconds;
            } else if (next.kind == "soun") {
                movie.sound = true;
            }
        } else if (name == "mdia" || name == "minf" || name == "stbl") {
            walk(data, body, begin + size, movie, track);
        } else if (name == "tkhd") {
            track.width = big(data, begin + size - 8) >> 16;
            track.height = big(data, begin + size - 4) >> 16;
        } else if (name == "mdhd") {
            const bool wide = data[body] == 1;
            const std::uint32_t scale = big(data, body + (wide ? 20 : 12));
            const double length = wide ? static_cast<double>(big(data, body + 24)) * 4294967296.0 +
                                             static_cast<double>(big(data, body + 28))
                                       : static_cast<double>(big(data, body + 16));
            track.seconds = scale ? length / static_cast<double>(scale) : 0;
        } else if (name == "hdlr" && track.kind.empty()) { // QuickTime has a second one
            track.kind.assign(data.begin() + static_cast<std::ptrdiff_t>(body + 8),
                              data.begin() + static_cast<std::ptrdiff_t>(body + 12));
        } else if (name == "stsz") {
            track.frames = big(data, body + 8);
        }
        begin += size;
    }
}

constexpr std::uint32_t kWidth = 320, kHeight = 240, kFps = 30, kFrames = 30;

void write_film(drivers::VideoWriter& writer) {
    std::vector<std::uint8_t> picture(std::size_t{kWidth} * kHeight * 4, 255);
    std::vector<float> samples(48000 / kFps * 2);
    for (std::uint32_t frame = 0; frame < kFrames; ++frame) {
        for (std::size_t i = 0; i < picture.size(); i += 4) {
            picture[i] = static_cast<std::uint8_t>(frame * 8);
        }
        for (std::size_t i = 0; i < samples.size(); ++i) {
            samples[i] = 0.2f * std::sin(static_cast<float>(i / 2) * 0.05f);
        }
        const auto seen = writer.picture(picture);
        REQUIRE_MESSAGE(seen.ok(), seen.error().message);
        const auto heard = writer.sound(samples);
        REQUIRE_MESSAGE(heard.ok(), heard.error().message);
    }
}

void check_mp4(drivers::VideoBackend backend) {
    Folder folder("mp4");
    // A name that a shell or an option parser would trip over.
    const fs::path file = folder.path / "-a 'film' (x).mp4";
    std::ofstream(file) << "old";
    drivers::VideoConfig config;
    config.path = utf8(file);
    config.width = kWidth;
    config.height = kHeight;
    config.fps = kFps;
    auto writer = drivers::open_video(backend, config);
    REQUIRE_MESSAGE(writer.ok(), writer.error().message);
    write_film(**writer);
    CHECK(read_file(file).size() == 3U); // replaced only at the end
    const auto done = (*writer)->finish();
    REQUIRE_MESSAGE(done.ok(), done.error().message);
    writer.value().reset();
    CHECK(entries(folder.path) == 1U);

    const Bytes data = read_file(file);
    Mp4 movie;
    Track track;
    walk(data, 0, data.size(), movie, track);
    CHECK(movie.width == kWidth);
    CHECK(movie.height == kHeight);
    CHECK(movie.frames == kFrames);
    CHECK(movie.seconds == doctest::Approx(1.0).epsilon(0.05));
    CHECK(movie.sound);
    CHECK(movie.index_first);
}

} // namespace

TEST_CASE("video writer: pictures and sound land in a folder") {
    Folder folder("png");
    drivers::VideoConfig config;
    config.path = utf8(folder.path / "film");
    config.width = 4;
    config.height = 2;
    auto writer = drivers::open_video(drivers::VideoBackend::Pictures, config);
    REQUIRE_MESSAGE(writer.ok(), writer.error().message);
    std::vector<std::uint8_t> picture(4 * 2 * 4, 255);
    picture[0] = 10;
    CHECK((*writer)->picture(picture).ok());
    CHECK((*writer)->picture(picture).ok());
    const std::vector<float> samples = {0.0f, 1.0f, -2.0f, 0.5f};
    CHECK((*writer)->sound(samples).ok());
    CHECK_FALSE(fs::exists(folder.path / "film"));
    const auto done = (*writer)->finish();
    REQUIRE_MESSAGE(done.ok(), done.error().message);
    CHECK_FALSE((*writer)->picture(picture).ok());
    writer.value().reset();

    CHECK(entries(folder.path) == 1U);
    CHECK(entries(folder.path / "film") == 3U);
    const auto image = codec::image::read_image(read_file(folder.path / "film" / "frame_000002.png"));
    REQUIRE(image.ok());
    CHECK(image->width == 4U);
    CHECK(image->height == 2U);
    CHECK(image->rgba == picture);

    const Bytes wav = read_file(folder.path / "film" / "sound.wav");
    REQUIRE(wav.size() == 44U + 8U);
    CHECK(std::string_view(reinterpret_cast<const char*>(wav.data()), 4) == "RIFF");
    CHECK(little(wav, 4) == 36U + 8U);
    CHECK(little(wav, 24) == 48000U);
    CHECK(wav[22] == 2);
    CHECK(wav[34] == 16);
    CHECK(little(wav, 40) == 8U);
    CHECK(little(wav, 44) == 0x7fff0000U);
}

TEST_CASE("video writer: an unfinished folder is removed and other files stay") {
    Folder folder("unfinished");
    const fs::path target = folder.path / "film";
    fs::create_directory(target);
    std::ofstream(target / "notes.txt") << "mine";
    drivers::VideoConfig config;
    config.path = utf8(target);
    config.width = 2;
    config.height = 2;
    {
        auto writer = drivers::open_video(drivers::VideoBackend::Pictures, config);
        REQUIRE_MESSAGE(writer.ok(), writer.error().message);
        const std::vector<std::uint8_t> picture(16, 0);
        CHECK((*writer)->picture(picture).ok());
    }
    CHECK(entries(folder.path) == 1U);
    CHECK(entries(target) == 1U);
    CHECK(fs::exists(target / "notes.txt"));
}

TEST_CASE("video writer: odd sizes, wrong lengths and taken folders are refused") {
    Folder folder("refused");
    drivers::VideoConfig config;
    config.path = utf8(folder.path / "film");
    config.width = 3;
    config.height = 2;
    CHECK_FALSE(drivers::open_video(drivers::VideoBackend::Pictures, config).ok());
    config.width = 2;
    config.sample_rate = 0;
    auto writer = drivers::open_video(drivers::VideoBackend::Pictures, config);
    REQUIRE(writer.ok());
    CHECK_FALSE((*writer)->picture(std::vector<std::uint8_t>(15, 0)).ok());
    CHECK_FALSE((*writer)->sound(std::vector<float>(2, 0.0f)).ok());
    CHECK_FALSE((*writer)->finish().ok()); // no pictures
    writer.value().reset();
    CHECK(entries(folder.path) == 0U);

    fs::create_directory(folder.path / "film");
    std::ofstream(folder.path / "film" / "frame_000001.png") << "old";
    CHECK_FALSE(drivers::open_video(drivers::VideoBackend::Pictures, config).ok());
}

TEST_CASE("video writer: the system writes an MP4") {
#ifdef __APPLE__
    check_mp4(drivers::VideoBackend::System);
#else
    MESSAGE("checked on macOS only");
#endif
}

TEST_CASE("video writer: ffmpeg writes an MP4") {
    if (!drivers::video_backend_available(drivers::VideoBackend::Ffmpeg)) {
        MESSAGE("ffmpeg is not installed; skipped");
        return;
    }
    check_mp4(drivers::VideoBackend::Ffmpeg);
}
