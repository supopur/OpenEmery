// oe-sound: plays, inspects and checks sound files, and measures the mixer.
//
//   oe-sound info  <file>...
//   oe-sound check <dir>...
//   oe-sound play  [options] <file or path in the game>
//   oe-sound bench [options]
//
// See usage() for details.

#include "oe/audio/engine.hpp"
#include "oe/audio/library.hpp"
#include "oe/codec/audio/sound.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/pack.hpp"
#include "oe/vfs/vfs.hpp"

#if OE_SOUND_HAVE_DEVICE
#include "oe/drivers/audio_device.hpp"
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <new>
#include <numbers>
#include <string>
#include <thread>
#include <vector>

// Counts C++ heap allocations per thread, so `bench` can show that mixing
// allocates nothing.
namespace {
thread_local std::uint64_t t_allocations = 0;
} // namespace

void* operator new(std::size_t size) {
    ++t_allocations;
    if (void* p = std::malloc(size ? size : 1)) {
        return p;
    }
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept {
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}

namespace {

using Clock = std::chrono::steady_clock;
namespace fs = std::filesystem;

void usage() {
    std::fputs(R"(usage:
  oe-sound info  <file>...           format, rate, channels and length of sound files
  oe-sound check <dir>...            decode every .wav and .ogg under the folders (through
                                     the VFS, so compressed containers are unwrapped); report
                                     formats and failures
  oe-sound play  [options] <sound>   play a sound file; <sound> is a file on disk, or a path
                                     in the game with --base (e.g. Audio/FX/sirens/Emsiren01.wav)
  oe-sound bench [options]           measure the mixer's CPU time with many voices

play options:
  --base <dir>        game folder (or its Data folder); --mod <dir> mounts a mod over it
  --loop              loop the sound
  --stream            stream it (decode on the streaming thread) instead of decoding it first
  --volume <v>        linear volume (default 1)
  --pitch <p>         playback speed (default 1)
  --at <x,y,z>        play it positioned: the listener is at the origin looking along +Y,
                      +X is to the right; units are game units (about 57 per metre)
  --flyby <speed>     move it past the listener along X, 600 units in front, at this
                      speed in units per second (Doppler); implies --loop
  --seconds <s>       stop after this long (default: the sound's length, or 10 s looped)
  --out <file.wav>    render to a WAV file instead of the audio device

bench options:
  --voices <n>        playing voices (default 1000)
  --mixed <n>         voices mixed at a time (default 64)
  --seconds <s>       audio rendered (default 20)
  --block <frames>    render call size (default 512)
)",
               stderr);
}

fs::path to_path(const std::string& s) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

bool read_file(const fs::path& p, oe::Bytes& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) {
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(f), {});
    return true;
}

bool parse_vec3(const std::string& s, oe::Vec3& v) {
    return std::sscanf(s.c_str(), "%f,%f,%f", &v.x, &v.y, &v.z) == 3;
}

const char* format_name(oe::codec::audio::SoundFormat f) {
    switch (f) {
    case oe::codec::audio::SoundFormat::Wav: return "WAV";
    case oe::codec::audio::SoundFormat::OggVorbis: return "Ogg";
    default: return "?";
    }
}

int cmd_info(const std::vector<std::string>& files) {
    int failed = 0;
    for (const auto& name : files) {
        oe::Bytes data;
        if (!read_file(to_path(name), data)) {
            std::printf("%s: cannot read\n", name.c_str());
            ++failed;
            continue;
        }
        auto info = oe::codec::audio::probe_sound(data);
        if (!info) {
            std::printf("%s: %s\n", name.c_str(), info.error().message.c_str());
            ++failed;
            continue;
        }
        std::printf("%s: %s %s, %u Hz, %u channel%s, %llu frames (%.2f s)\n", name.c_str(),
                    format_name(info->format), info->encoding.c_str(), info->sample_rate, info->channels,
                    info->channels == 1 ? "" : "s", static_cast<unsigned long long>(info->frames),
                    info->sample_rate ? static_cast<double>(info->frames) / info->sample_rate : 0.0);
    }
    return failed ? 1 : 0;
}

int cmd_check(const std::vector<std::string>& dirs) {
    std::size_t total = 0, failures = 0, containers = 0;
    double seconds = 0, bytes = 0;
    std::map<std::string, std::size_t> formats;
    const auto start = Clock::now();
    for (const auto& dir : dirs) {
        auto mount = oe::vfs::open_mount(to_path(dir));
        if (!mount) {
            std::printf("%s: %s\n", dir.c_str(), mount.error().message.c_str());
            return 1;
        }
        oe::vfs::Vfs vfs;
        vfs.add_mount("dir", std::move(*mount));
        for (const auto& rel : vfs.list()) {
            const std::string folded = oe::vfs::fold_case(rel);
            if (!folded.ends_with(".wav") && !folded.ends_with(".ogg")) {
                continue;
            }
            ++total;
            oe::vfs::ReadInfo ri;
            auto data = vfs.read(rel, &ri);
            if (!data) {
                std::printf("FAIL %s/%s: %s\n", dir.c_str(), rel.c_str(), data.error().message.c_str());
                ++failures;
                continue;
            }
            containers += ri.was_container;
            auto info = oe::codec::audio::probe_sound(*data);
            auto clip = oe::codec::audio::read_sound(*data);
            if (!info || !clip) {
                std::printf("FAIL %s/%s: %s\n", dir.c_str(), rel.c_str(),
                            (!info ? info.error() : clip.error()).message.c_str());
                ++failures;
                continue;
            }
            char key[96];
            std::snprintf(key, sizeof key, "%s %s, %u Hz, %s", format_name(info->format), info->encoding.c_str(),
                          info->sample_rate, info->channels == 1 ? "mono" : "stereo");
            ++formats[key];
            seconds += clip->seconds();
            bytes += static_cast<double>(clip->samples.size() * 2);
        }
    }
    std::printf("%zu sound files, %zu failed, %zu in compressed containers; %.1f minutes, %.0f MB decoded, "
                "checked in %.1f s\n",
                total, failures, containers, seconds / 60, bytes / 1e6,
                std::chrono::duration<double>(Clock::now() - start).count());
    std::vector<std::pair<std::size_t, std::string>> sorted;
    for (const auto& [k, n] : formats) {
        sorted.emplace_back(n, k);
    }
    std::sort(sorted.rbegin(), sorted.rend());
    for (const auto& [n, k] : sorted) {
        std::printf("  %6zu  %s\n", n, k.c_str());
    }
    return failures ? 1 : 0;
}

struct PlayOptions {
    std::string base;
    std::vector<std::string> mods;
    std::string sound;
    bool loop = false, stream = false, positional = false;
    float volume = 1, pitch = 1;
    oe::Vec3 at;
    float flyby = 0;
    double seconds = 0;
    std::string out;
};

int cmd_play(const PlayOptions& o) {
    // The sound: a file on disk, else a path in the game's VFS.
    oe::vfs::Vfs vfs;
    if (!o.base.empty()) {
        fs::path dir = to_path(o.base);
        if (fs::is_directory(dir / "Data")) {
            dir /= "Data";
        }
        std::vector<fs::path> roots{dir};
        for (const auto& m : o.mods) {
            roots.push_back(to_path(m));
        }
        for (std::size_t i = 0; i < roots.size(); ++i) {
            auto mount = oe::vfs::open_mount(roots[i]);
            if (!mount) {
                std::fprintf(stderr, "%s\n", mount.error().message.c_str());
                return 1;
            }
            vfs.add_mount(i == 0 ? "base" : "mod" + std::to_string(i), std::move(*mount));
        }
    }
    oe::Bytes data;
    if (!read_file(to_path(o.sound), data)) {
        auto r = vfs.read(o.sound);
        if (!r) {
            std::fprintf(stderr, "%s: %s\n", o.sound.c_str(), r.error().message.c_str());
            return 1;
        }
        data = std::move(*r);
    }
    auto info = oe::codec::audio::probe_sound(data);
    if (!info) {
        std::fprintf(stderr, "%s: %s\n", o.sound.c_str(), info.error().message.c_str());
        return 1;
    }
    std::fprintf(stderr, "%s: %s %s, %u Hz, %u channels, %.2f s\n", o.sound.c_str(), format_name(info->format),
                 info->encoding.c_str(), info->sample_rate, info->channels,
                 static_cast<double>(info->frames) / info->sample_rate);

    oe::audio::EngineConfig config;
    config.streaming_thread = true;
    oe::audio::Engine engine(config);
    oe::audio::Listener listener;
    engine.set_listener(listener);

    const bool loop = o.loop || o.flyby > 0;
    oe::audio::VoiceParams p;
    p.loop = loop;
    p.volume = o.volume;
    p.pitch = o.pitch;
    p.positional = o.positional || o.flyby > 0;
    p.position = o.at;
    const float fly_half = 6000; // the flyby runs from x = -6000 to +6000
    if (o.flyby > 0) {
        p.position = {-fly_half, 600, 0};
        p.velocity = {o.flyby, 0, 0};
    }
    oe::audio::VoiceId voice;
    if (o.stream) {
        auto stream = oe::codec::audio::open_sound_stream(std::make_shared<const oe::Bytes>(std::move(data)));
        if (!stream) {
            std::fprintf(stderr, "%s\n", stream.error().message.c_str());
            return 1;
        }
        voice = engine.play_stream(std::move(*stream), p);
    } else {
        auto clip = oe::codec::audio::read_sound(data);
        if (!clip) {
            std::fprintf(stderr, "%s\n", clip.error().message.c_str());
            return 1;
        }
        voice = engine.play(std::make_shared<const oe::model::SoundClip>(std::move(*clip)), p);
    }
    if (!voice.valid()) {
        std::fprintf(stderr, "cannot play\n");
        return 1;
    }
    const double length = static_cast<double>(info->frames) / info->sample_rate / std::max(o.pitch, 0.01f);
    double duration = o.seconds > 0 ? o.seconds : (loop ? 10.0 : length + 0.1);
    if (o.flyby > 0 && o.seconds <= 0) {
        duration = 2 * fly_half / o.flyby;
    }

    // One simulation step every 10 ms: move the flyby source.
    auto step = [&](double t) {
        if (o.flyby > 0) {
            const float x = -fly_half + o.flyby * static_cast<float>(t);
            engine.set_position(voice, {x, 600, 0}, {o.flyby, 0, 0});
        }
        engine.update();
    };

    if (!o.out.empty()) { // offline
        const std::size_t block = engine.sample_rate() / 100;
        const auto frames = static_cast<std::size_t>(duration * engine.sample_rate());
        std::vector<float> buf(block * 2);
        oe::model::SoundClip out;
        out.sample_rate = engine.sample_rate();
        out.channels = 2;
        out.samples.reserve(frames * 2);
        for (std::size_t done = 0; done < frames; done += block) {
            step(static_cast<double>(done) / engine.sample_rate());
            engine.render(buf.data(), block);
            for (float v : buf) {
                out.samples.push_back(static_cast<std::int16_t>(std::lround(std::clamp(v, -1.0f, 1.0f) * 32767)));
            }
        }
        const oe::Bytes wav = oe::codec::audio::write_wav(out);
        std::ofstream f(to_path(o.out), std::ios::binary);
        f.write(reinterpret_cast<const char*>(wav.data()), static_cast<std::streamsize>(wav.size()));
        if (!f) {
            std::fprintf(stderr, "cannot write %s\n", o.out.c_str());
            return 1;
        }
        std::fprintf(stderr, "wrote %s (%.1f s)\n", o.out.c_str(), duration);
        return 0;
    }

#if OE_SOUND_HAVE_DEVICE
    auto device = oe::drivers::AudioDevice::open({engine.sample_rate(), 512},
                                                 [&engine](float* out, std::size_t frames) { engine.render(out, frames); });
    if (!device) {
        std::fprintf(stderr, "cannot open the audio device: %s\n", device.error().message.c_str());
        return 1;
    }
    std::fprintf(stderr, "playing on %s (%u Hz, %u-frame buffer)\n", (*device)->name().c_str(),
                 (*device)->device_sample_rate(), (*device)->device_buffer_frames());
    const auto start = Clock::now();
    for (;;) {
        const double t = std::chrono::duration<double>(Clock::now() - start).count();
        if (t >= duration || (!loop && !engine.playing(voice))) {
            break;
        }
        step(t);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    engine.stop(voice, 0.05f);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const auto s = engine.stats();
    std::fprintf(stderr, "rendered %.1f s; mixer CPU %.3f%% of real time; %llu stream underruns\n",
                 static_cast<double>(s.frames_rendered) / engine.sample_rate(),
                 s.frames_rendered ? 100.0 * static_cast<double>(s.render_ns) / 1e9 /
                                         (static_cast<double>(s.frames_rendered) / engine.sample_rate())
                                   : 0.0,
                 static_cast<unsigned long long>(s.stream_underruns));
    device->reset(); // stop the callbacks before the engine goes
    return 0;
#else
    std::fprintf(stderr, "built without an audio device (OE_BUILD_VIEWER=OFF): use --out\n");
    return 1;
#endif
}

struct BenchOptions {
    std::uint32_t voices = 1000, mixed = 64, block = 512;
    double seconds = 20;
};

int cmd_bench(const BenchOptions& o) {
    oe::audio::EngineConfig config;
    config.max_voices = std::max<std::uint32_t>(o.voices, 1);
    config.max_mixed = o.mixed;
    config.streaming_thread = false;
    oe::audio::Engine engine(config);

    // Clips like the game's: mono 22050 Hz and 44100 Hz, stereo 22050 Hz, a few
    // seconds of noise-like signal each.
    std::vector<std::shared_ptr<const oe::model::SoundClip>> clips;
    std::uint32_t seed = 12345;
    for (auto [rate, channels] : {std::pair{22050u, 1}, {44100u, 1}, {22050u, 2}, {11025u, 1}}) {
        for (int k = 0; k < 4; ++k) {
            auto c = std::make_shared<oe::model::SoundClip>();
            c->sample_rate = rate;
            c->channels = static_cast<std::uint16_t>(channels);
            c->samples.resize(static_cast<std::size_t>(rate) * (2 + k) * static_cast<std::size_t>(channels));
            for (auto& s : c->samples) {
                seed = seed * 1664525u + 1013904223u;
                s = static_cast<std::int16_t>((seed >> 16) & 0x3FFF) - 0x2000;
            }
            clips.push_back(std::move(c));
        }
    }
    // Voices spread over a 20,000 x 20,000 area around the listener (like a map's
    // sounds), half of them moving, with priorities in four classes.
    std::vector<oe::audio::VoiceId> ids;
    std::vector<oe::Vec3> velocity;
    for (std::uint32_t i = 0; i < o.voices; ++i) {
        seed = seed * 1664525u + 1013904223u;
        oe::audio::VoiceParams p;
        p.loop = true;
        p.positional = true;
        p.priority = static_cast<std::uint8_t>(64 * (seed >> 30));
        p.position = {static_cast<float>((seed >> 4) % 20000) - 10000.0f,
                      static_cast<float>((seed >> 12) % 20000) - 10000.0f, 0};
        p.velocity = (i % 2) ? oe::Vec3{500, 0, 0} : oe::Vec3{};
        p.attenuation = {300, 8000, 1};
        p.start_seconds = static_cast<float>(i % 7);
        p.pitch = 0.9f + 0.2f * static_cast<float>(i % 5) / 4;
        ids.push_back(engine.play(clips[i % clips.size()], p));
        velocity.push_back(p.velocity);
    }
    engine.update();

    std::vector<float> buf(std::size_t{o.block} * 2);
    const auto frames = static_cast<std::size_t>(o.seconds * engine.sample_rate());
    std::uint64_t render_allocations = 0;
    std::vector<double> call_us;
    call_us.reserve(frames / o.block + 1);
    oe::audio::Listener l;
    double t = 0;
    for (std::size_t done = 0; done < frames; done += o.block) {
        // The game side: the listener circles, moving sources move; positions are
        // sent for every moving voice every call (about 100 times a second).
        const double dt = static_cast<double>(o.block) / engine.sample_rate();
        t += dt;
        l.position = {static_cast<float>(4000 * std::cos(t * 0.2)), static_cast<float>(4000 * std::sin(t * 0.2)), 0};
        engine.set_listener(l);
        for (std::size_t i = 1; i < ids.size(); i += 2) {
            engine.set_position(ids[i], {static_cast<float>(std::fmod(500 * t + static_cast<double>(i) * 37, 20000) - 10000), 0, 0},
                                velocity[i]);
        }
        engine.update();
        const std::uint64_t before = t_allocations;
        const auto start = Clock::now();
        engine.render(buf.data(), o.block);
        call_us.push_back(std::chrono::duration<double, std::micro>(Clock::now() - start).count());
        render_allocations += t_allocations - before;
    }
    const auto s = engine.stats();
    std::sort(call_us.begin(), call_us.end());
    double total = 0;
    for (double v : call_us) {
        total += v;
    }
    const double audio_s = static_cast<double>(frames) / engine.sample_rate();
    const double block_ms = 1000.0 * o.block / engine.sample_rate();
    std::printf("bench: %u voices (%u mixed at most), %.0f s of 48 kHz stereo in %u-frame calls (%.1f ms)\n",
                o.voices, o.mixed, audio_s, o.block, block_ms);
    std::printf("  render: %.3f ms per second of audio = %.3f%% of one core; per call average %.1f us, "
                "99th percentile %.1f us, slowest %.1f us (budget %.0f us)\n",
                total / 1000 / audio_s, total / 1e4 / audio_s, total / static_cast<double>(call_us.size()),
                call_us[call_us.size() * 99 / 100], call_us.back(), block_ms * 1000);
    std::printf("  voices: %u playing, %u mixed in the last block, peak %u; heap allocations in render: %llu\n",
                s.voices, s.mixed, s.peak_mixed, static_cast<unsigned long long>(render_allocations));
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        usage();
        return 2;
    }
    const std::string cmd = argv[1];
    std::vector<std::string> rest(argv + 2, argv + argc);
    if (cmd == "info" && !rest.empty()) {
        return cmd_info(rest);
    }
    if (cmd == "check" && !rest.empty()) {
        return cmd_check(rest);
    }
    if (cmd == "play") {
        PlayOptions o;
        for (std::size_t i = 0; i < rest.size(); ++i) {
            const std::string& a = rest[i];
            auto next = [&]() -> std::string { return i + 1 < rest.size() ? rest[++i] : std::string(); };
            if (a == "--base") {
                o.base = next();
            } else if (a == "--mod") {
                o.mods.push_back(next());
            } else if (a == "--loop") {
                o.loop = true;
            } else if (a == "--stream") {
                o.stream = true;
            } else if (a == "--volume") {
                o.volume = std::strtof(next().c_str(), nullptr);
            } else if (a == "--pitch") {
                o.pitch = std::strtof(next().c_str(), nullptr);
            } else if (a == "--at") {
                if (!parse_vec3(next(), o.at)) {
                    std::fprintf(stderr, "--at needs x,y,z\n");
                    return 2;
                }
                o.positional = true;
            } else if (a == "--flyby") {
                o.flyby = std::strtof(next().c_str(), nullptr);
            } else if (a == "--seconds") {
                o.seconds = std::strtod(next().c_str(), nullptr);
            } else if (a == "--out") {
                o.out = next();
            } else if (a.starts_with("--")) {
                std::fprintf(stderr, "unknown option %s\n", a.c_str());
                return 2;
            } else {
                o.sound = a;
            }
        }
        if (o.sound.empty()) {
            usage();
            return 2;
        }
        return cmd_play(o);
    }
    if (cmd == "bench") {
        BenchOptions o;
        for (std::size_t i = 0; i < rest.size(); i += 2) {
            const std::string& a = rest[i];
            const char* v = i + 1 < rest.size() ? rest[i + 1].c_str() : "0";
            if (a == "--voices") {
                o.voices = static_cast<std::uint32_t>(std::atoi(v));
            } else if (a == "--mixed") {
                o.mixed = static_cast<std::uint32_t>(std::atoi(v));
            } else if (a == "--seconds") {
                o.seconds = std::atof(v);
            } else if (a == "--block") {
                o.block = static_cast<std::uint32_t>(std::max(16, std::atoi(v)));
            } else {
                std::fprintf(stderr, "unknown option %s\n", a.c_str());
                return 2;
            }
        }
        return cmd_bench(o);
    }
    usage();
    return 2;
}
