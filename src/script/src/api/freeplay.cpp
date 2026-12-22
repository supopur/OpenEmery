// What the mods' free-play start scripts need besides creating units: camera height
// limits, unit groups, event and hint texts, and queued hiding (docs/sim.md, "Free play
// start").
#include "api/bridge.hpp"
#include "api/supervisor.hpp"
#include "api/texts.hpp"
#include "host_hooks.hpp"

#include "legacy_api.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace oe::legacy_api {
namespace {

// What the getters answer while no script has set a limit (**unknown** in the original):
// no lower and no upper bound, so a script that only widens the range leaves it alone.
constexpr float kNoLowerLimit = 0;
constexpr float kNoUpperLimit = 1e9f;

void set_camera_limit(bool upper, float z) {
    if (bridge::simulation() && std::isfinite(z) && z >= 0) {
        bridge::execute(sim::cmd::SetCameraLimit{upper, z});
    }
}

// Scripts count unit groups from 0: KH puts its overview desk in group 5, which its own
// start text calls group 6 (**likely** the keys 1..6 of the original).
std::int32_t sim_group(int group) { return group >= 0 && group < sim::kGroupCount ? group + 1 : 0; }

// The text of a game string key, else the key itself (scripts also pass plain text); api/texts.hpp.
std::string localized(const char* key) { return texts::resolve(key); }

// A shown line of text; nothing is shown for an empty one (a media path with no title).
void show_text(sim::MessageKind kind, const char* name) {
    if (const std::string text = localized(name); !text.empty()) {
        bridge::execute(sim::cmd::ShowMessage{kind, sim::kNoObject, text, -1, {1, 1, 1}});
    }
}

} // namespace

float Camera::GetMinCamZ() {
    const sim::Simulation* s = bridge::simulation();
    return s ? s->camera_min_z().value_or(kNoLowerLimit) : kNoLowerLimit;
}

float Camera::GetMaxCamZ() {
    const sim::Simulation* s = bridge::simulation();
    return s ? s->camera_max_z().value_or(kNoUpperLimit) : kNoUpperLimit;
}

Vector Camera::Get() {
    const sim::Simulation* s = bridge::simulation();
    return s ? bridge::vec_to_legacy(s->camera_eye()) : Vector{};
}

void Camera::GetDirection(float& x, float& y, float& z) {
    const sim::Simulation* s = bridge::simulation();
    const Vector d = s ? bridge::vec_to_legacy(s->camera_forward()) : Vector{};
    x = d.x;
    y = d.y;
    z = d.z;
}

void Camera::Set(const Vector& position) {
    if (bridge::simulation()) {
        bridge::execute(sim::cmd::SetCamera{bridge::vec_from_legacy(position)});
    }
}

void Camera::SetMinCamZ(float z) { set_camera_limit(false, z); }
void Camera::SetMaxCamZ(float z) { set_camera_limit(true, z); }

void Game::HideObjects(const GameObjectList& objects) {
    for (int i = 0; i < objects.GetNumObjects(); ++i) {
        objects.GetObject(i)->Hide();
    }
}

void Game::ShowObjects(const GameObjectList& objects) {
    for (int i = 0; i < objects.GetNumObjects(); ++i) {
        objects.GetObject(i)->Show();
    }
}

void Game::AddToGroup(GameObject* object, int group) {
    sim::Simulation* s = bridge::simulation();
    const std::int32_t n = sim_group(group);
    if (!s || n == 0 || !bridge::valid_ptr(object)) {
        return;
    }
    if (const sim::ObjectId id = bridge::as_object(*object)) {
        std::vector<sim::ObjectId> members = s->group(n);
        if (std::find(members.begin(), members.end(), id) == members.end()) {
            members.push_back(id);
            bridge::execute(sim::cmd::SetGroup{n, std::move(members)});
        }
    }
}

bool Game::IsInGroup(GameObject* object, int group) {
    sim::Simulation* s = bridge::simulation();
    const std::int32_t n = sim_group(group);
    if (!s || n == 0 || !bridge::valid_ptr(object)) {
        return false;
    }
    const std::vector<sim::ObjectId>& members = s->group(n);
    return std::find(members.begin(), members.end(), bridge::as_object(*object)) != members.end();
}

bool Game::RemoveFromGroup(GameObject* object, int group) {
    sim::Simulation* s = bridge::simulation();
    const std::int32_t n = sim_group(group);
    if (!s || n == 0 || !bridge::valid_ptr(object)) {
        return false;
    }
    std::vector<sim::ObjectId> members = s->group(n);
    if (std::erase(members, bridge::as_object(*object)) == 0) {
        return false;
    }
    bridge::execute(sim::cmd::SetGroup{n, std::move(members)});
    return true;
}

// Creates a freeplay event entry in the simulation, shows its localized text in the
// ticker, and returns the new event id (0 if nothing was shown).
int Game::ShowEvent(const char* key, Vector position) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !key || !*key) {
        return 0;
    }
    const std::int32_t expected_id = s->next_freeplay_event_id();
    bridge::execute(sim::cmd::ShowFreeplayEvent{localized(key), bridge::vec_from_legacy(position), {}, 0});
    for (const auto& ev : s->freeplay_events()) {
        if (ev.id == expected_id) {
            return static_cast<int>(ev.id);
        }
    }
    return 0;
}

bool Game::SetEventFinished(int id, bool success, int score) {
    sim::Simulation* s = bridge::simulation();
    if (!s || id <= 0) {
        return false;
    }
    const auto found = std::find_if(s->freeplay_events().begin(), s->freeplay_events().end(),
                                    [&](const sim::ActiveFreeplayEvent& e) { return e.id == id; });
    if (found == s->freeplay_events().end()) {
        return false;
    }
    bridge::execute(sim::cmd::FinishFreeplayEvent{static_cast<std::int32_t>(id), success,
                                                  static_cast<std::int32_t>(score)});
    return true;
}

// The supervisor window plays the comment's clip (`SUPERV_OBJ_FIRE2`: Lang/<lang>/Supervisor/<key>.mpg,
// or a file such as KH's caller `mod:Lang/de/Melder/EVENT_FEU1`), and the ticker shows its text: the
// key's own entry in the text tables (a path with no entry shows nothing there).
void Mission::PlayComment(const char* key) {
    if (bridge::simulation() && key && *key) {
        show_text(sim::MessageKind::Ticker, key);
        play_supervisor(key);
        bridge::execute(sim::cmd::SetMissionCommentPlaying{70});
    }
}

// The second argument's meaning is **unknown**. Voice files use the hint key.
void Mission::PlayHint(const char* hint, const char*) {
    if (bridge::simulation() && hint && *hint) {
        show_text(sim::MessageKind::HintWindow, hint);
        const std::string_view key(hint);
        if (key.size() <= 255 && key.find_first_of("/\\:") == std::string_view::npos) {
            const std::string file =
                script::detail::voice_file("Audio/FX/voices/Hints/" + std::string(key) + ".wav");
            if (!file.empty()) Audio::PlaySample(file.c_str());
        }
    }
}

// The bool hides: scripts push `true` right after Hide() and `false` to reveal what they
// made hidden.
void GameObject::PushActionShowHide(ActionInsertMode mode, bool hide) {
    if (const sim::ObjectId id = bridge::as_object(*this); bridge::simulation() && id) {
        bridge::execute(sim::cmd::ShowHide{id, hide, bridge::insert_mode(mode)});
    }
}

} // namespace oe::legacy_api
