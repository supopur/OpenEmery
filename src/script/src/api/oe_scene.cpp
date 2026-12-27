// OpenEmery OEScene namespace (api/openemery/scene.json): joint scenes on vehicles, such as
// cutting a door off together (docs/modding/extraction.md). The simulation decides everything;
// these only ask it and send cmd::JoinScene / cmd::CancelScene. A null or removed object gives
// false or -1.
#include "api/bridge.hpp"

#include "legacy_api.hpp"
#include "oe/sim/scene.hpp"

#include <string_view>

namespace oe::legacy_api {
namespace {

std::string_view text(const char* s) {
    return s ? std::string_view(s) : std::string_view();
}

// The object of a script's pointer, or nothing.
sim::ObjectId object_of(const Actor* actor) {
    const sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = s && actor && bridge::valid_ptr(actor) ? bridge::as_object(*actor) : sim::ObjectId{};
    return id && s->world().exists(id) ? id : sim::ObjectId{};
}

bool can_join(const char* scene, sim::ObjectId vehicle, sim::ObjectId person) {
    const sim::Simulation* s = bridge::simulation();
    return s && vehicle && person && !s->scene_refusal(text(scene), vehicle, person);
}

const sim::SceneRun* run_of(const GameObject* vehicle) {
    const sim::ObjectId id = object_of(vehicle);
    return id ? bridge::simulation()->scene_run(id) : nullptr;
}

} // namespace

namespace OEScene {

bool Has(const char* scene) {
    const sim::Simulation* s = bridge::simulation();
    return s && s->find_scene(text(scene));
}

bool CanJoin(const char* scene, GameObject* vehicle, Person* who) {
    return can_join(scene, object_of(vehicle), object_of(who));
}

bool Join(const char* scene, GameObject* vehicle, Person* who) {
    const sim::ObjectId car = object_of(vehicle);
    const sim::ObjectId person = object_of(who);
    if (!can_join(scene, car, person)) {
        return false;
    }
    bridge::execute(sim::cmd::JoinScene{person, std::string(text(scene)), car});
    return true;
}

bool Cancel(GameObject* vehicle) {
    if (!run_of(vehicle)) {
        return false;
    }
    bridge::execute(sim::cmd::CancelScene{object_of(vehicle)});
    return true;
}

bool IsRunning(GameObject* vehicle) {
    return run_of(vehicle) != nullptr;
}

bool IsDone(GameObject* vehicle, const char* scene) {
    const sim::ObjectId id = object_of(vehicle);
    return id && bridge::simulation()->scene_done(id, text(scene));
}

int GetPhase(GameObject* vehicle) {
    const sim::SceneRun* run = run_of(vehicle);
    return run ? static_cast<int>(run->phase) : -1;
}

bool HasPartRemoved(GameObject* vehicle, const char* part) {
    const sim::ObjectId id = object_of(vehicle);
    const sim::VehicleParts* removed = id ? bridge::simulation()->removed_parts(id) : nullptr;
    if (removed) {
        for (const sim::RemovedPart& p : removed->parts) {
            if (p.name == text(part)) {
                return true;
            }
        }
    }
    return false;
}

} // namespace OEScene
} // namespace oe::legacy_api
