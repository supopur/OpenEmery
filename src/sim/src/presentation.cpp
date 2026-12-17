// What scripts ask of the players' cameras and speakers (docs/sim.md "Script camera and
// sound"). The simulation only keeps it: every view carries it out itself. It times the
// camera moves, because the mission is told when one ends.

#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <cmath>
#include <string_view>
#include <variant>

namespace oe::sim {
namespace {

constexpr float kLongestMove = 600.0f; // seconds
constexpr std::size_t kMaxAmbientVolumes = 256;

bool finite(Vec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

float within(float v, float low, float high) {
    return std::isfinite(v) ? std::clamp(v, low, high) : low;
}

bool equal_ci(std::string_view a, std::string_view b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](char x, char y) {
        const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
        return lower(x) == lower(y);
    });
}

} // namespace

const model::MapCameraView* Simulation::map_camera(std::string_view name) const {
    for (const auto& c : setup_.cameras) {
        if (equal_ci(c.name, name)) {
            return &c;
        }
    }
    return nullptr;
}

void Simulation::release_script_camera() {
    script_camera_.follow = 0;
    script_camera_.look_at = 0;
    script_camera_.offset = {};
    if (script_camera_.spin_angle != 0) {
        ++script_camera_.spin;
        script_camera_.spin_rate = script_camera_.spin_angle = 0;
    }
}

bool Simulation::apply_presentation(const CommandMessage& msg) {
    const bool mine = std::visit(
        [](const auto& c) {
            using T = std::decay_t<decltype(c)>;
            return std::is_same_v<T, cmd::CameraMove> || std::is_same_v<T, cmd::CameraFollow> ||
                   std::is_same_v<T, cmd::CameraSpin> || std::is_same_v<T, cmd::CameraShake> ||
                   std::is_same_v<T, cmd::CameraShakeEnabled> || std::is_same_v<T, cmd::CameraLock> ||
                   std::is_same_v<T, cmd::SetCameraPitchLimit> || std::is_same_v<T, cmd::PlayMusic> ||
                   std::is_same_v<T, cmd::SetMusicLevel> || std::is_same_v<T, cmd::SetAmbientVolume>;
        },
        msg.command);
    if (!mine) {
        return false;
    }
    if (msg.issuer != kSystemPlayer) {
        events_.push_back(event::CommandRejected{msg.issuer, static_cast<std::uint8_t>(msg.command.index()),
                                                 "only the game may do this"});
        return true;
    }
    model::ScriptCamera& camera = script_camera_;
    if (const auto* c = std::get_if<cmd::CameraMove>(&msg.command)) {
        if (!finite(c->eye) || !finite(c->forward)) {
            return true;
        }
        release_script_camera();
        ++camera.move;
        camera.restore = c->restore;
        camera.eye = c->eye;
        camera.forward = c->forward;
        camera.seconds = within(c->seconds, 0.0f, kLongestMove);
        camera.move_started = time();
        camera_move_report_ = c->report;
    } else if (const auto* f = std::get_if<cmd::CameraFollow>(&msg.command)) {
        camera.follow = world_.exists(f->follow) ? f->follow.value : 0;
        camera.look_at = world_.exists(f->look_at) ? f->look_at.value : 0;
        camera.offset = finite(f->offset) ? f->offset : Vec3{};
    } else if (const auto* s = std::get_if<cmd::CameraSpin>(&msg.command)) {
        ++camera.spin;
        camera.spin_rate = within(s->rate, -20.0f, 20.0f);
        camera.spin_angle = within(s->angle, 0.0f, 1.0e6f);
        camera.spin_started = time();
    } else if (const auto* shake = std::get_if<cmd::CameraShake>(&msg.command)) {
        ++camera.shake;
        camera.shake_strength = within(shake->strength, 0.0f, 1000.0f);
        camera.shake_seconds = within(shake->seconds, 0.0f, kLongestMove);
        camera.shake_started = time();
    } else if (const auto* enabled = std::get_if<cmd::CameraShakeEnabled>(&msg.command)) {
        camera.shake_enabled = enabled->enabled;
    } else if (const auto* lock = std::get_if<cmd::CameraLock>(&msg.command)) {
        const auto bits = static_cast<std::uint8_t>(lock->locks & model::kCameraLockAll);
        camera.locks = static_cast<std::uint8_t>(lock->locked ? camera.locks | bits : camera.locks & ~bits);
    } else if (const auto* limit = std::get_if<cmd::SetCameraPitchLimit>(&msg.command)) {
        const float degrees = std::isfinite(limit->degrees) && limit->degrees >= 0 ? std::min(limit->degrees, 89.0f) : -1;
        (limit->upper ? camera.max_pitch : camera.min_pitch) = degrees;
    } else if (const auto* music = std::get_if<cmd::PlayMusic>(&msg.command)) {
        ++script_audio_.soundtrack_started;
        script_audio_.soundtrack = music->soundtrack;
        script_audio_.music_level = within(music->level, 0.0f, 1.0f);
    } else if (const auto* level = std::get_if<cmd::SetMusicLevel>(&msg.command)) {
        script_audio_.music_level = within(level->level, 0.0f, 1.0f);
    } else if (const auto* ambient = std::get_if<cmd::SetAmbientVolume>(&msg.command)) {
        if (ambient->name.empty()) {
            return true;
        }
        const float volume = within(ambient->volume, 0.0f, 1.0f);
        for (auto& a : script_audio_.ambient) {
            if (a.by_file == ambient->by_file && equal_ci(a.name, ambient->name)) {
                a.volume = volume;
                return true;
            }
        }
        if (script_audio_.ambient.size() < kMaxAmbientVolumes) {
            script_audio_.ambient.push_back({ambient->name, ambient->by_file, volume});
        }
    }
    return true;
}

void Simulation::update_script_camera() {
    model::ScriptCamera& camera = script_camera_;
    if (camera.follow != 0 && !world_.exists(ObjectId{camera.follow})) {
        camera.follow = 0;
    }
    if (camera.look_at != 0 && !world_.exists(ObjectId{camera.look_at})) {
        camera.look_at = 0;
    }
    if (camera_move_done_ == camera.move || time() < camera.move_started + static_cast<double>(camera.seconds)) {
        return;
    }
    camera_move_done_ = camera.move;
    // Without a view (tools, tests) scripts still read back where they sent the camera;
    // a view's own reports replace this.
    if (!camera.restore && (camera.forward.x != 0 || camera.forward.y != 0 || camera.forward.z != 0)) {
        default_view_.eye = camera.eye;
        default_view_.forward = camera.forward;
        for (auto& [player, v] : views_) {
            v.eye = camera.eye;
            v.forward = camera.forward;
        }
    }
    if (camera_move_report_) {
        MissionCall call;
        call.kind = MissionCall::Kind::CameraTransitionFinished;
        queue_mission_call(std::move(call));
    }
}

} // namespace oe::sim
