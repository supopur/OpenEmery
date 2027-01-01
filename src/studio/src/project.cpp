#include "oe/studio/project.hpp"

#include "oe/model/look.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <utility>

namespace oe::studio {
namespace {

struct Named {
    std::string_view id;
    ValueKind kind;
    int components;
};

constexpr Named kNamed[] = {
    {"speed", ValueKind::Linear, 1},
    {"volume", ValueKind::Linear, 1},
    {"position", ValueKind::Position, 3},
    {"orientation", ValueKind::Rotation, 4},
    {"roll", ValueKind::Linear, 1},
    {"offset", ValueKind::Position, 3},
    {"target", ValueKind::Position, 3},
    {"orbit.angle", ValueKind::Linear, 1},
    {"orbit.radius", ValueKind::Linear, 1},
    {"orbit.height", ValueKind::Linear, 1},
    {"shake.handheld", ValueKind::Linear, 1},
    {"lens.focal", ValueKind::Log, 1},
    {"lens.blur", ValueKind::Step, 1},
    {"lens.f_stop", ValueKind::Log, 1},
    {"lens.focus", ValueKind::Log, 1},
    {"lens.blades", ValueKind::Step, 1},
    {"lens.blade_turn", ValueKind::Linear, 1},
    {"lens.squeeze", ValueKind::Linear, 1},
    {"lens.cat_eye", ValueKind::Linear, 1},
    {"lens.tilt_shift", ValueKind::Linear, 1},
    {"lens.tilt_centre", ValueKind::Linear, 1},
    {"lens.tilt_width", ValueKind::Linear, 1},
    {"lens.shutter", ValueKind::Linear, 1},
    {"lens.aberration", ValueKind::Linear, 1},
    {"lens.distortion", ValueKind::Linear, 1},
    {"lens.flare", ValueKind::Linear, 1},
    {"world.hour", ValueKind::Linear, 1},
    {"world.sun_azimuth", ValueKind::Azimuth, 1},
    {"world.sun_height", ValueKind::Linear, 1},
    {"world.rain", ValueKind::Linear, 1},
    {"world.snow", ValueKind::Linear, 1},
    {"world.storm", ValueKind::Linear, 1},
    {"world.fog", ValueKind::Linear, 1},
    {"world.wind_x", ValueKind::Linear, 1},
    {"world.wind_y", ValueKind::Linear, 1},
    {"world.wetness", ValueKind::Linear, 1},
    {"world.puddles", ValueKind::Step, 1},
    {"world.snow_cover", ValueKind::Linear, 1},
};

void shift(Track& track, double by) {
    for (Key& k : track.keys) k.time -= by;
}

std::uint32_t take_id(Project& project) { return project.next_id++; }

} // namespace

std::optional<ValueInfo> value_info(std::string_view id) {
    for (const Named& n : kNamed) {
        if (n.id == id) return ValueInfo{n.kind, n.components};
    }
    if (id.starts_with("look.")) {
        const auto param = model::find_look_param(id.substr(5));
        if (!param) return std::nullopt;
        const auto& info = model::kLookParamInfo[static_cast<std::size_t>(*param)];
        const ValueKind kind = *param == model::LookParam::Curve ? ValueKind::Step : ValueKind::Linear;
        return ValueInfo{kind, info.components};
    }
    if (id.starts_with("light.")) {
        const std::string_view rest = id.substr(6);
        std::uint32_t light = 0;
        const auto r = std::from_chars(rest.data(), rest.data() + rest.size(), light);
        if (r.ec != std::errc{}) return std::nullopt;
        const std::string_view field(r.ptr, static_cast<std::size_t>(rest.data() + rest.size() - r.ptr));
        if (field == ".on") return ValueInfo{ValueKind::Step, 1};
        if (field == ".position") return ValueInfo{ValueKind::Position, 3};
        if (field == ".strength") return ValueInfo{ValueKind::Linear, 1};
    }
    return std::nullopt;
}

double clip_duration(const Clip& clip) {
    const double length = std::max(clip.out - clip.in, 0.0);
    double reached = 0;
    if (const auto t = time_of_integral(clip.speed, length)) {
        reached = *t;
    } else if (!clip.speed.keys.empty()) {
        reached = std::max(clip.speed.keys.back().time, 0.0); // frozen before `out`: up to the last key
    }
    return std::clamp(reached + std::max(clip.tail, 0.0), 0.0, kMaxClipSeconds);
}

double replay_at(const Clip& clip, double clip_time) {
    const double t = std::max(clip_time, 0.0);
    return std::min(clip.in + speed_integral(clip.speed, t), std::max(clip.out, clip.in));
}

double clip_time_of(const Clip& clip, double replay) {
    const double wanted = std::clamp(replay, clip.in, std::max(clip.out, clip.in)) - clip.in;
    const auto t = time_of_integral(clip.speed, wanted);
    return t ? std::min(*t, clip_duration(clip)) : clip_duration(clip);
}

double crossfade_overlap(const Project& project, std::size_t index) {
    if (index + 1 >= project.clips.size()) return 0;
    const Transition& t = project.clips[index].transition;
    if (t.kind != TransitionKind::Crossfade) return 0;
    const double half = 0.5 * std::min(clip_duration(project.clips[index]),
                                       clip_duration(project.clips[index + 1]));
    return std::clamp(static_cast<double>(t.seconds), 0.0, half);
}

double clip_start(const Project& project, std::size_t index) {
    double start = 0;
    for (std::size_t i = 0; i < index && i < project.clips.size(); ++i) {
        start += clip_duration(project.clips[i]) - crossfade_overlap(project, i);
    }
    return start;
}

double film_duration(const Project& project) {
    if (project.clips.empty()) return 0;
    return clip_start(project, project.clips.size() - 1) + clip_duration(project.clips.back());
}

Clip* find_clip(Project& project, std::uint32_t clip) {
    for (Clip& c : project.clips) {
        if (c.id == clip) return &c;
    }
    return nullptr;
}

const Clip* find_clip(const Project& project, std::uint32_t clip) {
    for (const Clip& c : project.clips) {
        if (c.id == clip) return &c;
    }
    return nullptr;
}

CameraRig* find_camera(Clip& clip, std::uint32_t camera) {
    for (CameraRig& c : clip.cameras) {
        if (c.id == camera) return &c;
    }
    return nullptr;
}

const Track* find_track(const std::vector<Track>& tracks, std::string_view id) {
    for (const Track& t : tracks) {
        if (t.id == id) return &t;
    }
    return nullptr;
}

Track* ensure_track(Project& project, const TrackRef& ref) {
    if (!value_info(ref.id)) return nullptr;
    if (ref.sound != 0) {
        for (Sound& s : project.sounds) {
            if (s.id == ref.sound) return ref.id == "volume" ? &s.volume : nullptr;
        }
        return nullptr;
    }
    Clip* clip = find_clip(project, ref.clip);
    if (!clip) return nullptr;
    std::vector<Track>* tracks = &clip->tracks;
    if (ref.camera != 0) {
        CameraRig* camera = find_camera(*clip, ref.camera);
        if (!camera) return nullptr;
        tracks = &camera->tracks;
    } else if (ref.id == "speed") {
        return &clip->speed;
    }
    for (Track& t : *tracks) {
        if (t.id == ref.id) return &t;
    }
    tracks->push_back({ref.id, {}});
    return &tracks->back();
}

bool set_key(Project& project, const TrackRef& ref, const Key& key) {
    Track* track = ensure_track(project, ref);
    if (!track || !std::isfinite(key.time)) return false;
    for (float v : key.value) {
        if (!std::isfinite(v)) return false;
    }
    insert_key(*track, key);
    return true;
}

bool remove_key(Project& project, const TrackRef& ref, double time) {
    Track* track = ensure_track(project, ref);
    return track && erase_key(*track, time);
}

bool move_key(Project& project, const TrackRef& ref, double from, double to) {
    Track* track = ensure_track(project, ref);
    if (!track || !std::isfinite(to)) return false;
    for (const Key& k : track->keys) {
        if (std::abs(k.time - from) <= kSameTime) {
            Key moved = k;
            moved.time = to;
            erase_key(*track, from);
            insert_key(*track, moved);
            return true;
        }
    }
    return false;
}

std::uint32_t add_clip(Project& project, Clip clip) {
    clip.id = take_id(project);
    clip.speed.id = "speed";
    for (CameraRig& camera : clip.cameras) {
        const std::uint32_t old = camera.id;
        camera.id = take_id(project);
        for (CameraCut& cut : clip.cuts) {
            if (old != 0 && cut.camera == old) cut.camera = camera.id;
        }
    }
    project.clips.push_back(std::move(clip));
    return project.clips.back().id;
}

bool remove_clip(Project& project, std::uint32_t clip) {
    return std::erase_if(project.clips, [clip](const Clip& c) { return c.id == clip; }) > 0;
}

bool move_clip(Project& project, std::uint32_t clip, std::size_t index) {
    for (std::size_t i = 0; i < project.clips.size(); ++i) {
        if (project.clips[i].id != clip) continue;
        Clip moved = std::move(project.clips[i]);
        project.clips.erase(project.clips.begin() + static_cast<std::ptrdiff_t>(i));
        const std::size_t at = std::min(index, project.clips.size());
        project.clips.insert(project.clips.begin() + static_cast<std::ptrdiff_t>(at), std::move(moved));
        return true;
    }
    return false;
}

std::uint32_t split_clip(Project& project, std::uint32_t clip, double clip_time) {
    for (std::size_t i = 0; i < project.clips.size(); ++i) {
        Clip& first = project.clips[i];
        if (first.id != clip) continue;
        const double length = clip_duration(first);
        if (!(clip_time > kSameTime && clip_time < length - kSameTime)) return 0;
        const double replay = replay_at(first, clip_time);
        const double reached = length - std::max(first.tail, 0.0);
        Clip second = first; // camera and light ids are per clip, so they can stay
        second.id = take_id(project);
        second.in = replay;
        second.tail = std::min(std::max(first.tail, 0.0), length - clip_time);
        shift(second.speed, clip_time);
        for (Track& t : second.tracks) shift(t, clip_time);
        for (CameraRig& c : second.cameras) {
            for (Track& t : c.tracks) shift(t, clip_time);
            for (Impact& x : c.impacts) x.time -= clip_time;
        }
        for (CameraCut& c : second.cuts) c.time -= clip_time;
        for (Bolt& b : second.bolts) b.time -= clip_time;
        std::erase_if(second.bolts, [](const Bolt& b) { return b.time < 0; });
        std::erase_if(first.bolts, [clip_time](const Bolt& b) { return b.time >= clip_time; });
        first.out = replay;
        first.tail = 0;
        // Split inside a freeze (or the tail): the first half stands on until the split.
        const auto there = time_of_integral(first.speed, replay - first.in);
        if (there && *there < clip_time) first.tail = clip_time - *there;
        if (clip_time > reached) second.out = second.in;
        first.transition = {};
        project.clips.insert(project.clips.begin() + static_cast<std::ptrdiff_t>(i) + 1, std::move(second));
        return project.clips[i + 1].id;
    }
    return 0;
}

std::uint32_t add_camera(Project& project, std::uint32_t clip, CameraRig camera) {
    Clip* c = find_clip(project, clip);
    if (!c) return 0;
    camera.id = take_id(project);
    c->cameras.push_back(std::move(camera));
    return c->cameras.back().id;
}

bool remove_camera(Project& project, std::uint32_t clip, std::uint32_t camera) {
    Clip* c = find_clip(project, clip);
    if (!c) return false;
    std::erase_if(c->cuts, [camera](const CameraCut& x) { return x.camera == camera; });
    return std::erase_if(c->cameras, [camera](const CameraRig& x) { return x.id == camera; }) > 0;
}

bool set_cut(Project& project, std::uint32_t clip, double time, std::uint32_t camera) {
    Clip* c = find_clip(project, clip);
    if (!c || !find_camera(*c, camera) || !std::isfinite(time)) return false;
    std::erase_if(c->cuts, [time](const CameraCut& x) { return std::abs(x.time - time) <= kSameTime; });
    const auto at = std::lower_bound(c->cuts.begin(), c->cuts.end(), time,
                                     [](const CameraCut& x, double t) { return x.time < t; });
    c->cuts.insert(at, {time, camera});
    return true;
}

bool remove_cut(Project& project, std::uint32_t clip, double time) {
    Clip* c = find_clip(project, clip);
    return c && std::erase_if(c->cuts, [time](const CameraCut& x) {
                    return std::abs(x.time - time) <= kSameTime;
                }) > 0;
}

std::uint32_t add_light(Project& project, std::uint32_t clip, LightData light) {
    Clip* c = find_clip(project, clip);
    if (!c) return 0;
    light.id = take_id(project);
    c->lights.push_back(light);
    return light.id;
}

std::uint32_t add_bolt(Project& project, std::uint32_t clip, Bolt bolt) {
    Clip* c = find_clip(project, clip);
    if (!c) return 0;
    bolt.seed = take_id(project);
    const auto at = std::upper_bound(c->bolts.begin(), c->bolts.end(), bolt.time,
                                     [](double t, const Bolt& b) { return t < b.time; });
    c->bolts.insert(at, bolt);
    return bolt.seed;
}

std::uint32_t add_title(Project& project, Title title) {
    title.id = take_id(project);
    project.titles.push_back(std::move(title));
    return project.titles.back().id;
}

std::uint32_t add_sound(Project& project, Sound sound) {
    sound.id = take_id(project);
    sound.volume.id = "volume";
    project.sounds.push_back(std::move(sound));
    return project.sounds.back().id;
}

} // namespace oe::studio
