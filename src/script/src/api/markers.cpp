#include "api/bridge.hpp"
#include "config_rows.hpp"
#include "host_hooks.hpp"
#include "legacy_api.hpp"
#include "oe/vfs/path.hpp"

#include <cmath>
#include <numbers>

namespace oe::legacy_api {
namespace {
using Index = script::detail::ConfigRows::MarkerIndex;

const Index& markers(GameObject* obj) {
    static const Index empty;
    auto* sim = bridge::simulation();
    if (!sim || (obj && (!bridge::valid_ptr(obj) || !obj->IsValid()))) return empty;
    const auto& config = script::detail::config_rows();
    const std::string_view asset = obj ? obj->GetPrototypeFileName() : sim->map_asset().c_str();
    if (asset.empty()) return empty;
    if (const auto cached = config.markers.find(asset); cached != config.markers.end()) return cached->second;
    auto& idx = config.markers[std::string(asset)];
    const auto path = codec::native::marker_path(std::string(asset));
    const auto bytes = config.files.read(path);
    if (!bytes) return idx;
    auto result = codec::native::read_markers({reinterpret_cast<const char*>(bytes->data()), bytes->size()});
    if (!result) {
        script::detail::script_output(script::ScriptMessage::Severity::Warning, path + ": " + result.error().message);
        return idx;
    }
    idx.list = std::move(*result);
    int i = 0;
    for (const auto& m : idx.list) {
        idx.by_name.emplace(m.name, i);
        for (const auto& [key, count] : m.equipment) idx.by_item.emplace(key, i);
        ++i;
    }
    return idx;
}

const codec::native::PositionMarker* get_marker(GameObject* obj, int i) {
    const auto& list = markers(obj).list;
    return i >= 0 && static_cast<size_t>(i) < list.size() ? &list[i] : nullptr;
}

const sim::DoorAnimation* animation(GameObject* obj, const char* name) {
    auto* s = bridge::simulation();
    if (!s || !bridge::valid_ptr(obj) || !name) return nullptr;
    const auto& states = s->world().anim_states();
    const auto it = states.find(bridge::as_object(*obj));
    if (it == states.end()) return nullptr;
    const auto& doors = it->second.doors;
    const auto d = doors.find(vfs::fold_case(name));
    return d == doors.end() ? nullptr : &d->second;
}
} // namespace

const codec::native::PositionMarker* find_marker(GameObject* obj, const char* name) {
    const auto& index = markers(obj);
    const auto it = index.by_name.find(name ? name : "");
    return it == index.by_name.end() ? nullptr : &index.list[static_cast<size_t>(it->second)];
}

namespace OEMarkers {
int Count(GameObject* obj) { return static_cast<int>(markers(obj).list.size()); }
const char* Name(GameObject* obj, int i) {
    const auto* m = get_marker(obj, i);
    return m ? m->name.c_str() : "";
}
int Find(GameObject* obj, const char* name) {
    const auto& index = markers(obj).by_name;
    auto it = index.find(name ? name : "");
    return it == index.end() ? -1 : it->second;
}
int ForItem(GameObject* obj, const char* key) {
    const auto& index = markers(obj).by_item;
    auto it = index.find(key ? key : "");
    return it == index.end() ? -1 : it->second;
}
Vector Position(GameObject* obj, int i) {
    const auto* m = get_marker(obj, i);
    if (!m) return {};
    auto p = bridge::vec_to_legacy(m->position);
    return obj ? obj->RelativeToWorldPosition(p) : p;
}
Vector Forward(GameObject* obj, int i) {
    const auto* m = get_marker(obj, i);
    if (!m) return {};
    const float yaw = m->yaw * (std::numbers::pi_v<float> / 180.f);
    const float x = std::cos(yaw), y = std::sin(yaw);
    if (!obj) return bridge::vec_to_legacy({x,y,0});
    const auto& w = bridge::simulation()->world();
    const auto& r = w.rotation(w.slot(bridge::as_object(*obj)));
    return bridge::vec_to_legacy({r.m[0][0]*x + r.m[0][1]*y, r.m[1][0]*x + r.m[1][1]*y, r.m[2][0]*x + r.m[2][1]*y});
}
const char* Door(GameObject* obj, int i) {
    const auto* m = get_marker(obj, i);
    return m ? m->door.c_str() : "";
}
int ItemCount(GameObject* obj, int i) {
    const auto* m = get_marker(obj, i);
    return m ? static_cast<int>(m->equipment.size()) : 0;
}
const char* Item(GameObject* obj, int i, int j) {
    const auto* m = get_marker(obj, i);
    if (!m || j < 0 || static_cast<size_t>(j) >= m->equipment.size()) return "";
    return std::next(m->equipment.begin(), j)->first.c_str();
}
int Capacity(GameObject* obj, int i, const char* key) {
    const auto* m = get_marker(obj, i);
    if (!m || !key) return 0;
    auto it = m->equipment.find(key);
    return it == m->equipment.end() ? 0 : it->second;
}
} // namespace OEMarkers

namespace OEAnimation {
void Play(GameObject* obj, const char* name, bool open, float seconds) {
    if (bridge::valid_ptr(obj) && name && std::isfinite(seconds))
        bridge::execute(sim::cmd::PlayDoorAnimation{bridge::as_object(*obj),name,open,seconds,{}});
}
bool IsOpen(GameObject* obj, const char* name) {
    const auto* a = animation(obj, name);
    return a && a->open;
}
bool Moving(GameObject* obj, const char* name) {
    const auto* a = animation(obj, name);
    return a && a->started + a->duration > bridge::simulation()->time();
}
} // namespace OEAnimation
} // namespace oe::legacy_api
