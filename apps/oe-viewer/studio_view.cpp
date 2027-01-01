#include "studio_view.hpp"

#include "oe/render/math.hpp"
#include "oe/render/shot.hpp"
#include "oe/vfs/path.hpp"
#include "studio_files.hpp"
#include "oe/studio/picture_sum.hpp"
#include "studio_keys.hpp"
#include "ui_assets.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <filesystem>
#include <future>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace oe::viewer {

using render::operator+;
using render::operator-;
using render::operator*;

namespace {

using SharedReplay = std::shared_ptr<const net::Replay>;

constexpr std::size_t kHeldReplays = 3;
constexpr std::size_t kReplayBudget = std::size_t{768} << 20;
constexpr double kAutosaveSeconds = 60;
constexpr double kMessageSeconds = 4;
constexpr double kScrubSeconds = 0.1;   // between seeks while the playhead is dragged
constexpr double kJumpSeconds = 0.5;    // further ahead than playing gets is a jump
constexpr double kRunUpSeconds = 1.5;   // of effects before an export's clip
constexpr double kSampleGap = 0.5;      // the unit history says nothing across longer holes
constexpr double kHistorySeconds = 40;  // kept around the shown time
constexpr double kWindowSeconds = 0.25; // an export lets the window show its progress this often
constexpr std::uint32_t kBestSamples = 32;   // pictures of a frame in best quality
constexpr std::uint32_t kOutgoingWidth = 960; // of the pictures a crossfade is previewed with
constexpr double kOutgoingRate = 30;
constexpr std::uint32_t kOutgoingMost = 60;
constexpr int kSettleFrames = 600;      // an export takes a picture that never settles after this
constexpr const char* kAutosave = "autosave";

std::filesystem::path to_path(const std::string& utf8) {
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

std::string to_utf8(const std::filesystem::path& path) {
    const auto text = path.u8string();
    return std::string(text.begin(), text.end());
}

std::string absolute_path(const std::string& path) {
    std::error_code error;
    const auto full = std::filesystem::absolute(to_path(path), error);
    return error ? path : to_utf8(full);
}

std::string lower(std::string text) {
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return text;
}

bool same_map(const std::string& a, const std::string& b) { return vfs::fold_case(a) == vfs::fold_case(b); }

// A film may have moved from another computer: then its replay is looked for among the player's.
std::string find_replay(const std::string& path) {
    std::error_code error;
    if (std::filesystem::exists(to_path(path), error)) return path;
    if (const auto folder = replays_folder()) {
        const std::string there = *folder + to_utf8(to_path(path).filename());
        if (std::filesystem::exists(to_path(there), error)) return there;
    }
    return path;
}

Result<SharedReplay> read_replay(const std::string& path) {
    auto loaded = net::load_replay(path);
    if (!loaded) return loaded.error();
    if (loaded->chunks.empty()) return make_error("empty replay");
    return SharedReplay(std::make_shared<const net::Replay>(std::move(*loaded)));
}

std::size_t bytes_of(const net::Replay& replay) {
    std::size_t total = replay.info.picture.size();
    for (const auto& chunk : replay.chunks) {
        if (chunk.data) total += chunk.data->size();
    }
    return total;
}

studio::Clip clip_of(const net::Replay& replay, const std::string& path) {
    studio::Clip clip;
    clip.name = to_utf8(to_path(path).stem());
    clip.replay = path;
    clip.out = std::clamp(replay.info.length, 0.1, studio::kMaxClipSeconds);
    studio::CameraRig camera;
    camera.name = "Camera";
    camera.kind = studio::CameraKind::Path;
    clip.cameras.push_back(std::move(camera));
    return clip;
}

// A new clip's camera starts where the player looks from, not at the map's origin.
void place_camera(studio::Project& project, std::uint32_t clip_id, const render::Camera& from) {
    const studio::Clip* clip = studio::find_clip(project, clip_id);
    if (!clip || clip->cameras.empty()) return;
    const std::uint32_t camera = clip->cameras.front().id;
    const Vec3 eye = from.eye();
    const render::Quat q = from.orientation;
    const auto put = [&](const char* id, studio::Value value) {
        studio::Key key;
        key.value = value;
        studio::set_key(project, {clip_id, camera, 0, id}, key);
    };
    put("position", {eye.x, eye.y, eye.z, 0});
    put("orientation", {q.x, q.y, q.z, q.w});
    put("lens.focal", {render::focal_from_fov(from.fov), 0, 0, 0});
}

// Replay seconds per film second there; 0 where the picture stands.
float replay_rate(const studio::Clip& clip, double clip_time) {
    constexpr double kStep = 1e-3;
    const double passed = studio::replay_at(clip, clip_time + kStep) - studio::replay_at(clip, clip_time);
    return static_cast<float>(std::max(passed, 0.0) / kStep);
}

// A unit as the client's view draws it. Its axes: the simulation's object has +X forward.
std::optional<studio::UnitState> drawn_unit(const SimView& sim, std::uint32_t id) {
    const GameLink* game = sim.game();
    if (!game) return std::nullopt;
    const auto view = game->view();
    if (!view.latest) return std::nullopt;
    const sim::ObjectState* b = view.latest->find(sim::ObjectId{id});
    if (!b || (b->flags & sim::kHidden)) return std::nullopt;
    Vec3 position = b->position;
    Mat3 rotation = b->rotation;
    const sim::ObjectState* a = view.previous ? view.previous->find(sim::ObjectId{id}) : nullptr;
    if (a && !(a->flags & sim::kHidden)) {
        sim::interpolate(*a, *b, view.alpha, position, rotation);
    }
    Mat4 axes = Mat4::identity();
    for (std::size_t row = 0; row < 3; ++row) {
        axes.m[row][0] = -rotation.m[row][1];
        axes.m[row][1] = rotation.m[row][0];
        axes.m[row][2] = rotation.m[row][2];
    }
    return studio::UnitState{position, render::quat_from_matrix(axes)};
}

struct Sample {
    double time = 0;
    studio::UnitState state;
};

} // namespace

struct StudioView::Data {
    struct Held {
        std::string path;
        SharedReplay replay;
        std::uint64_t used = 0;
    };

    // Replays: at most kHeldReplays, loaded one at a time on a worker.
    std::vector<Held> held;
    std::uint64_t uses = 0;
    std::future<Result<SharedReplay>> loading;
    std::string loading_path;
    std::map<std::string, std::string> failed; // path: why
    std::vector<std::string> adding;           // files waiting to become clips
    std::string playing;                       // the file the game plays
    SharedReplay first;

    // The replay's clock as last set.
    double at = 0;
    bool at_known = false;
    std::uint32_t clip = 0; // shown last
    std::map<std::uint32_t, std::deque<Sample>> history;

    double clock = 0; // seconds since open
    double playhead_was = 0, moved_at = -1, autosaved_at = 0, listed_at = 0;
    bool scrubbing = false, was_playing = false, waiting = false, leave = false, new_film = false;
    std::uint64_t autosaved_revision = 0;
    std::future<std::vector<StudioFile>> listing;

    model::LookValues base_look;
    bool look_shown = false;
    int frames = 0;
    render::SceneOverrides overrides; // without the look, for show()
    std::vector<studio::Bolt> bolts;  // of what is shown

    // The outgoing clip of the last crossfade shown.
    struct Outgoing {
        studio::Clip clip; // as it was drawn
        double overlap = 0;
        std::uint32_t width = 0, height = 0, count = 0;
        std::vector<model::Image> pictures;
        bool drawing = false, failed = false, muted = false;
        bool holds(const studio::Clip& c, double o, std::uint32_t w, std::uint32_t h) const {
            return width == w && height == h && overlap == o && clip == c;
        }
        void stop(ViewerAudio* sound) { // unfinished: drawn anew when next needed
            if (!drawing) return;
            drawing = false;
            width = 0;
            if (sound) sound->set_master_muted(muted);
        }
        bool ready() const { return !drawing && !failed && count > 0 && pictures.size() == count; }
    } outgoing;
    drivers::Renderer* gpu = nullptr;
    std::uint32_t texture = 0, texture_width = 0, texture_height = 0, old_texture = 0;
    std::uint32_t texture_shows = kOutgoingMost; // index

    ViewerAudio* audio = nullptr;
    std::function<std::unique_ptr<ViewerAudio>()> offline_audio;
    std::unique_ptr<StudioSounds> sounds;
    bool muted_was = false;

    // Export
    std::optional<StudioExportStep> step;
    bool prepared = false, run_first = false;
    double run_at = -1, run_end = 0, window_at = 0;
    int warm = 0, waited = 0;
    std::uint32_t fps = 30;
    std::uint32_t samples = 1, sample = 0; // pictures of a frame; the one being made
    double shutter = 0;                    // film seconds the samples are spread over
    double world_at = -1;                  // replay time of the last picture; negative: a jump
    studio::PictureSum sum;
    std::string saving; // what is being written
    studio::FilmFrame film;
    studio::ClipView export_view;
    render::UiDrawList pictures;
    UiAssets assets;

    const Held* find(const std::string& path) {
        for (Held& h : held) {
            if (h.path == path) {
                h.used = ++uses;
                return &h;
            }
        }
        return nullptr;
    }

    void request(const std::string& path) {
        if (loading.valid() || failed.contains(path) || find(path)) return;
        loading_path = path;
        loading = std::async(std::launch::async, [path] { return read_replay(path); });
    }

    void poll(const std::string& map) {
        using std::chrono::seconds;
        if (!loading.valid() || loading.wait_for(seconds(0)) != std::future_status::ready) return;
        auto result = loading.get();
        if (!result) {
            failed[loading_path] = result.error().message;
        } else if (!same_map((*result)->info.map, map)) {
            failed[loading_path] = "Another map";
        } else {
            keep(loading_path, std::move(*result));
        }
    }

    void keep(const std::string& path, SharedReplay replay) {
        held.push_back({path, std::move(replay), ++uses});
        for (;;) {
            std::size_t total = 0;
            for (const Held& h : held) total += bytes_of(*h.replay);
            if (held.size() <= kHeldReplays && total <= kReplayBudget) return;
            auto oldest = held.end();
            for (auto it = held.begin(); it != held.end(); ++it) {
                if (it->path == playing || it->path == path) continue;
                if (oldest == held.end() || it->used < oldest->used) oldest = it;
            }
            if (oldest == held.end()) return;
            held.erase(oldest);
        }
    }

    // Remembers where the units the clip's cameras care about are at the time now shown.
    void record(const studio::Project& project, std::size_t index, const SimView& sim) {
        if (index >= project.clips.size()) return;
        for (const auto& camera : project.clips[index].cameras) {
            for (const std::uint32_t id : {camera.unit, camera.focus_unit}) {
                if (id == 0) continue;
                const auto state = drawn_unit(sim, id);
                if (!state) continue;
                auto& places = history[id];
                const auto after = std::lower_bound(places.begin(), places.end(), at - 1e-3,
                                                    [](const Sample& s, double t) { return s.time < t; });
                if (after != places.end() && after->time <= at + 1e-3) {
                    after->state = *state;
                } else {
                    places.insert(after, {at, *state});
                }
                while (!places.empty() && places.front().time < at - kHistorySeconds) places.pop_front();
                while (!places.empty() && places.back().time > at + kHistorySeconds) places.pop_back();
            }
        }
    }
};

struct StudioView::Query final : studio::SceneQuery {
    Query(const SimView& view, const Data& own) : sim(view), data(own) {}

    std::optional<studio::UnitState> unit(std::uint32_t id, double replay_time) const override {
        if (data.at_known && std::abs(replay_time - data.at) < 1e-4) return drawn_unit(sim, id);
        const auto found = data.history.find(id);
        if (found == data.history.end() || found->second.empty()) return std::nullopt;
        const auto& samples = found->second;
        const auto after = std::lower_bound(samples.begin(), samples.end(), replay_time,
                                            [](const Sample& s, double t) { return s.time < t; });
        if (after == samples.end()) {
            if (replay_time - samples.back().time > kSampleGap) return std::nullopt;
            return samples.back().state;
        }
        if (after == samples.begin() || after->time - replay_time < 1e-4) {
            if (after->time - replay_time > kSampleGap) return std::nullopt;
            return after->state;
        }
        const auto before = std::prev(after);
        if (after->time - before->time > kSampleGap) return std::nullopt;
        const float t = static_cast<float>((replay_time - before->time) / (after->time - before->time));
        studio::UnitState state;
        state.position = before->state.position + (after->state.position - before->state.position) * t;
        state.rotation = render::slerp(before->state.rotation, after->state.rotation, t);
        return state;
    }

    float height(float x, float y) const override {
        const GameLink* game = sim.game();
        return game ? game->ground_height(x, y) : 0.0f;
    }

    model::LookValues base_look(double /*replay_time*/) const override { return data.base_look; }

    const SimView& sim;
    const Data& data;
};

Result<std::unique_ptr<StudioView>> StudioView::load(const std::string& path) {
    auto made = std::make_unique<StudioView>();
    made->data_ = std::make_unique<Data>();
    Data& data = *made->data_;
    StudioState& state = made->state_;
    const std::string file = absolute_path(path);
    if (lower(to_utf8(to_path(file).extension())) == ".oefilm") {
        auto film = read_film(file);
        if (!film) return film.error();
        state.project = std::move(*film);
        if (state.project.clips.empty()) return make_error("the film has no clips");
        for (auto& clip : state.project.clips) clip.replay = find_replay(clip.replay);
        // The autosave is never the player's own file: saving it makes a new one.
        if (lower(to_utf8(to_path(file).stem())) != kAutosave) state.file = file;
        const std::string& first = state.project.clips.front().replay;
        auto read = read_replay(first);
        if (!read) return make_error(first + ": " + read.error().message);
        data.first = std::move(*read);
        data.playing = first;
    } else {
        auto read = read_replay(file);
        if (!read) return read.error();
        data.first = std::move(*read);
        data.playing = file;
        data.new_film = true;
        state.project.name = to_utf8(to_path(file).stem());
        state.project.map = data.first->info.map;
        for (const auto& mod : data.first->info.mods) state.project.mods.push_back(mod.name);
        studio::add_clip(state.project, clip_of(*data.first, file));
    }
    if (state.project.map.empty()) state.project.map = data.first->info.map;
    data.keep(data.playing, data.first);
    return made;
}

StudioView::~StudioView() = default;

std::shared_ptr<const net::Replay> StudioView::replay() const { return data_->first; }

void StudioView::open(drivers::Renderer& gpu, Scene& scene, SimView& sim, ViewerAudio* preview_audio,
                      std::function<std::unique_ptr<ViewerAudio>()> offline_audio) {
    Data& data = *data_;
    data.audio = preview_audio;
    data.gpu = &gpu;
    data.offline_audio = std::move(offline_audio);
    if (preview_audio) data.sounds = std::make_unique<StudioSounds>(preview_audio->engine());
    interface_.open(gpu);
    data.assets.bind(gpu);
    view_.open(scene);
    state_.free_camera = scene.camera;
    state_.free_lens.focal_mm = render::focal_from_fov(scene.camera.fov);
    if (data.new_film) place_camera(state_.project, state_.project.clips.front().id, scene.camera);
    if (GameLink* game = sim.game()) game->client().set_exact_clock(true);
    sim.show_route(false);
    sim.show_roads(scene, false);
    state_.unit_name = [&sim](std::uint32_t id) {
        const auto* unit = sim.unit(sim::ObjectId{id});
        if (!unit) return std::string();
        return unit->name.empty() ? to_utf8(to_path(unit->prototype).stem()) : unit->name;
    };
    data.listing = std::async(std::launch::async, list_studio_files);
}

void StudioView::close(Scene& scene) {
    if (export_) end_export({});
    autosave();
    data_->outgoing.stop(data_->audio);
    data_->sounds.reset();
    data_->audio = nullptr;
    interface_.close();
    data_->assets.release();
    for (std::uint32_t* made : {&data_->texture, &data_->old_texture}) {
        if (*made != 0) data_->gpu->destroy_texture(*made);
        *made = 0;
    }
    state_.fade_texture = 0;
    view_.close(scene);
    state_.unit_name = nullptr;
}

void StudioView::say(std::string text) {
    state_.message = std::move(text);
    state_.message_until = data_->clock + kMessageSeconds;
}

void StudioView::save() {
    std::string file = state_.file;
    if (file.empty()) {
        const auto folder = films_folder();
        if (!folder) {
            say(folder.error().message);
            return;
        }
        const std::string stem = lower(state_.project.name) == kAutosave ? "film" : state_.project.name;
        file = *folder + free_name(*folder, stem, ".oefilm");
    }
    if (const auto written = write_film(file, state_.project); !written) {
        say(written.error().message);
        return;
    }
    state_.file = file;
    state_.dirty = false;
    say("Saved");
}

void StudioView::autosave() {
    Data& data = *data_;
    data.autosaved_at = data.clock;
    if (!state_.dirty || state_.history.revision() == data.autosaved_revision) return;
    const auto folder = films_folder();
    if (!folder) return;
    if (const auto written = write_film(*folder + kAutosave + ".oefilm", state_.project); !written) {
        say(written.error().message);
        return;
    }
    data.autosaved_revision = state_.history.revision();
}

// What the interface asked for in the last frame. pick_unit stays until a click.
void StudioView::answer(const Scene& scene) {
    Data& data = *data_;
    const StudioAsk ask = std::move(state_.ask);
    state_.ask = {};
    state_.ask.pick_unit = ask.pick_unit;
    if (export_) {
        if (ask.cancel_export) end_export("Cancelled");
        return;
    }
    if (ask.undo && state_.history.undo(state_.project)) {
        state_.dirty = true;
        state_.armed.clear();
    }
    if (ask.redo && state_.history.redo(state_.project)) {
        state_.dirty = true;
        state_.armed.clear();
    }
    if (ask.save) save();
    if (ask.add_replay) {
        const std::string file = absolute_path(*ask.add_replay);
        data.failed.erase(file);
        data.adding.push_back(file);
        // Where the added clip's camera starts.
        if (!state_.flying) state_.free_camera = scene.camera;
    }
    if (ask.add_sound) {
        studio::Sound sound;
        sound.file = absolute_path(*ask.add_sound);
        sound.start = state_.time;
        state_.edit("Add sound", "",
                    [&sound](studio::Project& project) { studio::add_sound(project, sound); });
    }
    if (ask.start_export) start_export(*ask.start_export);
    data.leave = ask.leave;
}

void StudioView::append_replays() {
    Data& data = *data_;
    if (data.adding.empty() || export_) return;
    const std::string file = data.adding.front();
    if (const auto failure = data.failed.find(file); failure != data.failed.end()) {
        say(failure->second);
        data.adding.erase(data.adding.begin());
        return;
    }
    const Data::Held* held = data.find(file);
    if (!held) {
        data.request(file);
        return;
    }
    const studio::Clip clip = clip_of(*held->replay, file);
    const render::Camera from = state_.free_camera;
    state_.edit("Add replay", "", [&](studio::Project& project) {
        const std::uint32_t id = studio::add_clip(project, clip);
        place_camera(project, id, from);
    });
    data.adding.erase(data.adding.begin());
}

bool StudioView::ensure_replay(const std::string& path, SimView& sim) {
    Data& data = *data_;
    if (path == data.playing) return true;
    const Data::Held* held = data.find(path);
    if (!held) {
        data.request(path);
        return false;
    }
    sim.play(held->replay); // the client keeps its exact clock
    data.playing = path;
    data.history.clear();
    data.at_known = false;
    return true;
}

bool StudioView::move_replay(double time, SimView& sim) {
    Data& data = *data_;
    net::ReplayConnection* connection = sim.replay();
    GameLink* game = sim.game();
    if (!connection || !game) return false;
    // A new connection starts at 0: seeking before the client reads spares it that state.
    if (data.at_known) {
        connection->set_time(time);
    } else {
        connection->seek(time);
    }
    sim.take_in();
    if (!connection->error().empty()) say(connection->error());
    if (!game->client().joined() || !game->view().latest) return false;
    data.at = connection->time();
    data.at_known = true;
    return true;
}

void StudioView::show(const studio::ClipView& clip, bool looks, Scene& scene, SimView& sim) {
    Data& data = *data_;
    data.bolts = clip.bolts;
    sim.set_unit_looks(clip.units);
    render::Shot shot = clip.shot;
    if (state_.flying && !export_) {
        shot.camera = state_.free_camera;
        shot.lens = state_.free_lens;
        render::apply_lens(shot);
    } else {
        state_.free_camera = shot.camera;
        state_.free_lens = shot.lens;
    }
    // The first frames go without look tracks, so the files' own values can be read back.
    if (clip.overrides.look && (!looks || data.frames < 3)) {
        data.overrides = clip.overrides;
        data.overrides.look.reset();
        view_.show(shot, data.overrides, scene);
        data.look_shown = false;
    } else {
        view_.show(shot, clip.overrides, scene);
        data.look_shown = clip.overrides.look.has_value();
    }
}

const std::vector<studio::Bolt>& StudioView::bolts() const { return data_->bolts; }

bool StudioView::draw_outgoing(const drivers::InputFrame& input, Scene& scene, SimView& sim) {
    Data& data = *data_;
    Data::Outgoing& out = data.outgoing;
    const auto stop = [&] {
        out.stop(data.audio);
        return false;
    };
    const Query query(sim, data);
    studio::evaluate(state_.project, state_.time, query, state_.shown);
    const bool between = state_.shown.valid && state_.shown.next;
    if (!between) return stop();
    const std::size_t index = state_.shown.view.clip;
    const studio::Clip& clip = state_.project.clips[index];
    const double overlap = studio::crossfade_overlap(state_.project, index);
    const auto seen = part();
    if (seen.width == 0 || seen.height == 0) return stop();
    const std::uint32_t width = std::min(seen.width, kOutgoingWidth);
    const std::uint32_t height = std::max(seen.height * width / seen.width, 1u);
    if (!out.holds(clip, overlap, width, height)) {
        stop();
        // Not in the middle of a change: every step of it would draw them anew.
        if (input.left_button || state_.flying || data.failed.contains(clip.replay)) return false;
        out.clip = clip;
        out.overlap = overlap;
        out.width = width;
        out.height = height;
        out.count = std::clamp(static_cast<std::uint32_t>(std::ceil(overlap * kOutgoingRate)), 2u, kOutgoingMost);
        out.pictures.clear();
        out.failed = false;
        out.drawing = true;
        data.texture_shows = kOutgoingMost;
        if (data.audio) {
            out.muted = data.audio->master_muted();
            data.audio->set_master_muted(true);
        }
    }
    if (!out.drawing) return false;

    data.waiting = true; // the playhead and the music stand
    const std::string previous = data.playing;
    if (!ensure_replay(clip.replay, sim)) return !data.failed.contains(clip.replay) || stop();
    const double step = overlap / out.count;
    const double time =
        studio::clip_duration(clip) - overlap + step * static_cast<double>(out.pictures.size());
    const double target = studio::replay_at(clip, time);
    const bool jump = !data.at_known || previous != data.playing || data.clip != clip.id ||
                      target < data.at - 1e-4 || target > data.at + kJumpSeconds;
    const double before = data.at;
    if (!move_replay(target, sim)) return true;
    data.clip = clip.id;
    if (jump) {
        sim.restart_effects(scene);
        view_.restart();
        jumped_ = true;
    } else {
        world_dt_ = static_cast<float>(std::max(data.at - before, 0.0));
    }
    data.record(state_.project, index, sim);
    studio::ClipView view;
    studio::evaluate_clip(state_.project, index, time, studio::clip_start(state_.project, index) + time, query, view);
    show(view, true, scene, sim);
    data.pictures.clear();
    width_ = width;
    height_ = height;
    frame_dt_ = static_cast<float>(step);
    taking_ = true;
    return true;
}

void StudioView::show_outgoing() {
    Data& data = *data_;
    const Data::Outgoing& out = data.outgoing;
    const studio::FilmFrame& shown = state_.shown;
    state_.fade_opacity = 0;
    if (!state_.blended || !shown.next || !data.gpu) return;
    if (data.texture == 0 || data.texture_width != out.width || data.texture_height != out.height) {
        if (data.old_texture != 0) return; // freed at the next frame
        // The interface's list of this frame may still draw the one before.
        data.old_texture = std::exchange(data.texture, 0);
        state_.fade_texture = 0;
        const auto made = data.gpu->create_stream_texture(out.width, out.height);
        if (!made) return;
        data.texture = *made;
        data.texture_width = out.width;
        data.texture_height = out.height;
        data.texture_shows = kOutgoingMost;
    }
    const double at = shown.view.clip_time - (studio::clip_duration(out.clip) - out.overlap);
    const double place = std::max(at, 0.0) / out.overlap * out.count;
    const std::uint32_t n = std::min(static_cast<std::uint32_t>(place), out.count - 1);
    if (n != data.texture_shows) {
        data.gpu->update_stream_texture(data.texture, out.pictures[n].rgba);
        data.texture_shows = n;
    }
    state_.fade_texture = data.texture;
    state_.fade_opacity = 1 - shown.mix;
}

void StudioView::preview(const drivers::InputFrame& input, float dt, Scene& scene, SimView& sim) {
    Data& data = *data_;
    state_.blended = false;
    state_.fade_opacity = 0;
    if (data.scrubbing) {
        data.outgoing.stop(data.audio);
    } else if (draw_outgoing(input, scene, sim)) {
        return;
    }
    // Moved by the interface while the button is down: dragged.
    const bool moved = state_.time != data.playhead_was;
    data.scrubbing = input.left_button && (data.scrubbing || moved);

    const double total = studio::film_duration(state_.project);
    if (state_.playing && !data.was_playing && state_.time >= total - 1e-3) state_.time = 0;
    if (state_.playing && !data.scrubbing && !data.waiting) {
        state_.time += static_cast<double>(dt) * static_cast<double>(state_.play_rate);
        if (state_.time >= total) state_.playing = false;
    }
    state_.time = std::clamp(state_.time, 0.0, std::max(total, 0.0));
    data.playhead_was = state_.time;
    data.was_playing = state_.playing;

    const Query query(sim, data);
    studio::evaluate(state_.project, state_.time, query, state_.shown);
    data.waiting = false;
    if (!state_.shown.valid) return;
    if (state_.shown.next) {
        const std::size_t leaving = state_.shown.view.clip;
        const auto& out = data.outgoing;
        state_.blended = out.ready() && out.holds(state_.project.clips[leaving],
                                                  studio::crossfade_overlap(state_.project, leaving), out.width, out.height);
        show_outgoing();
    }
    const studio::ClipView& wanted = clip_on_screen(state_);
    const std::size_t index = wanted.clip;
    const studio::Clip& clip = state_.project.clips[index];
    const std::uint32_t id = clip.id;
    const std::string previous = data.playing;
    if (!ensure_replay(clip.replay, sim)) {
        if (const auto failure = data.failed.find(clip.replay); failure != data.failed.end()) {
            if (data.clip != id) say(failure->second);
            data.clip = id;
        } else {
            data.waiting = true;
        }
        return;
    }
    // A dragged playhead seeks a few times a second; the drag's end is not scrubbing and lands.
    if (data.scrubbing && data.at_known && data.clock - data.moved_at < kScrubSeconds) return;

    const double target = wanted.replay_time;
    const double furthest = data.at + kJumpSeconds + 4.0 * static_cast<double>(dt);
    const bool jump = !data.at_known || previous != data.playing || data.clip != id ||
                      target < data.at - 1e-4 || target > furthest;
    const double before = data.at;
    if (!move_replay(target, sim)) {
        data.waiting = true;
        return;
    }
    data.moved_at = data.clock;
    data.clip = id;
    if (jump) {
        sim.restart_effects(scene);
        view_.restart();
        jumped_ = true;
        if (data.audio) data.audio->restart();
    } else {
        world_dt_ = static_cast<float>(std::max(data.at - before, 0.0));
    }
    data.record(state_.project, index, sim);
    studio::evaluate(state_.project, state_.time, query, state_.shown);
    const studio::ClipView& now = clip_on_screen(state_);
    if (data.audio) {
        data.audio->set_rate(replay_rate(state_.project.clips[now.clip], now.clip_time) * state_.play_rate);
    }
    show(now, true, scene, sim);
}

bool StudioView::frame(const drivers::InputFrame& input, std::uint32_t width, std::uint32_t height, float dt,
                       Scene& scene, const MapStream& stream, SimView& sim, bool puddles) {
    Data& data = *data_;
    taking_ = jumped_ = false;
    world_dt_ = 0;
    frame_dt_ = dt;
    GameLink* game = sim.game();
    if (!game) return false;
    data.clock += static_cast<double>(dt);
    ++data.frames;
    if (data.old_texture != 0) data.gpu->destroy_texture(std::exchange(data.old_texture, 0));
    data.poll(state_.project.map);
    // The look as the files give it, while no track of ours is laid over it.
    if (!data.look_shown && data.frames > 2) data.base_look = scene.look.current();

    answer(scene);
    if (data.leave) return false;
    append_replays();

    if (data.listing.valid() && data.listing.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        state_.replays.clear();
        for (auto& file : data.listing.get()) {
            if (file.film || !file.problem.empty() || !same_map(file.info.map, state_.project.map)) continue;
            state_.replays.push_back({std::move(file.path), std::move(file.name)});
        }
        data.listed_at = data.clock;
    } else if (!export_ && !data.listing.valid() && input.left_clicked && data.clock - data.listed_at > 5) {
        // A click may open a picker: its list should not be old.
        data.listing = std::async(std::launch::async, list_studio_files);
    }

    StudioScene ask;
    ask.camera = scene.camera;
    ask.game.puddles = puddles;
    ask.distance = [&](float x, float y) -> std::optional<float> {
        const auto& cam = scene.camera;
        const auto& at = interface_.picture();
        const Vec2 size{at.width(), at.height()};
        x -= at.x0;
        y -= at.y0;
        const Vec3 origin = cam.eye();
        const Vec3 direction = render::normalize(cam.point_at({x, y}, size, 1000) - origin);
        std::optional<float> nearest;
        if (const auto ground = game->ground_hit(origin, direction)) {
            nearest = cam.depth_of(*ground);
        }
        std::vector<MapStream::PickHit> hits;
        stream.pick_scenery(origin, direction, hits);
        for (const auto& hit : hits) {
            const float depth = cam.depth_of(origin + direction * hit.distance);
            if (depth > 0 && (!nearest || depth < *nearest)) {
                nearest = depth;
            }
        }
        if (const auto unit = sim.hovered(scene, stream, x, y, part().width, part().height); unit.id) {
            if (const auto* box = sim.pick_box(unit.id)) {
                const float depth = cam.depth_of(box->position);
                if (depth > 0 && (!nearest || depth < *nearest)) {
                    nearest = depth;
                }
            }
        }
        return nearest;
    };
    ask.unit_at = [&](float x, float y) -> std::optional<std::uint32_t> {
        const auto& at = interface_.picture();
        const auto unit = sim.hovered(scene, stream, x - at.x0, y - at.y0, part().width, part().height);
        if (!unit.id || unit.scenery) return std::nullopt;
        return unit.id.value;
    };
    ask.ground_at = [&](float x, float y) -> std::optional<Vec3> {
        const auto& cam = scene.camera;
        const auto& at = interface_.picture();
        const Vec2 size{at.width(), at.height()};
        x -= at.x0;
        y -= at.y0;
        const Vec3 origin = cam.eye();
        return game->ground_hit(origin, render::normalize(cam.point_at({x, y}, size, 1000) - origin));
    };
    ask.height = [game](float x, float y) { return game->ground_height(x, y); };
    ask.unit_position = [&](std::uint32_t id) -> std::optional<Vec3> {
        const auto unit = drawn_unit(sim, id);
        return unit ? std::optional<Vec3>(unit->position) : std::nullopt;
    };

    if (const auto latest = game->view().latest) {
        const auto& w = latest->weather_now;
        ask.game.hour = static_cast<float>(latest->time_of_day / 3600.0);
        ask.game.sun_azimuth = view_.sun_azimuth();
        ask.game.sun_height = view_.sun_elevation();
        ask.game.rain = w.rain;
        const auto& grids = latest->weather_grids;
        const Vec3 at = scene.camera.pivot;
        ask.game.wetness = grids ? grids->wetness_at(at.x, at.y) : 0.0f;
        ask.game.snow_cover = grids ? grids->snow_at(at.x, at.y) : 0.0f;
        ask.game.snow = w.snow;
        ask.game.storm = w.storm;
        ask.game.wind_x = w.wind_x;
        ask.game.wind_y = w.wind_y;
        ask.game.fog = latest->weather.fog;
        ask.game.look = data.base_look;
    }
    interface_.frame(input, width, height, dt, state_, ask);

    if (export_) {
        if (input.was_pressed(drivers::Key::Escape) || state_.ask.cancel_export) {
            state_.ask.cancel_export = false;
            end_export("Cancelled");
        }
    }

    if (export_) {
        export_frame(scene, sim);
        if (taking_) frame_dt_ = 1.0f / static_cast<float>(data.fps);
    } else {
        preview(input, dt, scene, sim);
        if (data.clock - data.autosaved_at >= kAutosaveSeconds) autosave();
    }
    view_.set_taking(taking_);
    if (data.sounds) {
        data.sounds->update(state_.project, state_.shown.sounds,
                            state_.playing && std::abs(state_.play_rate - 1.0f) < 1e-3f &&
                                !data.scrubbing && !data.waiting && !export_);
    }
    return true;
}

void StudioView::start_export(const StudioExportSettings& settings) {
    Data& data = *data_;
    const auto refuse = [this](const std::string& why) {
        state_.exporting.message = why;
        say(why);
    };
    if (state_.project.clips.empty()) {
        refuse("No clips");
        return;
    }
    const auto folder = drivers::videos_folder();
    if (!folder) {
        refuse(folder.error().message);
        return;
    }
    const std::string ending = settings.format == StudioExportSettings::Format::Mp4 ? ".mp4" : "";
    const std::string path = *folder + free_name(*folder, state_.project.name, ending);
    std::unique_ptr<ViewerAudio> sound;
    if (settings.sound && data.offline_audio) sound = data.offline_audio();
    auto started = StudioExport::start(state_.project, settings, path, std::move(sound));
    if (!started) {
        refuse(started.error().message);
        return;
    }
    data.saving = path;
    data.outgoing.stop(data.audio);
    export_ = std::move(*started);
    state_.playing = state_.flying = false;
    state_.ask.pick_unit = false;
    state_.exporting = {};
    state_.exporting.running = true;
    data.fps = std::max(settings.fps, 1u);
    data.samples = settings.quality == StudioExportSettings::Quality::Best ? kBestSamples : 1;
    data.sample = 0;
    data.sum.clear();
    data.world_at = -1;
    state_.blended = false;
    state_.fade_opacity = 0;
    data.step.reset();
    data.window_at = data.clock;
    // The device's engine is not updated meanwhile: it would go on with what it was playing.
    if (data.audio) {
        data.muted_was = data.audio->master_muted();
        data.audio->set_master_muted(true);
    }
}

void StudioView::end_export(std::string message) {
    Data& data = *data_;
    export_.reset();
    taking_ = false;
    data.step.reset();
    data.sum.clear();
    data.clip = 0; // the preview starts anew
    if (data.audio) data.audio->set_master_muted(data.muted_was);
    state_.exporting = {};
    state_.exporting.message = message;
    if (!message.empty()) say(std::move(message));
}

void StudioView::export_frame(Scene& scene, SimView& sim) {
    Data& data = *data_;
    state_.exporting.done = export_->done();
    state_.exporting.seconds_left = export_->seconds_left();
    if (!data.step) {
        data.step = export_->step();
        data.prepared = false;
        data.waited = 0;
        data.sample = 0;
        data.shutter = 0;
        if (!data.step) {
            const auto finished = export_->finish();
            end_export(finished ? std::string() : finished.error().message);
            if (finished) {
                state_.exporting.saved = data.saving;
                state_.interface_hidden = false;
            }
            return;
        }
    }
    const StudioExportStep step = *data.step;
    if (step.clip >= state_.project.clips.size()) {
        end_export("Clip is gone");
        return;
    }
    const studio::Clip& clip = state_.project.clips[step.clip];
    const double into = data.shutter * data.sample / data.samples; // of the time the shutter is open
    const double clip_time = step.clip_time + into;
    const std::string previous = data.playing;
    if (!ensure_replay(clip.replay, sim)) {
        if (const auto failure = data.failed.find(clip.replay); failure != data.failed.end()) {
            end_export(failure->second);
        }
        return;
    }
    if (!data.prepared) {
        const bool jump = (step.jump && data.sample == 0) || previous != data.playing || !data.at_known;
        data.prepared = true;
        data.run_end = studio::replay_at(clip, clip_time);
        if (jump) data.world_at = -1;
        data.run_at = jump ? std::max(data.run_end - kRunUpSeconds, 0.0) : -1.0;
        data.run_first = jump;
        data.warm = jump ? 0 : 1;
    }
    const bool running_up = data.run_at >= 0 && data.run_at < data.run_end - 1e-6;
    if (!move_replay(running_up ? data.run_at : data.run_end, sim)) return;
    if (data.run_first) {
        data.run_first = false;
        sim.restart_effects(scene);
        view_.restart();
        jumped_ = true;
    } else if (running_up) {
        world_dt_ = 1.0f / static_cast<float>(data.fps);
    }
    data.record(state_.project, step.clip, sim);
    const Query query(sim, data);
    studio::evaluate_clip(state_.project, step.clip, clip_time, step.film_time + into, query, data.export_view);
    if (data.samples > 1) {
        // No longer than a frame: the world never runs back.
        if (data.sample == 0) {
            data.shutter = std::min(static_cast<double>(data.export_view.shot.lens.shutter), 1.0 / data.fps);
        }
        render::sample_shot(data.export_view.shot, data.sample, data.samples, static_cast<float>(export_->width()),
                            static_cast<float>(export_->height()));
    }
    show(data.export_view, !running_up, scene, sim);
    if (ViewerAudio* sound = export_->world_audio()) sound->set_rate(replay_rate(clip, step.clip_time));
    if (running_up) {
        data.run_at += 1.0 / static_cast<double>(data.fps);
        return;
    }
    data.run_at = -1;
    ++data.warm;
    // One frame at the exact state at least, and all of it loaded.
    if (data.warm < 2 || (!settled_ && ++data.waited < kSettleFrames)) return;
    if (data.clock - data.window_at >= kWindowSeconds) {
        data.window_at = data.clock;
        return;
    }
    width_ = export_->width();
    height_ = export_->height();
    studio::evaluate(state_.project, step.film_time, query, data.film);
    data.pictures.clear();
    draw_titles(data.pictures, data.assets, state_.project, data.film.titles, step.fade,
                {0, 0, static_cast<float>(width_), static_cast<float>(height_)});
    world_dt_ = data.world_at < 0 ? 0.0f : static_cast<float>(std::max(data.run_end - data.world_at, 0.0));
    data.world_at = data.run_end;
    taking_ = true;
}

void StudioView::take(const Result<model::Image>& picture) {
    if (!taking_) return;
    taking_ = false;
    if (!export_) { // of a crossfade's outgoing clip
        Data::Outgoing& out = data_->outgoing;
        out.failed = !picture;
        if (picture) out.pictures.push_back(*picture);
        if (out.failed || out.pictures.size() >= out.count) {
            out.drawing = false;
            if (data_->audio) data_->audio->set_master_muted(out.muted);
        }
        return;
    }
    if (!picture) {
        end_export("No picture: " + picture.error().message);
        return;
    }
    if (data_->samples > 1) {
        data_->sum.add(*picture);
        if (++data_->sample < data_->samples) {
            data_->prepared = false;
            data_->waited = 0;
            return;
        }
    }
    const auto written = data_->samples > 1 ? export_->picture(data_->sum.take()) : export_->picture(*picture);
    if (!written) {
        end_export(written.error().message);
        return;
    }
    data_->step.reset();
    data_->sample = 0;
}

ViewerAudio* StudioView::audio() const { return export_ ? export_->world_audio() : data_->audio; }

const render::UiDrawList& StudioView::list() const { return interface_.list(); }

render::FrameParams::Part StudioView::part() const {
    const auto& r = interface_.picture();
    return {static_cast<std::uint32_t>(r.x0), static_cast<std::uint32_t>(r.y0),
            static_cast<std::uint32_t>(r.width()), static_cast<std::uint32_t>(r.height())};
}

const render::UiDrawList& StudioView::picture_list() const { return data_->pictures; }

} // namespace oe::viewer
