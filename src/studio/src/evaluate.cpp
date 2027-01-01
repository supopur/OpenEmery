#include "oe/studio/evaluate.hpp"

#include "oe/studio/shake.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <numbers>

namespace oe::studio {
namespace {

using namespace oe::render;

constexpr float kMetre = kShotUnitsPerMetre;
constexpr float kRadians = std::numbers::pi_v<float> / 180;

std::optional<Value> value_of(const std::vector<Track>& tracks, std::string_view id, double time) {
    const Track* track = find_track(tracks, id);
    if (!track) return std::nullopt;
    const auto info = value_info(id);
    return info ? sample(*track, info->kind, time) : std::nullopt;
}

float number_of(const std::vector<Track>& tracks, std::string_view id, double time, float fallback) {
    const auto v = value_of(tracks, id, time);
    return v ? (*v)[0] : fallback;
}

Vec3 vector_of(const std::vector<Track>& tracks, std::string_view id, double time, Vec3 fallback) {
    const auto v = value_of(tracks, id, time);
    return v ? Vec3{(*v)[0], (*v)[1], (*v)[2]} : fallback;
}

// The unit now, or where it was last seen since the clip's start.
std::optional<UnitState> seen(const SceneQuery& scene, std::uint32_t id, double replay, double since) {
    if (id == 0) return std::nullopt;
    for (int i = 0; i <= 120; ++i) {
        const double t = replay - 0.25 * i;
        if (i > 0 && t < since) break;
        if (auto state = scene.unit(id, t)) return state;
    }
    return std::nullopt;
}

float heading_of(Quat rotation) {
    const Vec3 f = rotate(rotation, {0, 1, 0});
    return std::atan2(f.x, f.y);
}

// The unit a little smoothed: a following camera lags half a second behind its turns and jolts.
std::optional<UnitState> smoothed(const SceneQuery& scene, std::uint32_t id, double replay, double since) {
    auto now = seen(scene, id, replay, since);
    if (!now) return std::nullopt;
    Vec3 position{};
    float s = 0, c = 0, count = 0;
    for (int i = 0; i < 6; ++i) {
        const auto state = i == 0 ? now : scene.unit(id, replay - 0.1 * i);
        if (!state) continue;
        position = position + state->position;
        const float h = heading_of(state->rotation);
        s += std::sin(h);
        c += std::cos(h);
        count += 1;
    }
    // Position is not delayed, only its jitter in height; heading is the average.
    position = position * (1 / count);
    UnitState out;
    out.position = {now->position.x, now->position.y, position.z};
    out.rotation = axis_angle({0, 0, 1}, -std::atan2(s, c));
    return out;
}

VehicleState vehicle_of(const SceneQuery& scene, std::uint32_t id, double replay, const UnitState& now) {
    VehicleState v;
    v.position = now.position;
    v.heading = heading_of(now.rotation);
    const auto before = scene.unit(id, replay - 0.1);
    if (before) v.speed = length(now.position - before->position) / 0.1f;
    return v;
}

struct Pose {
    Vec3 eye{0, 0, 10 * kMetre};
    Quat orientation;
    std::optional<Vec3> target; // what it looks at, for the focus
    std::optional<float> focal;
};

Pose pose_of(const Clip& clip, const CameraRig& camera, double t, double replay, const SceneQuery& scene) {
    const std::vector<Track>& tracks = camera.tracks;
    Camera level;
    level.look_along(0, 0);
    Camera down;
    down.look_along(0, 0.5f);
    Pose pose;
    pose.eye = vector_of(tracks, "position", t, pose.eye);
    pose.orientation = down.orientation;
    const auto turned = value_of(tracks, "orientation", t);
    const Quat own = turned ? unit({(*turned)[0], (*turned)[1], (*turned)[2], (*turned)[3]}) : Quat{};
    const Vec3 target_offset = vector_of(tracks, "target", t, {0, 0, 1.2f * kMetre});
    const float roll = number_of(tracks, "roll", t, 0) * kRadians;
    const auto aim = [&pose, roll](Vec3 at) {
        pose.target = at;
        pose.orientation = aim_orientation(pose.eye, at) * axis_angle({0, 0, 1}, roll);
    };

    switch (camera.kind) {
    case CameraKind::Path:
        if (turned) pose.orientation = own;
        break;
    case CameraKind::LookAt:
        if (const auto u = seen(scene, camera.unit, replay, clip.in)) {
            aim(u->position + rotate(u->rotation, target_offset));
        } else if (turned) {
            pose.orientation = own;
        }
        break;
    case CameraKind::Follow:
        if (const auto u = smoothed(scene, camera.unit, replay, clip.in)) {
            const Vec3 offset = vector_of(tracks, "offset", t, {0, -8 * kMetre, 3 * kMetre});
            pose.eye = u->position + rotate(u->rotation, offset);
            pose.eye.z = std::max(pose.eye.z, scene.height(pose.eye.x, pose.eye.y) + 0.3f * kMetre);
            aim(u->position + rotate(u->rotation, target_offset));
        }
        break;
    case CameraKind::Orbit: {
        const auto u = seen(scene, camera.unit, replay, clip.in);
        if (!u && !find_track(tracks, "position")) break;
        const Vec3 centre = u ? u->position : pose.eye;
        const float angle = number_of(tracks, "orbit.angle", t, 0) * kRadians;
        const float radius = number_of(tracks, "orbit.radius", t, 10 * kMetre);
        const float height = number_of(tracks, "orbit.height", t, 4 * kMetre);
        pose.eye = {centre.x + std::sin(angle) * radius, centre.y + std::cos(angle) * radius,
                    centre.z + height};
        pose.eye.z = std::max(pose.eye.z, scene.height(pose.eye.x, pose.eye.y) + 0.3f * kMetre);
        aim(centre + target_offset);
        break;
    }
    case CameraKind::Mounted:
    case CameraKind::Helmet:
        if (const auto u = seen(scene, camera.unit, replay, clip.in)) {
            const Vec3 standard = camera.kind == CameraKind::Helmet ? Vec3{0, 0.15f * kMetre, 1.75f * kMetre}
                                                                    : Vec3{0, 0, 2.5f * kMetre};
            pose.eye = u->position + rotate(u->rotation, vector_of(tracks, "offset", t, standard));
            pose.orientation = unit(u->rotation * level.orientation * own);
        }
        break;
    case CameraKind::Cinematic: {
        const CinematicCut cut = cut_at(camera.seed, std::max(t, 0.0));
        const auto now = seen(scene, camera.unit, replay, clip.in);
        if (!now) break;
        const double anchor_replay = replay_at(clip, cut.start);
        const auto anchor = seen(scene, camera.unit, anchor_replay, clip.in);
        const VehicleState current = vehicle_of(scene, camera.unit, replay, *now);
        const VehicleState began = anchor ? vehicle_of(scene, camera.unit, anchor_replay, *anchor) : current;
        const CinematicPose c = cinematic_pose(cut, began, current, t - cut.start, scene);
        pose.eye = c.eye;
        pose.focal = c.focal_mm;
        aim(c.aim);
        break;
    }
    }
    return pose;
}

Lens lens_of(const std::vector<Track>& tracks, double t, std::optional<float> focal) {
    Lens lens;
    const auto n = [&tracks, t](std::string_view id, float fallback) {
        return number_of(tracks, id, t, fallback);
    };
    lens.focal_mm = std::clamp(n("lens.focal", focal.value_or(lens.focal_mm)), kMinFocalMm, kMaxFocalMm);
    lens.blur = n("lens.blur", 0) > 0.5f;
    lens.f_stop = std::clamp(n("lens.f_stop", lens.f_stop), kMinStop, kMaxStop);
    lens.focus = std::max(n("lens.focus", lens.focus), 1.0f);
    const float blades = std::clamp(n("lens.blades", 0), 0.0f, 9.0f);
    lens.blades = blades < 5 ? std::uint8_t{0} : static_cast<std::uint8_t>(std::lround(blades));
    lens.blade_turn = n("lens.blade_turn", 0);
    lens.squeeze = std::clamp(n("lens.squeeze", 1), 1.0f, 2.0f);
    lens.cat_eye = std::clamp(n("lens.cat_eye", 0), 0.0f, 1.0f);
    lens.tilt_shift = std::clamp(n("lens.tilt_shift", 0), 0.0f, 1.0f);
    lens.tilt_centre = std::clamp(n("lens.tilt_centre", lens.tilt_centre), 0.0f, 1.0f);
    lens.tilt_width = std::clamp(n("lens.tilt_width", lens.tilt_width), 0.0f, 1.0f);
    lens.shutter = std::clamp(n("lens.shutter", 0), 0.0f, 1.0f);
    lens.aberration = std::clamp(n("lens.aberration", 0), 0.0f, 1.0f);
    lens.distortion = std::clamp(n("lens.distortion", 0), -1.0f, 1.0f);
    lens.flare = std::clamp(n("lens.flare", 0), 0.0f, 1.0f);
    return lens;
}

std::uint32_t camera_at(const Clip& clip, double t) {
    std::uint32_t id = clip.cameras.empty() ? 0 : clip.cameras.front().id;
    for (const CameraCut& cut : clip.cuts) {
        if (cut.time > t) break;
        id = cut.camera;
    }
    return id;
}

std::optional<float>* world_field(SceneOverrides& o, std::string_view name) {
    if (name == "hour") return &o.hour;
    if (name == "sun_azimuth") return &o.sun_azimuth;
    if (name == "sun_height") return &o.sun_height;
    if (name == "rain") return &o.rain;
    if (name == "snow") return &o.snow;
    if (name == "storm") return &o.storm;
    if (name == "fog") return &o.fog;
    if (name == "wind_x") return &o.wind_x;
    if (name == "wind_y") return &o.wind_y;
    if (name == "wetness") return &o.wetness;
    if (name == "snow_cover") return &o.snow_cover;
    return nullptr;
}

void overrides_of(const Clip& clip, double t, double replay, const SceneQuery& scene, SceneOverrides& out) {
    std::vector<StudioLight> lights = std::move(out.lights); // keeps its room
    lights.clear();
    out = {};
    out.lights = std::move(lights);
    for (const LightData& data : clip.lights) {
        StudioLight& light = out.lights.emplace_back();
        light.on = data.on;
        light.light.type = data.spot ? Light::Type::Spot : Light::Type::Point;
        light.light.position = data.position;
        light.light.direction = data.direction;
        light.light.color = data.color;
        light.light.range = data.range;
        light.light.cone_cos = data.cone_cos;
    }
    for (const Track& track : clip.tracks) {
        const auto info = value_info(track.id);
        if (!info) continue;
        const auto value = sample(track, info->kind, t);
        if (!value) continue;
        const std::string_view id = track.id;
        if (id == "world.puddles") {
            out.puddles = (*value)[0] > 0.5f;
        } else if (id.starts_with("world.")) {
            if (auto* field = world_field(out, id.substr(6))) *field = (*value)[0];
        } else if (id.starts_with("look.")) {
            const auto param = model::find_look_param(id.substr(5));
            if (!param) continue;
            if (!out.look) out.look = scene.base_look(replay);
            const auto& limits = model::kLookParamInfo[static_cast<std::size_t>(*param)];
            model::LookValue& v = out.look->at(*param);
            for (std::size_t c = 0; c < v.size(); ++c) {
                const float given = (*value)[limits.components == 1 ? 0 : c];
                v[c] = std::clamp(given, limits.minimum, limits.maximum);
            }
        } else if (id.starts_with("light.")) {
            std::uint32_t wanted = 0;
            const auto r = std::from_chars(id.data() + 6, id.data() + id.size(), wanted);
            for (std::size_t i = 0; i < clip.lights.size(); ++i) {
                if (clip.lights[i].id != wanted) continue;
                const std::string_view field(r.ptr, static_cast<std::size_t>(id.data() + id.size() - r.ptr));
                StudioLight& light = out.lights[i];
                if (field == ".on") light.on = (*value)[0] > 0.5f;
                if (field == ".position") light.light.position = {(*value)[0], (*value)[1], (*value)[2]};
                if (field == ".strength") {
                    light.light.color = clip.lights[i].color * std::max((*value)[0], 0.0f);
                }
            }
        }
    }
}

} // namespace

Shot make_shot(Vec3 eye, Quat orientation, const Lens& lens) {
    Shot shot;
    shot.lens = lens;
    shot.camera.orientation = unit(orientation);
    shot.camera.distance = std::clamp(lens.focus, 1.0f, 1e6f);
    shot.camera.pivot = eye + shot.camera.forward() * shot.camera.distance;
    shot.camera.fov = fov_from_focal(lens.focal_mm);
    return shot;
}

void evaluate_clip(const Project& project, std::size_t index, double clip_time, double output_time,
                   const SceneQuery& scene, ClipView& out) {
    const Clip& clip = project.clips[index];
    out.clip = index;
    out.clip_time = clip_time;
    out.replay_time = replay_at(clip, clip_time);
    out.camera = camera_at(clip, clip_time);
    out.bolts.clear();
    for (const Bolt& bolt : clip.bolts) {
        const double age = clip_time - bolt.time;
        if (age >= 0 && age < 1) out.bolts.push_back({age, bolt.position, bolt.seed});
    }
    out.units = clip.units;
    overrides_of(clip, clip_time, out.replay_time, scene, out.overrides);

    const CameraRig* camera = nullptr;
    for (const CameraRig& c : clip.cameras) {
        if (c.id == out.camera) camera = &c;
    }
    static const CameraRig kNone{};
    if (!camera) camera = &kNone;
    const Pose pose = pose_of(clip, *camera, clip_time, out.replay_time, scene);
    Lens lens = lens_of(camera->tracks, clip_time, pose.focal);
    const Vec3 forward = rotate(pose.orientation, {0, 0, -1});
    if (const auto u = seen(scene, camera->focus_unit, out.replay_time, clip.in)) {
        const Vec3 to = u->position + Vec3{0, 0, 1.2f * kMetre} - pose.eye;
        lens.focus = std::max(dot(to, forward), kMetre / 2);
    } else if (pose.target && !find_track(camera->tracks, "lens.focus")) {
        lens.focus = std::max(length(*pose.target - pose.eye), kMetre / 2);
    }

    const float handheld = number_of(camera->tracks, "shake.handheld", clip_time, camera->handheld);
    const Shake shake = shake_at(camera->seed, output_time, handheld, impact_strength(camera->impacts, clip_time));
    const Quat turned = unit(pose.orientation * axis_angle({0, 1, 0}, -shake.yaw) *
                             axis_angle({1, 0, 0}, shake.pitch) * axis_angle({0, 0, 1}, shake.roll));
    const Vec3 eye = pose.eye + rotate(pose.orientation, {shake.move.x, shake.move.y, -shake.move.z});
    out.shot = make_shot(eye, turned, lens);
}

void evaluate(const Project& project, double output_time, const SceneQuery& scene, FilmFrame& out) {
    out.titles.clear();
    out.sounds.clear();
    out.mix = 0;
    out.fade = 0;
    out.valid = !project.clips.empty();
    if (!out.valid) {
        out.next.reset();
        return;
    }
    const double total = film_duration(project);
    const double t = std::clamp(std::isfinite(output_time) ? output_time : 0.0, 0.0, total);

    // The first clip still on screen; during a crossfade that is the outgoing one.
    std::size_t index = 0;
    double start = 0;
    while (index + 1 < project.clips.size() && t >= start + clip_duration(project.clips[index])) {
        start += clip_duration(project.clips[index]) - crossfade_overlap(project, index);
        ++index;
    }
    const Clip& clip = project.clips[index];
    const double length_of_clip = clip_duration(clip);
    evaluate_clip(project, index, t - start, t, scene, out.view);

    const double overlap = crossfade_overlap(project, index);
    const double next_start = start + length_of_clip - overlap;
    if (overlap > 0 && t >= next_start) {
        if (!out.next) out.next.emplace();
        evaluate_clip(project, index + 1, t - next_start, t, scene, *out.next);
        out.mix = static_cast<float>(std::clamp((t - next_start) / overlap, 0.0, 1.0));
    } else {
        out.next.reset();
    }

    // Through black: half before the cut, half after.
    const auto dip = [&out](const Transition& transition, double from_cut, double clip_length) {
        const double half = std::min(0.5 * transition.seconds, 0.5 * clip_length);
        if (transition.kind == TransitionKind::FadeBlack && half > 0 && from_cut < half) {
            out.fade = std::max(out.fade, static_cast<float>(1 - std::max(from_cut, 0.0) / half));
        }
    };
    dip(clip.transition, start + length_of_clip - t, length_of_clip);
    if (index > 0) dip(project.clips[index - 1].transition, t - start, length_of_clip);

    for (const Title& title : project.titles) {
        if (t < title.start || t >= title.end) continue;
        double opacity = 1;
        if (title.fade_in > 0) opacity = std::min(opacity, (t - title.start) / title.fade_in);
        if (title.fade_out > 0) opacity = std::min(opacity, (title.end - t) / title.fade_out);
        out.titles.push_back({title.id, static_cast<float>(std::clamp(opacity, 0.0, 1.0))});
    }
    for (const Sound& sound : project.sounds) {
        const double age = t - sound.start;
        if (age < 0 || (sound.length > 0 && age >= sound.length)) continue;
        const auto v = sample(sound.volume, ValueKind::Linear, age);
        out.sounds.push_back({sound.id, sound.offset + age, std::max(v ? (*v)[0] : 1.0f, 0.0f)});
    }
}

} // namespace oe::studio
