// Studio's timeline (studio_interface.hpp), laid out and worked like a film editor's: the tools on the left,
// title and clip tracks, the cameras and their keyframes, sounds below.

#include "studio_curves.hpp"
#include "studio_interface.hpp"
#include "studio_files.hpp"
#include "studio_keys.hpp"

#include "oe/render/math.hpp"
#include "oe/render/shot.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace oe::viewer {
namespace {

namespace km = ui::modern;
using km::UiRect;
using K = drivers::Key;
using Kind = StudioPick::Kind;

constexpr float kNames = 190; // width of the left column, layout units
constexpr float kBar = 32, kRuler = 28, kRow = 26;
constexpr float kTools = 44; // width of the tool strip
constexpr float kGrab = 8;    // how near the pointer takes an edge or a key
constexpr float kSlop = 4;    // before a press becomes a drag
constexpr float kDiamond = 6; // half its width
constexpr std::uint32_t kCameraColors[] = {km::rgb(0x4a6a86), km::rgb(0x6a5a86), km::rgb(0x4f7a5e),
                                           km::rgb(0x86684a), km::rgb(0x7a4f5e), km::rgb(0x4a7a7e)};

enum class RowKind : std::uint8_t { Clips, Camera, CameraTrack, Values, ClipTrack, Bolts, Titles, Sound };

// Pointers are into the project: rows are built anew after every edit.
struct Row {
    RowKind kind = RowKind::Clips;
    std::uint32_t id = 0; // camera or sound
    const studio::Track* track = nullptr;
};

float height_of(RowKind kind) {
    switch (kind) {
    case RowKind::Clips: return 44;
    case RowKind::Titles:
    case RowKind::Sound: return 32;
    case RowKind::Camera:
    case RowKind::Values: return 28;
    case RowKind::CameraTrack:
    case RowKind::Bolts:
    case RowKind::ClipTrack: break;
    }
    return 22;
}

enum class Drag : std::uint8_t {
    None,
    Scrub,
    ClipMove,
    ClipLeft,
    ClipRight,
    Key,
    Moment, // all keys of a camera, or of the clip, at one time
    Cut,
    Bolt,
    TitleMove,
    TitleLeft,
    TitleRight,
    SoundMove,
    SoundLeft,
    SoundRight
};

std::size_t clip_index(const studio::Project& p, std::uint32_t id) {
    for (std::size_t i = 0; i < p.clips.size(); ++i) {
        if (p.clips[i].id == id) return i;
    }
    return p.clips.size();
}

const studio::CameraRig* camera_of(const studio::Clip& clip, std::uint32_t id) {
    for (const studio::CameraRig& c : clip.cameras) {
        if (c.id == id) return &c;
    }
    return nullptr;
}

std::uint32_t live_camera(const studio::Clip& clip, double t) {
    std::uint32_t id = clip.cameras.empty() ? 0 : clip.cameras.front().id;
    for (const studio::CameraCut& cut : clip.cuts) {
        if (cut.time > t) break;
        id = cut.camera;
    }
    return id;
}

const studio::Sound* sound_of(const studio::Project& p, std::uint32_t id) {
    for (const studio::Sound& s : p.sounds) {
        if (s.id == id) return &s;
    }
    return nullptr;
}

std::string_view file_name(std::string_view path) {
    const std::size_t slash = path.find_last_of("/\\");
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

// A value as the player reads it.
std::string track_label(std::string_view id) {
    constexpr std::pair<std::string_view, std::string_view> kSpecial[] = {
        {"orientation", "Direction"},     {"orbit.angle", "Orbit angle"}, {"orbit.radius", "Orbit radius"},
        {"orbit.height", "Orbit height"}, {"lens.focal", "Focal length"}, {"lens.f_stop", "Aperture"},
        {"lens.squeeze", "Anamorphic"},   {"lens.tilt_centre", "Band centre"},
        {"lens.tilt_width", "Band width"}, {"world.sun_azimuth", "Sun direction"},
        {"world.wind_x", "Wind east"},    {"world.wind_y", "Wind north"},
        {"world.wetness", "Road wetness"}};
    for (const auto& [from, to] : kSpecial) {
        if (id == from) return std::string(to);
    }
    std::string out(id.substr(id.find_last_of('.') == std::string_view::npos ? 0 : id.find_last_of('.') + 1));
    std::replace(out.begin(), out.end(), '_', ' ');
    if (!out.empty() && out[0] >= 'a' && out[0] <= 'z') out[0] = static_cast<char>(out[0] - 'a' + 'A');
    return out;
}

const char* kind_name(studio::CameraKind kind) {
    constexpr const char* kNamesOf[] = {"Path",    "Follow", "Orbit",    "Look at",
                                        "Mounted", "Helmet", "Cinematic"};
    const auto i = static_cast<std::size_t>(kind);
    return i < static_cast<std::size_t>(studio::kCameraKinds) ? kNamesOf[i] : "Camera";
}

// --- Trimming ------------------------------------------------------------------------------------

void shift_clip(studio::Clip& clip, double by) {
    const auto shift = [by](studio::Track& track) {
        for (studio::Key& k : track.keys) k.time -= by;
    };
    shift(clip.speed);
    for (studio::Track& t : clip.tracks) shift(t);
    for (studio::CameraRig& c : clip.cameras) {
        for (studio::Track& t : c.tracks) shift(t);
        for (studio::Impact& x : c.impacts) x.time -= by;
    }
    for (studio::CameraCut& c : clip.cuts) c.time -= by;
    for (studio::Bolt& b : clip.bolts) b.time -= by;
}

// The start moves by `d` clip seconds (negative: earlier); keys keep their replay moment.
studio::Clip trimmed_left(const studio::Clip& orig, double d, double frame) {
    const double length = studio::clip_duration(orig);
    const double reached = length - std::max(orig.tail, 0.0);
    d = std::clamp(d, length - studio::kMaxClipSeconds, std::max(length - frame, 0.0));
    studio::Clip clip = orig;
    if (d >= 0) {
        clip.in = studio::replay_at(orig, d);
        if (d > reached) {
            clip.out = clip.in;
            clip.tail = length - d;
        }
    } else {
        if (orig.in + studio::speed_integral(orig.speed, d) < 0) {
            double low = d, high = 0; // the earliest start the recording has
            for (int i = 0; i < 40; ++i) {
                const double mid = 0.5 * (low + high);
                (orig.in + studio::speed_integral(orig.speed, mid) < 0 ? low : high) = mid;
            }
            d = high;
        }
        clip.in = std::max(orig.in + studio::speed_integral(orig.speed, d), 0.0);
    }
    shift_clip(clip, d);
    return clip;
}

// The clip is to be `length` seconds long; `limit`: the recording's length.
studio::Clip trimmed_right(const studio::Clip& orig, double length, double limit, double frame) {
    const double old = studio::clip_duration(orig);
    const double reached = old - std::max(orig.tail, 0.0);
    length = std::clamp(length, frame, studio::kMaxClipSeconds);
    studio::Clip clip = orig;
    if (length > old && orig.tail > 0) {
        clip.tail = length - reached;
    } else if (length >= reached && length <= old) {
        clip.tail = std::max(length - reached, 0.0);
    } else {
        const double most = std::max(limit, orig.out);
        const double wanted = orig.in + studio::speed_integral(orig.speed, length);
        clip.out = length > old ? std::min(wanted, most) : studio::replay_at(orig, length);
        clip.tail = 0;
        const auto there = studio::time_of_integral(clip.speed, clip.out - clip.in);
        if (wanted <= most && there && *there < length - 1e-6) clip.tail = length - *there;
    }
    return clip;
}

} // namespace

struct StudioTimeline::Data {
    // View.
    float per_second = 40; // layout units
    double scroll = 0;     // film seconds at the left edge
    float rows_scroll = 0;
    bool fit = true;
    bool fold_camera = true, fold_values = true; // the combined keyframes only
    float left = 0, right = 0; // of the time part, layout units

    // Input gathered by keys().
    float pinch = 1;
    float sideways = 0; // wheel
    bool command = false, apart = false;
    std::string note; // to tell the player at the next draw

    // The curve editor in place of the rows.
    bool curves = false;
    studio::TrackRef curve; // the one shown
    StudioCurves editor;

    // Layout of the film, made anew when it changes.
    std::uint64_t revision = 0;
    std::uint32_t next_id = 0;
    std::size_t clip_count = static_cast<std::size_t>(-1);
    std::vector<double> starts, lengths;
    double total = 0;
    std::vector<Row> rows;
    std::vector<float> tops; // of the rows, and the bottom of the last

    // The drag under way.
    Drag drag = Drag::None;
    bool moved = false;
    float press_x = 0;
    double press_time = 0; // film seconds under the press
    double origin = 0;     // film seconds of what is dragged
    double key_time = 0;   // of the dragged key or cut, as picked
    studio::TrackRef ref;
    studio::Clip clip_before;
    studio::Title title_before;
    studio::Sound sound_before;
    std::vector<studio::Key> keys_before;
    std::vector<studio::CameraCut> cuts_before;
    std::vector<double> others; // middles of the other clips, for reordering
    double limit = 0;           // the recording's length
    std::vector<double> snaps;  // sorted film times
    std::optional<double> snap_line;
    std::map<std::string, double> replay_lengths;

    float x_of(double t) const {
        return left + static_cast<float>((t - scroll) * static_cast<double>(per_second));
    }
    double t_of(float x) const {
        return scroll + static_cast<double>(x - left) / static_cast<double>(per_second);
    }

    static double frame_of(const StudioState& state) {
        return 1.0 / static_cast<double>(std::max(state.project.fps, 1u));
    }

    void layout(const StudioState& state) {
        const studio::Project& p = state.project;
        if (revision == state.history.revision() && next_id == p.next_id && clip_count == p.clips.size()) {
            return;
        }
        revision = state.history.revision();
        next_id = p.next_id;
        clip_count = p.clips.size();
        starts.clear();
        lengths.clear();
        double at = 0;
        total = 0;
        for (std::size_t i = 0; i < p.clips.size(); ++i) {
            const double length = studio::clip_duration(p.clips[i]);
            starts.push_back(at);
            lengths.push_back(length);
            total = at + length;
            at += length - studio::crossfade_overlap(p, i);
        }
    }

    // The clip on screen at a film time (the outgoing one during a crossfade); count: no clips.
    std::size_t clip_at(double t) const {
        std::size_t i = 0;
        while (i + 1 < starts.size() && t >= starts[i] + lengths[i]) ++i;
        return starts.empty() ? 0 : i;
    }

    // The picked clip, else the one under the playhead; the one that plays while playing.
    std::size_t shown_clip(const StudioState& state) const {
        if (state.playing) return clip_at(state.time);
        const std::size_t picked = clip_index(state.project, state.pick.clip);
        return picked < state.project.clips.size() ? picked : clip_at(state.time);
    }

    // Where an edit at the playhead goes: the picked clip if the playhead is in it.
    std::size_t edit_clip(const StudioState& state) const {
        const std::size_t picked = clip_index(state.project, state.pick.clip);
        if (picked < starts.size() && state.time >= starts[picked] &&
            state.time <= starts[picked] + lengths[picked]) {
            return picked;
        }
        return clip_at(state.time);
    }

    static std::uint32_t picked_camera(const StudioState& state, const studio::Clip& clip) {
        const Kind kind = state.pick.kind;
        if ((kind == Kind::Camera || kind == Kind::Key || kind == Kind::Cut) && state.pick.clip == clip.id &&
            camera_of(clip, state.pick.camera)) {
            return state.pick.camera;
        }
        return 0;
    }

    void add_row(Row row) {
        rows.push_back(row);
        tops.push_back(tops.back() + height_of(row.kind));
    }

    // The row at `y` from the first one's top; count: below them.
    std::size_t row_at(float y) const {
        std::size_t n = 0;
        while (n < rows.size() && y >= tops[n + 1]) ++n;
        return n;
    }

    void build_rows(const StudioState& state) {
        const studio::Project& p = state.project;
        rows.clear();
        tops.assign(1, 0.0f);
        add_row({RowKind::Titles, 0, nullptr});
        add_row({RowKind::Clips, 0, nullptr});
        const std::size_t i = shown_clip(state);
        if (i < p.clips.size()) {
            const studio::Clip& clip = p.clips[i];
            std::uint32_t open = picked_camera(state, clip);
            if (open == 0) open = live_camera(clip, state.time - starts[i]);
            for (const studio::CameraRig& camera : clip.cameras) {
                add_row({RowKind::Camera, camera.id, nullptr});
                if (camera.id != open || fold_camera) continue;
                for (const studio::Track& track : camera.tracks) {
                    if (!constant(state, {clip.id, camera.id, 0, {}}, track)) {
                        add_row({RowKind::CameraTrack, camera.id, &track});
                    }
                }
            }
            std::vector<const studio::Track*> values;
            const auto offer = [&](const studio::Track& track) {
                if (!constant(state, {clip.id, 0, 0, {}}, track)) values.push_back(&track);
            };
            offer(clip.speed);
            for (const studio::Track& track : clip.tracks) offer(track);
            if (!values.empty()) {
                add_row({RowKind::Values, 0, nullptr});
                if (!fold_values) {
                    for (const studio::Track* track : values) add_row({RowKind::ClipTrack, 0, track});
                }
            }
        }
        if (i < p.clips.size() && !p.clips[i].bolts.empty()) add_row({RowKind::Bolts, 0, nullptr});
        for (const studio::Sound& s : p.sounds) add_row({RowKind::Sound, s.id, &s.volume});
    }

    // The times at which a camera (0: the clip itself) has keys, in order.
    static std::vector<double> moments(const StudioState& state, const studio::Clip& clip, std::uint32_t camera) {
        std::vector<double> out;
        const auto add = [&](const studio::Track& track) {
            if (constant(state, {clip.id, camera, 0, {}}, track)) return;
            for (const studio::Key& k : track.keys) out.push_back(k.time);
        };
        if (camera == 0) {
            add(clip.speed);
            for (const studio::Track& t : clip.tracks) add(t);
        } else if (const studio::CameraRig* c = camera_of(clip, camera)) {
            for (const studio::Track& t : c->tracks) add(t);
        }
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end(),
                              [](double a, double b) { return b - a <= studio::kSameTime; }),
                  out.end());
        return out;
    }

    // `with` on each animated track of a camera, or of the clip.
    static void each_track(const StudioState& state, studio::Clip& clip, std::uint32_t camera,
                           const std::function<void(studio::Track&)>& with) {
        const studio::TrackRef owner{clip.id, camera, 0, {}};
        std::vector<studio::Track*> found;
        if (camera == 0) {
            if (!constant(state, owner, clip.speed)) found.push_back(&clip.speed);
            for (studio::Track& t : clip.tracks) {
                if (!constant(state, owner, t)) found.push_back(&t);
            }
        } else if (studio::CameraRig* c = studio::find_camera(clip, camera)) {
            for (studio::Track& t : c->tracks) {
                if (!constant(state, owner, t)) found.push_back(&t);
            }
        }
        for (studio::Track* t : found) with(*t); // which are animated may change on the way
    }

    double sound_length(const studio::Sound& s) const {
        return s.length > 0 ? s.length : std::max(total - s.start, 2.0); // the file's end is not known
    }

    double replay_length(const std::string& file, double fallback) {
        auto found = replay_lengths.find(file);
        if (found == replay_lengths.end()) {
            const auto read = read_studio_file(file);
            found = replay_lengths.emplace(file, read ? read->info.length : 0).first;
        }
        return found->second > 0 ? found->second : fallback;
    }

    // --- Snapping --------------------------------------------------------------------------------

    // `skip`: a clip whose own keys and edges move with the drag; `without`: the dragged time.
    void collect_snaps(const StudioState& state, std::uint32_t skip, std::optional<double> without) {
        const studio::Project& p = state.project;
        snaps.clear();
        const auto add = [this, &without](double t) {
            if (!without || std::abs(t - *without) > studio::kSameTime) snaps.push_back(t);
        };
        add(0);
        add(total);
        if (drag != Drag::Scrub) add(state.time);
        for (std::size_t i = 0; i < p.clips.size(); ++i) {
            const studio::Clip& clip = p.clips[i];
            if (clip.id == skip) continue;
            const double start = starts[i];
            add(start);
            add(start + lengths[i]);
            const auto keys = [&add, start](const studio::Track& track) {
                for (const studio::Key& k : track.keys) add(start + k.time);
            };
            keys(clip.speed);
            for (const studio::Track& t : clip.tracks) keys(t);
            for (const studio::CameraRig& c : clip.cameras) {
                for (const studio::Track& t : c.tracks) keys(t);
            }
            for (const studio::CameraCut& c : clip.cuts) add(start + c.time);
        }
        for (const studio::Title& t : p.titles) {
            add(t.start);
            add(t.end);
        }
        for (const studio::Sound& s : p.sounds) {
            add(s.start);
            if (s.length > 0) add(s.start + s.length);
        }
        std::sort(snaps.begin(), snaps.end());
    }

    double snapped(const StudioState& state, double t) {
        if (!state.snap) return t;
        const double within = static_cast<double>(kGrab) / static_cast<double>(per_second);
        const auto after = std::lower_bound(snaps.begin(), snaps.end(), t);
        std::optional<double> best;
        if (after != snaps.end() && *after - t <= within) best = *after;
        if (after != snaps.begin() && t - *(after - 1) <= within && (!best || t - *(after - 1) < *best - t)) {
            best = *(after - 1);
        }
        if (best) {
            snap_line = *best;
            return *best;
        }
        const double frame = frame_of(state);
        return std::round(t / frame) * frame;
    }

    // --- Actions ---------------------------------------------------------------------------------

    void play(StudioState& state) const {
        if (!state.playing && state.time >= total - frame_of(state)) state.time = 0;
        state.playing = !state.playing;
    }

    void seek(StudioState& state, double t) const {
        state.time = std::clamp(t, 0.0, total);
        state.playing = false;
        // The panels go along to the clip that is now on screen.
        const std::size_t picked = clip_index(state.project, state.pick.clip);
        if (state.pick.clip != 0 && picked != clip_at(state.time) && edit_clip(state) != picked) state.pick = {};
    }

    void step_frames(StudioState& state, int by) const {
        const double frame = frame_of(state);
        seek(state, (std::round(state.time / frame) + by) * frame);
    }

    // To the previous or next key or cut of what the rows show.
    void jump(StudioState& state, bool forward) const {
        const std::size_t i = shown_clip(state);
        if (i >= state.project.clips.size()) return;
        const studio::Clip& clip = state.project.clips[i];
        const double start = starts[i];
        std::optional<double> best;
        const auto offer = [&](double t) {
            const double film = start + t;
            if (forward ? film > state.time + 1e-3 && (!best || film < *best)
                        : film < state.time - 1e-3 && (!best || film > *best)) {
                best = film;
            }
        };
        std::uint32_t camera = picked_camera(state, clip);
        if (camera == 0) camera = live_camera(clip, state.time - start);
        for (const double t : moments(state, clip, camera)) offer(t);
        for (const double t : moments(state, clip, 0)) offer(t);
        offer(0);
        offer(lengths[i]);
        for (const studio::CameraCut& c : clip.cuts) offer(c.time);
        if (best) {
            seek(state, *best);
        } else {
            seek(state, forward ? total : 0);
        }
    }

    void split(StudioState& state) { split_clip(state, edit_clip(state), state.time); }

    void split_clip(StudioState& state, std::size_t i, double at) {
        if (i >= state.project.clips.size()) return;
        const std::uint32_t id = state.project.clips[i].id;
        const double inside = at - starts[i];
        if (inside < frame_of(state) * 0.5 || inside > lengths[i] - frame_of(state) * 0.5) return;
        std::uint32_t second = 0;
        state.edit("Cut clip", "", [&](studio::Project& p) { second = studio::split_clip(p, id, inside); });
        if (second != 0) state.pick = {Kind::Clip, second, 0, 0, {}, 0};
    }

    // The razor on a row at film time `at`: cuts what is under it in two.
    void slice(StudioState& state, const Row& row, double at) {
        const studio::Project& p = state.project;
        if (row.kind == RowKind::Clips) {
            for (std::size_t i = p.clips.size(); i-- > 0;) {
                if (at > starts[i] && at < starts[i] + lengths[i]) {
                    split_clip(state, i, at);
                    return;
                }
            }
        } else if (row.kind == RowKind::Titles) {
            for (const studio::Title& title : p.titles) {
                if (at <= title.start || at >= title.end) continue;
                studio::Title second = title;
                second.start = at;
                second.fade_in = 0;
                state.edit("Cut title", "", [&, id = title.id](studio::Project& q) {
                    for (studio::Title& t : q.titles) {
                        if (t.id != id) continue;
                        t.end = at;
                        t.fade_out = 0;
                    }
                    studio::add_title(q, second);
                });
                return;
            }
        } else if (row.kind == RowKind::Sound) {
            const studio::Sound* sound = sound_of(p, row.id);
            if (!sound || at <= sound->start || at >= sound->start + sound_length(*sound)) return;
            const double from = at - sound->start;
            studio::Sound second = *sound;
            second.start = at;
            second.offset += from;
            if (second.length > 0) second.length -= from;
            for (studio::Key& k : second.volume.keys) k.time -= from;
            state.edit("Cut sound", "", [&, id = sound->id](studio::Project& q) {
                for (studio::Sound& s : q.sounds) {
                    if (s.id == id) s.length = from;
                }
                studio::add_sound(q, second);
            });
        }
    }

    // Takes the clip's part before (or after) the playhead away; the rest closes up.
    void trim_to_playhead(StudioState& state, bool before) {
        if (state.project.clips.empty()) return;
        const std::size_t i = edit_clip(state);
        const double at = state.time - starts[i];
        const double frame = frame_of(state);
        if (at < frame || at > lengths[i] - frame) return;
        const studio::Clip& clip = state.project.clips[i];
        const studio::Clip changed =
            before ? trimmed_left(clip, at, frame) : trimmed_right(clip, at, clip.out, frame);
        state.edit("Trim", "", [&](studio::Project& p) {
            if (studio::Clip* c = studio::find_clip(p, changed.id)) *c = changed;
        });
        if (before) state.time = starts[i];
    }

    void remove(StudioState& state) {
        const StudioPick pick = state.pick;
        if (pick.kind == Kind::None) return;
        bool kept = false;
        state.edit("Delete", "", [&](studio::Project& p) {
            switch (pick.kind) {
            case Kind::Clip: studio::remove_clip(p, pick.clip); break;
            case Kind::Camera: {
                const studio::Clip* clip = studio::find_clip(p, pick.clip);
                if (clip && clip->cameras.size() > 1) {
                    studio::remove_camera(p, pick.clip, pick.camera);
                } else {
                    kept = true;
                }
                break;
            }
            case Kind::Key:
                if (pick.track.empty()) {
                    if (studio::Clip* clip = studio::find_clip(p, pick.clip)) {
                        each_track(state, *clip, pick.camera,
                                   [&](studio::Track& t) {
                                       if (t.keys.size() > 1) studio::erase_key(t, pick.time);
                                   });
                    }
                } else {
                    const studio::TrackRef where{pick.clip, pick.camera, pick.item, pick.track};
                    studio::remove_key(p, where, pick.time);
                }
                break;
            case Kind::Cut: studio::remove_cut(p, pick.clip, pick.time); break;
            case Kind::Bolt:
                if (studio::Clip* clip = studio::find_clip(p, pick.clip)) {
                    std::erase_if(clip->bolts, [&](const studio::Bolt& b) { return b.seed == pick.item; });
                }
                break;
            case Kind::Light:
                if (studio::Clip* clip = studio::find_clip(p, pick.clip)) {
                    std::erase_if(clip->lights,
                                  [&](const studio::LightData& l) { return l.id == pick.item; });
                    const std::string prefix = "light." + std::to_string(pick.item) + ".";
                    std::erase_if(clip->tracks,
                                  [&](const studio::Track& t) { return t.id.starts_with(prefix); });
                }
                break;
            case Kind::Title:
                std::erase_if(p.titles, [&](const studio::Title& t) { return t.id == pick.item; });
                break;
            case Kind::Sound:
                std::erase_if(p.sounds, [&](const studio::Sound& s) { return s.id == pick.item; });
                break;
            case Kind::None: break;
            }
        });
        if (!kept) state.pick = {};
    }

    // --- Pointer ---------------------------------------------------------------------------------

    void begin_drag(Drag what, float x, double at) {
        drag = what;
        moved = false;
        press_x = x;
        press_time = t_of(x);
        origin = at;
        snap_line.reset();
    }

    void press_clips(StudioState& state, float x) {
        const studio::Project& p = state.project;
        for (std::size_t n = p.clips.size(); n-- > 0;) { // the later one is drawn on top
            const float x0 = x_of(starts[n]), x1 = x_of(starts[n] + lengths[n]);
            if (x < x0 || x > x1) continue;
            const studio::Clip& clip = p.clips[n];
            state.pick = {Kind::Clip, clip.id, 0, 0, {}, 0};
            const float grab = std::min(kGrab, (x1 - x0) / 3);
            clip_before = clip;
            if (x > x1 - grab) {
                begin_drag(Drag::ClipRight, x, starts[n] + lengths[n]);
                limit = replay_length(clip.replay, clip.out);
                collect_snaps(state, 0, origin);
            } else if (x < x0 + grab) {
                begin_drag(Drag::ClipLeft, x, starts[n]);
                collect_snaps(state, clip.id, std::nullopt);
            } else {
                begin_drag(Drag::ClipMove, x, starts[n]);
                others.clear();
                double at = 0;
                for (std::size_t i = 0; i < p.clips.size(); ++i) {
                    if (i == n) continue;
                    others.push_back(at + lengths[i] / 2);
                    at += lengths[i];
                }
            }
            return;
        }
        state.pick = {};
    }

    void start_key_drag(StudioState& state, const studio::TrackRef& where, const studio::Track& track,
                        const studio::Key& k, double start, float x) {
        state.pick = {Kind::Key, where.clip, where.camera, where.sound, where.id, k.time};
        begin_drag(Drag::Key, x, start + k.time);
        ref = where;
        key_time = k.time;
        keys_before = track.keys;
        collect_snaps(state, 0, origin);
    }

    // True: a key was near enough to be taken.
    bool press_keys(StudioState& state, const studio::TrackRef& where, const studio::Track& track,
                    double start, float x) {
        const studio::Key* best = nullptr;
        float reach = kGrab;
        for (const studio::Key& k : track.keys) {
            const float d = std::abs(x_of(start + k.time) - x);
            if (d <= reach) {
                reach = d;
                best = &k;
            }
        }
        if (best) start_key_drag(state, where, track, *best, start, x);
        return best != nullptr;
    }

    // The moment of the camera (0: the clip) nearest to x, clip seconds.
    std::optional<double> moment_at(const StudioState& state, const studio::Clip& clip, std::uint32_t camera,
                                    double start, float x) const {
        std::optional<double> best;
        float reach = kGrab;
        for (const double t : moments(state, clip, camera)) {
            const float d = std::abs(x_of(start + t) - x);
            if (d <= reach) {
                reach = d;
                best = t;
            }
        }
        return best;
    }

    void start_moment_drag(StudioState& state, const studio::Clip& clip, std::uint32_t camera, double start,
                           double time, float x) {
        seek(state, start + time); // what is picked is what the monitor shows
        state.pick = {Kind::Key, clip.id, camera, 0, {}, time};
        begin_drag(Drag::Moment, x, start + time);
        ref = {clip.id, camera, 0, {}};
        key_time = time;
        clip_before = clip;
        collect_snaps(state, 0, origin);
    }

    void press(StudioState& state, const Row& row, float x) {
        const studio::Project& p = state.project;
        const std::size_t i = shown_clip(state);
        const studio::Clip* clip = i < p.clips.size() ? &p.clips[i] : nullptr;
        switch (row.kind) {
        case RowKind::Clips: press_clips(state, x); break;
        case RowKind::Camera: {
            if (!clip) break;
            if (const auto moment = moment_at(state, *clip, row.id, starts[i], x)) {
                start_moment_drag(state, *clip, row.id, starts[i], *moment, x);
                break;
            }
            const studio::CameraCut* best = nullptr;
            float reach = kGrab;
            for (const studio::CameraCut& c : clip->cuts) {
                const float d = std::abs(x_of(starts[i] + c.time) - x);
                if (c.camera == row.id && d <= reach) {
                    reach = d;
                    best = &c;
                }
            }
            if (!best) {
                state.pick = {Kind::Camera, clip->id, row.id, 0, {}, 0};
                break;
            }
            state.pick = {Kind::Cut, clip->id, row.id, 0, {}, best->time};
            begin_drag(Drag::Cut, x, starts[i] + best->time);
            ref = {clip->id, row.id, 0, {}};
            key_time = best->time;
            cuts_before = clip->cuts;
            collect_snaps(state, 0, origin);
            break;
        }
        case RowKind::CameraTrack:
        case RowKind::ClipTrack:
            if (!clip || !row.track) break;
            if (!press_keys(state, {clip->id, row.id, 0, row.track->id}, *row.track, starts[i], x)) {
                state.pick = row.id != 0 ? StudioPick{Kind::Camera, clip->id, row.id, 0, {}, 0}
                                         : StudioPick{Kind::Clip, clip->id, 0, 0, {}, 0};
            }
            break;
        case RowKind::Values:
            if (!clip) break;
            if (const auto moment = moment_at(state, *clip, 0, starts[i], x)) {
                start_moment_drag(state, *clip, 0, starts[i], *moment, x);
            }
            break;
        case RowKind::Bolts: {
            if (!clip) break;
            const studio::Bolt* best = nullptr;
            float reach = kGrab;
            for (const studio::Bolt& b : clip->bolts) {
                const float d = std::abs(x_of(starts[i] + b.time) - x);
                if (d <= reach) {
                    reach = d;
                    best = &b;
                }
            }
            if (!best) break;
            state.pick = {Kind::Bolt, clip->id, 0, best->seed, {}, best->time};
            begin_drag(Drag::Bolt, x, starts[i] + best->time);
            ref = {clip->id, 0, 0, {}};
            key_time = best->time;
            collect_snaps(state, 0, origin);
            break;
        }
        case RowKind::Titles:
            for (std::size_t n = p.titles.size(); n-- > 0;) {
                const studio::Title& title = p.titles[n];
                const float x0 = x_of(title.start), x1 = x_of(title.end);
                if (x < x0 || x > x1) continue;
                state.pick = {Kind::Title, 0, 0, title.id, {}, 0};
                const float grab = std::min(kGrab, (x1 - x0) / 3);
                const Drag what = x > x1 - grab  ? Drag::TitleRight
                                  : x < x0 + grab ? Drag::TitleLeft
                                                  : Drag::TitleMove;
                begin_drag(what, x, what == Drag::TitleRight ? title.end : title.start);
                title_before = title;
                collect_snaps(state, 0, origin);
                return;
            }
            state.pick = {};
            break;
        case RowKind::Sound: {
            const studio::Sound* sound = sound_of(p, row.id);
            if (!sound) break;
            if (press_keys(state, {0, 0, sound->id, "volume"}, sound->volume, sound->start, x)) break;
            const float x0 = x_of(sound->start), x1 = x_of(sound->start + sound_length(*sound));
            if (x < x0 || x > x1) {
                state.pick = {};
                break;
            }
            state.pick = {Kind::Sound, 0, 0, sound->id, {}, 0};
            const float grab = std::min(kGrab, (x1 - x0) / 3);
            const Drag what = x > x1 - grab  ? Drag::SoundRight
                              : x < x0 + grab ? Drag::SoundLeft
                                              : Drag::SoundMove;
            begin_drag(what, x,
                       what == Drag::SoundRight ? sound->start + sound_length(*sound) : sound->start);
            sound_before = *sound;
            collect_snaps(state, 0, origin);
            break;
        }
        }
    }

    void drag_to(StudioState& state, float x) {
        if (drag == Drag::None) return;
        if (drag == Drag::Scrub) {
            snap_line.reset();
            seek(state, snapped(state, t_of(x)));
            return;
        }
        if (!moved && std::abs(x - press_x) < kSlop) return;
        moved = true;
        snap_line.reset();
        const double frame = frame_of(state);
        const double delta = t_of(x) - press_time;
        // A whole block snaps by its start, else by its end.
        const auto moved_start = [&](double length) {
            const double start = snapped(state, origin + delta);
            if (snap_line) return std::max(start, 0.0);
            const double end = snapped(state, origin + delta + length);
            return std::max(snap_line ? end - length : start, 0.0);
        };
        switch (drag) {
        case Drag::None:
        case Drag::Scrub: break;
        case Drag::ClipMove: {
            const double t = t_of(x);
            const auto at = static_cast<std::size_t>(
                std::lower_bound(others.begin(), others.end(), t) - others.begin());
            state.edit("Move clip", "timeline",
                       [&](studio::Project& p) { studio::move_clip(p, clip_before.id, at); });
            break;
        }
        case Drag::ClipLeft:
        case Drag::ClipRight: {
            const double d = snapped(state, origin + delta) - origin;
            const studio::Clip changed =
                drag == Drag::ClipLeft
                    ? trimmed_left(clip_before, d, frame)
                    : trimmed_right(clip_before, studio::clip_duration(clip_before) + d, limit, frame);
            state.edit("Trim", "timeline", [&](studio::Project& p) {
                if (studio::Clip* clip = studio::find_clip(p, changed.id)) *clip = changed;
            });
            break;
        }
        case Drag::Moment: {
            const double start = origin - key_time;
            const double to =
                std::clamp(snapped(state, origin + delta) - start, 0.0, studio::kMaxClipSeconds);
            // The keys as they were at the press, moved from there.
            state.edit("Move keyframe", "timeline", [&](studio::Project& p) {
                studio::Clip* clip = studio::find_clip(p, clip_before.id);
                if (!clip) return;
                *clip = clip_before;
                each_track(state, *clip, ref.camera, [&](studio::Track& moving) {
                    for (const studio::Key& k : moving.keys) {
                        if (std::abs(k.time - key_time) > studio::kSameTime) continue;
                        studio::Key copy = k;
                        copy.time = to;
                        studio::erase_key(moving, key_time);
                        studio::insert_key(moving, copy);
                        break;
                    }
                });
            });
            state.pick.time = to;
            break;
        }
        case Drag::Key:
        case Drag::Cut: {
            const double start = origin - key_time;
            const double to =
                std::clamp(snapped(state, origin + delta) - start, 0.0, studio::kMaxClipSeconds);
            if (drag == Drag::Key) {
                state.edit("Move key", "timeline", [&](studio::Project& p) {
                    if (studio::Track* track = studio::ensure_track(p, ref)) {
                        track->keys = keys_before;
                        studio::move_key(p, ref, key_time, to);
                    }
                });
            } else {
                state.edit("Move cut", "timeline", [&](studio::Project& p) {
                    if (studio::Clip* clip = studio::find_clip(p, ref.clip)) {
                        clip->cuts = cuts_before;
                        studio::remove_cut(p, ref.clip, key_time);
                        studio::set_cut(p, ref.clip, to, ref.camera);
                    }
                });
            }
            state.pick.time = to;
            break;
        }
        case Drag::Bolt: {
            const double start = origin - key_time;
            const double to = std::clamp(snapped(state, origin + delta) - start, 0.0, studio::kMaxClipSeconds);
            const std::uint32_t seed = state.pick.item;
            state.edit("Move lightning", "timeline", [&](studio::Project& p) {
                studio::Clip* clip = studio::find_clip(p, ref.clip);
                if (!clip) return;
                for (studio::Bolt& b : clip->bolts) {
                    if (b.seed == seed) b.time = to;
                }
                std::stable_sort(clip->bolts.begin(), clip->bolts.end(),
                                 [](const studio::Bolt& a, const studio::Bolt& b) { return a.time < b.time; });
            });
            state.pick.time = to;
            break;
        }
        case Drag::TitleMove:
        case Drag::TitleLeft:
        case Drag::TitleRight: {
            studio::Title changed = title_before;
            const double length = title_before.end - title_before.start;
            if (drag == Drag::TitleMove) {
                changed.start = moved_start(length);
                changed.end = changed.start + length;
            } else if (drag == Drag::TitleLeft) {
                changed.start = std::clamp(snapped(state, origin + delta), 0.0,
                                           std::max(changed.end - frame, 0.0));
            } else {
                changed.end = std::max(snapped(state, origin + delta), changed.start + frame);
            }
            state.edit("Title", "timeline", [&](studio::Project& p) {
                for (studio::Title& t : p.titles) {
                    if (t.id == changed.id) t = changed;
                }
            });
            break;
        }
        case Drag::SoundMove:
        case Drag::SoundLeft:
        case Drag::SoundRight: {
            studio::Sound changed = sound_before;
            const double length = sound_length(sound_before);
            if (drag == Drag::SoundMove) {
                changed.start = moved_start(length);
            } else if (drag == Drag::SoundLeft) {
                double d = snapped(state, origin + delta) - origin;
                d = std::max(d, -std::min(sound_before.offset, sound_before.start));
                d = std::min(d, std::max(length - frame, 0.0));
                changed.start += d;
                changed.offset += d;
                if (changed.length > 0) changed.length -= d;
                for (studio::Key& k : changed.volume.keys) k.time -= d;
            } else {
                changed.length = std::max(snapped(state, origin + delta) - changed.start, frame);
            }
            state.edit("Sound", "timeline", [&](studio::Project& p) {
                for (studio::Sound& s : p.sounds) {
                    if (s.id == changed.id) s = changed;
                }
            });
            break;
        }
        }
    }

    void end_drag(StudioState& state) {
        if (drag != Drag::None && drag != Drag::Scrub) state.history.seal();
        drag = Drag::None;
        snap_line.reset();
    }

    // --- Drawing ---------------------------------------------------------------------------------

    void block(km::Kit& kit, const UiRect& r, std::string_view label, std::uint32_t color,
               bool picked) const {
        const UiRect shown{std::max(r.x0, left - 4), r.y0, std::min(r.x1, right + 4), r.y1};
        if (shown.empty()) return;
        kit.fill(shown, color, 4);
        if (picked) kit.frame(shown, km::color::kSignal, 2);
        if (shown.width() > 24) {
            kit.text({shown.x0 + 8, r.y0, shown.x1 - 4, r.y1}, label, {.size = 15});
        }
    }

    void diamond(km::Kit& kit, float x, float y, std::uint32_t color) const {
        if (x < left - 1 || x > right + 1) return;
        const UiRect r{x - kDiamond, y - kDiamond, x + kDiamond, y + kDiamond};
        auto& list = kit.list();
        const std::size_t first = list.vertices.size();
        kit.fill(r, color, 0);
        if (list.vertices.size() != first + 4) return;
        const UiRect p = kit.pixels(r);
        const float cx = (p.x0 + p.x1) / 2, cy = (p.y0 + p.y1) / 2;
        auto* v = &list.vertices[first];
        // Cut at the rows' edge: left as it is.
        if (v[0].x != p.x0 || v[0].y != p.y0 || v[2].x != p.x1 || v[2].y != p.y1) return;
        v[0].x = cx;
        v[1].y = cy;
        v[2].x = cx;
        v[3].y = cy;
    }

    // Only those in view, and none closer than three units to the last.
    void draw_keys(km::Kit& kit, const studio::Track& track, double start, double length, float y,
                   const StudioState& state, const StudioPick& of) const {
        const double from = t_of(left) - start;
        auto at = std::lower_bound(track.keys.begin(), track.keys.end(), from,
                                   [](const studio::Key& k, double t) { return k.time < t; });
        const bool mine = state.pick.kind == Kind::Key && state.pick.clip == of.clip &&
                          state.pick.camera == of.camera && state.pick.item == of.item &&
                          state.pick.track == track.id;
        float last = left - 100;
        for (; at != track.keys.end(); ++at) {
            const float x = x_of(start + at->time);
            if (x > right) break;
            const bool picked = mine && std::abs(at->time - state.pick.time) <= studio::kSameTime;
            if (!picked && x - last < 3) continue;
            last = x;
            const bool outside = at->time < -studio::kSameTime || at->time > length + studio::kSameTime;
            diamond(kit, x, y,
                    picked    ? km::color::kSignal
                    : outside ? km::color::kDim
                              : km::color::kInk);
        }
    }

    void draw_time(km::Kit& kit, const StudioState& state, const UiRect& r, double t, bool frames) const {
        const double fps = static_cast<double>(std::max(state.project.fps, 1u));
        const auto all = static_cast<long long>(std::llround(std::max(t, 0.0) * fps));
        const auto per = static_cast<long long>(std::max(state.project.fps, 1u));
        const long long seconds = all / per;
        char out[48]{};
        if (frames) {
            std::snprintf(out, sizeof out, "%lld:%02lld:%02lld", seconds / 60, seconds % 60, all % per);
        } else {
            std::snprintf(out, sizeof out, "%lld:%02lld", seconds / 60, seconds % 60);
        }
        kit.text(r, out, {.size = 14, .color = km::color::kInk2});
    }

    void draw_ruler(km::Kit& kit, const StudioState& state, const UiRect& r) const {
        kit.fill(r, km::color::kWell, 0);
        const double frame = frame_of(state);
        const double per = static_cast<double>(per_second);
        const double steps[] = {frame, 2 * frame, 5 * frame, 10 * frame, 1,   2,   5,    10,
                                15,    30,        60,        120,        300, 600, 1800, 3600};
        double major = 3600;
        for (const double s : steps) {
            if (s * per >= 90) {
                major = s;
                break;
            }
        }
        const double minor = frame * per >= 6 ? frame : major / 5;
        const double end = t_of(right);
        kit.push_clip(r);
        for (auto n = static_cast<long long>(std::floor(scroll / minor));
             static_cast<double>(n) * minor <= end; ++n) {
            const float x = x_of(static_cast<double>(n) * minor);
            if (x >= left) kit.fill({x, r.y1 - 6, x + 1, r.y1}, km::color::kLine, 0);
        }
        for (auto n = static_cast<long long>(std::floor(scroll / major));
             static_cast<double>(n) * major <= end; ++n) {
            const double t = static_cast<double>(n) * major;
            const float x = x_of(t);
            if (t < 0 || x < left - 80) continue;
            kit.fill({x, r.y0 + 6, x + 1, r.y1}, km::color::kDim, 0);
            draw_time(kit, state, {x + 4, r.y0, x + 90, r.y1 - 4}, t, major < 1);
        }
        kit.pop_clip();
    }

    void draw_moments(km::Kit& kit, const StudioState& state, const studio::Clip& clip, std::uint32_t camera,
                      double start, double length, float y) const {
        const bool mine = state.pick.kind == Kind::Key && state.pick.track.empty() &&
                          state.pick.clip == clip.id && state.pick.camera == camera;
        for (const double t : moments(state, clip, camera)) {
            const bool picked = mine && std::abs(t - state.pick.time) <= studio::kSameTime;
            const bool outside = t < -studio::kSameTime || t > length + studio::kSameTime;
            diamond(kit, x_of(start + t), y,
                    picked    ? km::color::kSignal
                    : outside ? km::color::kDim
                              : km::color::kInk);
        }
    }

    void draw_playhead(km::Kit& kit, const StudioState& state, const UiRect& ruler, const UiRect& body) const {
        if (snap_line) {
            const float sx = x_of(*snap_line);
            if (sx >= left && sx <= right) kit.fill({sx, ruler.y0, sx + 1, body.y1}, km::color::kInk, 0);
        }
        const float head = x_of(state.time);
        if (head >= left && head <= right) {
            kit.fill({head - 1, ruler.y0, head + 1, body.y1}, km::color::kSignal, 0);
            kit.fill({head - 6, ruler.y0, head + 6, ruler.y0 + 8}, km::color::kSignal, 2);
        }
    }

    void tell(km::Kit& kit, StudioState& state) {
        if (note.empty()) return;
        state.message = std::move(note);
        state.message_until = kit.time() + 3;
        note.clear();
    }

    // --- Curves ----------------------------------------------------------------------------------

    struct Animated {
        studio::TrackRef ref;
        double start = 0, length = 0; // film seconds
        std::string name;
    };
    std::vector<Animated> animated_tracks(const StudioState& state) const {
        std::vector<Animated> out;
        const studio::Project& p = state.project;
        const std::size_t i = shown_clip(state);
        if (i < p.clips.size()) {
            const studio::Clip& clip = p.clips[i];
            const auto offer = [&](std::uint32_t camera, const studio::Track& t) {
                if (t.keys.empty() || constant(state, {clip.id, camera, 0, {}}, t)) return;
                out.push_back({{clip.id, camera, 0, t.id}, starts[i], lengths[i], track_label(t.id)});
            };
            std::uint32_t camera = picked_camera(state, clip);
            if (camera == 0) camera = live_camera(clip, state.time - starts[i]);
            offer(0, clip.speed);
            if (const studio::CameraRig* c = camera_of(clip, camera)) {
                for (const studio::Track& t : c->tracks) offer(camera, t);
            }
            for (const studio::Track& t : clip.tracks) offer(0, t);
        }
        for (const studio::Sound& s : p.sounds) {
            if (!s.volume.keys.empty()) {
                out.push_back({{0, 0, s.id, "volume"}, s.start, sound_length(s), std::string(file_name(s.file))});
            }
        }
        return out;
    }

    void draw_curves(km::Kit& kit, StudioState& state, const UiRect& names, const UiRect& time, bool locked) {
        const auto same = [](const studio::TrackRef& a, const studio::TrackRef& b) {
            return a.clip == b.clip && a.camera == b.camera && a.sound == b.sound && a.id == b.id;
        };
        const std::vector<Animated> tracks = animated_tracks(state);
        if (state.pick.kind == Kind::Key && !state.pick.track.empty()) {
            curve = {state.pick.clip, state.pick.camera, state.pick.item, state.pick.track};
        }
        const Animated* shown = nullptr;
        for (const Animated& t : tracks) {
            if (same(t.ref, curve)) shown = &t;
        }
        if (!shown && !tracks.empty()) shown = &tracks.front();
        if (shown) curve = shown->ref;

        constexpr float kLine = 26;
        rows_scroll = std::clamp(rows_scroll, 0.0f,
                                 std::max(static_cast<float>(tracks.size()) * kLine - names.height(), 0.0f));
        kit.push_clip(names);
        float y = names.y0 - rows_scroll;
        for (std::size_t n = 0; n < tracks.size(); ++n) {
            const UiRect r{names.x0, y, names.x1 - 1, y + kLine};
            y += kLine;
            kit.push_id(n);
            const km::Kit::Hit h = kit.hit("curve", r, !locked, false);
            if (&tracks[n] == shown || h.over) {
                kit.fill(r, &tracks[n] == shown ? km::color::kRaise2 : km::color::kRaise, 0);
            }
            kit.text({r.x0 + 14, r.y0, r.x1 - 6, r.y1}, tracks[n].name,
                     {.size = 16,
                      .color = &tracks[n] == shown ? km::color::kSignal : km::color::kInk2,
                      .face = km::Face::Strong});
            if (h.clicked) {
                curve = tracks[n].ref;
                if (state.pick.kind == Kind::Key) state.pick = {};
            }
            kit.pop_id();
        }
        kit.pop_clip();
        kit.fill({left - 1, names.y0, left, names.y1}, km::color::kLine, 0);
        if (!shown) {
            kit.text(time, "No keyframes", {.size = 17, .color = km::color::kDim, .h = km::HAlign::Center});
            return;
        }
        editor.draw(kit, state, shown->ref,
                    {time, left, scroll, static_cast<double>(per_second), shown->start, shown->length, apart}, locked);
    }

    void draw_row(km::Kit& kit, const StudioState& state, const Row& row, float y0, const UiRect& names,
                  const UiRect& time) {
        const studio::Project& p = state.project;
        const float y1 = y0 + height_of(row.kind), middle = (y0 + y1) / 2;
        const std::size_t i = shown_clip(state);
        const studio::Clip* clip = i < p.clips.size() ? &p.clips[i] : nullptr;
        const auto name = [&](std::string_view label, float indent, bool picked) {
            kit.push_clip(names);
            kit.text({names.x0 + 8 + indent, y0, names.x1 - 6, y1}, label,
                     {.size = 16,
                      .color = picked ? km::color::kSignal : km::color::kInk2,
                      .face = km::Face::Strong});
            kit.pop_clip();
        };
        const auto arrow = [&](bool open) {
            kit.push_clip(names);
            // A small triangle made of bars: right when folded, down when open.
            const float x = names.x0 + 8;
            for (int n = 0; n < 4; ++n) {
                const auto f = static_cast<float>(n);
                if (open) {
                    kit.fill({x + f, middle - 3 + f * 2, x + 8 - f, middle - 1 + f * 2}, km::color::kInk2, 0);
                } else {
                    kit.fill({x + f * 2, middle - 4 + f, x + 2 + f * 2, middle + 4 - f}, km::color::kInk2, 0);
                }
            }
            kit.pop_clip();
        };
        const auto badge = [&](std::string_view text) { // the track's name: V1, A1
            kit.push_clip(names);
            const UiRect r{names.x0 + 6, middle - 10, names.x0 + 34, middle + 10};
            kit.fill(r, km::color::kRaise2, 3);
            kit.text(r, text, {.size = 14, .face = km::Face::Strong, .h = km::HAlign::Center});
            kit.pop_clip();
        };
        const bool track = row.kind == RowKind::Clips || row.kind == RowKind::Titles || row.kind == RowKind::Sound;
        if (track) kit.fill({time.x0, y0, time.x1, y1 - 1}, km::color::kFront, 0);
        kit.fill({names.x0, y1 - 1, time.x1, y1}, km::color::kWell, 0);
        switch (row.kind) {
        case RowKind::Clips: badge("V1"); name("Clips", 34, false); break;
        case RowKind::Camera: {
            if (!clip) return;
            const studio::CameraRig* camera = camera_of(*clip, row.id);
            if (!camera) return;
            std::uint32_t open = picked_camera(state, *clip);
            if (open == 0) open = live_camera(*clip, state.time - starts[i]);
            if (open == row.id) arrow(!fold_camera);
            name(camera->name.empty() ? std::string_view(kind_name(camera->kind))
                                      : std::string_view(camera->name),
                 14, picked_camera(state, *clip) == row.id);
            break;
        }
        case RowKind::Values:
            arrow(!fold_values);
            name("World", 14, false);
            break;
        case RowKind::CameraTrack:
        case RowKind::ClipTrack:
            if (row.track) name(track_label(row.track->id), 28, false);
            break;
        case RowKind::Bolts: name("Lightning", 28, false); break;
        case RowKind::Titles: badge("V2"); name("Titles", 34, false); break;
        case RowKind::Sound:
            if (const studio::Sound* s = sound_of(p, row.id)) {
                const auto n = static_cast<std::size_t>(s - p.sounds.data()) + 1;
                badge("A" + std::to_string(n));
                name(file_name(s->file), 34, state.pick.kind == Kind::Sound && state.pick.item == s->id);
            }
            break;
        }

        kit.push_clip({time.x0 - kDiamond, time.y0, time.x1, time.y1}); // a key at the very start shows whole
        switch (row.kind) {
        case RowKind::Clips:
            for (std::size_t n = 0; n < p.clips.size(); ++n) {
                const float x0 = x_of(starts[n]), x1 = x_of(starts[n] + lengths[n]);
                if (x1 < left || x0 > right) continue;
                const studio::Clip& c = p.clips[n];
                block(kit, {x0, y0 + 2, x1 - 1, y1 - 3}, c.name.empty() ? file_name(c.replay) : c.name,
                      km::rgb(0x3d5f7d), state.pick.kind == Kind::Clip && state.pick.clip == c.id);
            }
            for (std::size_t n = 0; n + 1 < p.clips.size(); ++n) {
                const studio::Transition& t = p.clips[n].transition;
                if (t.kind == studio::TransitionKind::Cut) continue;
                const float a = x_of(starts[n + 1]), b = x_of(starts[n] + lengths[n]);
                const float middle_x = (a + b) / 2;
                const bool cross = t.kind == studio::TransitionKind::Crossfade;
                kit.fill({cross ? a : middle_x - 7, y0 + 2, cross ? b : middle_x + 7, y1 - 3},
                         cross ? km::rgb(0xf3f1ea, 60) : km::rgb(0x000000, 200), 3);
            }
            break;
        case RowKind::Camera: {
            if (!clip) break;
            std::size_t n = 0;
            while (n < clip->cameras.size() && clip->cameras[n].id != row.id) ++n;
            const std::uint32_t color = kCameraColors[n % std::size(kCameraColors)];
            const auto span = [&](double from, double to) {
                const float x0 = x_of(starts[i] + std::max(from, 0.0));
                const float x1 = x_of(starts[i] + std::min(to, lengths[i]));
                if (x1 > x0 && x1 > left && x0 < right) kit.fill({x0, y0 + 4, x1, y1 - 5}, color, 2);
            };
            double from = 0;
            std::uint32_t camera = clip->cameras.front().id;
            for (const studio::CameraCut& c : clip->cuts) {
                if (camera == row.id) span(from, c.time);
                from = std::max(c.time, 0.0);
                camera = c.camera;
            }
            if (camera == row.id) span(from, lengths[i]);
            for (const studio::CameraCut& c : clip->cuts) {
                const float x = x_of(starts[i] + c.time);
                if (c.camera != row.id || x < left - 3 || x > right) continue;
                const bool picked = state.pick.kind == Kind::Cut && state.pick.clip == clip->id &&
                                    std::abs(state.pick.time - c.time) <= studio::kSameTime;
                kit.fill({x - 2, y0 + 2, x + 2, y1 - 3}, picked ? km::color::kSignal : km::color::kInk, 1);
            }
            draw_moments(kit, state, *clip, row.id, starts[i], lengths[i], middle);
            break;
        }
        case RowKind::CameraTrack:
        case RowKind::ClipTrack:
            if (clip && row.track) {
                draw_keys(kit, *row.track, starts[i], lengths[i], middle, state,
                          {Kind::Key, clip->id, row.id, 0, {}, 0});
            }
            break;
        case RowKind::Values:
            if (clip) draw_moments(kit, state, *clip, 0, starts[i], lengths[i], middle);
            break;
        case RowKind::Bolts:
            if (!clip) break;
            for (const studio::Bolt& b : clip->bolts) {
                const bool picked = state.pick.kind == Kind::Bolt && state.pick.item == b.seed;
                diamond(kit, x_of(starts[i] + b.time), middle, picked ? km::color::kSignal : km::rgb(0xa9c8ff));
            }
            break;
        case RowKind::Titles:
            for (const studio::Title& t : p.titles) {
                const float x0 = x_of(t.start), x1 = x_of(t.end);
                if (x1 < left || x0 > right) continue;
                block(kit, {x0, y0 + 3, x1, y1 - 4}, t.text, km::rgb(0x7b5580),
                      state.pick.kind == Kind::Title && state.pick.item == t.id);
            }
            break;
        case RowKind::Sound:
            if (const studio::Sound* s = sound_of(p, row.id)) {
                const double length = sound_length(*s);
                block(kit, {x_of(s->start), y0 + 3, x_of(s->start + length), y1 - 4}, {}, km::rgb(0x3f7358),
                      state.pick.kind == Kind::Sound && state.pick.item == s->id);
                draw_keys(kit, s->volume, s->start, length, middle, state, {Kind::Key, 0, 0, s->id, {}, 0});
            }
            break;
        }
        kit.pop_clip();
    }
};

void StudioTimeline::draw(ui::modern::Kit& kit, StudioState& state, const ui::modern::UiRect& area) {
    if (!data_) data_ = std::make_shared<Data>();
    Data& d = *data_;
    const km::Input& in = kit.input();
    const float column = area.x0 + kTools; // where the tracks begin
    d.left = column + kNames;
    d.right = std::max(area.x1 - 8, d.left + 1);
    const float width = d.right - d.left;
    const UiRect ruler{d.left, area.y0 + kBar, d.right, area.y0 + kBar + kRuler};
    const UiRect body{column, ruler.y1, area.x1, std::max(area.y1, ruler.y1)};
    const UiRect names{column, body.y0, d.left, body.y1};
    const UiRect time{d.left, body.y0, d.right, body.y1};

    d.layout(state);
    kit.push_id("timeline");
    kit.push_clip(area);
    kit.fill(area, km::color::kPanel, 0);

    if (d.fit && d.total > 0) {
        d.per_second = width * 0.97f / static_cast<float>(d.total);
        d.scroll = 0;
        d.fit = false;
    }

    // Zoom about the pointer, pan and scroll.
    const bool over = kit.hit("area", area, true, false).over;
    const float mx = kit.mouse_x();
    const float most_per_second = 24 * static_cast<float>(std::max(state.project.fps, 1u));
    const float least_per_second = width / static_cast<float>(std::max(d.total, 10.0) * 2);
    if (over) {
        float factor = std::clamp(d.pinch, 0.25f, 4.0f);
        if (d.command) factor *= std::pow(1.15f, in.wheel);
        if (factor != 1) {
            const float about = std::max(mx, d.left);
            const double at = d.t_of(about);
            d.per_second *= factor;
            d.per_second = std::clamp(d.per_second, least_per_second,
                                      std::max(most_per_second, least_per_second));
            d.scroll = at - static_cast<double>(about - d.left) / static_cast<double>(d.per_second);
        }
        d.scroll += static_cast<double>(d.sideways * 48 / d.per_second);
        if (!d.command && in.wheel != 0) {
            if (mx < d.left) {
                d.rows_scroll -= in.wheel * kRow;
            } else {
                d.scroll -= static_cast<double>(in.wheel * 48 / d.per_second);
            }
        }
    }
    d.pinch = 1;
    d.sideways = 0;
    d.command = false;
    const double visible = static_cast<double>(width / d.per_second);
    if (state.playing && d.drag == Drag::None &&
        (state.time < d.scroll || state.time > d.scroll + visible * 0.97)) {
        d.scroll = state.time - visible * 0.1;
    }
    d.scroll = std::clamp(d.scroll, 0.0, std::max(d.total - visible * 0.5, 0.0));

    const bool locked = state.exporting.running;
    // Title and clock.
    kit.text({area.x0 + 12, area.y0, d.left, area.y0 + kBar}, "Timeline", {.size = 17, .face = km::Face::Strong});
    char clock[48]{};
    const auto fps = static_cast<long long>(std::max(state.project.fps, 1u));
    const auto all = static_cast<long long>(std::llround(std::max(state.time, 0.0) * static_cast<double>(fps)));
    std::snprintf(clock, sizeof clock, "%02lld:%02lld:%02lld:%02lld", all / fps / 3600, all / fps / 60 % 60,
                  all / fps % 60, all % fps);
    kit.text({column + 8, ruler.y0, d.left, ruler.y1}, clock,
             {.size = 17, .color = km::color::kSignal, .face = km::Face::Strong});

    // The tool strip.
    kit.fill({area.x0, area.y0 + kBar, column, area.y1}, km::color::kFront, 0);
    float tool_y = area.y0 + kBar + 4;
    const auto tool = [&](const char* tip, km::Icon icon, bool on) {
        const UiRect r{area.x0 + 5, tool_y, column - 5, tool_y + 32};
        tool_y += 36;
        return kit.icon_button(tip, r, icon, !locked, on);
    };
    if (tool("Selection (V)", km::Icon::Pointer, state.tool == StudioTool::Select)) {
        state.tool = StudioTool::Select;
    }
    if (tool("Razor (C)", km::Icon::Razor, state.tool == StudioTool::Razor)) state.tool = StudioTool::Razor;
    if (tool("Snap (S)", km::Icon::Magnet, state.snap)) state.snap = !state.snap;
    if (tool("Curves (G)", km::Icon::Curve, d.curves)) d.curves = !d.curves;
    if (tool("Fit (/)", km::Icon::Fit, false)) d.fit = true;
    if (tool("Delete", km::Icon::Trash, false)) d.remove(state);
    d.layout(state);

    // Ruler: the playhead.
    const km::Kit::Hit on_ruler = kit.hit("ruler", ruler, !locked, false);
    if (on_ruler.held && in.left_pressed && d.drag == Drag::None) {
        d.begin_drag(Drag::Scrub, mx, state.time);
        d.collect_snaps(state, 0, std::nullopt);
    }

    if (d.curves) {
        if (d.drag == Drag::Scrub) {
            if (!locked && on_ruler.held) d.drag_to(state, mx);
            if (!in.left_down || !on_ruler.held) d.end_drag(state);
        }
        d.draw_ruler(kit, state, ruler);
        d.draw_curves(kit, state, names, time, locked);
        d.draw_playhead(kit, state, ruler, body);
        d.tell(kit, state);
        kit.pop_clip();
        kit.pop_id();
        return;
    }

    // Rows.
    d.build_rows(state);
    const float tall = d.tops.back();
    d.rows_scroll = std::clamp(d.rows_scroll, 0.0f, std::max(tall - body.height(), 0.0f));
    const km::Kit::Hit on_body = kit.hit("body", body, !locked, false);
    // The razor: a line where it would cut, on the tracks it can cut.
    std::optional<double> blade;
    if (state.tool == StudioTool::Razor && !locked && on_body.over && mx >= d.left && d.drag == Drag::None) {
        const std::size_t n = d.row_at(kit.mouse_y() - body.y0 + d.rows_scroll);
        const bool cuts = n < d.rows.size() &&
                          (d.rows[n].kind == RowKind::Clips || d.rows[n].kind == RowKind::Titles ||
                           d.rows[n].kind == RowKind::Sound);
        if (cuts) {
            d.collect_snaps(state, 0, std::nullopt);
            blade = d.snapped(state, d.t_of(mx));
            d.snap_line.reset();
            if (in.left_pressed) {
                d.slice(state, d.rows[n], *blade);
                d.layout(state);
                d.build_rows(state);
            }
        }
    }
    if (on_body.held && in.left_pressed && d.drag == Drag::None && !blade) {
        const float offset = kit.mouse_y() - body.y0 + d.rows_scroll;
        const std::size_t n = d.row_at(offset);
        if (n >= d.rows.size()) {
            state.pick = {};
        } else if (mx >= d.left) {
            d.press(state, d.rows[n], mx);
        } else {
            const Row row = d.rows[n];
            const std::size_t i = d.shown_clip(state);
            const bool arrow = mx < column + 24;
            if (row.kind == RowKind::Values) {
                d.fold_values = !d.fold_values;
            } else if (row.kind == RowKind::Camera && i < state.project.clips.size()) {
                const std::uint32_t clip = state.project.clips[i].id;
                std::uint32_t open = Data::picked_camera(state, state.project.clips[i]);
                if (open == 0) open = live_camera(state.project.clips[i], state.time - d.starts[i]);
                if (arrow && open == row.id) {
                    d.fold_camera = !d.fold_camera;
                } else {
                    state.pick = {Kind::Camera, clip, row.id, 0, {}, 0};
                    if (arrow) d.fold_camera = false;
                }
            } else if (row.kind == RowKind::Sound) {
                state.pick = {Kind::Sound, 0, 0, row.id, {}, 0};
            }
        }
    }
    if (d.drag != Drag::None) {
        if (!locked && (on_ruler.held || on_body.held)) d.drag_to(state, mx);
        if (!in.left_down || !(on_ruler.held || on_body.held)) d.end_drag(state);
    }

    // The edits above may have changed the film.
    d.layout(state);
    state.time = std::clamp(state.time, 0.0, d.total);
    d.build_rows(state);

    d.draw_ruler(kit, state, ruler);
    kit.push_clip(body);
    for (std::size_t n = 0; n < d.rows.size(); ++n) {
        const float y = body.y0 + d.tops[n] - d.rows_scroll;
        if (y + height_of(d.rows[n].kind) <= body.y0 || y >= body.y1) continue;
        d.draw_row(kit, state, d.rows[n], y, names, time);
    }
    kit.fill({d.left - 1, body.y0, d.left, body.y1}, km::color::kLine, 0);
    const float rows_tall = d.tops.back();
    if (rows_tall > body.height()) {
        const float length = std::max(body.height() * body.height() / rows_tall, 16.0f);
        const float y = body.y0 + d.rows_scroll / (rows_tall - body.height()) * (body.height() - length);
        kit.fill({area.x1 - 5, y, area.x1 - 1, y + length}, km::color::kLine, 2);
    }
    kit.pop_clip();

    d.draw_playhead(kit, state, ruler, body);

    if (blade) {
        const float bx = d.x_of(*blade);
        kit.fill({bx - 1, ruler.y1, bx + 1, body.y1}, km::color::kBad, 0);
        kit.icon({mx + 10, kit.mouse_y() - 24, mx + 32, kit.mouse_y() - 2}, km::Icon::Razor);
    }

    d.tell(kit, state);
    kit.pop_clip();
    kit.pop_id();
}

bool StudioTimeline::keys(const drivers::InputFrame& input, StudioState& state) {
    if (!data_) data_ = std::make_shared<Data>();
    Data& d = *data_;
    d.pinch = input.pinch; // taken by the next draw
    d.sideways = input.wheel_x;
    d.command = input.is_held(K::Cmd) || input.is_held(K::Ctrl);
    d.apart = input.is_held(K::LAlt) || input.is_held(K::RAlt);
    if (state.exporting.running) return false;
    d.layout(state);

    const auto pressed = [&input](K k) { return input.was_pressed(k); };
    const auto struck = [&input](K k) { return input.struck[static_cast<std::size_t>(k)]; };
    const bool shift = input.is_held(K::Shift);
    const bool command = input.is_held(K::Cmd) || input.is_held(K::Ctrl);
    if (command) {
        if (struck(K::Z)) {
            (shift ? state.ask.redo : state.ask.undo) = true;
        } else if (pressed(K::S)) {
            state.ask.save = true;
        } else if (pressed(K::K)) {
            d.split(state);
        } else {
            return false;
        }
        return true;
    }
    const bool timeline = state.panel == StudioPanel::Timeline;
    constexpr K kNumbers[] = {K::Num1, K::Num2, K::Num3, K::Num4, K::Num5, K::Num6, K::Num7, K::Num8, K::Num9};
    for (std::size_t n = 0; n < std::size(kNumbers); ++n) {
        if (pressed(kNumbers[n])) {
            switch_camera(state, n);
            return true;
        }
    }
    if (pressed(K::Space)) {
        d.play(state);
    } else if (pressed(K::K)) {
        state.playing = false;
    } else if (pressed(K::L)) {
        if (state.playing) {
            state.play_rate = std::min(state.play_rate * 2, 2.0f);
        } else {
            state.play_rate = 1;
            d.play(state);
        }
    } else if (struck(K::J)) {
        d.seek(state, state.time - 1);
    } else if (struck(K::Left) || struck(K::Right)) {
        d.step_frames(state, (struck(K::Right) ? 1 : -1) * (shift ? 5 : 1));
    } else if (struck(K::Up) || struck(K::Down)) {
        d.jump(state, struck(K::Down));
    } else if (pressed(K::Home)) {
        d.seek(state, 0);
    } else if (pressed(K::End)) {
        d.seek(state, d.total);
    } else if (pressed(K::V)) {
        state.tool = StudioTool::Select;
    } else if (pressed(K::C)) {
        state.tool = StudioTool::Razor;
    } else if (pressed(K::S)) {
        state.snap = !state.snap;
    } else if (pressed(K::G)) {
        d.curves = !d.curves;
    } else if (pressed(K::B)) {
        add_lightning(state);
    } else if (pressed(K::F)) {
        write_view(state, true);
    } else if (timeline && pressed(K::Q)) {
        d.trim_to_playhead(state, true);
    } else if (timeline && pressed(K::W)) {
        d.trim_to_playhead(state, false);
    } else if (pressed(K::Slash)) {
        d.fit = true;
    } else if (pressed(K::Delete) || pressed(K::Backspace)) {
        d.remove(state);
    } else {
        return false;
    }
    return true;
}

void StudioTimeline::go(StudioState& state, Go where) {
    if (!data_) data_ = std::make_shared<Data>();
    Data& d = *data_;
    d.layout(state);
    switch (where) {
    case Go::Start: d.seek(state, 0); break;
    case Go::Back: d.step_frames(state, -1); break;
    case Go::Play: d.play(state); break;
    case Go::On: d.step_frames(state, 1); break;
    case Go::End: d.seek(state, d.total); break;
    }
}

void StudioTimeline::switch_camera(StudioState& state, std::size_t n) {
    std::size_t index = 0;
    std::uint32_t live = 0;
    double time = 0;
    if (!camera_on_screen(state, index, live, time)) return;
    const studio::Clip& clip = state.project.clips[index];
    if (n >= clip.cameras.size()) return;
    const std::uint32_t id = clip.id, camera = clip.cameras[n].id;
    if (camera != live) {
        state.edit("Switch camera", "", [&](studio::Project& p) { studio::set_cut(p, id, time, camera); });
    }
    state.pick = {Kind::Camera, id, camera, 0, {}, 0};
}

} // namespace oe::viewer
