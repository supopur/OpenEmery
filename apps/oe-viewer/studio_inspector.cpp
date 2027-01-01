// Studio's effect controls (studio_interface.hpp): the values of what is under the playhead or picked, one
// line each, with a stopwatch that animates it and buttons to walk its keyframes.

#include "studio_interface.hpp"
#include "studio_keys.hpp"

#include "oe/model/look.hpp"
#include "oe/render/math.hpp"
#include "oe/render/shot.hpp"
#include "oe/studio/curve.hpp"
#include "oe/studio/project.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <numbers>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace oe::viewer {
namespace {

namespace km = ui::modern;
using km::UiRect;

constexpr float kUnit = render::kShotUnitsPerMetre;
constexpr float kRadians = std::numbers::pi_v<float> / 180.0f;
constexpr float kClickSlop = 8; // pixels

struct Spec {
    const char* name;
    const char* id;
    float lo, hi;       // as shown
    float unit;         // stored = shown * unit
    const char* format; // of the shown value
    bool log = false;
    float step = 0;
};

constexpr Spec kWorld[] = {
    {"Hour", "world.hour", 0, 24, 1, nullptr},
    {"Sun direction", "world.sun_azimuth", 0, 360, 1, "%.0f\xc2\xb0"},
    {"Sun height", "world.sun_height", -10, 90, 1, "%.0f\xc2\xb0"},
    {"Rain", "world.rain", 0, 1, 1, "%.2f"},
    {"Road wetness", "world.wetness", 0, 1, 1, "%.2f"},
    {"Snow", "world.snow", 0, 1, 1, "%.2f"},
    {"Storm", "world.storm", 0, 1, 1, "%.2f"},
    {"Fog", "world.fog", 0, 1, 1, "%.2f"},
    {"Wind east", "world.wind_x", -30, 30, 1, "%.0f m/s"},
    {"Wind north", "world.wind_y", -30, 30, 1, "%.0f m/s"},
    {"Snow cover", "world.snow_cover", 0, 1, 1, "%.2f"},
};

constexpr Spec kFocal{"Focal length", "lens.focal", render::kMinFocalMm, render::kMaxFocalMm, 1,
                      "%.0f mm", true};
constexpr Spec kStop{"Aperture", "lens.f_stop", render::kMinStop, render::kMaxStop, 1, "f/%.1f", true};
constexpr Spec kFocus{"Focus", "lens.focus", 0.3f, 500, kUnit, "%.1f m", true};
constexpr Spec kBokeh[] = {
    {"Blade turn", "lens.blade_turn", 0, 360, kRadians, "%.0f\xc2\xb0", false, 1},
    {"Anamorphic", "lens.squeeze", 1, 2, 1, "%.2f"},
    {"Cat eye", "lens.cat_eye", 0, 1, 1, "%.2f"},
};
constexpr Spec kEffects[] = {
    {"Tilt-shift", "lens.tilt_shift", 0, 1, 1, "%.2f"},
    {"Band centre", "lens.tilt_centre", 0, 1, 1, "%.2f"},
    {"Band width", "lens.tilt_width", 0.02f, 1, 1, "%.2f"},
    {"Aberration", "lens.aberration", 0, 1, 1, "%.2f"},
    {"Distortion", "lens.distortion", -1, 1, 1, "%.2f"},
    {"Flare", "lens.flare", 0, 1, 1, "%.2f"},
};
constexpr Spec kHandheld{"Handheld", "shake.handheld", 0, 3, 1, "%.2f"};
constexpr Spec kRoll{"Roll", "roll", -180, 180, 1, "%.0f\xc2\xb0", false, 1};
constexpr Spec kOrbit[] = {
    {"Angle", "orbit.angle", -360, 720, 1, "%.0f\xc2\xb0", false, 1},
    {"Radius", "orbit.radius", 1, 100, kUnit, "%.1f m", true},
    {"Height", "orbit.height", -5, 60, kUnit, "%.1f m"},
};
constexpr Spec kSpeed{"Speed", "speed", 0, 4, 1, "%.2fx"};
constexpr Spec kVolume{"Volume", "volume", 0, 2, 1, "%.2f"};
constexpr int kShutterTimes[] = {0, 500, 250, 125, 60, 30, 15, 8}; // 1/n seconds; 0: off
constexpr const char* kLookList[] = {
    "exposure.bias",     "grade.temperature", "grade.tint",        "grade.saturation",
    "grade.vibrance",    "grade.contrast",    "lens.vignette",     "lens.grain",
    "lens.sharpen",      "effects.bloom",     "grade.lift",        "grade.gamma",
    "grade.gain",        "grade.shadow_tint", "grade.highlight_tint"};
constexpr const char* kLookNames[] = {"Exposure", "Temperature", "Tint",    "Saturation", "Vibrance",
                                      "Contrast", "Vignette",    "Grain",   "Sharpen",    "Bloom",
                                      "Lift",     "Gamma",       "Gain",    "Shadows",    "Highlights"};
static_assert(std::size(kLookList) == std::size(kLookNames));
constexpr const char* kKindsTop[] = {"Free", "Follow", "Orbit", "Look at"};
constexpr const char* kKindsLow[] = {"On vehicle", "Helmet", "Cinematic"};
constexpr const char* kTransitions[] = {"Cut", "Fade", "Crossfade"};
constexpr const char* kEasesTop[] = {"Hold", "Linear", "In"};
constexpr const char* kEasesLow[] = {"Out", "Smooth", "Bezier"};
constexpr const char* kLightKinds[] = {"Point", "Spot"};
constexpr const char* kSizeNames[] = {"720p", "1080p", "1440p", "4K"};
constexpr std::uint32_t kSizes[][2] = {{1280, 720}, {1920, 1080}, {2560, 1440}, {3840, 2160}};
constexpr const char* kFrameRateNames[] = {"24", "25", "30", "60"};
constexpr std::uint32_t kFrameRates[] = {24, 25, 30, 60};

std::string number(float value, const char* format) {
    char out[32]{};
    std::snprintf(out, sizeof out, format, static_cast<double>(value));
    return out;
}

std::string shown_text(const Spec& spec, float shown) {
    if (spec.format) {
        return number(shown, spec.format);
    }
    // The hour of the day.
    const int minutes = std::clamp(static_cast<int>(std::lround(shown * 60)), 0, 24 * 60);
    char out[16]{};
    std::snprintf(out, sizeof out, "%02d:%02d", minutes / 60, minutes % 60);
    return out;
}

std::size_t clip_index(const studio::Project& project, std::uint32_t clip) {
    std::size_t i = 0;
    while (i < project.clips.size() && project.clips[i].id != clip) {
        ++i;
    }
    return i;
}

// The last clip that has begun at film time `time`.
std::size_t clip_at(const studio::Project& project, double time) {
    std::size_t at = 0;
    for (std::size_t i = 1; i < project.clips.size(); ++i) {
        if (studio::clip_start(project, i) <= time) {
            at = i;
        }
    }
    return at;
}

const studio::Sound* find_sound(const studio::Project& project, std::uint32_t id) {
    for (const auto& sound : project.sounds) {
        if (sound.id == id) {
            return &sound;
        }
    }
    return nullptr;
}

std::optional<float> world_value(const render::SceneOverrides& o, std::string_view id) {
    if (id == "world.hour") return o.hour;
    if (id == "world.sun_azimuth") return o.sun_azimuth;
    if (id == "world.sun_height") return o.sun_height;
    if (id == "world.rain") return o.rain;
    if (id == "world.snow") return o.snow;
    if (id == "world.storm") return o.storm;
    if (id == "world.fog") return o.fog;
    if (id == "world.wind_x") return o.wind_x;
    if (id == "world.wind_y") return o.wind_y;
    if (id == "world.wetness") return o.wetness;
    if (id == "world.snow_cover") return o.snow_cover;
    return std::nullopt;
}

float lens_value(const render::Lens& lens, std::string_view id) {
    if (id == "lens.focal") return lens.focal_mm;
    if (id == "lens.blur") return lens.blur ? 1.0f : 0.0f;
    if (id == "lens.f_stop") return lens.f_stop;
    if (id == "lens.focus") return lens.focus;
    if (id == "lens.blades") return static_cast<float>(lens.blades);
    if (id == "lens.blade_turn") return lens.blade_turn;
    if (id == "lens.squeeze") return lens.squeeze;
    if (id == "lens.cat_eye") return lens.cat_eye;
    if (id == "lens.tilt_shift") return lens.tilt_shift;
    if (id == "lens.tilt_centre") return lens.tilt_centre;
    if (id == "lens.tilt_width") return lens.tilt_width;
    if (id == "lens.shutter") return lens.shutter;
    if (id == "lens.aberration") return lens.aberration;
    if (id == "lens.distortion") return lens.distortion;
    if (id == "lens.flare") return lens.flare;
    return 0;
}

// The offsets a camera of this kind has without keys (studio/evaluate.cpp).
Vec3 default_vector(studio::CameraKind kind, std::string_view id) {
    if (id == "target") {
        return {0, 0, 1.2f * kUnit};
    }
    switch (kind) {
    case studio::CameraKind::Follow: return {0, -8 * kUnit, 3 * kUnit};
    case studio::CameraKind::Helmet: return {0, 0.15f * kUnit, 1.75f * kUnit};
    default: return {0, 0, 2.5f * kUnit};
    }
}

studio::Value as_value(Vec3 v) { return {v.x, v.y, v.z, 0}; }

// Stands a camera at a view for the whole clip.
void place_view(studio::Project& project, std::uint32_t clip, std::uint32_t camera, const render::Camera& view,
                float focal_mm) {
    const render::Quat q = view.orientation;
    put_value(project, {clip, camera, 0, "position"}, false, 0, as_value(view.eye()));
    put_value(project, {clip, camera, 0, "orientation"}, false, 0, {q.x, q.y, q.z, q.w});
    put_value(project, {clip, camera, 0, "lens.focal"}, false, 0, {focal_mm, 0, 0, 0});
}

const Spec* spec_for(std::string_view id) {
    const auto in = [id](const auto& specs) -> const Spec* {
        for (const Spec& spec : specs) {
            if (id == spec.id) {
                return &spec;
            }
        }
        return nullptr;
    };
    for (const Spec* spec : {&kFocal, &kStop, &kFocus, &kHandheld, &kRoll, &kSpeed, &kVolume}) {
        if (id == spec->id) {
            return spec;
        }
    }
    if (const Spec* spec = in(kWorld)) {
        return spec;
    }
    if (const Spec* spec = in(kBokeh)) {
        return spec;
    }
    if (const Spec* spec = in(kEffects)) {
        return spec;
    }
    return in(kOrbit);
}

constexpr const char* kBlueNames[] = {"Recorded", "On", "Off"};

// What the click that answers "Pick" is for.
enum class PickFor : std::uint8_t { Unit, Focus, Look };

struct Edit {
    std::string label, merge;
    std::function<void(studio::Project&)> change;
};

// What lasts between frames.
struct Hot {
    std::string dragged; // the number held
    float from = 0, x = 0; // its value and the pointer at the press
    bool moved = false;
    std::string typed, text; // the number being typed
    bool typing_seen = false;
    std::set<std::string> toggled; // sections not as they start
};

// One frame of the panel. Edits are collected and made after drawing, so that what is drawn stays valid.
struct Pane {
    km::Kit& kit;
    StudioState& state;
    const StudioScene& scene;
    std::vector<Edit>& edits;
    PickFor& pick_for;
    Hot& hot;
    float x0, x1, y;

    void edit(std::string label, std::string merge, std::function<void(studio::Project&)> change) {
        edits.push_back({std::move(label), std::move(merge), std::move(change)});
    }

    // --- Lines
    UiRect line(float height = 34) {
        const UiRect r{x0, y, x1, y + height - 4};
        y += height;
        return r;
    }
    void heading(std::string_view text) {
        y += 6;
        kit.text(line(30), text, {.size = 19, .face = km::Face::Strong});
    }
    // A foldable group. False: folded.
    bool section(const char* name, bool open = true) {
        y += 6;
        const UiRect r = line(32);
        const bool changed = hot.toggled.contains(name);
        const km::Kit::Hit h = kit.hit(name, r);
        kit.fill({r.x0 - 8, r.y0, r.x1, r.y1}, h.over ? km::color::kRaise2 : km::color::kRaise);
        const bool shown = open != changed;
        kit.icon({r.x0, r.y0 + 7, r.x0 + 14, r.y1 - 7}, shown ? km::Icon::Down : km::Icon::Right,
                 km::color::kInk2);
        kit.text({r.x0 + 22, r.y0, r.x1, r.y1}, name, {.size = 17, .face = km::Face::Strong});
        if (h.clicked) {
            if (changed) {
                hot.toggled.erase(name);
            } else {
                hot.toggled.insert(name);
            }
        }
        return shown;
    }
    void label(const UiRect& r, std::string_view text) {
        kit.text({r.x0 + 26, r.y0, r.x0 + 150, r.y1}, text, {.size = 16, .color = km::color::kInk2});
    }
    bool button(std::string_view text, bool picked = false, bool enabled = true) {
        return kit.button(text, line(), picked ? km::Look::Main : km::Look::Plain, enabled);
    }

    // A number in a box that fills up with it: drag it sideways, or click it and type.
    bool number_box(const std::string& id, const UiRect& r, float& value, float lo, float hi, bool log,
                    float step, const std::string& text, std::string_view track = {}, bool tracked = false) {
        const bool hour = track == "world.hour";
        const auto kept = [&](float v) {
            if (step > 0) v = std::round(v / step) * step;
            return std::clamp(v, std::min(lo, hi), std::max(lo, hi));
        };
        if (hot.typed == id) {
            const bool entered = kit.field("typed", r, hot.text, {}, 24);
            const km::Input& in = kit.input();
            const bool left = in.left_pressed && !r.contains(kit.mouse_x(), kit.mouse_y());
            const bool lost = hot.typing_seen && !kit.typing();
            hot.typing_seen = hot.typing_seen || kit.typing();
            if (in.keys[km::Input::Escape]) {
                hot.typed.clear();
                return false;
            }
            if (!entered && !left && !lost) return false;
            hot.typed.clear();
            std::string typed = hot.text;
            std::replace(typed.begin(), typed.end(), ',', '.');
            if (typed.starts_with("f/")) typed.erase(0, 2);
            char* end = nullptr;
            float v = std::strtof(typed.c_str(), &end);
            if (end == typed.c_str() || !std::isfinite(v)) return false;
            if (hour && *end == ':') v += std::strtof(end + 1, nullptr) / 60;
            v = std::clamp(v, std::min(lo, hi), std::max(lo, hi));
            // Enter can fix the entire clip at the current local reading, including zero.
            const bool pin = entered && !tracked && (track == "world.wetness" || track == "world.snow_cover");
            if (v == value && !pin) return false;
            value = v;
            return true;
        }
        const km::Kit::Hit h = kit.hit("number", r);
        if (h.over && track == "world.wetness") {
            kit.tip(r, "0 = dry, 1 = soaked. Puddles start above 0.45, even without rain.");
        }
        kit.fill(r, km::color::kWell);
        const float share = log ? std::log(std::max(value, lo) / lo) / std::log(hi / lo) : (value - lo) / (hi - lo);
        const float fill = std::clamp(share, 0.0f, 1.0f) * r.width();
        if (fill > 1) kit.fill({r.x0, r.y0, r.x0 + fill, r.y1}, h.over || h.held ? km::rgb(0x5a6a72) : km::color::kRaise2);
        kit.text({r.x0 + 3, r.y0, r.x1 - (r.width() < 90 ? 5.0f : 8.0f), r.y1}, text,
                 {.size = 16, .color = km::color::kSignal, .face = km::Face::Strong, .h = km::HAlign::Right});
        if (h.held && kit.input().left_pressed) {
            hot.dragged = id;
            hot.from = value;
            hot.x = kit.mouse_x();
            hot.moved = false;
            state.history.seal();
        }
        bool changed = false;
        if (h.held && hot.dragged == id) {
            const float by = kit.mouse_x() - hot.x;
            if (std::abs(by) > 3) hot.moved = true;
            if (hot.moved) {
                const float part = by / 320; // of the whole range
                const float v = kept(log ? std::max(hot.from, lo) * std::pow(hi / lo, part)
                                         : hot.from + part * (hi - lo));
                changed = v != value;
                value = v;
            }
        }
        if (h.clicked && !hot.moved) {
            hot.typed = id;
            hot.text = hour ? text : number(value, "%.3g");
            hot.typing_seen = false;
            kit.focus_field("typed");
        }
        return changed;
    }
    static UiRect value_part(const UiRect& r) { return {r.x0 + 152, r.y0, r.x1 - 100, r.y1}; }

    // A number that edits the film's data, not a track.
    bool plain(const char* name, float& value, float lo, float hi, const char* format, float step = 0,
               bool log = false) {
        const UiRect r = line(32);
        label(r, name);
        kit.push_id(name);
        const bool changed =
            number_box(std::string("plain/") + name, value_part(r), value, lo, hi, log, step, number(value, format));
        kit.pop_id();
        return changed;
    }
    bool field(const char* id, std::string& value, std::string_view hint, std::size_t max_bytes = 120) {
        return kit.field(id, line(), value, hint, max_bytes);
    }

    // The times of the keys of some tracks, in order.
    std::vector<double> times_of(const std::vector<studio::TrackRef>& refs) const {
        std::vector<double> out;
        for (const studio::TrackRef& ref : refs) {
            if (const studio::Track* track = studio_track(state.project, ref)) {
                for (const studio::Key& k : track->keys) out.push_back(k.time);
            }
        }
        std::sort(out.begin(), out.end());
        return out;
    }
    // Back to the key before, a key here or not, on to the next. True: the middle one was clicked.
    bool walk(const UiRect& r, const std::vector<studio::TrackRef>& refs, double time) {
        const auto times = times_of(refs);
        std::optional<double> before, after;
        bool here = false;
        for (const double t : times) {
            if (std::abs(t - time) <= studio::kSameTime * 10) {
                here = true;
            } else if (t < time) {
                before = t;
            } else if (!after) {
                after = t;
            }
        }
        const auto go = [&](double to) {
            state.time += to - time;
            state.playing = false;
        };
        const float x = r.x1 - 96;
        if (kit.icon_button("Previous", {x, r.y0 + 3, x + 22, r.y1 - 3}, km::Icon::Left, before.has_value())) {
            go(*before);
        }
        const bool set = kit.icon_button("Keyframe", {x + 24, r.y0 + 3, x + 46, r.y1 - 3}, km::Icon::Key, true, here);
        if (kit.icon_button("Next", {x + 48, r.y0 + 3, x + 70, r.y1 - 3}, km::Icon::Right, after.has_value())) {
            go(*after);
        }
        return set;
    }
    bool stopwatch(const UiRect& r, bool on) {
        return kit.icon_button("Animate", {r.x0, r.y0 + 4, r.x0 + 22, r.y1 - 4}, km::Icon::Stopwatch, true, on);
    }

    // The common parts of a value's line: stopwatch, name, keyframes, reset. Returns the middle for the
    // value itself.
    UiRect head(const char* name, const studio::TrackRef& ref, double time, const studio::Value& now) {
        const UiRect r = line(32);
        const bool on = animated(state, ref);
        if (stopwatch(r, on)) {
            if (on) {
                state.armed.erase(armed_name(ref));
                edit("Stop animating", {}, [ref, now](studio::Project& p) { put_value(p, ref, false, 0, now); });
            } else {
                state.armed.insert(armed_name(ref));
                edit("Animate", {}, [ref, now, time](studio::Project& p) {
                    put_value(p, ref, false, 0, now);
                    studio::move_key(p, ref, 0, time);
                });
            }
        }
        label(r, name);
        const studio::Track* track = studio_track(state.project, ref);
        if (on && walk(r, {ref}, time)) key_clicked(ref, time, now);
        if (track && !track->keys.empty() &&
            kit.icon_button("Reset", {r.x1 - 24, r.y0 + 3, r.x1 - 2, r.y1 - 3}, km::Icon::Reset)) {
            state.armed.erase(armed_name(ref));
            drop(ref);
        }
        return value_part(r);
    }

    // --- Tracks
    void write(const studio::TrackRef& ref, double time, const studio::Value& to) {
        const bool animate = animated(state, ref);
        if (animate) state.playing = false; // else every frame would leave a key
        const std::string merge = "value/" + std::to_string(ref.clip) + "/" + std::to_string(ref.camera) +
                                  "/" + std::to_string(ref.sound) + "/" + ref.id;
        edit("Change value", merge,
             [ref, animate, time, to](studio::Project& p) { put_value(p, ref, animate, time, to); });
    }
    void key_clicked(const studio::TrackRef& ref, double time, const studio::Value& to) {
        const studio::Track* track = studio_track(state.project, ref);
        if (!studio_key(track, time)) {
            edit("Add key", {}, [ref, time, to](studio::Project& p) { put_value(p, ref, true, time, to); });
        } else if (track->keys.size() > 1) {
            edit("Remove key", {},
                 [ref, time](studio::Project& p) { studio::remove_key(p, ref, time); });
        }
    }
    void drop(const studio::TrackRef& ref) {
        edit("Remove keys", {}, [ref](studio::Project& p) { drop_track(p, ref); });
    }
    // The track at `time`; without keys `fallback`.
    studio::Value sampled(const studio::TrackRef& ref, double time, const studio::Value& fallback,
                          bool& tracked) const {
        const studio::Track* track = studio_track(state.project, ref);
        const auto info = studio::value_info(ref.id);
        tracked = track && !track->keys.empty();
        if (tracked && info) {
            if (const auto v = studio::sample(*track, info->kind, time)) {
                return *v;
            }
        }
        return fallback;
    }

    // One number over time. `known`: `fallback` is what the picture has without a track.
    void value(const Spec& spec, studio::TrackRef ref, double time, float fallback, bool known = true) {
        ref.id = spec.id;
        bool tracked = false;
        const float stored = sampled(ref, time, {fallback, 0, 0, 0}, tracked)[0];
        float shown = stored / spec.unit;
        kit.push_id(spec.id);
        const UiRect r = head(spec.name, ref, time, {stored, 0, 0, 0});
        if (number_box("track/" + armed_name(ref), r, shown, spec.lo, spec.hi, spec.log, spec.step,
                       tracked || known ? shown_text(spec, shown) : std::string("--"), ref.id, tracked)) {
            write(ref, time, {shown * spec.unit, 0, 0, 0});
        }
        kit.pop_id();
    }

    // Three numbers of one track, a box each.
    void triple(const char* name, const studio::TrackRef& ref, double time, const studio::Value& fallback,
                const std::array<const char*, 3>& parts, float lo, float hi, float unit) {
        bool tracked = false;
        const studio::Value now = sampled(ref, time, fallback, tracked);
        kit.push_id(ref.id);
        UiRect r = head(name, ref, time, now);
        r.x0 -= 60; // three numbers need the room; the name is short
        const float w = (r.width() - 8) / 3;
        for (std::size_t c = 0; c < 3; ++c) {
            kit.push_id(c);
            float shown = now[c] / unit;
            const float x = r.x0 + static_cast<float>(c) * (w + 4);
            const UiRect box{x, r.y0, x + w, r.y1};
            if (number_box("track/" + armed_name(ref) + "/" + std::to_string(c), box, shown, lo, hi, false, 0,
                           number(shown, "%.1f"))) {
                studio::Value next = now;
                next[c] = shown * unit;
                write(ref, time, next);
            }
            if (box.contains(kit.mouse_x(), kit.mouse_y())) kit.tip(box, parts[c]);
            kit.pop_id();
        }
        kit.pop_id();
    }

    void vector(const studio::TrackRef& ref, double time, studio::CameraKind kind) {
        static constexpr std::array<const char*, 3> kParts{"Right", "Forward", "Up"};
        const bool target = ref.id == "target";
        triple(target ? "Target" : "Offset", ref, time, as_value(default_vector(kind, ref.id)), kParts,
               target ? -5.0f : -30.0f, target ? 5.0f : 30.0f, kUnit);
    }

    // A switch over time.
    void flag(const char* name, const studio::TrackRef& ref, double time, bool fallback) {
        bool tracked = false;
        bool on = sampled(ref, time, {fallback ? 1.0f : 0.0f, 0, 0, 0}, tracked)[0] > 0.5f;
        kit.push_id(ref.id);
        const UiRect r = head(name, ref, time, {on ? 1.0f : 0.0f, 0, 0, 0});
        if (kit.toggle("value", {r.x1 - 50, r.y0 + 2, r.x1, r.y1 - 2}, on)) {
            write(ref, time, {on ? 1.0f : 0.0f, 0, 0, 0});
        }
        kit.pop_id();
    }

    // Aperture blades and shutter: a list of choices over time.
    void choice(const studio::TrackRef& ref, double time, float fallback) {
        const bool blades = ref.id == "lens.blades";
        bool tracked = false;
        const float now = sampled(ref, time, {fallback, 0, 0, 0}, tracked)[0];
        constexpr int shutters = static_cast<int>(std::size(kShutterTimes));
        int at = 0;
        if (blades) {
            at = now < 5 ? 0 : std::clamp(static_cast<int>(std::lround(now)) - 4, 1, 5);
        } else if (now > 0) {
            at = 1;
            for (int i = 2; i < shutters; ++i) {
                if (std::abs(1.0f / static_cast<float>(kShutterTimes[i]) - now) <
                    std::abs(1.0f / static_cast<float>(kShutterTimes[at]) - now)) {
                    at = i;
                }
            }
        }
        const std::string shown = blades ? (at == 0 ? std::string("Round") : std::to_string(at + 4))
                                  : at == 0 ? std::string("Off")
                                            : "1/" + std::to_string(kShutterTimes[at]);
        kit.push_id(ref.id);
        const UiRect r = head(blades ? "Blades" : "Shutter", ref, time, {now, 0, 0, 0});
        const int by = kit.stepper("value", r, shown);
        if (by != 0) {
            const int next = std::clamp(at + by, 0, blades ? 5 : shutters - 1);
            const float v = next == 0  ? 0.0f
                            : blades   ? static_cast<float>(next + 4)
                                       : 1.0f / static_cast<float>(kShutterTimes[next]);
            write(ref, time, {v, 0, 0, 0});
        }
        kit.pop_id();
    }

    void look_value(const char* name, model::LookParam param, const studio::TrackRef& base, double time,
                    const std::optional<model::LookValues>& picture) {
        const model::LookParamInfo& info = model::kLookParamInfo[static_cast<std::size_t>(param)];
        studio::TrackRef ref = base;
        ref.id = "look." + std::string(info.group) + "." + std::string(info.name);
        const model::LookValues values = picture.value_or(model::LookValues{});
        const model::LookValue& v = values.color(param);
        if (info.components == 1) {
            const Spec spec{name, ref.id.c_str(), info.minimum, info.maximum, 1, "%.2f"};
            // value() copies the id out of the spec.
            value(spec, ref, time, v[0], picture.has_value());
            return;
        }
        static constexpr std::array<const char*, 3> kChannels{"Red", "Green", "Blue"};
        triple(name, ref, time, {v[0], v[1], v[2], 0}, kChannels, info.minimum, info.maximum, 1);
    }

    render::Camera view_camera() const {
        return state.flying        ? state.free_camera
               : state.shown.valid ? state.shown.view.shot.camera
                                   : scene.camera;
    }
    float view_focal() const {
        if (state.flying) {
            return state.free_lens.focal_mm;
        }
        return state.shown.valid ? state.shown.view.shot.lens.focal_mm
                                 : render::focal_from_fov(scene.camera.fov);
    }
    double clip_time(std::size_t index) const {
        return std::clamp(state.time - studio::clip_start(state.project, index), 0.0,
                          studio::clip_duration(state.project.clips[index]));
    }
    std::string unit_text(std::uint32_t unit) const {
        if (unit == 0) {
            return "None";
        }
        std::string name = state.unit_name ? state.unit_name(unit) : std::string();
        return name.empty() ? "Unit " + std::to_string(unit) : name;
    }

    // --- Panes
    void sequence();
    void effects(std::size_t index, std::uint32_t camera);
    void camera_rows(std::size_t index, const studio::CameraRig& camera);
    void lens_rows(std::size_t index, const studio::CameraRig& camera);
    void world_rows(std::size_t index);
    void clip_rows(std::size_t index);
    void unit_row(const char* title, std::uint32_t clip, const studio::CameraRig& camera, bool focus);

    // Done after the frame's edits: these edit the film themselves.
    struct ViewClick {
        std::size_t clip = 0;
        std::uint32_t camera = 0; // 0: none
        double time = 0;
        bool on = false;
    } view_clicked;
    bool add_view_key = false, add_bolt = false;
    bool key_pane(const StudioPick& pick);
    bool cut_pane(const StudioPick& pick);
    void light_pane(std::size_t index, const studio::LightData& light);
    void title_pane(const studio::Title& title);
    void sound_pane(const studio::Sound& sound);
    void unit_rows(std::size_t index);
    bool bolt_pane(const StudioPick& pick);
    void body(const StudioPick& pick);
};

void Pane::sequence() {
    const studio::Project& project = state.project;
    const bool upright_now = project.height > project.width;
    const std::uint32_t shorter = std::min(project.width, project.height);
    int size = -1;
    for (int i = 0; i < static_cast<int>(std::size(kSizes)); ++i) {
        if (kSizes[i][1] == shorter) {
            size = i;
        }
    }
    bool upright = upright_now;
    bool resized = kit.segmented("size", line(40), kSizeNames, size);
    UiRect r = line();
    label(r, "Upright");
    resized |= kit.toggle("upright", {r.x1 - 54, r.y0 + 4, r.x1, r.y1 - 4}, upright);
    if (resized) {
        const std::size_t at = static_cast<std::size_t>(std::clamp(size, 0, 3));
        std::uint32_t wide = kSizes[at][0], high = kSizes[at][1];
        if (size < 0) {
            wide = std::max(project.width, project.height);
            high = shorter;
        }
        if (upright) {
            std::swap(wide, high);
        }
        edit("Film size", {}, [wide, high](studio::Project& p) {
            p.width = wide;
            p.height = high;
        });
    }
    int fps = -1;
    for (int i = 0; i < static_cast<int>(std::size(kFrameRates)); ++i) {
        if (kFrameRates[i] == project.fps) {
            fps = i;
        }
    }
    r = line(40);
    label(r, "FPS");
    if (kit.segmented("fps", {r.x0 + 60, r.y0, r.x1, r.y1}, kFrameRateNames, fps) && fps >= 0) {
        const std::uint32_t rate = kFrameRates[static_cast<std::size_t>(fps)];
        edit("Frame rate", {}, [rate](studio::Project& p) { p.fps = rate; });
    }

}

void Pane::clip_rows(std::size_t index) {
    const studio::Clip& clip = state.project.clips[index];
    const std::uint32_t id = clip.id;
    const auto change = [this, id](std::string what, std::string merge,
                                   std::function<void(studio::Clip&)> with) {
        edit(std::move(what), std::move(merge), [id, with = std::move(with)](studio::Project& p) {
            if (studio::Clip* c = studio::find_clip(p, id)) {
                with(*c);
            }
        });
    };
    std::string name = clip.name;
    field("name", name, "Name", 80);
    if (name != clip.name) {
        change("Rename clip", "clip-name/" + std::to_string(id),
               [name](studio::Clip& c) { c.name = name; });
    }
    value(kSpeed, {id, 0, 0, {}}, clip_time(index), 1);
    float tail = static_cast<float>(clip.tail);
    if (plain("End freeze", tail, 0, 30, "%.1f s", 0.1f)) {
        change("End freeze", "tail/" + std::to_string(id),
               [tail](studio::Clip& c) { c.tail = static_cast<double>(tail); });
    }
    int transition = static_cast<int>(clip.transition.kind);
    if (kit.segmented("transition", line(40), kTransitions, transition)) {
        const auto kind = static_cast<studio::TransitionKind>(transition);
        change("Transition", {}, [kind](studio::Clip& c) { c.transition.kind = kind; });
    }
    if (clip.transition.kind != studio::TransitionKind::Cut) {
        float seconds = clip.transition.seconds;
        if (plain("Duration", seconds, 0.1f, 5, "%.1f s", 0.1f)) {
            change("Transition", "transition/" + std::to_string(id),
                   [seconds](studio::Clip& c) { c.transition.seconds = seconds; });
        }
    }
}

void Pane::world_rows(std::size_t index) {
    const studio::Clip& clip = state.project.clips[index];
    const double time = clip_time(index);
    const bool shown = state.shown.valid && state.shown.view.clip == index;
    const studio::TrackRef ref{clip.id, 0, 0, {}};
    if (section("World")) {
        for (const Spec& spec : kWorld) {
            const std::string_view value_id = spec.id;
            std::optional<float> now =
                shown ? world_value(state.shown.view.overrides, value_id) : std::nullopt;
            if (!now) {
                now = world_value(scene.game, value_id);
            }
            const float neutral = value_id == "world.hour"         ? 12.0f
                                  : value_id == "world.sun_height" ? 45.0f
                                                                   : 0.0f;
            value(spec, ref, time, now.value_or(neutral), now.has_value());
            if (value_id == "world.wetness") {
                flag("Puddles", {clip.id, 0, 0, "world.puddles"}, time, scene.game.puddles.value_or(true));
            }
        }
        if (button("Lightning")) {
            add_bolt = true;
        }
    }
    if (section("Colour", false)) {
        const std::optional<model::LookValues> picture =
            shown && state.shown.view.overrides.look ? state.shown.view.overrides.look : scene.game.look;
        for (std::size_t i = 0; i < std::size(kLookList); ++i) {
            if (const auto param = model::find_look_param(kLookList[i])) {
                look_value(kLookNames[i], *param, ref, time, picture);
            }
        }
    }
    if (!clip.lights.empty() && section("Lights", false)) {
        for (std::size_t i = 0; i < clip.lights.size(); ++i) {
            const std::string title =
                std::string(clip.lights[i].spot ? "Spot " : "Point ") + std::to_string(i + 1);
            kit.push_id(i + 1000);
            if (button(title)) {
                state.pick = {};
                state.pick.kind = StudioPick::Kind::Light;
                state.pick.clip = clip.id;
                state.pick.item = clip.lights[i].id;
            }
            kit.pop_id();
        }
    }
}

// Everything of the clip at the playhead: its camera, lens, world and speed.
void Pane::effects(std::size_t index, std::uint32_t wanted) {
    const studio::Clip& clip = state.project.clips[index];
    const double time = clip_time(index);
    if (wanted == 0 && !clip.cameras.empty()) {
        wanted = clip.cameras.front().id;
        for (const studio::CameraCut& cut : clip.cuts) {
            if (cut.time <= time) wanted = cut.camera;
        }
    }
    const studio::CameraRig* camera = nullptr;
    if (clip.cameras.size() > 1) {
        const UiRect r = line(34);
        const float w = r.width() / static_cast<float>(clip.cameras.size());
        for (std::size_t i = 0; i < clip.cameras.size(); ++i) {
            const studio::CameraRig& c = clip.cameras[i];
            const float x = r.x0 + static_cast<float>(i) * w;
            kit.push_id(i);
            if (kit.button(c.name.empty() ? "Camera " + std::to_string(i + 1) : c.name, {x, r.y0, x + w - 4, r.y1},
                           c.id == wanted ? km::Look::Main : km::Look::Plain)) {
                state.pick = {};
                state.pick.kind = StudioPick::Kind::Camera;
                state.pick.clip = clip.id;
                state.pick.camera = c.id;
            }
            kit.pop_id();
        }
    }
    for (const studio::CameraRig& c : clip.cameras) {
        if (c.id == wanted) camera = &c;
    }
    if (camera) {
        if (section("Camera")) camera_rows(index, *camera);
        lens_rows(index, *camera);
    }
    world_rows(index);
    unit_rows(index);
    if (section("Clip", false)) clip_rows(index);
    if (section("Sequence", false)) sequence();
}

void Pane::camera_rows(std::size_t index, const studio::CameraRig& camera) {
    const std::uint32_t clip = state.project.clips[index].id, id = camera.id;
    const double time = clip_time(index);
    const auto change = [this, clip, id](std::string what, std::string merge,
                                         std::function<void(studio::CameraRig&)> with) {
        edit(std::move(what), std::move(merge), [clip, id, with = std::move(with)](studio::Project& p) {
            studio::Clip* c = studio::find_clip(p, clip);
            if (studio::CameraRig* rig = c ? studio::find_camera(*c, id) : nullptr) {
                with(*rig);
            }
        });
    };
    const studio::TrackRef ref{clip, id, 0, {}};
    const auto track = [&ref](const char* value_id) {
        studio::TrackRef out = ref;
        out.id = value_id;
        return out;
    };

    std::string name = camera.name;
    field("name", name, "Name", 80);
    if (name != camera.name) {
        change("Rename camera", "camera-name/" + std::to_string(id),
               [name](studio::CameraRig& c) { c.name = name; });
    }

    const int kind_now = static_cast<int>(camera.kind);
    int top = kind_now < 4 ? kind_now : -1;
    int low = kind_now >= 4 ? kind_now - 4 : -1;
    int picked = -1;
    if (kit.segmented("kind-top", line(40), kKindsTop, top)) {
        picked = top;
    }
    if (kit.segmented("kind-low", line(40), kKindsLow, low)) {
        picked = low + 4;
    }
    if (picked >= 0) {
        const auto kind = static_cast<studio::CameraKind>(picked);
        // From another kind the view stays; back on its path a camera has its keyframes again.
        const studio::Track* position = studio::find_track(camera.tracks, "position");
        const bool place = kind == studio::CameraKind::Path && (!position || position->keys.size() < 2);
        const render::Camera view = view_camera();
        const float focal = view_focal();
        edit("Camera kind", {}, [clip, id, kind, place, view, focal](studio::Project& p) {
            studio::Clip* c = studio::find_clip(p, clip);
            studio::CameraRig* rig = c ? studio::find_camera(*c, id) : nullptr;
            if (!rig) {
                return;
            }
            rig->kind = kind;
            if (place) {
                place_view(p, clip, id, view, focal);
            }
        });
    }

    if (camera.kind != studio::CameraKind::Path) {
        unit_row("Unit", clip, camera, false);
    }
    // The view itself: moved in the monitor.
    if (camera.kind != studio::CameraKind::Cinematic) {
        const bool on = view_animated(state, clip, camera);
        const UiRect r = line(32);
        kit.push_id("view");
        if (stopwatch(r, on)) {
            view_clicked = {index, id, time, !on};
        }
        label(r, "Position");
        const Vec3 eye = view_camera().eye();
        char place[64]{};
        std::snprintf(place, sizeof place, "%.0f, %.0f, %.0f", static_cast<double>(eye.x / kUnit),
                      static_cast<double>(eye.y / kUnit), static_cast<double>(eye.z / kUnit));
        const UiRect box = value_part(r);
        kit.text({box.x0, box.y0, box.x1 - 8, box.y1}, place,
                 {.size = 16, .face = km::Face::Strong, .h = km::HAlign::Right});
        if (on) {
            std::vector<studio::TrackRef> refs;
            for (const std::string& track_id : view_tracks(camera)) refs.push_back(track(track_id.c_str()));
            if (walk(r, refs, time)) {
                bool here = false;
                for (const double t : times_of(refs)) here = here || std::abs(t - time) <= studio::kSameTime;
                if (!here) {
                    add_view_key = true;
                } else if (times_of(refs).size() > refs.size()) {
                    edit("Remove keyframe", {}, [refs, time](studio::Project& p) {
                        for (const studio::TrackRef& t : refs) {
                            const studio::Track* had = studio_track(p, t);
                            if (had && had->keys.size() > 1) studio::remove_key(p, t, time);
                        }
                    });
                }
            }
        }
        kit.pop_id();
    }

    value(kHandheld, ref, time, camera.handheld);
    UiRect r = line();
    label(r, "Variation");
    const int by = kit.stepper("seed", {r.x0 + 112, r.y0, r.x1, r.y1}, std::to_string(camera.seed));
    if (by != 0 && (by > 0 || camera.seed > 1)) {
        const std::uint32_t seed = by > 0 ? camera.seed + 1 : camera.seed - 1;
        change("Variation", {}, [seed](studio::CameraRig& c) { c.seed = seed; });
    }

    using studio::CameraKind;
    if (camera.kind == CameraKind::Follow || camera.kind == CameraKind::Mounted ||
        camera.kind == CameraKind::Helmet) {
        vector(track("offset"), time, camera.kind);
    }
    if (camera.kind == CameraKind::Follow || camera.kind == CameraKind::LookAt ||
        camera.kind == CameraKind::Orbit) {
        vector(track("target"), time, camera.kind);
    }
    if (camera.kind == CameraKind::Orbit) {
        value(kOrbit[0], ref, time, 0);
        value(kOrbit[1], ref, time, 10 * kUnit);
        value(kOrbit[2], ref, time, 4 * kUnit);
    }
    if (camera.kind == CameraKind::Follow || camera.kind == CameraKind::LookAt ||
        camera.kind == CameraKind::Orbit) {
        value(kRoll, ref, time, 0);
    }

    if (state.project.clips[index].cameras.size() > 1 && button("Remove camera")) {
        edit("Remove camera", {},
             [clip, id](studio::Project& p) { studio::remove_camera(p, clip, id); });
        state.pick = {};
        state.pick.kind = StudioPick::Kind::Clip;
        state.pick.clip = clip;
    }
}

void Pane::unit_row(const char* title, std::uint32_t clip, const studio::CameraRig& camera, bool focus) {
    const std::uint32_t id = camera.id, unit = focus ? camera.focus_unit : camera.unit;
    kit.push_id(title);
    const UiRect r = line(34);
    label(r, title);
    const PickFor wanted = focus ? PickFor::Focus : PickFor::Unit;
    const bool picking = state.ask.pick_unit && pick_for == wanted;
    const UiRect box = value_part(r);
    if (kit.button(picking ? std::string("Click a unit") : unit == 0 ? std::string("Pick") : unit_text(unit),
                   {box.x0, box.y0, r.x1 - 28, box.y1}, picking ? km::Look::Main : km::Look::Plain)) {
        state.ask.pick_unit = !picking;
        state.playing = false;
        pick_for = wanted;
        state.pick = {};
        state.pick.kind = StudioPick::Kind::Camera;
        state.pick.clip = clip;
        state.pick.camera = id;
    }
    if (unit != 0 && kit.icon_button("Clear", {r.x1 - 24, r.y0 + 3, r.x1 - 2, r.y1 - 3}, km::Icon::Cross)) {
        edit("Clear unit", {}, [clip, id, focus](studio::Project& p) {
            studio::Clip* c = studio::find_clip(p, clip);
            if (studio::CameraRig* rig = c ? studio::find_camera(*c, id) : nullptr) {
                (focus ? rig->focus_unit : rig->unit) = 0;
            }
        });
    }
    kit.pop_id();
}

// Units shown otherwise than recorded, for the whole clip.
void Pane::unit_rows(std::size_t index) {
    if (!section("Units", false)) {
        return;
    }
    const studio::Clip& clip = state.project.clips[index];
    const std::uint32_t id = clip.id;
    for (std::size_t i = 0; i < clip.units.size(); ++i) {
        const studio::UnitLook& look = clip.units[i];
        const std::uint32_t unit = look.unit;
        const auto change = [this, id, unit](const char* what, std::function<void(studio::UnitLook&)> with) {
            edit(what, {}, [id, unit, with = std::move(with)](studio::Project& p) {
                if (studio::Clip* c = studio::find_clip(p, id)) {
                    for (studio::UnitLook& l : c->units) {
                        if (l.unit == unit) with(l);
                    }
                }
            });
        };
        kit.push_id(i + 3000);
        UiRect r = line(32);
        kit.text({r.x0, r.y0, r.x1 - 30, r.y1}, unit_text(unit), {.size = 17, .face = km::Face::Strong});
        if (kit.icon_button("Remove", {r.x1 - 24, r.y0 + 3, r.x1 - 2, r.y1 - 3}, km::Icon::Cross)) {
            edit("Remove unit", {}, [id, unit](studio::Project& p) {
                if (studio::Clip* c = studio::find_clip(p, id)) {
                    std::erase_if(c->units, [unit](const studio::UnitLook& l) { return l.unit == unit; });
                }
            });
        }
        r = line(32);
        label(r, "Hide");
        bool hidden = look.hidden;
        if (kit.toggle("hide", {r.x1 - 54, r.y0 + 3, r.x1, r.y1 - 3}, hidden)) {
            change("Hide unit", [hidden](studio::UnitLook& l) { l.hidden = hidden; });
        }
        r = line(40);
        label(r, "Blue lights");
        int blue = static_cast<int>(look.blue);
        if (kit.segmented("blue", {r.x0 + 124, r.y0, r.x1, r.y1}, kBlueNames, blue)) {
            change("Blue lights", [blue](studio::UnitLook& l) { l.blue = static_cast<studio::UnitBlue>(blue); });
        }
        kit.pop_id();
    }
    const bool picking = state.ask.pick_unit && pick_for == PickFor::Look;
    if (button(picking ? "Click a unit" : "Pick unit", picking)) {
        state.ask.pick_unit = !picking;
        state.playing = false;
        pick_for = PickFor::Look;
        state.pick = {};
        state.pick.kind = StudioPick::Kind::Clip;
        state.pick.clip = id;
    }
}

bool Pane::bolt_pane(const StudioPick& pick) {
    const std::size_t index = clip_index(state.project, pick.clip);
    if (index >= state.project.clips.size()) {
        return false;
    }
    const studio::Clip& clip = state.project.clips[index];
    const studio::Bolt* bolt = nullptr;
    for (const studio::Bolt& b : clip.bolts) {
        if (b.seed == pick.item) bolt = &b;
    }
    if (!bolt) {
        return false;
    }
    const std::uint32_t id = clip.id, seed = bolt->seed;
    const std::string merge = "bolt/" + std::to_string(seed);
    const auto change = [this, id, seed, merge](std::function<void(studio::Bolt&)> with) {
        edit("Lightning", merge, [id, seed, with = std::move(with)](studio::Project& p) {
            if (studio::Clip* c = studio::find_clip(p, id)) {
                for (studio::Bolt& b : c->bolts) {
                    if (b.seed == seed) with(b);
                }
                std::stable_sort(c->bolts.begin(), c->bolts.end(),
                                 [](const studio::Bolt& a, const studio::Bolt& b) { return a.time < b.time; });
            }
        });
    };
    heading("Lightning");
    float at = static_cast<float>(bolt->time);
    if (plain("Time", at, 0, std::max(static_cast<float>(studio::clip_duration(clip)), at), "%.2f s",
              1.0f / static_cast<float>(std::max(state.project.fps, 1u)))) {
        change([at](studio::Bolt& b) { b.time = static_cast<double>(at); });
    }
    const Vec3 eye = view_camera().eye();
    const float dx = bolt->position.x - eye.x, dy = bolt->position.y - eye.y;
    float metres = std::max(std::hypot(dx, dy) / kUnit, 1.0f);
    float heading_of = std::atan2(dx, dy) / kRadians;
    if (heading_of < 0) heading_of += 360;
    bool moved = plain("Distance", metres, 100, 4000, "%.0f m", 0, true);
    moved |= plain("Direction", heading_of, 0, 360, "%.0f\xc2\xb0", 1);
    if (moved) {
        const Vec3 to{eye.x + std::sin(heading_of * kRadians) * metres * kUnit,
                      eye.y + std::cos(heading_of * kRadians) * metres * kUnit, bolt->position.z};
        change([to](studio::Bolt& b) { b.position = to; });
    }
    y += 8;
    if (button("Remove")) {
        edit("Remove lightning", {}, [id, seed](studio::Project& p) {
            if (studio::Clip* c = studio::find_clip(p, id)) {
                std::erase_if(c->bolts, [seed](const studio::Bolt& b) { return b.seed == seed; });
            }
        });
        state.pick = {};
    }
    return true;
}

void Pane::lens_rows(std::size_t index, const studio::CameraRig& camera) {
    const std::uint32_t clip = state.project.clips[index].id;
    const double time = clip_time(index);
    const studio::TrackRef ref{clip, camera.id, 0, {}};
    const auto track = [&ref](const char* value_id) {
        studio::TrackRef out = ref;
        out.id = value_id;
        return out;
    };
    const bool shown =
        state.shown.valid && state.shown.view.clip == index && state.shown.view.camera == camera.id;
    const render::Lens lens = shown ? state.shown.view.shot.lens : render::Lens{};
    const auto lens_row = [&](const Spec& spec) { value(spec, ref, time, lens_value(lens, spec.id)); };
    if (section("Lens")) {
        lens_row(kFocal);
        flag("Blur", track("lens.blur"), time, lens.blur);
        lens_row(kStop);
        lens_row(kFocus);
        unit_row("Focus unit", clip, camera, true);
        choice(track("lens.shutter"), time, lens.shutter);
    }
    if (section("Bokeh", false)) {
        choice(track("lens.blades"), time, lens_value(lens, "lens.blades"));
        for (const Spec& spec : kBokeh) {
            lens_row(spec);
        }
    }
    if (section("Lens effects", false)) {
        for (const Spec& spec : kEffects) {
            lens_row(spec);
        }
    }
}

bool Pane::key_pane(const StudioPick& pick) {
    const studio::Project& project = state.project;
    if (pick.track.empty()) { // all keys there: how the way to the next goes
        const std::size_t at = clip_index(project, pick.clip);
        if (at >= project.clips.size()) {
            return false;
        }
        const studio::Clip& clip = project.clips[at];
        std::vector<studio::TrackRef> refs;
        int ease = -1;
        const auto offer = [&](const studio::Track& track) {
            const studio::Key* key = studio_key(&track, pick.time);
            const studio::TrackRef ref{clip.id, pick.camera, 0, track.id};
            if (key && animated(state, ref)) {
                refs.push_back(ref);
                ease = static_cast<int>(key->ease);
            }
        };
        if (pick.camera == 0) {
            offer(clip.speed);
            for (const studio::Track& t : clip.tracks) offer(t);
        } else {
            for (const studio::CameraRig& c : clip.cameras) {
                if (c.id != pick.camera) continue;
                for (const studio::Track& t : c.tracks) offer(t);
            }
        }
        if (refs.empty()) {
            return false;
        }
        const double when = pick.time;
        heading("Keyframe");
        int first = ease < 3 ? ease : -1, second = ease >= 3 ? ease - 3 : -1, chosen = -1;
        if (kit.segmented("ease-top", line(40), kEasesTop, first)) chosen = first;
        if (kit.segmented("ease-low", line(40), kEasesLow, second)) chosen = second + 3;
        if (chosen >= 0) {
            edit("Easing", {}, [refs, when, chosen](studio::Project& p) {
                for (const studio::TrackRef& ref : refs) {
                    if (const studio::Key* key = studio_key(studio_track(p, ref), when)) {
                        studio::Key next = *key;
                        next.ease = static_cast<studio::Ease>(chosen);
                        studio::set_key(p, ref, next);
                    }
                }
            });
        }
        effects(at, pick.camera);
        return true;
    }
    studio::TrackRef ref{pick.clip, pick.camera, 0, pick.track};
    double length = 0;
    std::size_t index = project.clips.size();
    if (pick.track == "volume") {
        const studio::Sound* sound = find_sound(project, pick.item);
        if (!sound) {
            return false;
        }
        ref = {0, 0, pick.item, pick.track};
        length = std::max(sound->length, studio::film_duration(project) - sound->start);
    } else {
        index = clip_index(project, pick.clip);
        if (index >= project.clips.size()) {
            return false;
        }
        length = studio::clip_duration(project.clips[index]);
    }
    const studio::Track* track = studio_track(project, ref);
    const studio::Key* key = studio_key(track, pick.time);
    const auto info = studio::value_info(pick.track);
    if (!key || !info) {
        return false;
    }
    const double time = key->time;
    const studio::Value now = key->value;

    heading("Keyframe");
    float at = static_cast<float>(time);
    const float lo = std::min(0.0f, at), hi = std::max(static_cast<float>(length), at);
    const float frame = 1.0f / static_cast<float>(std::max(project.fps, 1u));
    if (plain("Time", at, lo, std::max(hi, lo + frame), "%.2f s", frame)) {
        const double to = static_cast<double>(at);
        // Onto another key it would take its place.
        if (!studio_key(track, to)) {
            edit("Move key", "move-key",
                 [ref, time, to](studio::Project& p) { studio::move_key(p, ref, time, to); });
            state.pick.time = to;
        }
    }
    const int ease = static_cast<int>(key->ease);
    int top = ease < 3 ? ease : -1;
    int low = ease >= 3 ? ease - 3 : -1;
    int picked = -1;
    if (kit.segmented("ease-top", line(40), kEasesTop, top)) {
        picked = top;
    }
    if (kit.segmented("ease-low", line(40), kEasesLow, low)) {
        picked = low + 3;
    }
    if (picked >= 0) {
        studio::Key next = *key;
        next.ease = static_cast<studio::Ease>(picked);
        edit("Easing", {}, [ref, next](studio::Project& p) { studio::set_key(p, ref, next); });
    }

    const std::string_view id = pick.track;
    if (id == "lens.blur") {
        flag("Blur", ref, time, false);
    } else if (id == "world.puddles") {
        flag("Puddles", ref, time, scene.game.puddles.value_or(true));
    } else if (id == "lens.blades" || id == "lens.shutter") {
        choice(ref, time, now[0]);
    } else if (id == "offset" || id == "target") {
        const studio::Clip& clip = project.clips[index];
        studio::CameraKind kind = studio::CameraKind::Follow;
        for (const auto& camera : clip.cameras) {
            if (camera.id == pick.camera) {
                kind = camera.kind;
            }
        }
        vector(ref, time, kind);
    } else if (id == "position" || (id.starts_with("light.") && id.ends_with(".position"))) {
        static constexpr const char* kAxes[] = {"X", "Y", "Z"};
        for (std::size_t c = 0; c < 3; ++c) {
            kit.push_id(c);
            const UiRect r = line();
            label(r, kAxes[c]);
            const int by = kit.stepper("axis", {r.x0 + 112, r.y0, r.x1, r.y1},
                                       number(now[c] / kUnit, "%.1f m"));
            if (by != 0) {
                studio::Value next = now;
                next[c] += static_cast<float>(by) * 0.5f * kUnit;
                write(ref, time, next);
            }
            kit.pop_id();
        }
    } else if (id == "orientation") {
        if (button("From view")) {
            const render::Quat q = view_camera().orientation;
            write(ref, time, {q.x, q.y, q.z, q.w});
        }
    } else if (id.starts_with("light.") && id.ends_with(".on")) {
        flag("On", ref, time, true);
    } else if (id.starts_with("light.")) {
        const Spec spec{"Strength", pick.track.c_str(), 0, 10, 1, "%.2f"};
        value(spec, ref, time, now[0]);
    } else if (id.starts_with("look.")) {
        if (const auto param = model::find_look_param(id.substr(5))) {
            const char* name = "Value";
            for (std::size_t i = 0; i < std::size(kLookList); ++i) {
                if (id.substr(5) == kLookList[i]) {
                    name = kLookNames[i];
                }
            }
            studio::TrackRef base = ref;
            base.id.clear();
            look_value(name, *param, base, time, std::nullopt);
        }
    } else if (const Spec* spec = spec_for(id)) {
        value(*spec, ref, time, now[0]);
    }

    y += 8;
    if (button("Delete")) {
        if (track->keys.size() == 1) {
            drop(ref);
        } else {
            edit("Remove key", {},
                 [ref, time](studio::Project& p) { studio::remove_key(p, ref, time); });
        }
        state.pick = {};
    }
    return true;
}

bool Pane::cut_pane(const StudioPick& pick) {
    const std::size_t index = clip_index(state.project, pick.clip);
    if (index >= state.project.clips.size()) {
        return false;
    }
    const studio::Clip& clip = state.project.clips[index];
    const studio::CameraCut* cut = nullptr;
    for (const studio::CameraCut& c : clip.cuts) {
        if (std::abs(c.time - pick.time) <= studio::kSameTime) {
            cut = &c;
        }
    }
    if (!cut) {
        return false;
    }
    const std::uint32_t id = clip.id;
    const double time = cut->time;
    heading("Cut");
    const UiRect r = line();
    label(r, "Time");
    kit.text(r, number(static_cast<float>(time), "%.2f s"), {.size = 17, .h = km::HAlign::Right});
    for (std::size_t i = 0; i < clip.cameras.size(); ++i) {
        const studio::CameraRig& camera = clip.cameras[i];
        const std::uint32_t camera_id = camera.id;
        kit.push_id(i);
        if (button(camera.name.empty() ? std::string_view("Camera") : std::string_view(camera.name),
                   camera_id == cut->camera)) {
            edit("Cut", {}, [id, time, camera_id](studio::Project& p) {
                studio::set_cut(p, id, time, camera_id);
            });
        }
        kit.pop_id();
    }
    y += 8;
    if (button("Remove")) {
        edit("Remove cut", {}, [id, time](studio::Project& p) { studio::remove_cut(p, id, time); });
        state.pick = {};
    }
    return true;
}

void Pane::light_pane(std::size_t index, const studio::LightData& light) {
    const std::uint32_t clip = state.project.clips[index].id, id = light.id;
    const double time = clip_time(index);
    const auto change = [this, clip, id](std::string what, std::string merge,
                                         std::function<void(studio::LightData&)> with) {
        edit(std::move(what), std::move(merge), [clip, id, with = std::move(with)](studio::Project& p) {
            if (studio::Clip* c = studio::find_clip(p, clip)) {
                for (studio::LightData& l : c->lights) {
                    if (l.id == id) {
                        with(l);
                    }
                }
            }
        });
    };
    const std::string merge = "light/" + std::to_string(id) + "/";

    heading("Light");
    int kind = light.spot ? 1 : 0;
    if (kit.segmented("kind", line(40), kLightKinds, kind)) {
        const bool spot = kind == 1;
        change("Light kind", {}, [spot](studio::LightData& l) { l.spot = spot; });
    }
    bool on = light.on;
    UiRect r = line();
    label(r, "On");
    if (kit.toggle("on", {r.x1 - 54, r.y0 + 4, r.x1, r.y1 - 4}, on)) {
        change("Light", {}, [on](studio::LightData& l) { l.on = on; });
    }

    // The colour holds the strength: its largest channel.
    const float largest = std::max({light.color.x, light.color.y, light.color.z});
    const float strength = largest > 0 ? largest : 1.0f;
    const std::array<float, 3> hue{light.color.x / strength, light.color.y / strength,
                                   light.color.z / strength};
    static constexpr const char* kChannels[] = {"Red", "Green", "Blue"};
    for (std::size_t c = 0; c < 3; ++c) {
        float v = hue[c];
        if (plain(kChannels[c], v, 0, 1, "%.2f")) {
            std::array<float, 3> next = hue;
            next[c] = v;
            const Vec3 colour{next[0] * strength, next[1] * strength, next[2] * strength};
            change("Light colour", merge + "colour", [colour](studio::LightData& l) { l.color = colour; });
        }
    }
    float wanted = strength;
    if (plain("Strength", wanted, 0.1f, 50, "%.1f", 0, true)) {
        const Vec3 colour{hue[0] * wanted, hue[1] * wanted, hue[2] * wanted};
        change("Light strength", merge + "strength",
               [colour](studio::LightData& l) { l.color = colour; });
    }
    float metres = light.range / kUnit;
    if (plain("Range", metres, 1, 200, "%.0f m", 0, true)) {
        const float range = metres * kUnit;
        change("Light range", merge + "range", [range](studio::LightData& l) { l.range = range; });
    }
    if (light.spot) {
        float cone = std::acos(std::clamp(light.cone_cos, -1.0f, 1.0f)) / kRadians;
        if (plain("Cone", cone, 5, 80, "%.0f\xc2\xb0", 1)) {
            const float cosine = std::cos(cone * kRadians);
            change("Light cone", merge + "cone", [cosine](studio::LightData& l) { l.cone_cos = cosine; });
        }
    }

    if (button("Here")) {
        const render::Camera camera = view_camera();
        const Vec3 position = camera.eye(), direction = camera.forward();
        studio::TrackRef ref{clip, 0, 0, "light." + std::to_string(id) + ".position"};
        const studio::Track* track = studio_track(state.project, ref);
        if (track && !track->keys.empty()) {
            write(ref, time, as_value(position));
        }
        change("Move light", {}, [position, direction](studio::LightData& l) {
            l.position = position;
            l.direction = direction;
        });
    }
    y += 8;
    if (button("Remove")) {
        edit("Remove light", {}, [clip, id](studio::Project& p) {
            studio::Clip* c = studio::find_clip(p, clip);
            if (!c) {
                return;
            }
            std::erase_if(c->lights, [id](const studio::LightData& l) { return l.id == id; });
            const std::string prefix = "light." + std::to_string(id) + ".";
            std::erase_if(c->tracks,
                          [&prefix](const studio::Track& t) { return t.id.starts_with(prefix); });
        });
        state.pick = {};
    }
}

void Pane::title_pane(const studio::Title& title) {
    const std::uint32_t id = title.id;
    const auto change = [this, id](const char* what, std::function<void(studio::Title&)> with) {
        edit(what, std::string(what) + "/" + std::to_string(id),
             [id, with = std::move(with)](studio::Project& p) {
                 for (studio::Title& t : p.titles) {
                     if (t.id == id) {
                         with(t);
                     }
                 }
             });
    };

    heading("Title");
    std::string text = title.text;
    field("text", text, "Text", 200);
    if (text != title.text) {
        change("Title text", [text](studio::Title& t) { t.text = text; });
    }
    float x = title.x, at_y = title.y, size = title.size;
    if (plain("Across", x, 0, 1, "%.2f")) {
        change("Title position", [x](studio::Title& t) { t.x = x; });
    }
    if (plain("Down", at_y, 0, 1, "%.2f")) {
        change("Title position", [at_y](studio::Title& t) { t.y = at_y; });
    }
    if (plain("Size", size, 0.02f, 0.2f, "%.3f")) {
        change("Title size", [size](studio::Title& t) { t.size = size; });
    }
    const float length = static_cast<float>(
        std::max({studio::film_duration(state.project), title.end, 1.0}));
    float start = static_cast<float>(title.start), end = static_cast<float>(title.end);
    if (plain("Start", start, 0, length, "%.1f s", 0.1f)) {
        change("Title time", [start](studio::Title& t) {
            const double long_as = t.end - t.start;
            t.start = static_cast<double>(start);
            t.end = t.start + long_as;
        });
    }
    if (plain("End", end, 0, length, "%.1f s", 0.1f)) {
        change("Title time",
               [end](studio::Title& t) { t.end = std::max(static_cast<double>(end), t.start + 0.1); });
    }
    float fade_in = title.fade_in, fade_out = title.fade_out;
    if (plain("Fade in", fade_in, 0, 3, "%.1f s", 0.1f)) {
        change("Title fade", [fade_in](studio::Title& t) { t.fade_in = fade_in; });
    }
    if (plain("Fade out", fade_out, 0, 3, "%.1f s", 0.1f)) {
        change("Title fade", [fade_out](studio::Title& t) { t.fade_out = fade_out; });
    }
    y += 8;
    if (button("Remove")) {
        edit("Remove title", {}, [id](studio::Project& p) {
            std::erase_if(p.titles, [id](const studio::Title& t) { return t.id == id; });
        });
        state.pick = {};
    }
}

void Pane::sound_pane(const studio::Sound& sound) {
    const std::uint32_t id = sound.id;
    const auto change = [this, id](const char* what, std::function<void(studio::Sound&)> with) {
        edit(what, std::string(what) + "/" + std::to_string(id),
             [id, with = std::move(with)](studio::Project& p) {
                 for (studio::Sound& s : p.sounds) {
                     if (s.id == id) {
                         with(s);
                     }
                 }
             });
    };

    heading("Sound");
    const std::size_t slash = sound.file.find_last_of("/\\");
    kit.text(line(28),
             slash == std::string::npos ? std::string_view(sound.file)
                                        : std::string_view(sound.file).substr(slash + 1),
             {.size = 17});
    const float film_length = static_cast<float>(
        std::max({studio::film_duration(state.project), sound.start, 1.0}));
    float start = static_cast<float>(sound.start), offset = static_cast<float>(sound.offset);
    float length = static_cast<float>(sound.length);
    if (plain("Start", start, 0, film_length, "%.1f s", 0.1f)) {
        change("Sound start", [start](studio::Sound& s) { s.start = static_cast<double>(start); });
    }
    if (plain("Offset", offset, 0, std::max(600.0f, offset), "%.1f s", 0.1f)) {
        change("Sound offset", [offset](studio::Sound& s) { s.offset = static_cast<double>(offset); });
    }
    // 0: to the file's end.
    if (plain("Length", length, 0, std::max(600.0f, length), "%.1f s", 0.1f)) {
        change("Sound length", [length](studio::Sound& s) { s.length = static_cast<double>(length); });
    }
    value(kVolume, {0, 0, id, {}}, std::max(state.time - sound.start, 0.0), 1);
    y += 8;
    if (button("Remove")) {
        edit("Remove sound", {}, [id](studio::Project& p) {
            std::erase_if(p.sounds, [id](const studio::Sound& s) { return s.id == id; });
        });
        state.pick = {};
    }
}

// What is picked, else the clip at the playhead.
void Pane::body(const StudioPick& pick) {
    using Kind = StudioPick::Kind;
    const studio::Project& project = state.project;
    const std::size_t index = clip_index(project, pick.clip);
    const bool has_clip = index < project.clips.size();
    switch (pick.kind) {
    case Kind::None:
    case Kind::Clip: break;
    case Kind::Camera:
        if (has_clip) {
            for (const auto& camera : project.clips[index].cameras) {
                if (camera.id == pick.camera) {
                    return effects(index, camera.id);
                }
            }
        }
        break;
    case Kind::Key:
        if (key_pane(pick)) {
            return;
        }
        break;
    case Kind::Cut:
        if (cut_pane(pick)) {
            return;
        }
        break;
    case Kind::Light:
        if (has_clip) {
            for (const auto& light : project.clips[index].lights) {
                if (light.id == pick.item) {
                    return light_pane(index, light);
                }
            }
        }
        break;
    case Kind::Title:
        for (const auto& title : project.titles) {
            if (title.id == pick.item) {
                return title_pane(title);
            }
        }
        break;
    case Kind::Bolt:
        if (bolt_pane(pick)) {
            return;
        }
        break;
    case Kind::Sound:
        if (const studio::Sound* sound = find_sound(project, pick.item)) {
            return sound_pane(*sound);
        }
        break;
    }
    if (project.clips.empty()) {
        return sequence();
    }
    effects(has_clip && !state.playing ? index : clip_at(project, state.time), 0);
}

} // namespace

struct StudioInspector::Data {
    std::vector<Edit> edits;
    Hot hot;
    PickFor pick_for = PickFor::Unit;
    float press_x = -1, press_y = -1;
};

void StudioInspector::draw(km::Kit& kit, StudioState& state, const UiRect& area, const StudioScene& scene) {
    if (!data_) {
        data_ = std::make_shared<Data>();
    }
    Data& data = *data_;

    // The click in the picture that answers "Pick".
    if (state.ask.pick_unit) {
        const km::Input& in = kit.input();
        if (in.left_pressed) {
            data.press_x = in.mouse_x;
            data.press_y = in.mouse_y;
        }
        const bool for_look = data.pick_for == PickFor::Look;
        if (for_look ? state.pick.clip == 0 : state.pick.camera == 0) {
            state.ask.pick_unit = false;
        } else if (in.left_released && data.press_x >= 0) {
            const bool still =
                std::hypot(in.mouse_x - data.press_x, in.mouse_y - data.press_y) <= kClickSlop * kit.scale();
            const bool in_picture =
                scene.picture.contains(in.mouse_x, in.mouse_y);
            data.press_x = -1;
            const auto unit = still && in_picture && scene.unit_at ? scene.unit_at(in.mouse_x, in.mouse_y)
                                                                   : std::nullopt;
            if (unit) {
                const std::uint32_t clip = state.pick.clip, camera = state.pick.camera, picked = *unit;
                const bool focus = data.pick_for == PickFor::Focus;
                state.edit("Pick unit", {}, [clip, camera, picked, focus, for_look](studio::Project& p) {
                    studio::Clip* c = studio::find_clip(p, clip);
                    if (for_look) {
                        if (c && std::none_of(c->units.begin(), c->units.end(),
                                              [picked](const studio::UnitLook& l) { return l.unit == picked; })) {
                            c->units.push_back({picked, false, studio::UnitBlue::Recorded});
                        }
                        return;
                    }
                    if (studio::CameraRig* rig = c ? studio::find_camera(*c, camera) : nullptr) {
                        (focus ? rig->focus_unit : rig->unit) = picked;
                    }
                });
                state.ask.pick_unit = false;
            }
        }
    } else {
        data.press_x = -1;
    }

    kit.fill(area, km::color::kPanel, 0);
    const StudioPick pick = state.pick;
    // The clip's values keep their place whatever of it is picked.
    const bool of_clip = pick.kind == StudioPick::Kind::None || pick.kind == StudioPick::Kind::Clip ||
                         pick.kind == StudioPick::Kind::Camera ||
                         (pick.kind == StudioPick::Kind::Key && pick.track.empty());
    const std::string id =
        of_clip ? std::string("effects")
                : "effects/" + std::to_string(static_cast<int>(pick.kind)) + "/" + std::to_string(pick.item) + "/" + pick.track;
    const UiRect view{area.x0 + 16, area.y0 + 4, area.x1 - 4, area.y1 - 4};
    const float offset = kit.begin_scroll(id, view);
    kit.push_id(id);
    data.edits.clear();
    Pane pane{kit,          state,          scene,     data.edits, data.pick_for, data.hot,
              view.x0,      view.x1 - 16,   view.y0 + offset, {}, false};
    pane.body(pick);
    kit.pop_id();
    kit.end_scroll(pane.y + 8);

    for (const Edit& e : data.edits) {
        state.edit(e.label, e.merge, e.change);
    }
    data.edits.clear();
    if (pane.view_clicked.camera != 0) {
        const auto& v = pane.view_clicked;
        set_view_animated(state, v.clip, v.camera, v.time, v.on);
    }
    if (pane.add_view_key) {
        write_view(state, true);
    }
    if (pane.add_bolt) {
        add_lightning(state);
    }
}

std::pair<float, float> value_range(std::string_view id) {
    if (const Spec* spec = spec_for(id)) {
        return {spec->lo * spec->unit, spec->hi * spec->unit};
    }
    if (id.starts_with("look.")) {
        if (const auto param = model::find_look_param(id.substr(5))) {
            const model::LookParamInfo& info = model::kLookParamInfo[static_cast<std::size_t>(*param)];
            return {info.minimum, info.maximum};
        }
    }
    return {-1e6f, 1e6f};
}

std::string value_text(std::string_view id, float stored) {
    const Spec* spec = spec_for(id);
    return spec ? shown_text(*spec, stored / spec->unit) : number(stored, "%.2f");
}

} // namespace oe::viewer
