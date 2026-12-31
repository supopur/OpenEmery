// Camera paths, keys and lights drawn over Studio's picture, and dragging them there. The scene fills
// `picture`, a part of the window.
#include "studio_interface.hpp"

#include "oe/render/math.hpp"
#include "oe/render/shot.hpp"
#include "oe/studio/cinematic.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string>
#include <vector>

namespace oe::viewer {
namespace {

namespace km = ui::modern;
using km::UiRect;
using render::operator+;
using render::operator-;
using render::operator*;

constexpr float kMetre = render::kShotUnitsPerMetre;
constexpr float kRadians = std::numbers::pi_v<float> / 180;
constexpr int kSteps = 16;          // of a curve, from key to key
constexpr float kNear = 20;         // world units: what is nearer to the eye is cut away
constexpr float kGrab = 12;         // layout units around a dot
constexpr float kConeLength = 2 * kMetre;
constexpr float kFarthest = 2000 * kMetre; // a drag near the horizon goes no further
constexpr std::uint32_t kOther = km::rgb(0xb3babb, 110), kPlain = km::rgb(0xf3f1ea, 220),
                        kShade = km::rgb(0x12161a, 200);

struct KeyDot {
    double time = 0;
    Vec3 position;
    render::Quat orientation;
    float fov = 0;
};

struct Path {
    std::uint32_t camera = 0;
    std::vector<Vec3> curve;
    std::vector<KeyDot> keys;
};

const studio::CameraRig* camera_of(const studio::Clip& clip, std::uint32_t id) {
    for (const studio::CameraRig& c : clip.cameras) {
        if (c.id == id) {
            return &c;
        }
    }
    return nullptr;
}

std::optional<studio::Value> value_at(const std::vector<studio::Track>& tracks, std::string_view id,
                                      double time) {
    const studio::Track* track = studio::find_track(tracks, id);
    if (!track) {
        return std::nullopt;
    }
    const auto info = studio::value_info(id);
    return info ? studio::sample(*track, info->kind, time) : std::nullopt;
}

float number_at(const studio::CameraRig& camera, std::string_view id, double time, float fallback) {
    const auto v = value_at(camera.tracks, id, time);
    return v ? (*v)[0] : fallback;
}

Vec3 vector_at(const std::vector<studio::Track>& tracks, std::string_view id, double time, Vec3 fallback) {
    const auto v = value_at(tracks, id, time);
    return v ? Vec3{(*v)[0], (*v)[1], (*v)[2]} : fallback;
}

// How a path or look-at camera is turned at `time`, as the film's evaluation has it.
render::Quat orientation_at(const studio::CameraRig& camera, double time, Vec3 eye,
                            const std::optional<Vec3>& target) {
    if (camera.kind == studio::CameraKind::LookAt && target) {
        return studio::aim_orientation(eye, *target);
    }
    if (const auto v = value_at(camera.tracks, "orientation", time)) {
        return render::unit({(*v)[0], (*v)[1], (*v)[2], (*v)[3]});
    }
    render::Camera down;
    down.look_along(0, 0.5f);
    return down.orientation;
}

float fov_at(const studio::CameraRig& camera, double time) {
    return render::fov_from_focal(
        std::clamp(number_at(camera, "lens.focal", time, 35), render::kMinFocalMm, render::kMaxFocalMm));
}

// The world as the picture shows it, in drawable pixels of the window.
struct Screen {
    const render::Camera& camera;
    Mat4 view;
    UiRect area; // the picture
    float focal = 1; // pixels

    Screen(const render::Camera& c, const UiRect& picture)
        : camera(c), view(c.view()), area(picture),
          focal(0.5f * picture.height() / std::tan(c.lens_fov() / 2)) {}

    Vec3 seen(Vec3 world) const { return render::transform_point(view, world); }
    Vec2 flat(Vec3 v) const { return {(area.x0 + area.x1) / 2 - v.x / v.z * focal, (area.y0 + area.y1) / 2 + v.y / v.z * focal}; }
    std::optional<Vec2> point(Vec3 world) const {
        const Vec3 v = seen(world);
        if (-v.z < kNear) {
            return std::nullopt;
        }
        return flat(v);
    }
    void line(render::UiDrawList& list, Vec3 a, Vec3 b, float thickness, std::uint32_t color) const {
        Vec3 from = seen(a), to = seen(b);
        const float da = -from.z - kNear, db = -to.z - kNear;
        if (da < 0 && db < 0) {
            return;
        }
        if (da < 0) {
            from = from + (to - from) * (da / (da - db));
        } else if (db < 0) {
            to = to + (from - to) * (db / (db - da));
        }
        const Vec2 p = flat(from), q = flat(to);
        list.line(p.x, p.y, q.x, q.y, thickness, color, area);
    }
    // The ray through a pixel, from a point in front of the eye.
    void ray(Vec2 at, Vec3& origin, Vec3& direction) const {
        const Vec2 size{area.width(), area.height()};
        at = {at.x - area.x0, at.y - area.y0};
        origin = camera.point_at(at, size, 100);
        direction = render::normalize(camera.point_at(at, size, 1000) - origin);
    }
    std::optional<Vec3> on_height(Vec2 at, float z) const {
        Vec3 origin, direction;
        ray(at, origin, direction);
        if (std::abs(direction.z) < 1e-3f) {
            return std::nullopt;
        }
        const float t = (z - origin.z) / direction.z;
        if (!(t > 0) || t > kFarthest) {
            return std::nullopt;
        }
        return origin + direction * t;
    }
};

void cone(const Screen& screen, render::UiDrawList& list, Vec3 eye, render::Quat orientation, float fov,
          float aspect, float thickness, std::uint32_t color) {
    const Vec3 forward = render::rotate(orientation, {0, 0, -1});
    const Vec3 up = render::rotate(orientation, {0, 1, 0}) * (std::tan(fov / 2) * kConeLength);
    const Vec3 right = render::rotate(orientation, {1, 0, 0}) * (std::tan(fov / 2) * aspect * kConeLength);
    const Vec3 middle = eye + forward * kConeLength;
    const Vec3 corners[4] = {middle + up - right, middle + up + right, middle - up + right,
                             middle - up - right};
    for (int i = 0; i < 4; ++i) {
        screen.line(list, eye, corners[i], thickness, color);
        screen.line(list, corners[i], corners[(i + 1) % 4], thickness, color);
    }
}

void dot(km::Kit& kit, Vec2 at, float radius, std::uint32_t color) {
    const float s = kit.scale();
    const float x = at.x / s, y = at.y / s;
    kit.fill({x - radius - 2, y - radius - 2, x + radius + 2, y + radius + 2}, kShade, radius + 2);
    kit.fill({x - radius, y - radius, x + radius, y + radius}, color, radius);
}

// The playhead in the clip's own time.
double local_time(const StudioState& state, std::size_t index) {
    const studio::FilmFrame& shown = state.shown;
    if (shown.valid && shown.view.clip == index) {
        return shown.view.clip_time;
    }
    if (shown.valid && shown.next && shown.next->clip == index) {
        return shown.next->clip_time;
    }
    return std::clamp(state.time - studio::clip_start(state.project, index), 0.0,
                      studio::clip_duration(state.project.clips[index]));
}

Vec3 light_position(const studio::Clip& clip, const studio::LightData& light, double time) {
    return vector_at(clip.tracks, "light." + std::to_string(light.id) + ".position", time, light.position);
}

} // namespace

struct StudioHandles::Data {
    // The curves of one clip's cameras, as of `revision`.
    std::vector<Path> paths;
    std::uint32_t clip = 0;
    std::uint64_t revision = 0;
    bool sampled = false;

    // The drag under way.
    enum class Held : std::uint8_t { None, Key, Light };
    Held held = Held::None;
    std::uint32_t held_clip = 0, held_item = 0; // item: camera or light
    double held_time = 0;                       // of the key; a light track's key is made here
    Vec3 position;                              // where the held thing is
    Vec3 grabbed;                               // where it was at the anchor
    Vec2 anchor;                                // the pointer then
    bool vertical = false, moved = false;
    std::uint32_t drags = 0;
    std::string merge;

    void sample(const studio::Clip& of, const StudioScene& scene) {
        paths.clear();
        for (const studio::CameraRig& camera : of.cameras) {
            if (camera.kind != studio::CameraKind::Path && camera.kind != studio::CameraKind::LookAt) {
                continue;
            }
            const studio::Track* track = studio::find_track(camera.tracks, "position");
            if (!track || track->keys.empty()) {
                continue;
            }
            std::optional<Vec3> target;
            if (camera.kind == studio::CameraKind::LookAt && camera.unit != 0 && scene.unit_position) {
                target = scene.unit_position(camera.unit);
                if (target) {
                    *target = *target + vector_at(camera.tracks, "target", 0, {0, 0, 1.2f * kMetre});
                }
            }
            Path& path = paths.emplace_back();
            path.camera = camera.id;
            for (std::size_t i = 0; i < track->keys.size(); ++i) {
                const studio::Key& key = track->keys[i];
                const Vec3 at{key.value[0], key.value[1], key.value[2]};
                path.keys.push_back(
                    {key.time, at, orientation_at(camera, key.time, at, target), fov_at(camera, key.time)});
                path.curve.push_back(at);
                if (i + 1 == track->keys.size()) {
                    break;
                }
                const double span = track->keys[i + 1].time - key.time;
                for (int step = 1; step < kSteps; ++step) {
                    const auto v = studio::sample(*track, studio::ValueKind::Position,
                                                  key.time + span * step / kSteps);
                    if (v) {
                        path.curve.push_back({(*v)[0], (*v)[1], (*v)[2]});
                    }
                }
            }
        }
    }

    // Writes the dragged position into the film.
    void write(StudioState& state) {
        const Vec3 to = position;
        const std::uint32_t clip_id = held_clip, item = held_item;
        const double time = held_time;
        const bool key = held == Held::Key;
        state.edit(key ? "Move key" : "Move light", merge, [=](studio::Project& project) {
            studio::Clip* target = studio::find_clip(project, clip_id);
            if (!target) {
                return;
            }
            if (key) {
                studio::CameraRig* camera = studio::find_camera(*target, item);
                if (!camera) {
                    return;
                }
                for (studio::Track& track : camera->tracks) {
                    if (track.id != "position") {
                        continue;
                    }
                    for (studio::Key& k : track.keys) {
                        if (std::abs(k.time - time) <= studio::kSameTime) {
                            k.value = {to.x, to.y, to.z, 0};
                        }
                    }
                }
                return;
            }
            const std::string id = "light." + std::to_string(item) + ".position";
            const studio::Track* track = studio::find_track(target->tracks, id);
            if (track && !track->keys.empty()) {
                studio::Key k;
                for (const studio::Key& old : track->keys) {
                    if (std::abs(old.time - time) <= studio::kSameTime) {
                        k = old;
                    }
                }
                k.time = time;
                k.value = {to.x, to.y, to.z, 0};
                studio::set_key(project, {clip_id, 0, 0, id}, k);
                return;
            }
            for (studio::LightData& light : target->lights) {
                if (light.id == item) {
                    light.position = to;
                }
            }
        });
    }

    void release(StudioState& state) {
        if (held != Held::None) {
            state.history.seal();
            held = Held::None;
        }
    }

    void drag(StudioState& state, const Screen& screen, const drivers::InputFrame& input) {
        const Vec2 pointer{input.mouse_x, input.mouse_y};
        const bool up = input.is_held(drivers::Key::Shift);
        if (up != vertical) { // the other way from here on
            vertical = up;
            grabbed = position;
            anchor = pointer;
        }
        // A click only picks.
        if (!moved && std::hypot(pointer.x - anchor.x, pointer.y - anchor.y) <= input.click_slop) {
            return;
        }
        moved = true;
        Vec3 to = position;
        if (vertical) {
            const float depth = -screen.seen(grabbed).z;
            if (depth > 0) {
                to = grabbed + Vec3{0, 0, (anchor.y - pointer.y) * depth / screen.focal};
            }
        } else {
            const auto from = screen.on_height(anchor, grabbed.z);
            const auto now = screen.on_height(pointer, grabbed.z);
            if (from && now) {
                to = grabbed + (*now - *from);
            }
        }
        if (to.x != position.x || to.y != position.y || to.z != position.z) {
            position = to;
            write(state);
        }
    }
};

bool StudioHandles::draw(km::Kit& kit, StudioState& state, const drivers::InputFrame& input,
                         const UiRect& picture, const StudioScene& scene) {
    if (!data_) {
        data_ = std::make_shared<Data>();
    }
    Data& data = *data_;
    if (!input.left_button) {
        data.release(state);
    }
    const studio::Project& project = state.project;
    // The picked clip, else the one shown.
    std::uint32_t clip_id = state.pick.clip;
    if (!studio::find_clip(project, clip_id) && state.shown.valid &&
        state.shown.view.clip < project.clips.size()) {
        clip_id = project.clips[state.shown.view.clip].id;
    }
    const studio::Clip* clip = studio::find_clip(project, clip_id);
    if (!state.show_paths || state.playing || !clip || picture.empty()) {
        data.release(state);
        return false;
    }
    const auto index = static_cast<std::size_t>(clip - project.clips.data());
    const float s = kit.scale();
    const Screen screen(scene.camera, picture);

    if (data.held != Data::Held::None) {
        data.drag(state, screen, input);
        clip = studio::find_clip(project, clip_id); // the edit may have moved it
        if (!clip) {
            data.release(state);
            return false;
        }
    }
    if (!data.sampled || data.clip != clip_id || data.revision != state.history.revision()) {
        data.sample(*clip, scene);
        data.sampled = true;
        data.clip = clip_id;
        data.revision = state.history.revision();
    }

    const double time = local_time(state, index);
    const bool shown_here = state.shown.valid && state.shown.view.clip == index;
    const std::uint32_t through = !state.flying && shown_here ? state.shown.view.camera : 0;
    const float aspect = static_cast<float>(project.width) /
                         static_cast<float>(std::max<std::uint32_t>(project.height, 1));
    const bool camera_picked = state.pick.clip == clip_id && state.pick.camera != 0 &&
                               (state.pick.kind == StudioPick::Kind::Camera ||
                                state.pick.kind == StudioPick::Kind::Key ||
                                state.pick.kind == StudioPick::Kind::Cut);
    const std::uint32_t picked = camera_picked ? state.pick.camera : 0;

    // What the pointer is on: the nearest dot.
    const Vec2 pointer{input.mouse_x, input.mouse_y};
    const Vec2 pressed{input.left_down_x, input.left_down_y};
    const Vec2 at = input.left_pressed ? pressed : pointer;
    const bool inside = at.x >= picture.x0 && at.x < picture.x1 && at.y >= picture.y0 && at.y < picture.y1;
    const bool open = data.held == Data::Held::None && inside && !kit.holding() && !input.debug_ui_mouse &&
                      !state.ask.pick_unit;
    float best = kGrab * s;
    Data::Held over = Data::Held::None;
    std::uint32_t over_item = 0;
    double over_time = 0;
    Vec3 over_position;
    const auto consider = [&](Data::Held kind, std::uint32_t item, double when, Vec3 position, float favour) {
        const auto p = screen.point(position);
        if (!open || !p) {
            return;
        }
        const float away = std::hypot(p->x - at.x, p->y - at.y) - favour;
        if (away < best) {
            best = away;
            over = kind;
            over_item = item;
            over_time = when;
            over_position = position;
        }
    };
    for (const Path& path : data.paths) {
        for (const KeyDot& key : path.keys) {
            consider(Data::Held::Key, path.camera, key.time, key.position,
                     path.camera == picked ? 2 * s : 0.0f);
        }
    }
    for (const studio::LightData& light : clip->lights) {
        consider(Data::Held::Light, light.id, time, light_position(*clip, light, time), 0);
    }

    if (over != Data::Held::None && input.left_pressed) {
        data.held = over;
        data.held_clip = clip_id;
        data.held_item = over_item;
        data.held_time = over_time;
        data.position = data.grabbed = over_position;
        data.anchor = pressed;
        data.vertical = input.is_held(drivers::Key::Shift);
        data.moved = false;
        data.merge = "handle:" + std::to_string(++data.drags);
        state.history.seal();
        StudioPick pick;
        pick.clip = clip_id;
        if (over == Data::Held::Key) {
            pick.kind = StudioPick::Kind::Key;
            pick.camera = over_item;
            pick.track = "position";
            pick.time = over_time;
        } else {
            pick.kind = StudioPick::Kind::Light;
            pick.item = over_item;
        }
        state.pick = pick;
    }

    kit.push_clip({picture.x0 / s, picture.y0 / s, picture.x1 / s, picture.y1 / s});
    render::UiDrawList& list = kit.list();
    for (const Path& path : data.paths) {
        const bool own = path.camera == picked;
        const std::uint32_t color = own ? km::color::kSignal : kOther;
        for (std::size_t i = 1; i < path.curve.size(); ++i) {
            screen.line(list, path.curve[i - 1], path.curve[i], (own ? 3.0f : 2.0f) * s, color);
        }
        const studio::CameraRig* camera = camera_of(*clip, path.camera);
        if (!camera) {
            continue;
        }
        for (const KeyDot& key : path.keys) {
            // A cone standing where the picture is taken from would only be in the way.
            if (render::length(key.position - scene.camera.eye()) > kMetre) {
                cone(screen, list, key.position, key.orientation, key.fov, aspect, 1.5f * s,
                     own ? kPlain : kOther);
            }
        }
        if (path.camera != through) {
            const Vec3 eye = vector_at(camera->tracks, "position", time, {});
            std::optional<Vec3> target;
            if (camera->kind == studio::CameraKind::LookAt && camera->unit != 0 && scene.unit_position) {
                target = scene.unit_position(camera->unit);
                if (target) {
                    *target = *target + vector_at(camera->tracks, "target", time, {0, 0, 1.2f * kMetre});
                }
            }
            cone(screen, list, eye, orientation_at(*camera, time, eye, target), fov_at(*camera, time), aspect,
                 2 * s, color);
        }
        for (const KeyDot& key : path.keys) {
            if (const auto p = screen.point(key.position)) {
                const bool chosen = own && state.pick.kind == StudioPick::Kind::Key &&
                                    std::abs(state.pick.time - key.time) <= studio::kSameTime;
                const bool lit = over == Data::Held::Key && over_item == path.camera &&
                                 over_time == key.time;
                dot(kit, *p, chosen ? 8.0f : lit ? 7.0f : 5.0f,
                    chosen ? km::color::kSignal : own ? kPlain : kOther);
            }
        }
    }

    // The picked camera that goes with a unit: the line to it, and an orbit's circle.
    const studio::CameraRig* rig = picked != 0 ? camera_of(*clip, picked) : nullptr;
    if (rig && rig->unit != 0 && scene.unit_position &&
        (rig->kind == studio::CameraKind::Orbit || rig->kind == studio::CameraKind::Follow ||
         rig->kind == studio::CameraKind::LookAt)) {
        if (const auto unit = scene.unit_position(rig->unit)) {
            const Vec3 target = *unit + vector_at(rig->tracks, "target", time, {0, 0, 1.2f * kMetre});
            const bool film = shown_here && state.shown.view.camera == rig->id;
            std::optional<Vec3> eye;
            if (film) { // the film's own, also while flying
                eye = state.shown.view.shot.camera.eye();
            } else if (rig->kind == studio::CameraKind::LookAt) {
                eye = vector_at(rig->tracks, "position", time, {});
            }
            if (rig->kind == studio::CameraKind::Orbit) {
                const float radius = number_at(*rig, "orbit.radius", time, 10 * kMetre);
                const float height = number_at(*rig, "orbit.height", time, 4 * kMetre);
                const auto round = [&](float angle) {
                    return Vec3{unit->x + std::sin(angle) * radius, unit->y + std::cos(angle) * radius,
                                unit->z + height};
                };
                constexpr int kSides = 48;
                for (int i = 0; i < kSides; ++i) {
                    screen.line(list, round(2 * std::numbers::pi_v<float> * static_cast<float>(i) / kSides),
                                round(2 * std::numbers::pi_v<float> * static_cast<float>(i + 1) / kSides),
                                2 * s, km::color::kSignal);
                }
                if (!eye) {
                    eye = round(number_at(*rig, "orbit.angle", time, 0) * kRadians);
                }
            }
            if (eye) {
                screen.line(list, *eye, target, 1.5f * s, kPlain);
                // A look-at camera's cone is drawn with its path.
                const bool drawn = rig->kind == studio::CameraKind::LookAt &&
                                   studio::find_track(rig->tracks, "position");
                if (!drawn && rig->id != through) {
                    const render::Quat aimed = studio::aim_orientation(*eye, target);
                    cone(screen, list, *eye, aimed, fov_at(*rig, time), aspect, 2 * s, km::color::kSignal);
                }
            }
            if (const auto p = screen.point(target)) {
                dot(kit, *p, 4, kPlain);
            }
        }
    }

    for (const studio::LightData& light : clip->lights) {
        const Vec3 position = light_position(*clip, light, time);
        const auto p = screen.point(position);
        if (!p) {
            continue;
        }
        const bool chosen = state.pick.kind == StudioPick::Kind::Light && state.pick.item == light.id;
        const bool lit = over == Data::Held::Light && over_item == light.id;
        const std::uint32_t color = chosen ? km::color::kSignal : kPlain;
        if (light.spot) {
            screen.line(list, position, position + render::normalize(light.direction) * kMetre, 2 * s, color);
        }
        const float arm = (chosen || lit ? 14.0f : 11.0f) * s;
        list.line(p->x - arm, p->y, p->x + arm, p->y, 2 * s, color, picture);
        list.line(p->x, p->y - arm, p->x, p->y + arm, 2 * s, color, picture);
        dot(kit, *p, 4, color);
    }
    kit.pop_clip();
    return data.held != Data::Held::None || over != Data::Held::None;
}

} // namespace oe::viewer
