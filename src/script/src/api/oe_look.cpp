// OpenEmery OELook namespace (api/openemery/look.json): scripts set light and colour during play
// (docs/modding/look.md "Scripts"). Every change is a cmd::SetLook, so every player sees it; IsSet
// and Get read what scripts hold, not the look files, which are each player's own.
#include "api/bridge.hpp"

#include "legacy_api.hpp"

#include <string>

namespace oe::legacy_api {
namespace {

void send(sim::cmd::SetLook command) {
    if (bridge::simulation()) {
        bridge::execute(std::move(command));
    }
}

// The setting a script holds and has not let go.
const model::LookOverride* held(const char* setting) {
    const sim::Simulation* s = bridge::simulation();
    const auto param = setting ? model::find_look_param(setting) : std::nullopt;
    if (!s || !param) {
        return nullptr;
    }
    for (const model::LookOverride& o : s->look_overrides()) {
        if (o.param == static_cast<std::uint16_t>(*param) && o.weight_to > 0) {
            return &o;
        }
    }
    return nullptr;
}

} // namespace

namespace OELook {

void Set(const char* setting, float value, float seconds) {
    if (setting && *setting) {
        send({setting, value, value, value, seconds, false});
    }
}

void SetColor(const char* setting, float r, float g, float b, float seconds) {
    if (setting && *setting) {
        send({setting, r, g, b, seconds, false});
    }
}

void Clear(const char* setting, float seconds) {
    if (setting && *setting) {
        send({setting, 0, 0, 0, seconds, true});
    }
}

void ClearAll(float seconds) {
    send({std::string(), 0, 0, 0, seconds, true});
}

bool IsSet(const char* setting) {
    return held(setting) != nullptr;
}

float Get(const char* setting) {
    if (const model::LookOverride* o = held(setting)) {
        return o->to[0];
    }
    const auto param = setting ? model::find_look_param(setting) : std::nullopt;
    return param ? model::kLookParamInfo[static_cast<std::size_t>(*param)].initial : 0.0f;
}

// r, g, b in x, y, z; the built-in value (as Get) when no script holds the setting.
Vector GetColor(const char* setting) {
    if (const model::LookOverride* o = held(setting)) {
        return Vector(o->to[0], o->to[1], o->to[2]);
    }
    const float v = Get(setting);
    return Vector(v, v, v);
}

} // namespace OELook
} // namespace oe::legacy_api
