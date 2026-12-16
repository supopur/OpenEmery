// What the mods' free-play start scripts need besides creating units: camera height
// limits, unit groups, event and hint texts, and queued hiding (docs/sim.md, "Free play
// start").
#include "api/bridge.hpp"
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

// The text of a game string key, else the key itself (scripts also pass plain text).
std::string localized(const char* key) {
    return script::detail::game_string(key).value_or(std::string(key));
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

// The event's text goes to the ticker; the map marker and the event list are not there
// yet. Returns the message's number as the event id, 0 if nothing was shown.
int Game::ShowEvent(const char* key, Vector) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !key || !*key) {
        return 0;
    }
    bridge::execute(sim::cmd::ShowMessage{sim::MessageKind::Ticker, sim::kNoObject, localized(key), -1, {1, 1, 1}});
    return s->messages().empty() ? 0 : static_cast<int>(s->messages().back().seq);
}

// The original plays the report's video (a dispatcher reading the call); only its title
// is shown, in the ticker.
void Mission::PlayComment(const char* key) {
    if (bridge::simulation() && key && *key) {
        bridge::execute(sim::cmd::ShowMessage{sim::MessageKind::Ticker, sim::kNoObject, localized(key), -1,
                                              {1, 1, 1}});
    }
}

// The second argument's meaning is **unknown**; only the hint's text is shown.
void Mission::PlayHint(const char* hint, const char*) {
    if (bridge::simulation() && hint && *hint) {
        bridge::execute(sim::cmd::ShowMessage{sim::MessageKind::HintWindow, sim::kNoObject, localized(hint), -1,
                                              {1, 1, 1}});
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
