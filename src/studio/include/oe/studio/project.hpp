#pragma once
// A film as data: clips of replays with their cameras and keys, titles and sounds. The functions
// below are the edits; History (history.hpp) makes them undoable.
//
// Times: keys, cuts, impacts and bolts of a clip are output seconds from the clip's start (so a
// camera moves on while the replay stands still). They may be negative or past the end, which trimming
// and splitting use. Titles and sounds are output seconds of the whole film.

#include "oe/core/math.hpp"
#include "oe/studio/curve.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace oe::studio {

inline constexpr double kMaxClipSeconds = 3600;

// --- Value ids ----------------------------------------------------------------------------------
// Camera tracks: position, orientation, roll (degrees), offset, target, orbit.angle (degrees),
//   orbit.radius, orbit.height, shake.handheld, lens.<field of render::Lens>.
// Clip tracks: world.<field of render::SceneOverrides>, look.<group>.<name> (model::LookValues),
//   light.<id>.on|position|strength.
// The speed curve is "speed", a sound's volume "volume".
struct ValueInfo {
    ValueKind kind = ValueKind::Linear;
    int components = 1;
};
// Empty: no such value.
std::optional<ValueInfo> value_info(std::string_view id);

enum class CameraKind : std::uint8_t { Path, Follow, Orbit, LookAt, Mounted, Helmet, Cinematic };
inline constexpr int kCameraKinds = 7;

struct Impact {
    double time = 0;
    float strength = 1;
    bool operator==(const Impact&) const = default;
};

struct CameraRig {
    std::uint32_t id = 0;
    std::string name;
    CameraKind kind = CameraKind::Path;
    std::uint32_t unit = 0;       // followed, looked at, ridden; 0: none
    std::uint32_t focus_unit = 0; // focus locked on it; 0: none
    std::uint32_t seed = 1;       // shake and the cinematic camera's choices
    float handheld = 0;           // 0..1 and more, without a "shake.handheld" track
    std::vector<Impact> impacts;
    std::vector<Track> tracks;
    bool operator==(const CameraRig&) const = default;
};

struct CameraCut {
    double time = 0;
    std::uint32_t camera = 0;
    bool operator==(const CameraCut&) const = default;
};

enum class TransitionKind : std::uint8_t { Cut, FadeBlack, Crossfade };

struct Transition {
    TransitionKind kind = TransitionKind::Cut;
    float seconds = 1;
    bool operator==(const Transition&) const = default;
};

struct LightData {
    std::uint32_t id = 0;
    bool spot = false;
    bool on = true;
    Vec3 position;
    Vec3 direction{0, 0, -1};
    Vec3 color{1, 1, 1}; // linear, times strength
    float range = 1000;
    float cone_cos = 0.7f;
    bool operator==(const LightData&) const = default;
};

struct Bolt {
    double time = 0;
    Vec3 position;
    std::uint32_t seed = 0;
    bool operator==(const Bolt&) const = default;
};

// How a clip shows a unit, whatever the recording says. Picture only.
enum class UnitBlue : std::uint8_t { Recorded, On, Off };
struct UnitLook {
    std::uint32_t unit = 0;
    bool hidden = false;
    UnitBlue blue = UnitBlue::Recorded; // its blue lights
    bool operator==(const UnitLook&) const = default;
};

struct Clip {
    std::uint32_t id = 0;
    std::string name;
    std::string replay;        // file
    double in = 0, out = 10;   // replay seconds
    double tail = 0;           // seconds the last moment stands after `out` is reached
    Track speed{"speed", {}};
    std::vector<CameraRig> cameras; // the first is shown before the first cut
    std::vector<CameraCut> cuts;    // by time
    std::vector<Track> tracks;      // world, look and light values
    std::vector<LightData> lights;
    std::vector<Bolt> bolts;       // lightning, by time
    std::vector<UnitLook> units;   // one each
    Transition transition; // to the next clip; the last clip can only fade out
    bool operator==(const Clip&) const = default;
};

struct Title {
    std::uint32_t id = 0;
    std::string text;
    float x = 0.5f, y = 0.8f; // of the picture, from the top left
    float size = 0.06f;       // of the picture's height
    double start = 0, end = 3;
    float fade_in = 0.5f, fade_out = 0.5f;
    bool operator==(const Title&) const = default;
};

struct Sound {
    std::uint32_t id = 0;
    std::string file;
    double start = 0;
    double offset = 0; // into the file
    double length = 0; // 0: to its end
    Track volume{"volume", {}}; // seconds from `start`; 1 without keys
    bool operator==(const Sound&) const = default;
};

struct Project {
    std::string name;
    std::string map;
    std::vector<std::string> mods;
    std::uint32_t width = 1920, height = 1080;
    std::uint32_t fps = 30;
    std::vector<Clip> clips;
    std::vector<Title> titles;
    std::vector<Sound> sounds;
    std::uint32_t next_id = 1; // ids are never given twice
    bool operator==(const Project&) const = default;
};

// --- Timeline -----------------------------------------------------------------------------------
double clip_duration(const Clip& clip);
double replay_at(const Clip& clip, double clip_time); // never past `out`
// The first clip time at which `replay` is shown.
double clip_time_of(const Clip& clip, double replay);
// How long clips `index` and `index + 1` are on screen together.
double crossfade_overlap(const Project& project, std::size_t index);
double clip_start(const Project& project, std::size_t index);
double film_duration(const Project& project);

// --- Finding and editing -------------------------------------------------------------------------
Clip* find_clip(Project& project, std::uint32_t clip);
const Clip* find_clip(const Project& project, std::uint32_t clip);
CameraRig* find_camera(Clip& clip, std::uint32_t camera);
const Track* find_track(const std::vector<Track>& tracks, std::string_view id);

// Which track: of a sound, of a camera of a clip, or of a clip (camera 0); "speed" is the clip's curve.
struct TrackRef {
    std::uint32_t clip = 0;
    std::uint32_t camera = 0;
    std::uint32_t sound = 0;
    std::string id;
};
// Null: the owner is not there, or `id` is no value.
Track* ensure_track(Project& project, const TrackRef& ref);
bool set_key(Project& project, const TrackRef& ref, const Key& key);
bool remove_key(Project& project, const TrackRef& ref, double time);
bool move_key(Project& project, const TrackRef& ref, double from, double to);

// The add functions give the new thing its id (also the cameras' of an added clip) and return it.
std::uint32_t add_clip(Project& project, Clip clip);
bool remove_clip(Project& project, std::uint32_t clip);
bool move_clip(Project& project, std::uint32_t clip, std::size_t index);
// Cuts a clip in two at `clip_time`; both keep their keys. Returns the second's id, 0: not inside.
std::uint32_t split_clip(Project& project, std::uint32_t clip, double clip_time);
std::uint32_t add_camera(Project& project, std::uint32_t clip, CameraRig camera);
bool remove_camera(Project& project, std::uint32_t clip, std::uint32_t camera); // and its cuts
bool set_cut(Project& project, std::uint32_t clip, double time, std::uint32_t camera);
bool remove_cut(Project& project, std::uint32_t clip, double time);
std::uint32_t add_light(Project& project, std::uint32_t clip, LightData light);
// The bolt gets a seed of its own, which also names it. Returns it; 0: no such clip.
std::uint32_t add_bolt(Project& project, std::uint32_t clip, Bolt bolt);
std::uint32_t add_title(Project& project, Title title);
std::uint32_t add_sound(Project& project, Sound sound);

} // namespace oe::studio
