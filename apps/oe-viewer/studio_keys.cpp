#include "studio_keys.hpp"

#include "oe/render/math.hpp"
#include "oe/render/shot.hpp"
#include "oe/studio/cinematic.hpp"
#include "oe/studio/shake.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <optional>
#include <string_view>

namespace oe::viewer {
namespace {

using render::operator+;
using render::operator-;
using render::operator*;

constexpr float kRadians = std::numbers::pi_v<float> / 180.0f;
constexpr float kMetre = render::kShotUnitsPerMetre;

const studio::CameraRig* camera_of(const studio::Clip& clip, std::uint32_t id) {
    for (const studio::CameraRig& c : clip.cameras) {
        if (c.id == id) return &c;
    }
    return nullptr;
}

bool in_view(std::string_view id) {
    return id == "position" || id == "orientation" || id == "offset" || id == "target" || id == "roll" ||
           id.starts_with("orbit.");
}

float track_number(const studio::CameraRig& camera, std::string_view id, double t, float fallback) {
    const studio::Track* track = studio::find_track(camera.tracks, id);
    const auto info = studio::value_info(id);
    if (!track || !info) return fallback;
    const auto v = studio::sample(*track, info->kind, t);
    return v ? (*v)[0] : fallback;
}

std::optional<studio::Value> track_value(const studio::CameraRig& camera, std::string_view id, double t) {
    const studio::Track* track = studio::find_track(camera.tracks, id);
    const auto info = studio::value_info(id);
    if (!track || !info) return std::nullopt;
    return studio::sample(*track, info->kind, t);
}

Vec3 track_vector(const studio::CameraRig& camera, std::string_view id, double t, Vec3 fallback) {
    const auto v = track_value(camera, id, t);
    return v ? Vec3{(*v)[0], (*v)[1], (*v)[2]} : fallback;
}

render::Quat conjugate(render::Quat q) { return {-q.x, -q.y, -q.z, q.w}; }

// Degrees around the view axis against an upright view the same way, the turn nearest `around`.
float roll_of(render::Quat orientation, float around) {
    const Vec3 forward = render::rotate(orientation, {0, 0, -1});
    const render::Quat upright = studio::aim_orientation({0, 0, 0}, forward);
    const render::Quat q = conjugate(upright) * orientation;
    const float degrees = 2 * std::atan2(q.z, q.w) / kRadians;
    return around + std::remainder(degrees - around, 360.0f);
}

struct ValueToKey {
    const char* id;
    studio::Value value;
};

studio::Value value3(Vec3 v) { return {v.x, v.y, v.z, 0}; }
studio::Value value4(render::Quat q) { return {q.x, q.y, q.z, q.w}; }

} // namespace

std::string armed_name(const studio::TrackRef& ref) {
    return std::to_string(ref.clip) + "/" + std::to_string(ref.camera) + "/" + std::to_string(ref.sound) + "/" +
           ref.id;
}

const studio::Track* studio_track(const studio::Project& project, const studio::TrackRef& ref) {
    if (ref.sound != 0) {
        for (const studio::Sound& s : project.sounds) {
            if (s.id == ref.sound) return &s.volume;
        }
        return nullptr;
    }
    const studio::Clip* clip = studio::find_clip(project, ref.clip);
    if (!clip) return nullptr;
    if (ref.camera != 0) {
        const studio::CameraRig* camera = camera_of(*clip, ref.camera);
        return camera ? studio::find_track(camera->tracks, ref.id) : nullptr;
    }
    return ref.id == "speed" ? &clip->speed : studio::find_track(clip->tracks, ref.id);
}

const studio::Key* studio_key(const studio::Track* track, double time) {
    if (!track) return nullptr;
    for (const studio::Key& key : track->keys) {
        if (std::abs(key.time - time) <= studio::kSameTime) return &key;
    }
    return nullptr;
}

bool animated(const StudioState& state, const studio::TrackRef& ref) {
    if (ref.camera != 0 && in_view(ref.id)) {
        const studio::Clip* clip = studio::find_clip(state.project, ref.clip);
        const studio::CameraRig* camera = clip ? camera_of(*clip, ref.camera) : nullptr;
        return camera && view_animated(state, ref.clip, *camera);
    }
    const studio::Track* track = studio_track(state.project, ref);
    if (!track || track->keys.empty()) return false;
    return track->keys.size() > 1 || track->keys.front().time > studio::kSameTime ||
           state.armed.contains(armed_name(ref));
}

bool constant(const StudioState& state, const studio::TrackRef& owner, const studio::Track& track) {
    studio::TrackRef ref = owner;
    ref.id = track.id;
    return !animated(state, ref);
}

void put_value(studio::Project& project, const studio::TrackRef& ref, bool animate, double time,
               const studio::Value& value) {
    studio::Track* track = studio::ensure_track(project, ref);
    if (!track) return;
    studio::Key key;
    if (animate) {
        if (const studio::Key* old = studio_key(track, time)) key = *old;
        key.time = time;
    } else {
        track->keys.clear();
    }
    key.value = value;
    studio::set_key(project, ref, key);
}

void drop_track(studio::Project& project, const studio::TrackRef& ref) {
    if (ref.sound != 0) {
        for (studio::Sound& s : project.sounds) {
            if (s.id == ref.sound) s.volume.keys.clear();
        }
        return;
    }
    studio::Clip* clip = studio::find_clip(project, ref.clip);
    if (!clip) return;
    if (ref.camera == 0 && ref.id == "speed") {
        clip->speed.keys.clear();
        return;
    }
    studio::CameraRig* camera = ref.camera != 0 ? studio::find_camera(*clip, ref.camera) : nullptr;
    if (ref.camera != 0 && !camera) return;
    std::erase_if(camera ? camera->tracks : clip->tracks,
                  [&ref](const studio::Track& t) { return t.id == ref.id; });
}

std::vector<std::string> view_tracks(const studio::CameraRig& camera) {
    using studio::CameraKind;
    switch (camera.kind) {
    case CameraKind::Path: return {"position", "orientation"};
    case CameraKind::LookAt:
        if (camera.unit == 0) return {"position", "orientation"};
        return {"position", "target", "roll"};
    case CameraKind::Follow:
        if (camera.unit == 0) return {"position", "orientation"};
        return {"offset", "target", "roll"};
    case CameraKind::Orbit:
        if (camera.unit == 0) return {"position", "orientation"};
        return {"orbit.angle", "orbit.radius", "orbit.height", "target", "roll"};
    case CameraKind::Mounted:
    case CameraKind::Helmet:
        if (camera.unit == 0) return {"position", "orientation"};
        return {"offset", "orientation"};
    case CameraKind::Cinematic: return {"roll"};
    }
    return {};
}

bool view_animated(const StudioState& state, std::uint32_t clip, const studio::CameraRig& camera) {
    bool any = false;
    for (const std::string& id : view_tracks(camera)) {
        const studio::Track* track = studio::find_track(camera.tracks, id);
        if (!track || track->keys.empty()) continue;
        any = true;
        if (track->keys.size() > 1 || track->keys.front().time > studio::kSameTime) return true;
    }
    return any && state.armed.contains(armed_name({clip, camera.id, 0, "view"}));
}

void set_view_animated(StudioState& state, std::size_t index, std::uint32_t id, double time, bool on) {
    if (index >= state.project.clips.size()) return;
    const studio::Clip& clip = state.project.clips[index];
    const studio::CameraRig* camera = camera_of(clip, id);
    if (!camera) return;
    const std::uint32_t clip_id = clip.id;
    std::vector<ValueToKey> values;
    const auto names = view_tracks(*camera);
    for (const std::string& name : names) {
        if (const auto v = track_value(*camera, name, time)) values.push_back({name.c_str(), *v});
    }
    state.edit(on ? "Animate" : "Stop animating", "", [&](studio::Project& p) {
        for (const ValueToKey& v : values) {
            const studio::TrackRef ref{clip_id, id, 0, v.id};
            put_value(p, ref, false, 0, v.value);
            if (on) studio::move_key(p, ref, 0, time);
        }
    });
    const std::string name = armed_name({clip_id, id, 0, "view"});
    if (on) {
        state.armed.insert(name);
    } else {
        state.armed.erase(name);
    }
}

const studio::ClipView& clip_on_screen(const StudioState& state) {
    const studio::FilmFrame& shown = state.shown;
    return shown.next && (state.blended || shown.mix > 0.5f) ? *shown.next : shown.view;
}

bool add_lightning(StudioState& state) {
    if (!state.shown.valid) return false;
    const studio::ClipView& view = clip_on_screen(state);
    if (view.clip >= state.project.clips.size()) return false;
    const studio::Clip& clip = state.project.clips[view.clip];
    const std::uint32_t id = clip.id;
    // To the right and a little behind: what the camera sees is lit from the side.
    constexpr float kAway = 600 * render::kShotUnitsPerMetre;
    const float heading = state.free_camera.yaw() + 2.0f;
    const Vec3 eye = state.free_camera.eye();
    studio::Bolt bolt;
    bolt.time = std::clamp(state.time - studio::clip_start(state.project, view.clip), 0.0,
                           studio::clip_duration(clip));
    bolt.position = {eye.x + std::sin(heading) * kAway, eye.y + std::cos(heading) * kAway, 0};
    std::uint32_t seed = 0;
    state.edit("Lightning", "", [&](studio::Project& p) { seed = studio::add_bolt(p, id, bolt); });
    state.pick = {StudioPick::Kind::Bolt, id, 0, seed, {}, bolt.time};
    return seed != 0;
}

bool camera_on_screen(const StudioState& state, std::size_t& clip, std::uint32_t& camera, double& time) {
    if (!state.shown.valid) return false;
    const studio::ClipView& view = clip_on_screen(state);
    if (view.clip >= state.project.clips.size()) return false;
    clip = view.clip;
    camera = view.camera;
    time = std::clamp(state.time - studio::clip_start(state.project, clip), 0.0,
                      studio::clip_duration(state.project.clips[clip]));
    return camera_of(state.project.clips[clip], camera) != nullptr;
}

bool write_view(StudioState& state, bool key) {
    std::size_t index = 0;
    std::uint32_t id = 0;
    double t = 0;
    if (!camera_on_screen(state, index, id, t)) return false;
    const studio::Clip& clip = state.project.clips[index];
    const studio::CameraRig* camera = camera_of(clip, id);
    std::vector<ValueToKey> values;

    const studio::ClipView* live = nullptr;
    if (state.shown.valid && state.shown.view.clip == index) {
        live = &state.shown.view;
    } else if (state.shown.next && state.shown.next->clip == index) {
        live = &*state.shown.next;
    }
    if (live && live->camera != id) live = nullptr;
    if (state.flying && !live) return false;
    const bool flying = state.flying;

    using studio::CameraKind;
    const CameraKind kind = camera->kind;
    const bool free_standing =
        kind == CameraKind::Path || (kind != CameraKind::Cinematic && camera->unit == 0);
    Vec3 eye = flying ? state.free_camera.eye() : Vec3{};
    render::Quat turned = flying ? state.free_camera.orientation : render::Quat{};
    const float roll = track_number(*camera, "roll", t, 0);

    // The shown pose without its shake.
    std::optional<Vec3> shown_eye;
    render::Quat shown_turn;
    if (live) {
        const float handheld = track_number(*camera, "shake.handheld", t, camera->handheld);
        const studio::Shake shake = studio::shake_at(camera->seed, state.time, handheld,
                                                     studio::impact_strength(camera->impacts, t));
        const render::Quat jolt = render::axis_angle({0, 1, 0}, -shake.yaw) *
                                  render::axis_angle({1, 0, 0}, shake.pitch) *
                                  render::axis_angle({0, 0, 1}, shake.roll);
        shown_turn = render::unit(live->shot.camera.orientation * conjugate(jolt));
        shown_eye = live->shot.camera.eye() -
                    render::rotate(shown_turn, {shake.move.x, shake.move.y, -shake.move.z});
        if (flying) { // it was flown with the shake in it, which comes on top again
            turned = render::unit(turned * conjugate(jolt));
            eye = eye - render::rotate(turned, {shake.move.x, shake.move.y, -shake.move.z});
        }
    }

    const Vec3 ahead = render::rotate(turned, {0, 0, -1});
    const Vec3 offset = track_vector(*camera, "offset", t,
                                     kind == CameraKind::Helmet ? Vec3{0, 0.15f * kMetre, 1.75f * kMetre}
                                     : kind == CameraKind::Mounted
                                         ? Vec3{0, 0, 2.5f * kMetre}
                                         : Vec3{0, -8 * kMetre, 3 * kMetre});
    const Vec3 target = track_vector(*camera, "target", t, {0, 0, 1.2f * kMetre});
    const auto own_value = track_value(*camera, "orientation", t);
    const render::Quat own =
        own_value ? render::unit({(*own_value)[0], (*own_value)[1], (*own_value)[2], (*own_value)[3]})
                  : render::Quat{};

    if (free_standing || kind == CameraKind::LookAt) {
        // Without its unit a camera stands at "position"; Path and a lone LookAt also turn.
        if (flying) {
            values.push_back({"position", value3(eye)});
            if (kind == CameraKind::LookAt && camera->unit != 0) {
                values.push_back({"roll", {roll_of(turned, roll), 0, 0, 0}});
            } else {
                values.push_back({"orientation", value4(turned)});
            }
        } else {
            const auto position = track_value(*camera, "position", t);
            if (shown_eye) {
                values.push_back({"position", value3(*shown_eye)});
            } else if (position) {
                values.push_back({"position", *position});
            }
            if (kind == CameraKind::LookAt && camera->unit != 0) {
                values.push_back({"roll", {roll, 0, 0, 0}});
            } else if (shown_eye) {
                values.push_back({"orientation", value4(shown_turn)});
            } else if (own_value) {
                values.push_back({"orientation", *own_value});
            }
        }
    } else if (kind == CameraKind::Cinematic) {
        values.push_back({"roll", {flying ? roll_of(turned, roll) : roll, 0, 0, 0}});
    } else if (kind == CameraKind::Follow) {
        if (flying) {
            // Where the unit is and how it heads follows from the eye and the way it looks.
            const Vec3 line = target - offset;
            const float length = render::length(line);
            const Vec3 way = render::rotate(shown_turn, {0, 0, -1});
            const float heading = std::atan2(way.y, way.x) - std::atan2(line.y, line.x);
            const render::Quat yaw = render::axis_angle({0, 0, 1}, heading);
            const render::Quat back = conjugate(yaw);
            const Vec3 unit = *shown_eye + way * length - render::rotate(yaw, target);
            const float reach = render::length(unit + render::rotate(yaw, target) - eye);
            values.push_back({"offset", value3(render::rotate(back, eye - unit))});
            values.push_back({"target", value3(render::rotate(back, eye + ahead * reach - unit))});
            values.push_back({"roll", {roll_of(turned, roll), 0, 0, 0}});
        } else {
            values.push_back({"offset", value3(offset)});
            values.push_back({"target", value3(target)});
            values.push_back({"roll", {roll, 0, 0, 0}});
        }
    } else if (kind == CameraKind::Orbit) {
        float angle = track_number(*camera, "orbit.angle", t, 0);
        float radius = track_number(*camera, "orbit.radius", t, 10 * kMetre);
        float height = track_number(*camera, "orbit.height", t, 4 * kMetre);
        float turn = roll;
        if (flying) {
            const float a = angle * kRadians;
            const Vec3 centre = *shown_eye - Vec3{std::sin(a) * radius, std::cos(a) * radius, height};
            const Vec3 to = eye - centre;
            angle += std::remainder(std::atan2(to.x, to.y) / kRadians - angle, 360.0f);
            radius = std::hypot(to.x, to.y);
            height = to.z;
            const float reach = render::length(centre + target - eye);
            values.push_back({"target", value3(eye + ahead * reach - centre)});
            turn = roll_of(turned, roll);
        } else {
            values.push_back({"target", value3(target)});
        }
        values.push_back({"orbit.angle", {angle, 0, 0, 0}});
        values.push_back({"orbit.radius", {radius, 0, 0, 0}});
        values.push_back({"orbit.height", {height, 0, 0, 0}});
        values.push_back({"roll", {turn, 0, 0, 0}});
    } else { // Mounted, Helmet
        if (flying) {
            render::Camera level;
            level.look_along(0, 0);
            const render::Quat body =
                render::unit(shown_turn * conjugate(own) * conjugate(level.orientation));
            const render::Quat back = conjugate(body);
            const Vec3 unit = *shown_eye - render::rotate(body, offset);
            values.push_back({"offset", value3(render::rotate(back, eye - unit))});
            values.push_back(
                {"orientation", value4(render::unit(conjugate(level.orientation) * back * turned))});
        } else {
            values.push_back({"offset", value3(offset)});
            values.push_back({"orientation", value4(own)});
        }
    }

    const std::uint32_t clip_id = clip.id;
    const bool was = view_animated(state, clip_id, *camera);
    state.edit(key ? "Add keyframe" : "Move camera", "", [&](studio::Project& p) {
        for (const ValueToKey& v : values) {
            const studio::TrackRef ref{clip_id, id, 0, v.id};
            put_value(p, ref, was, t, v.value);
            if (key && !was) studio::move_key(p, ref, 0, t); // the stopwatch goes on here
        }
    });
    if (key) state.armed.insert(armed_name({clip_id, id, 0, "view"}));
    return true;
}

} // namespace oe::viewer
