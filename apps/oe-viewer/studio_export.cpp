#include "studio_export.hpp"

#include "oe/audio/engine.hpp"
#include "oe/codec/audio/sound.hpp"
#include "oe/core/bytes.hpp"
#include "oe/studio/curve.hpp"
#include "oe/studio/project.hpp"
#include "ui_assets.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <future>
#include <map>
#include <random>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace oe::viewer {
namespace {

namespace fs = std::filesystem;

constexpr std::uint32_t kRate = 48000; // as audio::EngineConfig and the offline ViewerAudio
constexpr double kDrift = 0.1;         // seconds a film sound may be off before it starts again
constexpr double kMaxFrames = 2'000'000;
constexpr double kMaxSoundSeconds = 7200;

using ClipPtr = std::shared_ptr<const model::SoundClip>;

fs::path to_path(const std::string& utf8) {
    return fs::path(std::u8string(utf8.begin(), utf8.end()));
}

// Null, after one line to stderr, for a file that cannot be used.
ClipPtr load_sound(const std::string& file) {
    const auto failed = [&file](const std::string& why) {
        std::fprintf(stderr, "studio: sound %s: %s\n", file.c_str(), why.c_str());
        return ClipPtr{};
    };
    const fs::path path = to_path(file);
    std::error_code error;
    const std::uintmax_t size = fs::file_size(path, error);
    if (error || size == 0 || size > (std::uintmax_t{1} << 31)) {
        return failed(error ? error.message() : "empty or too large");
    }
    Bytes bytes(static_cast<std::size_t>(size));
    std::ifstream in(path, std::ios::binary);
    in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!in) {
        return failed("cannot be read");
    }
    const auto info = codec::audio::probe_sound(bytes);
    if (!info) {
        return failed(info.error().message);
    }
    if (info->sample_rate == 0 ||
        static_cast<double>(info->frames) > kMaxSoundSeconds * static_cast<double>(info->sample_rate)) {
        return failed("too long");
    }
    auto decoded = codec::audio::read_sound(bytes);
    if (!decoded) {
        return failed(decoded.error().message);
    }
    return std::make_shared<const model::SoundClip>(std::move(*decoded));
}

} // namespace

// --- StudioSounds -------------------------------------------------------------------------------

struct StudioSounds::Data {
    struct Source {
        std::future<ClipPtr> loading;
        ClipPtr clip; // null once loaded: the file cannot be used
    };
    struct Voice {
        audio::VoiceId id;
        std::string file;
        double position = 0;     // in the file, when it started
        std::uint64_t frame = 0; // the engine's sample then
        std::uint64_t seen = 0;
    };

    explicit Data(audio::Engine& used) : engine(used) {}

    // Null while it is being decoded, and for a bad file.
    ClipPtr clip(const std::string& file) {
        const auto [it, added] = sources.try_emplace(file);
        Source& source = it->second;
        if (added) {
            source.loading = std::async(std::launch::async, load_sound, file);
        }
        if (source.loading.valid() &&
            source.loading.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            source.clip = source.loading.get();
        }
        return source.clip;
    }

    audio::Engine& engine;
    std::map<std::string, Source> sources;
    std::map<std::uint32_t, Voice> voices; // by the sound's id
    std::uint64_t pass = 0;
};

StudioSounds::StudioSounds(audio::Engine& engine) : data_(std::make_unique<Data>(engine)) {}

StudioSounds::~StudioSounds() {
    for (const auto& [id, voice] : data_->voices) {
        data_->engine.stop(voice.id);
    }
}

void StudioSounds::load(const studio::Project& project) {
    for (const studio::Sound& sound : project.sounds) {
        data_->clip(sound.file);
        Data::Source& source = data_->sources[sound.file];
        if (source.loading.valid()) {
            source.clip = source.loading.get();
        }
    }
}

void StudioSounds::update(const studio::Project& project, const std::vector<studio::SoundState>& sounds,
                          bool playing) {
    Data& d = *data_;
    ++d.pass;
    if (playing) {
        const std::uint64_t now = d.engine.stats().frames_rendered;
        for (const studio::SoundState& state : sounds) {
            const auto found = std::find_if(project.sounds.begin(), project.sounds.end(),
                                            [&](const studio::Sound& s) { return s.id == state.id; });
            if (found == project.sounds.end()) {
                continue;
            }
            const ClipPtr clip = d.clip(found->file);
            const double at = state.position;
            if (!clip || !(at >= 0) || at >= clip->seconds()) {
                continue; // not seen: a voice of it stops
            }
            Data::Voice& voice = d.voices[state.id];
            voice.seen = d.pass;
            const float volume = std::isfinite(state.volume) ? std::max(state.volume, 0.0f) : 0.0f;
            if (voice.file == found->file && d.engine.playing(voice.id)) {
                const double expected =
                    voice.position + static_cast<double>(now - voice.frame) / d.engine.sample_rate();
                if (std::abs(expected - at) <= kDrift) {
                    d.engine.set_volume(voice.id, volume);
                    continue;
                }
            }
            d.engine.stop(voice.id);
            audio::VoiceParams params;
            params.bus = audio::Bus::Music;
            params.priority = 255;
            params.volume = volume;
            params.start_seconds = static_cast<float>(at);
            voice.id = d.engine.play(clip, params);
            voice.file = found->file;
            voice.position = at;
            voice.frame = now;
        }
    }
    std::erase_if(d.voices, [&d](const auto& entry) {
        if (entry.second.seen == d.pass) {
            return false;
        }
        d.engine.stop(entry.second.id);
        return true;
    });
}

// --- StudioExport -------------------------------------------------------------------------------
// Each clip is drawn in one run, in clip order, so its effects start only once. In a crossfade the
// outgoing clip's run goes to its end first: those frames (picture on disk, world sound in memory) are
// only kept. The incoming clip's run then begins with the same film frames, blends each with the kept
// one and writes it, so the writer gets everything in film order. The film's own sounds follow the
// written frames only; the world's sound is made for every drawn step.

namespace {

enum class Use : std::uint8_t { Write, Keep, Blend };

struct Planned {
    std::uint32_t clip = 0;
    std::uint32_t frame = 0; // of the film
    Use use = Use::Write;
};

audio::EngineConfig offline_config() {
    audio::EngineConfig config;
    config.sample_rate = kRate;
    config.streaming_thread = false;
    return config;
}

// The first frame at or after `seconds`.
std::uint32_t frame_at(double seconds, std::uint32_t fps) {
    return static_cast<std::uint32_t>(std::clamp(std::ceil(seconds * fps - 1e-6), 0.0, kMaxFrames));
}

Result<fs::path> make_scratch(const fs::path& parent) {
    std::random_device random;
    for (int attempt = 0; attempt < 16; ++attempt) {
        char name[32];
        std::snprintf(name, sizeof name, "oe-frames-%08x", static_cast<unsigned>(random()));
        const fs::path folder = parent / name;
        std::error_code error;
        if (fs::create_directory(folder, error)) {
            return folder;
        }
    }
    return make_error("cannot make a temporary folder beside the film");
}

// Titles, black dips and sounds as studio::evaluate has them; it would need the scene.
float fade_at(const studio::Project& project, std::size_t index, double start, double t) {
    const double length = studio::clip_duration(project.clips[index]);
    float fade = 0;
    const auto dip = [&fade, length](const studio::Transition& transition, double from_cut) {
        const double half = std::min(0.5 * transition.seconds, 0.5 * length);
        if (transition.kind == studio::TransitionKind::FadeBlack && half > 0 && from_cut < half) {
            fade = std::max(fade, static_cast<float>(1 - std::max(from_cut, 0.0) / half));
        }
    };
    dip(project.clips[index].transition, start + length - t);
    if (index > 0) {
        dip(project.clips[index - 1].transition, t - start);
    }
    return fade;
}

void sounds_at(const studio::Project& project, double t, std::vector<studio::SoundState>& out) {
    out.clear();
    for (const studio::Sound& sound : project.sounds) {
        const double age = t - sound.start;
        if (age < 0 || (sound.length > 0 && age >= sound.length)) {
            continue;
        }
        const auto v = studio::sample(sound.volume, studio::ValueKind::Linear, age);
        out.push_back({sound.id, sound.offset + age, std::max(v ? (*v)[0] : 1.0f, 0.0f)});
    }
}

} // namespace

struct StudioExport::Data {
    ~Data() {
        writer.reset(); // unfinished: removes its file
        if (!scratch.empty()) {
            std::error_code error;
            fs::remove_all(scratch, error);
        }
    }

    double seconds_of(std::uint32_t frame) const { return static_cast<double>(frame) / settings.fps; }
    std::uint64_t sample_of(std::uint32_t frame) const {
        return std::uint64_t{frame} * kRate / settings.fps;
    }
    double clip_time(const Planned& p) const { return std::max(seconds_of(p.frame) - starts[p.clip], 0.0); }
    fs::path kept_file(std::uint32_t frame) const { return scratch / (std::to_string(frame) + ".rgba"); }
    // How much of the incoming clip `incoming` is in the picture at a film time.
    double mix_at(std::size_t incoming, double t) const {
        const double overlap = studio::crossfade_overlap(project, incoming - 1);
        return overlap > 0 ? std::clamp((t - starts[incoming]) / overlap, 0.0, 1.0) : 1.0;
    }

    Result<void> keep(const Planned& p, const model::Image& image) {
        std::ofstream out(kept_file(p.frame), std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(image.rgba.data()),
                  static_cast<std::streamsize>(image.rgba.size()));
        out.close();
        if (!out) {
            return make_error("cannot write a temporary picture; is the disk full?");
        }
        if (settings.sound) {
            kept_sound[p.frame] = world_samples;
        }
        return {};
    }

    Result<void> blend(const Planned& p, const model::Image& image) {
        const fs::path file = kept_file(p.frame);
        mixed.resize(image.rgba.size());
        {
            std::ifstream in(file, std::ios::binary);
            in.read(reinterpret_cast<char*>(mixed.data()), static_cast<std::streamsize>(mixed.size()));
            if (!in) {
                return make_error("cannot read a temporary picture back");
            }
        }
        std::error_code error;
        fs::remove(file, error);
        const double m = mix_at(p.clip, seconds_of(p.frame));
        const auto w = static_cast<std::uint32_t>(std::lround(m * 65535.0));
        for (std::size_t i = 0; i < mixed.size(); ++i) {
            mixed[i] = static_cast<std::uint8_t>(
                (std::uint32_t{mixed[i]} * (65535U - w) + std::uint32_t{image.rgba[i]} * w + 32767U) / 65535U);
        }
        if (const auto kept = kept_sound.find(p.frame); kept != kept_sound.end()) {
            const std::vector<float>& old = kept->second;
            const double next = mix_at(p.clip, seconds_of(p.frame + 1));
            const std::size_t frames = std::min(old.size(), world_samples.size()) / 2;
            for (std::size_t i = 0; i < frames; ++i) {
                const auto g = static_cast<float>(
                    m + (next - m) * static_cast<double>(i) / static_cast<double>(frames));
                for (std::size_t c = 2 * i; c < 2 * i + 2; ++c) {
                    world_samples[c] = old[c] + (world_samples[c] - old[c]) * g;
                }
            }
            kept_sound.erase(kept);
        }
        return emit(p.frame, mixed);
    }

    // The next frame of the film, with the world's sound in world_samples.
    Result<void> emit(std::uint32_t frame, const std::vector<std::uint8_t>& rgba) {
        if (auto written = writer->picture(rgba); !written) {
            return written;
        }
        if (!settings.sound) {
            return {};
        }
        sounds_at(project, seconds_of(frame), states);
        film_engine.update();
        film_sounds.update(project, states, true);
        film_samples.assign(world_samples.size(), 0.0f);
        film_engine.render(film_samples.data(), film_samples.size() / 2);
        for (std::size_t i = 0; i < film_samples.size(); ++i) {
            film_samples[i] = std::clamp(film_samples[i] + world_samples[i], -1.0f, 1.0f);
        }
        return writer->sound(film_samples);
    }

    studio::Project project;
    StudioExportSettings settings; // width and height: of the output
    std::vector<double> starts;    // of the clips, film seconds
    std::vector<Planned> plan;
    std::size_t at = 0;
    bool finished = false;

    std::unique_ptr<drivers::VideoWriter> writer;
    std::unique_ptr<ViewerAudio> world;
    audio::Engine film_engine{offline_config()};
    StudioSounds film_sounds{film_engine}; // after the engine: destroyed before it

    fs::path scratch; // kept pictures; empty: no crossfade
    std::map<std::uint32_t, std::vector<float>> kept_sound;
    std::vector<std::uint8_t> mixed;
    std::vector<float> world_samples, film_samples;
    std::vector<studio::SoundState> states;

    std::chrono::steady_clock::time_point last{};
    double step_seconds = 0; // moving average
    std::size_t timed = 0;
};

StudioExport::StudioExport(std::unique_ptr<Data> data) : data_(std::move(data)) {}
StudioExport::~StudioExport() = default;

Result<std::unique_ptr<StudioExport>> StudioExport::start(const studio::Project& project,
                                                          const StudioExportSettings& settings,
                                                          std::string path,
                                                          std::unique_ptr<ViewerAudio> audio) {
    auto data = std::make_unique<Data>();
    Data& d = *data;
    d.project = project;
    d.settings = settings;
    d.world = std::move(audio);
    if (settings.draft) {
        d.settings.width = settings.width / 2;
        d.settings.height = settings.height / 2;
    }
    d.settings.width &= ~1U;
    d.settings.height &= ~1U;
    const std::uint32_t width = d.settings.width, height = d.settings.height, fps = d.settings.fps;
    if (width == 0 || height == 0 || width > 16384 || height > 16384 || fps == 0 || fps > 240) {
        return make_error("bad picture size or frame rate");
    }

    const double length = studio::film_duration(project);
    if (!(length > 0) || !(length * fps <= kMaxFrames)) {
        return make_error(length > 0 ? "the film is too long" : "the film is empty");
    }
    const std::uint32_t total = std::max(frame_at(length, fps), 1U);
    const std::size_t clips = project.clips.size();
    for (std::size_t i = 0; i < clips; ++i) {
        d.starts.push_back(studio::clip_start(project, i));
    }
    const auto begin_of = [&](std::size_t i) { return std::min(frame_at(d.starts[i], fps), total); };
    const auto end_of = [&](std::size_t i) {
        return i + 1 == clips
                   ? total
                   : std::min(frame_at(d.starts[i] + studio::clip_duration(project.clips[i]), fps), total);
    };
    std::uint32_t longest_fade = 0;
    for (std::size_t i = 0; i < clips; ++i) {
        const std::uint32_t end = end_of(i);
        const std::uint32_t shared_before = i > 0 ? end_of(i - 1) : 0;
        const std::uint32_t shared_after = i + 1 < clips ? begin_of(i + 1) : total;
        if (i + 1 < clips && end > shared_after) {
            longest_fade = std::max(longest_fade, end - shared_after);
        }
        for (std::uint32_t frame = begin_of(i); frame < end; ++frame) {
            const Use use = frame < shared_before    ? Use::Blend
                            : frame >= shared_after  ? Use::Keep
                                                     : Use::Write;
            d.plan.push_back({static_cast<std::uint32_t>(i), frame, use});
        }
    }
    if (d.plan.empty()) {
        return make_error("the film is empty");
    }

    std::error_code error;
    const fs::path target = fs::absolute(to_path(path), error);
    if (error) {
        return make_error("bad file name: " + path);
    }
    fs::path parent = target.lexically_normal();
    if (!parent.has_filename()) {
        parent = parent.parent_path(); // a trailing slash
    }
    parent = parent.parent_path();

    // A rough need: the film at the writer's bit rate (or as PNGs) and the longest crossfade, raw.
    const double pixels = static_cast<double>(width) * height;
    const bool pictures = settings.format == StudioExportSettings::Format::Pictures;
    const double video = pictures ? pixels * 2 * total
                                  : std::clamp(pixels * fps / 5, 2e6, 120e6) / 8 * (total / double(fps));
    const double sound = d.settings.sound ? (pictures ? 192000.0 : 24000.0) * (total / double(fps)) : 0.0;
    const double needed = (video + sound) * 1.2 + pixels * 4 * longest_fade + 64e6;
    const fs::space_info space = fs::space(parent, error);
    if (!error && space.available != static_cast<std::uintmax_t>(-1) &&
        static_cast<double>(space.available) < needed) {
        return make_error("not enough free space: about " +
                          std::to_string(static_cast<std::uint64_t>(needed / 1e6)) + " MB needed");
    }

    drivers::VideoConfig config;
    config.path = std::move(path);
    config.width = width;
    config.height = height;
    config.fps = fps;
    config.sample_rate = d.settings.sound ? kRate : 0;
    Result<std::unique_ptr<drivers::VideoWriter>> writer = make_error("no MP4 encoder; export pictures");
    if (pictures) {
        writer = drivers::open_video(drivers::VideoBackend::Pictures, config);
    } else {
        for (const auto backend : {drivers::VideoBackend::System, drivers::VideoBackend::Ffmpeg}) {
            if (drivers::video_backend_available(backend)) {
                writer = drivers::open_video(backend, config);
                if (writer) {
                    break;
                }
            }
        }
    }
    if (!writer) {
        return writer.error();
    }
    d.writer = std::move(*writer);

    if (longest_fade > 0) {
        auto scratch = make_scratch(parent);
        if (!scratch) {
            return scratch.error();
        }
        d.scratch = std::move(*scratch);
    }
    if (d.settings.sound) {
        d.film_sounds.load(d.project);
    } else {
        d.world.reset();
    }
    return std::unique_ptr<StudioExport>(new StudioExport(std::move(data)));
}

std::uint32_t StudioExport::width() const {
    return data_->settings.width;
}

std::uint32_t StudioExport::height() const {
    return data_->settings.height;
}

std::optional<StudioExportStep> StudioExport::step() const {
    const Data& d = *data_;
    if (d.at >= d.plan.size()) {
        return std::nullopt;
    }
    const Planned& p = d.plan[d.at];
    const studio::Clip& clip = d.project.clips[p.clip];
    StudioExportStep out;
    out.clip = p.clip;
    out.clip_time = d.clip_time(p);
    out.film_time = d.seconds_of(p.frame);
    out.jump = d.at == 0 || d.plan[d.at - 1].clip != p.clip;
    if (!out.jump) {
        const double before = studio::replay_at(clip, d.clip_time(d.plan[d.at - 1]));
        out.world_dt = static_cast<float>(std::max(studio::replay_at(clip, out.clip_time) - before, 0.0));
    }
    out.fade = fade_at(d.project, p.clip, d.starts[p.clip], out.film_time);
    return out;
}

Result<void> StudioExport::picture(const model::Image& image) {
    Data& d = *data_;
    if (d.at >= d.plan.size()) {
        return make_error("the film is complete");
    }
    if (image.width != d.settings.width || image.height != d.settings.height || !image.valid()) {
        return make_error("the picture has the wrong size");
    }
    const Planned p = d.plan[d.at];
    if (d.settings.sound) {
        d.world_samples.assign(
            2 * static_cast<std::size_t>(d.sample_of(p.frame + 1) - d.sample_of(p.frame)), 0.0f);
        if (d.world) {
            d.world->render(d.world_samples);
        }
    }
    const Result<void> done = p.use == Use::Keep    ? d.keep(p, image)
                              : p.use == Use::Blend ? d.blend(p, image)
                                                    : d.emit(p.frame, image.rgba);
    if (!done) {
        return done;
    }
    ++d.at;
    if (d.world && d.at < d.plan.size() && d.plan[d.at].clip != p.clip) {
        d.world->restart(); // before the caller's update() for the new clip
    }

    const auto now = std::chrono::steady_clock::now();
    if (d.at > 1) {
        const double took = std::chrono::duration<double>(now - d.last).count();
        d.step_seconds = d.timed == 0 ? took : d.step_seconds * 0.95 + took * 0.05;
        ++d.timed;
    }
    d.last = now;
    return {};
}

ViewerAudio* StudioExport::world_audio() {
    return data_->world.get();
}

Result<void> StudioExport::finish() {
    Data& d = *data_;
    if (d.finished) {
        return {};
    }
    if (d.at < d.plan.size()) {
        return make_error("the film is not complete");
    }
    if (auto written = d.writer->finish(); !written) {
        return written;
    }
    d.finished = true;
    if (!d.scratch.empty()) {
        std::error_code error;
        fs::remove_all(d.scratch, error);
        d.scratch.clear();
    }
    return {};
}

float StudioExport::done() const {
    return static_cast<float>(static_cast<double>(data_->at) / static_cast<double>(data_->plan.size()));
}

double StudioExport::seconds_left() const {
    const Data& d = *data_;
    return d.timed < 5 ? -1.0 : d.step_seconds * static_cast<double>(d.plan.size() - d.at);
}

// --- Titles -------------------------------------------------------------------------------------

void draw_titles(render::UiDrawList& list, UiAssets& assets, const studio::Project& project,
                 const std::vector<studio::TitleState>& titles, float fade, const render::UiRect& picture) {
    const auto alpha = [](float a) {
        return static_cast<int>(std::lround(std::clamp(a, 0.0f, 1.0f) * 255.0f));
    };
    if (fade > 0) {
        list.quad(picture, {}, 0, ui::modern::rgb(0x000000, alpha(fade)), picture);
    }
    for (const studio::TitleState& state : titles) {
        const auto found = std::find_if(project.titles.begin(), project.titles.end(),
                                        [&](const studio::Title& t) { return t.id == state.id; });
        const float size = found == project.titles.end() ? 0.0f : found->size * picture.height();
        if (!(state.opacity > 0) || !(size >= 1) || !(size < 4096) || found->text.empty()) {
            continue;
        }
        // As Kit::style_of: large sizes are scaled up from a smaller atlas.
        const int wanted = std::max(6, static_cast<int>(std::lround(size)));
        const int baked = std::min(wanted, 120);
        render::UiTextStyle style;
        style.font = assets.font(ui::modern::Face::Title, baked);
        if (!style.font) {
            continue;
        }
        style.scale = size / static_cast<float>(baked);
        style.char_spacing = style.font->natural_char_spacing();
        style.halign = model::UiHAlign::Center;

        const std::string_view text = found->text;
        const auto lines = static_cast<float>(1 + std::count(text.begin(), text.end(), '\n'));
        const float line_height = size * 1.1f;
        const float x = picture.x0 + found->x * picture.width();
        float y = picture.y0 + found->y * picture.height() - lines * line_height * 0.5f;
        const float edge = std::max(1.0f, size * 0.03f);
        for (std::size_t from = 0; from <= text.size();) {
            const std::size_t to = std::min(text.find('\n', from), text.size());
            const std::string_view line = text.substr(from, to - from);
            const float half = render::text_width(line, style) * 0.5f + size;
            const auto draw = [&](float dx, float dy, std::uint32_t color) {
                style.color = color;
                render::draw_text(list, line, {x - half + dx, y + dy, x + half + dx, y + dy + size * 2}, style,
                                  picture);
            };
            // A soft shadow below, then a dark edge all round, so it reads on snow.
            draw(edge, edge * 2.5f, ui::modern::rgb(0x000000, alpha(state.opacity * 0.3f)));
            const std::uint32_t dark = ui::modern::rgb(0x000000, alpha(state.opacity * 0.22f));
            for (const float dx : {-edge, 0.0f, edge}) {
                for (const float dy : {-edge, 0.0f, edge}) {
                    if (dx != 0 || dy != 0) {
                        draw(dx, dy, dark);
                    }
                }
            }
            draw(0, 0, ui::modern::rgb(0xf3f1ea, alpha(state.opacity)));
            y += line_height;
            from = to + 1;
        }
    }
}

} // namespace oe::viewer
